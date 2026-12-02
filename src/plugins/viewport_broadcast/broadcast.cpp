#include "broadcast.h"
#include "video_encoder.h"

#include "usdcc/peers/channel.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"

#include "usdcc/core/worker.h"

#include <QBuffer>
#include <QJsonArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QImageWriter>
#include <QLoggingCategory>

#include <cmath>
#include <optional>

namespace usdcc::broadcast {

namespace {

Q_LOGGING_CATEGORY(lcBroadcast, "usdcc.broadcast")

using usdcc::peers::Channel;
using usdcc::peers::Delivery;
using usdcc::peers::Peer;
using usdcc::peers::Room;

constexpr char kChatChannel[] = "chat";

bool isWatcher(const Peer& peer) { return peer.kind == Peer::Kind::Guest; }

QByteArray toJpeg(const QImage& image, int quality) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(quality);
    // Empty when Qt's JPEG plugin (imageformats/qjpeg.dll) isn't beside the app.
    return writer.write(image) ? bytes : QByteArray();
}

}  // namespace

// What the worker made of one picture: a JPEG, an H.264 frame, or both.
struct Broadcast::Encoded {
    bool jpegDone = false;
    QByteArray jpeg;
    QSize size;
    size_t hash = 0;
    int quality = 0;
    bool unchanged = false;
    double ms = 0.0;
    bool videoDone = false;
    std::optional<VideoEncoder::Frame> frame;  // nullopt: the encoder failed
    qint64 timestampUs = 0;
};

Broadcast::Broadcast(QObject* parent) : QObject(parent) {
    m_keyRetry.setSingleShot(true);
    connect(&m_keyRetry, &QTimer::timeout, this, [this] { sendNext(); });
    m_still.setSingleShot(true);
    connect(&m_still, &QTimer::timeout, this, [this] {
        // The picture stopped changing: the same one again, sharper (§3).
        m_sharpPending = true;
        sendNext();
    });
}

Broadcast* Broadcast::start(usdcc::peers::Peers* peers, FrameSource* source, const Options& options, QString* error,
                            QObject* parent) {
    if (!peers || !source) {
        if (error) *error = QStringLiteral("Nothing to broadcast");
        return nullptr;
    }
    usdcc::peers::HostOptions host;
    host.name = options.name;
    host.address = options.address;
    host.port = options.port;
    host.admission = usdcc::peers::Admission::Invited;  // The link is the invitation, and it isn't announced
    host.guests = true;
    host.pageDirectory = options.pageDirectory;
    host.allowedOrigins = options.allowedOrigins;
    // The tunnel's pages come from its origin: they may open the WebSocket.
    if (options.publicAddress.isValid() && !options.publicAddress.host().isEmpty()) {
        const QString origin = options.publicAddress.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment |
                                                              QUrl::RemoveUserInfo | QUrl::StripTrailingSlash)
                                   .toString();
        if (!host.allowedOrigins.contains(origin)) host.allowedOrigins.append(origin);
    }
    host.limits.maxGuests = options.maxGuests;
    if (options.relay.isValid()) {
        // Phase 4b: watchers anywhere, through the relay, which serves the page.
        host.relay = options.relay;
        host.relayToken = options.relayToken;
    }
    Room* room = peers->host(host, error);
    if (!room) return nullptr;

    auto* broadcast = new Broadcast(parent);
    broadcast->m_room = room;
    broadcast->m_source = source;
    broadcast->m_options = options;

    Channel* view = room->channel(QString::fromLatin1(kViewChannel), Delivery::LatestOnly);
    view->setSenders(usdcc::peers::Senders::Host);
    view->setOpenToGuests(true);
    // A newcomer sees the picture at once, not at the next change.
    view->setSnapshotProvider([broadcast] {
        Channel::Snapshot snapshot;
        snapshot.body = broadcast->frameBody();
        snapshot.bytes = broadcast->m_latest;
        return snapshot;
    });
    broadcast->m_view = view;
    // The room's chat, which the Peers panel shows: watchers talk there too.
    room->channel(QString::fromLatin1(kChatChannel))->setOpenToGuests(true);
    // Navigating: watchers ask and move, to the host only. Not opened for a source that
    // can't be navigated, so the page offers nothing (phase 5: a Render View).
    if (source->canNavigate()) {
        Channel* nav = room->channel(QString::fromLatin1(kNavChannel), Delivery::Direct);
        nav->setOpenToGuests(true);
        broadcast->m_nav = nav;
        connect(nav, &Channel::received, broadcast, &Broadcast::onNav);
    }
    // H.264 (§11.9), only where this machine has an encoder: a page that can decode it asks.
    if (options.video && (options.videoEncoder || VideoEncoder::isAvailable())) {
        Channel* video = room->channel(QString::fromLatin1(kVideoChannel), Delivery::Direct);
        video->setOpenToGuests(true);
        broadcast->m_video = video;
        connect(video, &Channel::received, broadcast, &Broadcast::onVideo);
    }
    broadcast->m_clock.start();

    connect(room, &Room::relayReady, broadcast, &Broadcast::linkChanged);
    connect(room, &Room::relayFailed, broadcast, &Broadcast::relayFailed);
    connect(room, &Room::peerJoined, broadcast, [broadcast](const Peer& peer) {
        if (!isWatcher(peer)) return;
        qCInfo(lcBroadcast).noquote() << peer.name << "is watching";
        Q_EMIT broadcast->watcherJoined(peer);
        Q_EMIT broadcast->watchersChanged();
        broadcast->tellNavigator(peer.id);
        // Nothing is grabbed while nobody watches: the newcomer's snapshot may be old, and a
        // change since then is sent now. No JPEG is made while everyone is on video, so then
        // the snapshot may be old too: a fresh picture follows.
        if (!broadcast->m_videoWatchers.isEmpty()) broadcast->m_dirty = true;
        broadcast->sendNext();
    });
    connect(room, &Room::peerLeft, broadcast, [broadcast](const Peer& peer, const QString&) {
        if (!isWatcher(peer)) return;
        if (broadcast->m_asking.removeAll(peer.id) > 0 && peer.id != broadcast->m_navigator) {
            Q_EMIT broadcast->navigatorChanged();
        }
        if (peer.id == broadcast->m_navigator) broadcast->setNavigator({});
        broadcast->m_videoWatchers.remove(peer.id);
        Q_EMIT broadcast->watchersChanged();
    });
    connect(room, &Room::closed, broadcast, [broadcast](const QString& reason) {
        if (broadcast->m_stopped) return;
        broadcast->m_stopped = true;
        broadcast->m_still.stop();
        broadcast->m_keyRetry.stop();
        qCInfo(lcBroadcast).noquote() << "Broadcast ended:" << reason;
        Q_EMIT broadcast->stopped(reason);
    });
    connect(source, &FrameSource::frameChanged, broadcast, &Broadcast::frameChanged);
    connect(source, &FrameSource::gone, broadcast, [broadcast](const QString& reason) { broadcast->stop(reason); });
    connect(source, &QObject::destroyed, broadcast, [broadcast] { broadcast->stop(QStringLiteral("The viewport closed")); });

    qCInfo(lcBroadcast).noquote() << "Broadcasting" << source->title() << "on port" << room->port();
    broadcast->frameChanged();
    return broadcast;
}

Broadcast::~Broadcast() {
    m_still.stop();
    m_keyRetry.stop();
    if (!m_room) return;
    // Not told of its own closing: nothing of this is left to tell.
    disconnect(m_room, nullptr, this, nullptr);
    if (!m_stopped && m_room->state() != Room::State::Closed) m_room->close(QStringLiteral("The broadcast ended"));
}

usdcc::peers::Room* Broadcast::room() const { return m_room; }

QUrl Broadcast::localLink() const { return m_room && !m_room->isRelayed() ? m_room->guestLink() : QUrl(); }

bool Broadcast::isRelayed() const { return m_room && m_room->isRelayed(); }

QUrl Broadcast::link() const {
    if (isRelayed()) return m_room->guestLink();  // The relay's page, once it has the room
    const QUrl local = localLink();
    const QUrl& address = m_options.publicAddress;
    if (local.isEmpty() || !address.isValid() || address.host().isEmpty()) return local;
    // The tunnel's address, its path ending in "/" so the page's own files resolve under it.
    QUrl url = address.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::RemoveUserInfo);
    if (!url.path().endsWith(u'/')) url.setPath(url.path() + u'/');
    url.setFragment(local.fragment());
    return url;
}

QList<Peer> Broadcast::watchers() const {
    QList<Peer> result;
    if (!m_room) return result;
    for (const Peer& peer : m_room->peers()) {
        if (isWatcher(peer)) result.append(peer);
    }
    return result;
}

QStringList Broadcast::videoWatchers() const {
    QStringList result;
    for (auto it = m_videoWatchers.cbegin(); it != m_videoWatchers.cend(); ++it) {
        if (it->started) result.append(it.key());
    }
    return result;
}

// Who gets JPEG: everyone not on video yet.
QStringList Broadcast::jpegWatchers() const {
    QStringList result;
    for (const Peer& watcher : watchers()) {
        if (!m_videoWatchers.value(watcher.id).started) result.append(watcher.id);
    }
    return result;
}

bool Broadcast::videoKeyWanted() const {
    for (const VideoWatcher& watcher : m_videoWatchers) {
        if (watcher.needsKey) return true;
    }
    return false;
}

bool Broadcast::isLive() const { return !m_stopped && m_room && m_room->state() != Room::State::Closed; }

void Broadcast::stop(const QString& reason) {
    if (!isLive()) return;
    m_room->close(reason.isEmpty() ? QStringLiteral("The broadcast ended") : reason);
}

bool Broadcast::allowNavigating(const QString& watcher) {
    if (!isLive() || !m_nav || !m_room->peer(watcher).isValid()) return false;
    m_asking.removeAll(watcher);
    setNavigator(watcher);
    return true;
}

void Broadcast::denyNavigating(const QString& watcher) {
    if (m_asking.removeAll(watcher) == 0) return;
    if (m_nav && isLive()) m_nav->send(QStringLiteral("denied"), {}, {}, watcher);
    Q_EMIT navigatorChanged();
}

void Broadcast::takeBack() { setNavigator({}); }

void Broadcast::setNavigator(const QString& id) {
    if (id == m_navigator) return;
    m_navigator = id;
    qCInfo(lcBroadcast).noquote() << (id.isEmpty() ? QStringLiteral("Nobody navigates")
                                                   : QStringLiteral("%1 navigates").arg(m_room->peer(id).name));
    tellNavigator();
    Q_EMIT navigatorChanged();
}

// Who navigates, to each watcher (or to `to` alone): the page shows it, and the one
// named moves the camera.
void Broadcast::tellNavigator(const QString& to) {
    if (!m_nav || !isLive()) return;
    const QJsonObject body{{QStringLiteral("id"), m_navigator},
                           {QStringLiteral("name"), m_navigator.isEmpty() ? QString() : m_room->peer(m_navigator).name}};
    for (const Peer& watcher : watchers()) {
        if (to.isEmpty() || watcher.id == to) m_nav->send(QStringLiteral("navigator"), body, {}, watcher.id);
    }
}

// What a watcher sends on the nav channel: a closed list (§9), each checked.
void Broadcast::onNav(const usdcc::peers::Message& message) {
    if (!isLive() || !m_room) return;
    const Peer from = m_room->peer(message.from);
    if (!isWatcher(from)) return;
    const QString& type = message.type;
    if (type == QLatin1String("ask")) {
        if (from.id == m_navigator || m_asking.contains(from.id)) return;
        m_asking.append(from.id);
        qCInfo(lcBroadcast).noquote() << from.name << "asks to navigate";
        Q_EMIT navigateAsked(from);
        Q_EMIT navigatorChanged();
        return;
    }
    if (type == QLatin1String("cancel")) {
        // Asked and changed their mind, or navigated and stopped.
        if (m_asking.removeAll(from.id) > 0) Q_EMIT navigatorChanged();
        if (from.id == m_navigator) setNavigator({});
        return;
    }
    static const QStringList moves{QStringLiteral("orbit"), QStringLiteral("pan"), QStringLiteral("zoom"),
                                   QStringLiteral("fit")};
    if (!moves.contains(type)) {
        m_room->remove(from.id, QStringLiteral("The page sent something a watcher can't"));
        return;
    }
    // Fractions of the picture, at most a whole one a move; zoom in notches.
    const double x = message.body.value(type == QLatin1String("zoom") ? QStringLiteral("steps") : QStringLiteral("x")).toDouble();
    const double y = message.body.value(QStringLiteral("y")).toDouble();
    const double limit = type == QLatin1String("zoom") ? 10.0 : 1.0;
    if (from.id != m_navigator || !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > limit || std::abs(y) > limit ||
        !m_source || !m_source->navigate(type, x, y)) {
        ++m_stats.movesRefused;
        return;
    }
    ++m_stats.moves;
}

QJsonObject Broadcast::frameBody() const {
    return {{QStringLiteral("w"), m_latestSize.width()},
            {QStringLiteral("h"), m_latestSize.height()},
            {QStringLiteral("title"), m_source ? m_source->title() : QString()}};
}

void Broadcast::frameChanged() {
    m_dirty = true;
    m_still.start(m_options.stillAfterMs);
    sendNext();
}

// Grabs and compresses the newest picture when the last one is done: at the encoder's
// pace, not the viewport's, and never two at once. JPEG goes latest only, so a slow watcher
// gets fewer pictures, never older ones; H.264 goes to each video watcher that keeps up
// (sendVideo()).
void Broadcast::sendNext() {
    if (!isLive() || m_encoding || !m_source) return;
    if (watchers().isEmpty()) return;  // Grabbing costs the UI thread: only for someone
    const bool jpeg = !jpegWatchers().isEmpty();
    const bool video = m_encoder && !m_videoWatchers.isEmpty();
    if (m_dirty) {
        m_dirty = false;
        // Once the picture has been still for a while (the timer ran out before anyone
        // watched), the sharp one follows this one at once; else when the timer runs out.
        m_sharpPending = !m_still.isActive();
        const QImage image = m_source->grab();
        if (image.isNull()) return;
        m_lastImage = image;
        encode(image, m_options.movingQuality, jpeg, video);
    } else if (m_sharpPending) {
        m_sharpPending = false;
        // JPEG once more, sharper; H.264 once more, which refines the still picture.
        const bool sharper = jpeg && m_lastQuality < m_options.stillQuality;
        if (!m_lastImage.isNull() && (sharper || video)) encode(m_lastImage, m_options.stillQuality, sharper, video);
    } else if (video && videoKeyWanted() && !m_lastImage.isNull()) {
        // A watcher waits for a key frame and the picture is still: one of the same picture.
        encode(m_lastImage, m_options.stillQuality, false, true);
    }
}

void Broadcast::encode(const QImage& image, int quality, bool jpeg, bool video) {
    m_encoding = true;
    const size_t lastHash = m_lastHash;
    const int lastQuality = m_lastQuality;
    const int maxWidth = m_options.maxWidth;
    const bool sharp = quality >= m_options.stillQuality;
    const std::shared_ptr<VideoEncoder> encoder = video ? m_encoder : nullptr;
    const bool key = video && videoKeyWanted();
    const qint64 timestampUs = m_clock.nsecsElapsed() / 1000;
    // An exception from the JPEG writer or the system's encoder is logged, and encoded() still
    // runs, so the next picture can try. The encoder may be left half-way through a frame:
    // video stops (JPEG for everyone), as when it reports a failure.
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.broadcast", .what = "Encoding a picture"},
        [image, quality, lastHash, lastQuality, maxWidth, sharp, jpeg, encoder, key, timestampUs] {
            Encoded result;
            if (jpeg) {
                QElapsedTimer timer;
                timer.start();
                result.jpegDone = true;
                result.quality = quality;
                result.hash = qHashBits(image.constBits(), static_cast<size_t>(image.sizeInBytes()));
                // The same picture again, no sharper than it went: nothing to send.
                result.unchanged = result.hash == lastHash && quality <= lastQuality;
                result.size = image.size();
                if (!result.unchanged) {
                    const QImage scaled =
                        image.width() > maxWidth
                            ? image.scaledToWidth(maxWidth, sharp ? Qt::SmoothTransformation : Qt::FastTransformation)
                            : image;
                    result.jpeg = toJpeg(scaled, quality);
                    result.size = scaled.size();
                }
                result.ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
            }
            if (encoder) {
                result.videoDone = true;
                result.timestampUs = timestampUs;
                result.frame = encoder->encode(VideoEncoder::fit(image, maxWidth, sharp), timestampUs, key);
            }
            return result;
        },
        [this, video = encoder != nullptr](std::optional<Encoded> result) {
            if (!result) {
                result.emplace();
                result->videoDone = video;  // With no frame: the encoder failed
            }
            encoded(*result);
        });
}

void Broadcast::encoded(const Encoded& result) {
    m_encoding = false;
    if (result.jpegDone) {
        if (result.unchanged) {
            ++m_stats.unchanged;
        } else if (result.jpeg.isEmpty()) {
            if (!m_warnedEncoder) qCWarning(lcBroadcast) << "No JPEG: is imageformats/qjpeg.dll beside the app?";
            m_warnedEncoder = true;
        } else if (isLive() && m_view) {
            m_lastHash = result.hash;
            m_lastQuality = result.quality;
            m_latest = result.jpeg;
            m_latestSize = result.size;
            // Not to those on video: they'd decode both.
            const QStringList to = jpegWatchers();
            if (!to.isEmpty()) m_view->sendToMany(QStringLiteral("frame"), frameBody(), result.jpeg, to);
            ++m_stats.sent;
            m_stats.bytes += result.jpeg.size();
            m_stats.encodeMs = result.ms;
            m_stats.size = result.size;
        }
    }
    if (result.videoDone && isLive()) {
        if (!result.frame) {
            stopVideo(tr("The H.264 encoder failed"));
        } else if (!result.frame->annexB.isEmpty()) {
            sendVideo(result);
        }
    }
    sendNext();
}

// An H.264 frame to the video watchers that can take it: a key frame to each one with room
// in its queue, a difference to each that has decoded everything before it and has room. A
// watcher without room misses this one, and so every difference until a key frame: it
// never decodes one without the frame before (§11.7). sendNext() then makes a key frame.
void Broadcast::sendVideo(const Encoded& result) {
    const VideoEncoder::Frame& frame = *result.frame;  // NOLINT(bugprone-unchecked-optional-access): its only caller checks result.frame
    QStringList to;
    for (auto it = m_videoWatchers.begin(); it != m_videoWatchers.end(); ++it) {
        VideoWatcher& watcher = it.value();
        const bool room = m_room->queuedBytes(it.key()) < m_options.videoBudgetBytes;
        if (room && (frame.key || (watcher.started && !watcher.needsKey))) {
            to.append(it.key());
            if (frame.key) {
                watcher.needsKey = false;
                watcher.started = true;
            }
        } else {
            if (!room) watcher.needsKey = true;
            ++m_stats.videoSkipped;
        }
    }
    if (!to.isEmpty() && m_video) {
        QJsonObject body{{QStringLiteral("w"), frame.size.width()},
                         {QStringLiteral("h"), frame.size.height()},
                         {QStringLiteral("key"), frame.key},
                         {QStringLiteral("ts"), result.timestampUs},
                         {QStringLiteral("title"), m_source ? m_source->title() : QString()}};
        if (frame.key) body.insert(QStringLiteral("codec"), frame.codec);
        m_video->sendToMany(QStringLiteral("frame"), body, frame.annexB, to);
        ++m_stats.videoSent;
        m_stats.videoBytes += frame.annexB.size();
        if (frame.key) {
            ++m_stats.keyFrames;
            m_stats.videoCodec = frame.codec;
        }
    }
    // One still waiting (no room yet): try again soon, even if the picture doesn't change.
    if (videoKeyWanted()) m_keyRetry.start(200);
}

// What a watcher says on the video channel (§11.9): a closed list.
void Broadcast::onVideo(const usdcc::peers::Message& message) {
    if (!isLive() || !m_room || !m_video) return;
    const Peer from = m_room->peer(message.from);
    if (!isWatcher(from)) return;
    const QString& type = message.type;
    if (type == QLatin1String("want")) {
        if (!m_encoder && !m_videoFailed) {
            QString why;
            std::unique_ptr<VideoEncoder> encoder =
                m_options.videoEncoder ? m_options.videoEncoder(&why)
                                       : VideoEncoder::create({.bitsPerSecond = m_options.videoBitsPerSecond}, &why);
            if (encoder) {
                m_stats.videoEncoder = encoder->name();
                qCInfo(lcBroadcast).noquote() << "H.264 with" << encoder->name();
                m_encoder = std::move(encoder);
            } else {
                qCWarning(lcBroadcast).noquote() << "No H.264:" << why;
                m_videoFailed = true;
                m_videoFailure = why;
            }
        }
        if (!m_encoder) {
            m_video->send(QStringLiteral("unavailable"), {{QStringLiteral("reason"), m_videoFailure}}, {}, from.id);
            return;
        }
        m_videoWatchers.insert(from.id, VideoWatcher{});
        sendNext();
        return;
    }
    if (type == QLatin1String("key")) {
        // Its decoder failed: it waits for a key frame and skips what comes before.
        auto found = m_videoWatchers.find(from.id);
        if (found != m_videoWatchers.end()) {
            found->needsKey = true;
            sendNext();
        }
        return;
    }
    if (type == QLatin1String("stop")) {
        // Back to JPEG (its browser can't decode what this encoder makes).
        if (m_videoWatchers.remove(from.id) > 0) {
            // The last JPEG at once (the others had it), and a fresh one if it's old.
            if (!m_latest.isEmpty()) m_view->send(QStringLiteral("frame"), frameBody(), m_latest, from.id);
            m_dirty = true;
            sendNext();
        }
        return;
    }
    m_room->remove(from.id, QStringLiteral("The page sent something a watcher can't"));
}

void Broadcast::stopVideo(const QString& reason) {
    qCWarning(lcBroadcast).noquote() << "H.264 stopped:" << reason;
    for (auto it = m_videoWatchers.cbegin(); it != m_videoWatchers.cend(); ++it) {
        if (m_video) m_video->send(QStringLiteral("unavailable"), {{QStringLiteral("reason"), reason}}, {}, it.key());
        if (m_view && !m_latest.isEmpty()) m_view->send(QStringLiteral("frame"), frameBody(), m_latest, it.key());
    }
    m_videoWatchers.clear();
    m_encoder.reset();
    m_videoFailed = true;
    m_videoFailure = reason;
    m_dirty = true;  // They are on JPEG again: a picture for them
}

}  // namespace usdcc::broadcast

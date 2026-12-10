#include "usdcc/ui/peer_relays.h"

#include "usdcc/ui/peers_controller.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>
#include <QUrl>

namespace usdcc::ui {

namespace {

const QString kName = QStringLiteral("name");
const QString kUrl = QStringLiteral("url");
const QString kToken = QStringLiteral("token");

QString tr(const char* text) {
    return QCoreApplication::translate("usdcc::ui::PeerRelays", text);
}

QString settingText(const char* key) {
    return QString::fromStdString(core::Settings::instance().get<std::string>(key));
}

// Whose the relay of the old settings is: the studio config that locks its URL, or whose
// default the URL still is.
QString legacySetBy() {
    const auto& settings = core::Settings::instance();
    if (settings.isLocked(PeersController::relayUrlKey)) {
        return QString::fromStdString(settings.lockedBy(PeersController::relayUrlKey));
    }
    if (settings.isDefault(PeersController::relayUrlKey)) {
        return QString::fromStdString(settings.defaultBy(PeersController::relayUrlKey));
    }
    return {};
}

// What that relay is called while it has no name of its own: after its studio, else its
// host, and not as one of `taken` is.
QString legacyNameFor(const QString& url, const QStringList& taken) {
    PeerRelay relay;
    relay.url = url;
    const QString studio = legacySetBy();
    const QString base = studio.isEmpty() ? relay.host() : studio;
    QString name = base;
    for (int n = 2; taken.contains(name, Qt::CaseInsensitive); ++n) {
        name = QStringLiteral("%1 %2").arg(base).arg(n);
    }
    return name;
}

// Peers/relays as it is stored.
QList<PeerRelay> listed() {
    QList<PeerRelay> relays;
    const QJsonArray array = QJsonDocument::fromJson(settingText(PeersController::relaysKey).toUtf8()).array();
    for (const QJsonValue& value : array) {
        QJsonObject object = value.toObject();
        PeerRelay relay;
        relay.name = object.take(kName).toString().trimmed();
        relay.url = object.take(kUrl).toString().trimmed();
        relay.token = object.take(kToken).toString();
        relay.more = object;
        if (!relay.name.isEmpty() && !relay.url.isEmpty()) {
            relays.append(relay);
        }
    }
    return relays;
}

}  // namespace

QString PeerRelay::host() const {
    const QUrl relay(url.trimmed());
    if (relay.host().isEmpty()) {
        return url.trimmed();
    }
    return relay.port() > 0 ? QStringLiteral("%1:%2").arg(relay.host()).arg(relay.port()) : relay.host();
}

bool PeerRelay::usable() const {
    const QUrl relay(url.trimmed());
    return relay.isValid() && !relay.host().isEmpty() && (relay.scheme() == u"wss" || relay.scheme() == u"ws");
}

QList<PeerRelay> peerRelays() {
    const auto& settings = core::Settings::instance();
    if (!settings.contains(PeersController::relayUrlKey) || !settings.contains(PeersController::relaysKey)) {
        return {};
    }
    QList<PeerRelay> relays = listed();
    const QString url = settingText(PeersController::relayUrlKey).trimmed();
    if (!url.isEmpty()) {
        QStringList taken;
        for (const PeerRelay& relay : relays) {
            taken.append(relay.name);
        }
        PeerRelay first;
        first.legacy = true;
        first.url = url;
        first.token = settingText(PeersController::relayTokenKey);
        first.setBy = legacySetBy();
        first.name = settingText(PeersController::relayNameKey).trimmed();
        if (first.name.isEmpty()) {
            first.name = legacyNameFor(url, taken);
        }
        first.nameLocked = settings.isLocked(PeersController::relayNameKey);
        first.urlLocked = settings.isLocked(PeersController::relayUrlKey);
        first.tokenLocked = settings.isLocked(PeersController::relayTokenKey);
        relays.prepend(first);
    }
    return relays;
}

bool peerRelaysLocked() {
    return core::Settings::instance().isLocked(PeersController::relaysKey);
}

QString setPeerRelays(const QList<PeerRelay>& relays) {
    auto& settings = core::Settings::instance();
    QStringList names;
    for (int i = 0; i < relays.size(); ++i) {
        const QString name = relays[i].name.trimmed();
        if (name.isEmpty()) {
            return tr("A relay needs a name");
        }
        if (relays[i].url.trimmed().isEmpty()) {
            return tr("%1 needs a URL (wss://relay.example)").arg(name);
        }
        if (names.contains(name, Qt::CaseInsensitive)) {
            return tr("Two relays are named %1").arg(name);
        }
        names.append(name);
        if (relays[i].legacy && i > 0) {
            return tr("%1 can't be moved from the first place").arg(name);
        }
    }
    const QList<PeerRelay> before = peerRelays();
    const PeerRelay* old = !before.isEmpty() && before.first().legacy ? &before.first() : nullptr;
    const PeerRelay* kept = !relays.isEmpty() && relays.first().legacy ? &relays.first() : nullptr;
    const auto lockedBy = [&settings](const char* key) { return QString::fromStdString(settings.lockedBy(key)); };

    // What a studio config locks stays as it is: said before anything is stored.
    const QString url = kept ? kept->url.trimmed() : QString();
    const QString token = kept ? kept->token : QString();
    if (settings.isLocked(PeersController::relayUrlKey) && url != settingText(PeersController::relayUrlKey).trimmed()) {
        return old && !kept ? tr("%1 is set by %2 and can't be removed").arg(old->name, lockedBy(PeersController::relayUrlKey))
                            : tr("That relay's URL is set by %1").arg(lockedBy(PeersController::relayUrlKey));
    }
    if (settings.isLocked(PeersController::relayTokenKey) && kept &&
        token != settingText(PeersController::relayTokenKey)) {
        return tr("That relay's token is set by %1").arg(lockedBy(PeersController::relayTokenKey));
    }
    QJsonArray array;
    for (const PeerRelay& relay : relays) {
        if (relay.legacy) {
            continue;
        }
        QJsonObject object = relay.more;
        object.insert(kName, relay.name.trimmed());
        object.insert(kUrl, relay.url.trimmed());
        if (relay.token.isEmpty()) {
            object.remove(kToken);
        } else {
            object.insert(kToken, relay.token);
        }
        array.append(object);
    }
    const std::string list =
        array.isEmpty() ? std::string() : QJsonDocument(array).toJson(QJsonDocument::Compact).toStdString();
    // As lists: "[]", which a studio config locks it to, is no relay too.
    const bool listChanges =
        array != QJsonDocument::fromJson(settingText(PeersController::relaysKey).toUtf8()).array();
    if (listChanges && settings.isLocked(PeersController::relaysKey)) {
        return tr("The relays are set by %1: none can be added, changed or removed")
            .arg(lockedBy(PeersController::relaysKey));
    }

    if (listChanges && !settings.setValue(PeersController::relaysKey, list)) {
        return tr("The relays couldn't be stored");
    }
    if (!old && !kept) {
        return {};
    }
    // An empty URL rather than a reset: a studio's default would be back otherwise.
    settings.setValue(PeersController::relayTokenKey, token.toStdString());
    settings.setValue(PeersController::relayUrlKey, url.toStdString());
    if (!settings.isLocked(PeersController::relayNameKey)) {
        // Only a name the user gave is stored: without one it follows the studio or the host.
        QStringList taken = names;
        if (kept) {
            taken.removeFirst();
        }
        const QString name = kept ? kept->name.trimmed() : QString();
        if (!kept || name == legacyNameFor(url, taken)) {
            settings.reset(PeersController::relayNameKey);
        } else {
            settings.setValue(PeersController::relayNameKey, name.toStdString());
        }
    }
    return {};
}

std::optional<PeerRelay> peerRelayFor(const QString& name, QString* error) {
    const QList<PeerRelay> relays = peerRelays();
    const QString wanted = name.trimmed();
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return std::nullopt;
    };
    if (relays.isEmpty()) {
        return fail(tr("There is no relay in Settings > Peers > Relays"));
    }
    for (const PeerRelay& relay : relays) {
        if (wanted.isEmpty() || relay.name.compare(wanted, Qt::CaseInsensitive) == 0) {
            if (!relay.usable()) {
                return fail(tr("The URL of %1 in Settings > Peers > Relays isn't a ws:// or wss:// URL").arg(relay.name));
            }
            return relay;
        }
    }
    return fail(tr("There is no relay named \"%1\" in Settings > Peers > Relays").arg(wanted));
}

std::string peerRelaysRefused(const core::SettingValue& value) {
    const std::string* text = std::get_if<std::string>(&value);
    if (!text) {
        return "The relays are a text";
    }
    if (text->empty()) {
        return {};
    }
    QJsonParseError problem;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(*text), &problem);
    if (problem.error != QJsonParseError::NoError || !document.isArray()) {
        return R"(The relays are a JSON list: [{"name": "Studio A", "url": "wss://relay.example", "token": "..."}])";
    }
    QStringList names;
    for (const QJsonValue& entry : document.array()) {
        const QJsonObject object = entry.toObject();
        const QString name = object.value(kName).toString().trimmed();
        if (!entry.isObject() || name.isEmpty() || object.value(kUrl).toString().trimmed().isEmpty()) {
            return "Every relay needs a name and a url";
        }
        if (object.contains(kToken) && !object.value(kToken).isString()) {
            return "A relay's token is a text";
        }
        if (names.contains(name, Qt::CaseInsensitive)) {
            return "Two relays are named " + name.toStdString();
        }
        names.append(name);
    }
    return {};
}

}  // namespace usdcc::ui

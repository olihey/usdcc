#include "usdcc/usd/playblast.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/audio_playback.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_sound.h"
#include "usdcc/video/writer.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {
// Four digits, and the fraction when there is one: 0012, 0012.5, -0003.
QString frameText(double frame) {
    const double whole = std::round(frame);
    if (std::abs(frame - whole) < 1e-6) {
        const long long n = static_cast<long long>(whole);
        return (n < 0 ? QStringLiteral("-") : QString()) + QStringLiteral("%1").arg(std::llabs(n), 4, 10, QLatin1Char('0'));
    }
    QString text = QString::number(frame, 'f', 3);
    while (text.endsWith(QLatin1Char('0'))) text.chop(1);
    const int dot = text.indexOf(QLatin1Char('.'));
    const QString integer = text.left(dot);
    const bool negative = integer.startsWith(QLatin1Char('-'));
    const QString digits = negative ? integer.mid(1) : integer;
    return (negative ? QStringLiteral("-") : QString()) + digits.rightJustified(4, QLatin1Char('0')) + text.mid(dot);
}

bool hasFrameToken(const QString& pattern) {
    return pattern.contains(QStringLiteral("<frame>")) || pattern.contains(QStringLiteral("####")) ||
           pattern.contains(QStringLiteral("$F"));
}

// The one file for all the frames of `pattern`: its name without their number.
QString withoutFrame(const QString& pattern, const QString& extension) {
    static const QRegularExpression token(QStringLiteral(R"([ ._-]*(<frame>|####|\$F4|\$F))"));
    static const QRegularExpression slash(QStringLiteral(R"([/\\])"));
    const qsizetype nameAt = pattern.lastIndexOf(slash) + 1;
    QString folder = pattern.left(nameAt);
    // One folder for each frame: the sound goes beside those.
    if (const qsizetype number = folder.indexOf(token); number >= 0) {
        folder.truncate(folder.left(token.match(folder).capturedStart(1)).lastIndexOf(slash) + 1);
    }
    QString name = pattern.mid(nameAt);
    if (const qsizetype dot = name.lastIndexOf(QLatin1Char('.')); dot > 0) name.truncate(dot);
    name.remove(token);
    static const QRegularExpression separators(QStringLiteral("^[ ._-]+"));
    name.remove(separators);
    return folder + (name.isEmpty() ? QStringLiteral("playblast") : name) + extension;
}

// Pumps events until `done`, or `timeoutMs`.
bool waitFor(const std::function<bool()>& done, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}
}  // namespace

QString playblastFile(const QString& pattern, double frame) {
    QString path = pattern;
    if (!hasFrameToken(path)) {
        const int slash = std::max(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
        const int dot = path.lastIndexOf(QLatin1Char('.'));
        path = dot > slash ? path.left(dot) + QStringLiteral(".<frame>") + path.mid(dot) : path + QStringLiteral(".<frame>");
    }
    const QString number = frameText(frame);
    path.replace(QStringLiteral("<frame>"), number);
    path.replace(QStringLiteral("####"), number);
    path.replace(QStringLiteral("$F4"), number);
    path.replace(QStringLiteral("$F"), number);
    return path;
}

bool isPlayblastVideo(const QString& pattern) { return pattern.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive); }

QString playblastVideoFile(const QString& pattern) { return withoutFrame(pattern, QStringLiteral(".mp4")); }

QString playblastSoundFile(const QString& pattern) { return withoutFrame(pattern, QStringLiteral(".wav")); }

bool soundFits(const QString& pattern, double step) {
    return isPlayblastVideo(pattern) || step <= 0.0 || std::abs(step - 1.0) < 1e-9;
}

std::vector<double> playblastFrames(const PlayblastOptions& options) {
    std::vector<double> frames;
    const TimeRange range = ordered(options.frames);
    const double step = options.step > 0.0 ? options.step : 1.0;
    for (double frame = range.start; frame <= range.end + 1e-9; frame += step) frames.push_back(frame);
    return frames;
}

namespace {
// `image` in the middle of a black picture of `size`, as large as it fits.
QImage fitted(const QImage& image, QSize size) {
    QImage picture(size, QImage::Format_RGB32);
    picture.fill(Qt::black);
    QImage shown = image;
    shown.setDevicePixelRatio(1.0);
    // A row or a column more than the video has is cut off: scaling would blur the rest.
    const QSize over = shown.size() - size;
    const bool fits = over.width() >= 0 && over.width() <= 1 && over.height() >= 0 && over.height() <= 1;
    if (!fits) shown = shown.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&picture);
    painter.drawImage(fits ? QPoint() : QPoint((size.width() - shown.width()) / 2, (size.height() - shown.height()) / 2), shown);
    return picture;
}

// The size of a video of pictures of `size`: even, and not too large for an encoder.
QSize videoSize(QSize size) {
    const QSize most(video::kMostWidth, video::kMostHeight);
    if (size.width() > most.width() || size.height() > most.height()) size.scale(most, Qt::KeepAspectRatio);
    return {std::max(2, size.width() / 2 * 2), std::max(2, size.height() / 2 * 2)};
}

// One video of the frames. A picture waits for the next one, as the sound goes from this camera's
// place to that one's.
class PlayblastVideo {
public:
    PlayblastVideo(const Stage& stage, const PlayblastOptions& options, const std::vector<double>& frames, bool sounds)
        : m_file(playblastVideoFile(options.pattern)), m_step(options.step > 0.0 ? options.step : 1.0) {
        m_format.rate = video::rateOf(timeCodesPerSecond(stage.usdStage()) / m_step);
        m_format.sound = sounds;
        if (sounds) m_sound = std::make_unique<StageSound>(stage, TimeRange{frames.front(), frames.back() + m_step - 1.0});
    }

    const QString& file() const { return m_file; }
    const std::string& problem() const { return m_problem; }

    bool add(const QImage& image, double frame, const StageSound::Listener& listener) {
        if (!m_writer && !open(image.size())) return false;
        if (!m_waiting.isNull() && !write(frame, listener)) return false;
        m_waiting = fitted(image, {m_format.width, m_format.height});
        m_frame = frame;
        m_listener = listener;
        return true;
    }
    bool finish() {
        if (!m_waiting.isNull() && !write(m_frame + m_step, m_listener)) return false;
        return m_writer->finish() || fail(m_writer->problem());
    }

private:
    bool fail(const std::string& why) {
        m_problem = why;
        return false;
    }
    bool open(QSize image) {
        const QSize size = videoSize(image);
        m_format.width = size.width();
        m_format.height = size.height();
        QDir().mkpath(QFileInfo(m_file).absolutePath());
        m_writer = video::makeWriter(std::filesystem::path(m_file.toStdU16String()), m_format, m_problem);
        return m_writer != nullptr;
    }
    bool write(double end, const StageSound::Listener& atEnd) {
        std::vector<std::int16_t> sound;
        const auto sampleAt = [this](std::int64_t frame) { return frame * m_format.rate.seconds * video::kSampleRate / m_format.rate.frames; };
        if (m_sound) sound = m_sound->between(m_frame, m_listener, end, atEnd, sampleAt(m_written), sampleAt(m_written + 1) - sampleAt(m_written));
        ++m_written;
        return m_writer->add({m_waiting.constBits(), m_waiting.bytesPerLine()}, sound) || fail(m_writer->problem());
    }

    QString m_file;
    double m_step;
    video::Format m_format;
    std::unique_ptr<StageSound> m_sound;
    std::unique_ptr<video::Writer> m_writer;
    std::string m_problem;
    QImage m_waiting;
    double m_frame = 0.0;  // of m_waiting, as m_listener
    StageSound::Listener m_listener;
    std::int64_t m_written = 0;
};
}  // namespace

QStringList playblast(HydraViewportWindow& window, Stage& stage, const PlayblastOptions& options,
                      const std::function<bool(int, int)>& progress, QString* error) {
    QStringList written;
    const auto fail = [&](const QString& why) {
        if (error) *error = why;
        USDCC_LOG_WARNING("usdcc.playblast", "Playblast stopped: {}", why.toStdString());
        return written;
    };
    if (options.pattern.isEmpty()) return fail(QObject::tr("no file name"));
    const bool sounds = options.sound && soundFits(options.pattern, options.step) && hasSound(stage);
    const bool isVideo = isPlayblastVideo(options.pattern);
    const QString soundFile = playblastSoundFile(options.pattern);
    const QString single = isVideo ? playblastVideoFile(options.pattern) : soundFile;
    if ((isVideo || sounds) && playsFile(stage, single)) {
        return fail(QObject::tr("it would replace %1, which the stage plays; give it another name").arg(QDir::toNativeSeparators(single)));
    }
    // At the resolution's size, however large the gate is on screen.
    struct Picture {
        HydraViewportWindow& window;
        explicit Picture(HydraViewportWindow& w) : window(w) { window.setRendersPicture(true); }
        ~Picture() { window.setRendersPicture(false); }
        Picture(const Picture&) = delete;
        Picture& operator=(const Picture&) = delete;
    } const picture(window);
    std::vector<std::optional<PXR_NS::GfMatrix4d>> listeners;
    const std::vector<double> frames = playblastFrames(options);
    std::unique_ptr<PlayblastVideo> film;
    if (isVideo) film = std::make_unique<PlayblastVideo>(stage, options, frames, sounds);
    const double before = stage.time();
    const int total = int(frames.size());
    int done = 0;
    for (const double frame : frames) {
        stage.setTime(frame);
        // The viewport follows the stage's time; wait for a frame drawn at it, and converged.
        const bool drawn = waitFor(
            [&window, frame]() {
                return window.renderedTime() == PXR_NS::UsdTimeCode(frame) && window.isConverged() &&
                       !window.grabFrame().isNull();
            },
            options.convergeTimeoutMs);
        if (!drawn && window.renderedTime() != PXR_NS::UsdTimeCode(frame)) {
            stage.setTime(before);
            return fail(QObject::tr("the viewport didn't draw frame %1 (is it on screen?)").arg(frame));
        }
        const QImage image = window.grabRendered();
        const StageSound::Listener listener = sounds && soundsInSpace() ? listenerIn(window) : std::nullopt;
        const QString file = isVideo ? film->file() : playblastFile(options.pattern, frame);
        if (!isVideo) QDir().mkpath(QFileInfo(file).absolutePath());
        if (image.isNull() || !(isVideo ? film->add(image, frame, listener) : image.save(file))) {
            stage.setTime(before);
            const QString why = isVideo ? QString::fromStdString(film->problem()) : QString();
            return fail(QObject::tr("couldn't write %1").arg(QDir::toNativeSeparators(file)) + (why.isEmpty() ? QString() : QStringLiteral(": ") + why));
        }
        if (!isVideo) {
            written << file;
            listeners.push_back(listener);
        }
        ++done;
        if (progress && !progress(done, total)) break;
    }
    stage.setTime(before);
    if (isVideo && done > 0) {
        if (!film->finish()) {
            return fail(QObject::tr("couldn't write %1").arg(QDir::toNativeSeparators(film->file())) + QStringLiteral(": ") +
                        QString::fromStdString(film->problem()));
        }
        written << film->file();
    } else if (sounds && done > 0) {
        QString why;
        if (!writeStageSound(stage, frames.front(), done, soundFile, &why, listeners)) return fail(why);
        written << soundFile;
    }
    USDCC_LOG_INFO("usdcc.playblast", "Playblast: {} frames written, the first {}", done,
                   written.isEmpty() ? std::string() : written.front().toStdString());
    return written;
}

}  // namespace usdcc::usd

// The user's own ffmpeg, as a program: none comes with usdcc.

#include "writers.h"

#include <QByteArray>
#include <QFile>
#include <QList>
#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace usdcc::video {
namespace {

constexpr int kPatience = 60'000;       // ms without a step
constexpr int kLongest = 30 * 60'000;  // ms for its last work

QString pathOf(const std::filesystem::path& path) { return QString::fromStdU16String(path.u16string()); }

// Its H.264 encoder to use, the better one first. Empty: it has none.
QString encoderOf(const QString& program) {
    QProcess process;
    process.start(program, {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
    if (!process.waitForFinished(kPatience)) return {};
    const QString listed = QString::fromUtf8(process.readAllStandardOutput());
    for (const char* name : {"libx264", "libopenh264"}) {
        if (listed.contains(QStringLiteral(" %1 ").arg(QLatin1String(name)))) return QLatin1String(name);
    }
    return {};
}

class FfmpegWriter : public Writer {
public:
    FfmpegWriter(QString program, const std::filesystem::path& file, const Format& format)
        : m_program(std::move(program)), m_format(format), m_file(pathOf(file)), m_picture(m_file), m_sound(m_file + QStringLiteral(".pcm")) {}
    ~FfmpegWriter() override {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(kPatience);
        }
        if (!m_format.sound) return;
        m_sound.close();
        m_sound.remove();
        QFile::remove(m_picture);
    }

    bool open(const QString& encoder) {
        // The picture first, by itself: it takes one of the two at a time.
        if (m_format.sound) {
            m_picture = m_file + QStringLiteral(".picture.mp4");
            if (!m_sound.open(QIODevice::WriteOnly)) return fail(m_sound.errorString().toStdString());
        }
        const auto size = QStringLiteral("%1x%2").arg(m_format.width).arg(m_format.height);
        const auto rate = QStringLiteral("%1/%2").arg(m_format.rate.frames).arg(m_format.rate.seconds);
        start({"-f", "rawvideo", "-pix_fmt", "bgr0", "-video_size", size, "-framerate", rate, "-i", "pipe:0",
               "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709", "-c:v", encoder,
               "-b:v", QString::number(bitsPerSecond(m_format)),
               "-movflags", "+faststart", m_picture});
        return m_process.waitForStarted(kPatience) || failWithItsWords();
    }

    bool add(const Picture& picture, std::span<const std::int16_t> sound) override {
        const qint64 row = qint64{m_format.width} * 4;
        for (int y = 0; y < m_format.height; ++y) {
            if (m_process.write(reinterpret_cast<const char*>(picture.pixels + y * picture.bytesPerRow), row) != row) return failWithItsWords();
        }
        while (m_process.bytesToWrite() > row * m_format.height) {
            if (!m_process.waitForBytesWritten(kPatience)) return failWithItsWords();
        }
        const auto size = static_cast<qint64>(sound.size_bytes());
        if (m_format.sound && m_sound.write(reinterpret_cast<const char*>(sound.data()), size) != size) {
            return fail(m_sound.errorString().toStdString());
        }
        return true;
    }

    bool finish() override {
        m_process.closeWriteChannel();
        if (!ended()) return false;
        if (!m_format.sound) return true;
        if (!m_sound.flush()) return fail(m_sound.errorString().toStdString());
        m_sound.close();
        start({"-i", m_picture, "-f", "s16le", "-ar", QString::number(kSampleRate), "-ac", QString::number(kChannels), "-i", m_sound.fileName(),
               "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", m_file});
        return ended();
    }

private:
    void start(const QStringList& arguments) {
        m_process.setStandardOutputFile(QProcess::nullDevice());
        m_process.start(m_program, QStringList{"-hide_banner", "-loglevel", "error", "-nostats", "-y"} + arguments);
    }
    bool ended() {
        const bool good = m_process.waitForFinished(kLongest) && m_process.exitStatus() == QProcess::NormalExit && m_process.exitCode() == 0;
        return good || failWithItsWords();
    }
    bool failWithItsWords() {
        m_process.waitForFinished(1000);
        const QString words = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
        return fail("ffmpeg: " + (words.isEmpty() ? m_process.errorString() : words.section(QLatin1Char('\n'), -1)).toStdString());
    }

    QString m_program;
    Format m_format;
    QString m_file;
    QString m_picture;  // the file itself when there is no sound
    QFile m_sound;
    QProcess m_process;
};

}  // namespace

std::unique_ptr<Writer> makeFfmpegWriter(const std::filesystem::path& file, const Format& format, std::string& problem) {
    const QString program = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (program.isEmpty()) {
        problem = "nothing here writes video; with ffmpeg installed usdcc uses that";
        return nullptr;
    }
    const QString encoder = encoderOf(program);
    if (encoder.isEmpty()) {
        problem = "the installed ffmpeg has no H.264 encoder (libx264 or libopenh264)";
        return nullptr;
    }
    auto writer = std::make_unique<FfmpegWriter>(program, file, format);
    if (writer->open(encoder)) return writer;
    problem = writer->problem();
    return nullptr;
}

}  // namespace usdcc::video

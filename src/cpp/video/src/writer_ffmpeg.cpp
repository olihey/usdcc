// The user's own ffmpeg, as a program: none comes with usdcc.

#include "writers.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace usdcc::video {
namespace {

#if defined(_WIN32) || defined(__APPLE__)
constexpr bool kSystemWrites = true;  // Codec::H264
#else
constexpr bool kSystemWrites = false;
#endif

constexpr int kPatience = 60'000;       // ms without a step
constexpr int kLongest = 30 * 60'000;  // ms for its last work without another picture
constexpr int kTrial = 20'000;         // ms for one picture

QString pathOf(const std::filesystem::path& path) { return QString::fromStdU16String(path.u16string()); }

// One of ffmpeg's encoders, and how it is asked for.
struct Recipe {
    QString encoder;
    QString pixels;  // what it is given, in ffmpeg's words
    QStringList options;
};

// The encoders for a format, the better one first.
std::vector<Recipe> recipesOf(const Format& format) {
    const auto byQuality = [&format](int low, int medium, int high) {
        const int value = format.quality == Quality::Low ? low : format.quality == Quality::Medium ? medium
                                                                                                   : high;
        return QString::number(value);
    };
    // `quality`, or the bitrate in its place.
    const auto rated = [&format](const QStringList& quality) {
        if (format.megabits <= 0.0) return quality;
        return QStringList{"-b:v", QString::number(std::llround(format.megabits * 1000.0)) + QLatin1Char('k')};
    };
    switch (format.codec) {
        case Codec::H264: {
            const QStringList options{"-b:v", QString::number(bitsPerSecond(format))};
            return {{"libx264", "yuv420p", options}, {"libopenh264", "yuv420p", options}};
        }
        case Codec::X264: return {{"libx264", "yuv420p", rated({"-crf", byQuality(26, 20, 16)})}};
        case Codec::Hevc: {
            // hvc1: QuickTime doesn't open the other way to write it, hev1.
            const QStringList options = rated({"-crf", byQuality(28, 22, 18)}) + QStringList{"-tag:v", "hvc1", "-x265-params", "log-level=error"};
            return {{"libx265", "yuv420p10le", options},
                    {"libx265", "yuv420p", options},
                    {"hevc_videotoolbox", "p010le", rated({"-q:v", byQuality(45, 60, 75)}) + QStringList{"-tag:v", "hvc1"}}};
        }
        case Codec::Av1: return {{"libsvtav1", "yuv420p10le", rated({"-crf", byQuality(40, 30, 22)}) + QStringList{"-preset", "8"}}};
        case Codec::ProRes422: return {{"prores_ks", "yuv422p10le", {"-profile:v", "3", "-vendor", "apl0"}}};
        case Codec::ProRes4444: return {{"prores_ks", "yuv444p10le", {"-profile:v", "4", "-vendor", "apl0"}}};
        case Codec::Dnxhr: return {{"dnxhd", "yuv422p", {"-profile:v", "dnxhr_hq"}}};
        // Each picture by itself, so that an editor can go to any of them.
        case Codec::Ffv1: return {{"ffv1", "bgr0", {"-level", "3", "-g", "1", "-slicecrc", "1"}}};
    }
    return {};
}

QStringList argumentsOf(const Recipe& recipe) { return QStringList{"-c:v", recipe.encoder, "-pix_fmt", recipe.pixels} + recipe.options; }

// `arguments` after a filter that gives the pixels they ask for BT.709's colors. A filter in
// `arguments` takes its place.
QStringList encoding(const QStringList& arguments) {
    static const QRegularExpression rgb(QStringLiteral("rgb|bgr|gbr"));
    const qsizetype at = arguments.lastIndexOf(QStringLiteral("-pix_fmt"));
    const bool isRgb = at >= 0 && arguments.value(at + 1).contains(rgb);
    const QString filter = isRgb ? QStringLiteral("setparams=color_primaries=bt709:color_trc=bt709")
                                 : QStringLiteral(
                                       "scale=out_color_matrix=bt709:out_range=tv,"
                                       "setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709");
    return QStringList{"-vf", filter} + arguments;
}

// One of two passes, whose notes are in the folder ffmpeg runs in.
QStringList passing(int pass) { return {"-pass", QString::number(pass), "-passlogfile", "passes"}; }

// The sound as the codec's files have it: an .mp4's small, the others' without loss.
QStringList soundEncoding(Codec codec) {
    const std::string_view extension = infoOf(codec).extension;
    if (extension == ".mov") return {"-c:a", "pcm_s16le"};
    if (extension == ".mkv") return {"-c:a", "flac"};
    return {"-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart"};
}

void begin(QProcess& process, const QString& program, const QStringList& arguments) {
    // SVT-AV1 tells its settings as errors otherwise.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("SVT_LOG"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    process.start(program, QStringList{"-hide_banner", "-loglevel", "error", "-nostats", "-y"} + arguments);
}

// Its encoders, as it lists them.
QString listOf(const QString& program) {
    QProcess process;
    process.start(program, {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
    return process.waitForFinished(kTrial) ? QString::fromUtf8(process.readAllStandardOutput()) : QString();
}

// Encodes one black picture to nowhere. Returns what ffmpeg says against it.
QString trial(const QString& program, const QStringList& arguments, const Format& format) {
    const QString picture = QStringLiteral("color=black:size=%1x%2:rate=%3/%4").arg(format.width).arg(format.height).arg(format.rate.frames).arg(format.rate.seconds);
    const QTemporaryDir notes;
    QProcess process;
    process.setWorkingDirectory(notes.path());
    const QStringList pass = format.megabits > 0.0 ? passing(1) : QStringList();
    begin(process, program, QStringList{"-f", "lavfi", "-i", picture, "-frames:v", "1"} + encoding(arguments) + pass + QStringList{"-f", "null", "-"});
    if (process.waitForFinished(kTrial) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) return {};
    // The first line is the reason, with the part of ffmpeg that has it in brackets.
    static const QRegularExpression part(QStringLiteral(R"(^\[[^\]]*\]\s*)"));
    const QString words = QString::fromUtf8(process.readAllStandardError()).trimmed().section(QLatin1Char('\n'), 0, 0).remove(part);
    return words.isEmpty() ? process.errorString() : words;
}

struct Working {
    int encoder = 0;  // in recipesOf()
    QStringList arguments;
};

// The options the format asks for, else those of the first encoder that is there and works.
std::optional<Working> findWorking(const QString& program, const QString& listed, const Format& format, std::string& problem) {
    if (!format.options.empty()) {
        Working asked{.encoder = 0, .arguments = QProcess::splitCommand(QString::fromStdString(format.options))};
        const QString against = trial(program, asked.arguments, format);
        if (against.isEmpty()) return asked;
        problem = "ffmpeg: " + against.toStdString();
        return std::nullopt;
    }
    QStringList missing;
    QString words;
    const std::vector<Recipe> recipes = recipesOf(format);
    for (std::size_t i = 0; i < recipes.size(); ++i) {
        const QString& encoder = recipes[i].encoder;
        if (!listed.contains(QStringLiteral(" %1 ").arg(encoder))) {
            if (!missing.contains(encoder)) missing << encoder;
            continue;
        }
        Working found{.encoder = static_cast<int>(i), .arguments = argumentsOf(recipes[i])};
        words = trial(program, found.arguments, format);
        if (words.isEmpty()) return found;
    }
    problem = words.isEmpty() ? std::string("the installed ffmpeg has no encoder for ") + infoOf(format.codec).label + " (" +
                                    missing.join(QStringLiteral(", ")).toStdString() + ")"
                              : "ffmpeg: " + words.toStdString();
    return std::nullopt;
}

std::string noFfmpeg(Codec codec) {
    return std::string(infoOf(codec).label) + " takes ffmpeg, and none was found; with it installed usdcc uses that";
}

class FfmpegWriter : public Writer {
public:
    // `file` in full, as ffmpeg runs in a folder of its own for two passes.
    FfmpegWriter(QString program, const std::filesystem::path& file, const Format& format, QStringList arguments)
        : m_program(std::move(program)),
          m_format(format),
          m_arguments(std::move(arguments)),
          m_file(QFileInfo(pathOf(file)).absoluteFilePath()),
          m_picture(m_file),
          m_sound(m_file + QStringLiteral(".pcm")) {}
    ~FfmpegWriter() override {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(kPatience);
        }
        if (!m_stored.isEmpty()) QFile::remove(m_stored);
        if (!m_format.sound) return;
        m_sound.close();
        m_sound.remove();
        QFile::remove(m_picture);
    }

    bool open() {
        // The picture first, by itself: it takes one of the two at a time.
        if (m_format.sound) {
            m_picture = m_file + QStringLiteral(".picture") + QLatin1String(infoOf(m_format.codec).extension);
            if (!m_sound.open(QIODevice::WriteOnly)) return fail(m_sound.errorString().toStdString());
        }
        QStringList output = QStringList{"-progress", "pipe:1"} + encoding(m_arguments) + pictureFile();
        if (m_format.megabits > 0.0) {
            // Two passes read the pictures twice: until the end they are kept without loss.
            m_notes.emplace();
            if (!m_notes->isValid()) return fail(m_notes->errorString().toStdString());
            m_process.setWorkingDirectory(m_notes->path());
            m_stored = m_file + QStringLiteral(".stored.mkv");
            output = QStringList{"-c:v", "ffv1", "-level", "3", "-g", "1", "-pix_fmt", "bgr0", m_stored};
        }
        const auto size = QStringLiteral("%1x%2").arg(m_format.width).arg(m_format.height);
        begin(m_process, m_program, QStringList{"-f", "rawvideo", "-pix_fmt", "bgr0", "-video_size", size, "-framerate", rate(), "-i", "pipe:0"} + output);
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

    bool finish(const Progress& progress) override {
        m_process.closeWriteChannel();
        if (!ended(progress, m_stored.isEmpty() ? 0 : 1)) return false;
        for (int pass = 1; pass <= 2 && !m_stored.isEmpty(); ++pass) {
            // The rate once more: Matroska has times in whole milliseconds.
            const QStringList input{"-progress", "pipe:1", "-r", rate(), "-i", m_stored};
            const QStringList output = pass == 1 ? QStringList{"-f", "null", "-"} : pictureFile();
            begin(m_process, m_program, input + encoding(m_arguments) + passing(pass) + output);
            if (!ended(progress, pass)) return false;
        }
        if (!m_format.sound) return true;
        if (!m_sound.flush()) return fail(m_sound.errorString().toStdString());
        m_sound.close();
        const QStringList inputs{"-i", m_picture, "-f", "s16le", "-ar", QString::number(kSampleRate), "-ac", QString::number(kChannels), "-i", m_sound.fileName()};
        begin(m_process, m_program, inputs + QStringList{"-map", "0:v", "-map", "1:a", "-c:v", "copy"} + soundEncoding(m_format.codec) + QStringList{m_file});
        return ended(progress, kSoundPass);
    }

private:
    QString rate() const { return QStringLiteral("%1/%2").arg(m_format.rate.frames).arg(m_format.rate.seconds); }
    QStringList pictureFile() const {
        if (infoOf(m_format.codec).extension == std::string_view(".mp4")) return {"-movflags", "+faststart", m_picture};
        return {m_picture};
    }
    bool ended(const Progress& progress, int pass) {
        static const QRegularExpression frame(QStringLiteral(R"(frame=\s*(\d+))"));
        std::int64_t pictures = 0;
        QElapsedTimer still;
        still.start();
        do {
            m_process.waitForFinished(50);
            const QString told = QString::fromUtf8(m_process.readAllStandardOutput());
            for (const QRegularExpressionMatch& match : frame.globalMatch(told)) {
                const std::int64_t done = match.captured(1).toLongLong();
                if (done <= pictures) continue;
                pictures = done;
                still.restart();
            }
            if (progress && !progress(pass, pictures)) return fail("given up");
            if (still.elapsed() > kLongest) return fail("ffmpeg doesn't come to an end");
        } while (m_process.state() != QProcess::NotRunning);
        const bool good = m_process.error() != QProcess::FailedToStart && m_process.exitStatus() == QProcess::NormalExit && m_process.exitCode() == 0;
        return good || failWithItsWords();
    }
    bool failWithItsWords() {
        m_process.waitForFinished(1000);
        const QString words = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
        return fail("ffmpeg: " + (words.isEmpty() ? m_process.errorString() : words.section(QLatin1Char('\n'), -1)).toStdString());
    }

    QString m_program;
    Format m_format;
    QStringList m_arguments;
    QString m_file;
    QString m_picture;                     // the file itself when there is no sound
    QString m_stored;                      // the pictures for two passes; empty: one pass
    std::optional<QTemporaryDir> m_notes;  // what the first of them tells the second
    QFile m_sound;
    QProcess m_process;
};

}  // namespace

std::filesystem::path findFfmpeg(const std::filesystem::path& folder) {
    const QString name = QStringLiteral("ffmpeg");
    QString program;
    if (!folder.empty()) program = QStandardPaths::findExecutable(name, {pathOf(folder)});
    if (program.isEmpty()) program = QStandardPaths::findExecutable(name);
#ifndef _WIN32
    if (program.isEmpty()) program = QStandardPaths::findExecutable(name, {"/opt/homebrew/bin", "/usr/local/bin", "/opt/local/bin"});
#endif
    return program.toStdU16String();
}

std::vector<CodecState> codecStates(const Format& format, const std::filesystem::path& ffmpegFolder, const std::function<bool()>& stopped) {
    std::vector<CodecState> states(codecs().size());
    const QString program = pathOf(findFfmpeg(ffmpegFolder));
    const QString listed = program.isEmpty() ? QString() : listOf(program);
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (stopped && stopped()) break;
        Format tried = format;
        tried.codec = codecs()[i].codec;
        if (kSystemWrites && tried.codec == Codec::H264) continue;
        if (program.isEmpty()) {
            states[i].problem = noFfmpeg(tried.codec);
        } else if (const std::optional<Working> working = findWorking(program, listed, tried, states[i].problem)) {
            states[i].encoder = working->encoder;
        }
    }
    return states;
}

std::string ffmpegOptions(const Format& format, int encoder) {
    if (kSystemWrites && format.codec == Codec::H264) return {};
    return argumentsOf(recipesOf(format).at(static_cast<std::size_t>(encoder))).join(QLatin1Char(' ')).toStdString();
}

std::unique_ptr<Writer> makeFfmpegWriter(const std::filesystem::path& file, const Format& format, std::string& problem,
                                         const std::filesystem::path& ffmpegFolder) {
    const QString program = pathOf(findFfmpeg(ffmpegFolder));
    if (program.isEmpty()) {
        problem = noFfmpeg(format.codec);
        return nullptr;
    }
    const std::optional<Working> working = findWorking(program, listOf(program), format, problem);
    if (!working) return nullptr;
    auto writer = std::make_unique<FfmpegWriter>(program, file, format, working->arguments);
    if (writer->open()) return writer;
    problem = writer->problem();
    return nullptr;
}

}  // namespace usdcc::video

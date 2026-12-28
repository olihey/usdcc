// Writing an .mp4 (docs/done/VIDEO.md), with what this system has: on Linux an installed
// ffmpeg, and without one only that it says so. Runs in usdcc_ui_tests.
#include "../src/cpp/video/src/nv12.h"
#include "test_harness.h"

#include "usdcc/audio/sound.h"
#include "usdcc/video/writer.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace usdcc::video;

namespace {
QByteArray contentOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

quint32 numberAt(const QByteArray& bytes, qsizetype at) {
    return at >= 0 && at + 4 <= bytes.size() ? qFromBigEndian<quint32>(bytes.constData() + at) : 0;
}

// The first track of a kind ("vide", "soun") in a file, with its boxes. Empty: it has none.
QByteArray trackOf(const QByteArray& file, const char* kind) {
    for (qsizetype at = file.indexOf("trak", file.indexOf("moov")); at > 0; at = file.indexOf("trak", at + 4)) {
        const QByteArray track = file.mid(at, numberAt(file, at - 4) - 4);
        if (track.indexOf(kind, track.indexOf("hdlr")) > 0) return track;
    }
    return {};
}

struct Written {
    bool ok = false;
    std::string problem;
};

// `frames` pictures, with a click of 10 ms in the sound of one of them.
Written write(const QString& file, const Format& format, int frames, int click, bool finishes = true) {
    Written written;
    const std::unique_ptr<Writer> writer = makeWriter(std::filesystem::path(file.toStdU16String()), format, written.problem);
    if (!writer) return written;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(format.width) * static_cast<std::size_t>(format.height) * 4);
    const auto sampleAt = [&](std::int64_t frame) { return frame * format.rate.seconds * kSampleRate / format.rate.frames; };
    for (int frame = 0; frame < frames; ++frame) {
        std::fill(pixels.begin(), pixels.end(), static_cast<std::uint8_t>(frame * 3));
        std::vector<std::int16_t> sound(format.sound ? static_cast<std::size_t>(sampleAt(frame + 1) - sampleAt(frame)) * 2 : 0);
        for (std::size_t i = 0; frame == click && i < std::min<std::size_t>(960, sound.size()); ++i) {
            sound[i] = static_cast<std::int16_t>(20000.0 * std::sin(static_cast<double>(i - i % 2) * 0.065));
        }
        if (!writer->add({pixels.data(), std::ptrdiff_t{format.width} * 4}, sound)) {
            written.problem = writer->problem();
            return written;
        }
    }
    written.ok = !finishes || writer->finish();
    written.problem = writer->problem();
    return written;
}
}  // namespace

USDCC_TEST(video_rates) {
    CHECK(rateOf(24.0) == (Rate{24, 1}) && rateOf(60.0) == (Rate{60, 1}) && rateOf(1.0) == (Rate{1, 1}), "whole ones");
    CHECK(rateOf(23.976) == (Rate{24000, 1001}) && rateOf(29.97) == (Rate{30000, 1001}) && rateOf(60000.0 / 1001.0) == (Rate{60000, 1001}), "television's");
    CHECK(rateOf(12.5) == (Rate{25, 2}) && rateOf(24.0 / 7.0) == (Rate{24, 7}) && rateOf(0.1) == (Rate{1, 10}), "with a step");
    CHECK(rateOf(0.0) == (Rate{24, 1}) && rateOf(-3.0) == (Rate{24, 1}) && rateOf(std::nan("")) == (Rate{24, 1}), "none at all: USD's own");
}

USDCC_TEST(video_colors) {
    // Two pixels by two of one color, as BT.709 has it in video range.
    const auto as = [](std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
        std::vector<std::uint8_t> pixels;
        for (int i = 0; i < 4; ++i) pixels.insert(pixels.end(), {blue, green, red, 0});
        std::vector<std::uint8_t> out(nv12Size(2, 2));
        toNv12({pixels.data(), 8}, 2, 2, out.data());
        return std::vector<int>{out[0], out[3], out[4], out[5]};
    };
    CHECK(as(0, 0, 0) == std::vector<int>({16, 16, 128, 128}) && as(255, 255, 255) == std::vector<int>({235, 235, 128, 128}), "black and white");
    CHECK(as(255, 0, 0) == std::vector<int>({63, 63, 102, 240}) && as(0, 0, 255) == std::vector<int>({32, 32, 240, 118}), "red and blue");
}

USDCC_TEST(video_file) {
    const QTemporaryDir folder;
    // Not a name in Latin letters alone.
    const QString file = folder.filePath(QStringLiteral("f\u00fcr \u65e5\u672c.mp4"));
    const Format format{.width = 320, .height = 180, .rate = rateOf(24.0), .sound = true};
    const Written written = write(file, format, 60, 30);
    if (!written.ok && !QFile::exists(file)) {
#if defined(_WIN32) || defined(__APPLE__)
        CHECK(false, "the system writes it: %s", written.problem.c_str());
#else
        CHECK(written.problem.find("ffmpeg") != std::string::npos, "it says what is missing: %s", written.problem.c_str());
#endif
        return;
    }
    CHECK(written.ok, "written: %s", written.problem.c_str());
    const QByteArray bytes = contentOf(file);
    const QByteArray picture = trackOf(bytes, "vide");
    CHECK(picture.contains("avc1") && numberAt(picture, picture.indexOf("stsz") + 12) == 60, "60 pictures in H.264");
    const qsizetype size = picture.indexOf("tkhd") + 80;
    CHECK(numberAt(picture, size) == 320U << 16 && numberAt(picture, size + 4) == 180U << 16, "of their size");
    CHECK(trackOf(bytes, "soun").contains("mp4a"), "and sound in AAC");
    CHECK(QDir(folder.path()).entryList(QDir::Files | QDir::Hidden).size() == 1, "nothing else is left there");

#if defined(_WIN32) || defined(__APPLE__)
    std::string problem;
    const auto sound = usdcc::audio::decode(std::as_bytes(std::span(bytes.constData(), static_cast<std::size_t>(bytes.size()))), "mp4", problem);
    CHECK(sound, "usdcc reads its sound: %s", problem.c_str());
    if (!sound) return;
    const auto loud = std::find_if(sound->samples.begin(), sound->samples.end(), [](std::int16_t level) { return std::abs(int{level}) > 6000; });
    const auto at = static_cast<int>((loud - sound->samples.begin()) / 2);
    CHECK(std::abs(at - 30 * 2000) < 48, "the click is where its picture is, to a millisecond (%d)", at);
#endif
}

USDCC_TEST(video_file_rates_and_no_sound) {
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("a.mp4"));
    std::string problem;
    if (!makeWriter(std::filesystem::path(file.toStdU16String()), {.width = 64, .height = 64}, problem)) return;  // told in video_file
    // A picture for ten seconds, with their sound: each track has to wait for the other.
    Written written = write(file, {.width = 64, .height = 64, .rate = rateOf(0.1), .sound = true}, 6, 1);
    CHECK(written.ok && numberAt(trackOf(contentOf(file), "vide"), trackOf(contentOf(file), "vide").indexOf("stsz") + 12) == 6, "slow: %s", written.problem.c_str());
    written = write(file, {.width = 640, .height = 360, .rate = rateOf(60.0), .sound = true}, 600, 1);
    CHECK(written.ok && numberAt(trackOf(contentOf(file), "vide"), trackOf(contentOf(file), "vide").indexOf("stsz") + 12) == 600, "many: %s", written.problem.c_str());
    written = write(file, {.width = 64, .height = 64, .rate = rateOf(23.976)}, 10, 0);
    CHECK(written.ok && trackOf(contentOf(file), "soun").isEmpty() && !trackOf(contentOf(file), "vide").isEmpty(), "no sound: %s", written.problem.c_str());
}

USDCC_TEST(video_file_unfinished) {
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("a.mp4"));
    QFile before(file);
    CHECK(before.open(QIODevice::WriteOnly) && before.write("the one before") > 0, "a file that is there");
    before.close();
    write(file, {.width = 64, .height = 64, .rate = {}, .sound = true}, 5, 0, false);
    CHECK(contentOf(file) == "the one before", "it stays");
    CHECK(QDir(folder.path()).entryList(QDir::Files | QDir::Hidden).size() == 1, "and nothing is beside it");
    std::string problem;
    const auto nowhere = makeWriter(std::filesystem::path(folder.filePath(QStringLiteral("none/a.mp4")).toStdU16String()), {.width = 64, .height = 64}, problem);
    CHECK((!nowhere || !nowhere->finish()) && (nowhere || !problem.empty()), "a folder that isn't there: no file, and why");
}

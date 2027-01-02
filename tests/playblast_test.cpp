// The viewport playblast's file names and frames (docs/done/ANIMATION.md phase 5). The playblast
// itself draws in a viewport on screen, which the offscreen tests don't have; it was run in the
// app. Runs in usdcc_ui_tests.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/audio/sound.h"
#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/audio_playback.h"
#include "usdcc/usd/playblast.h"
#include "usdcc/usd/playblast_dialog.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_sound.h"
#include "usdcc/usd/viewport_display.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDataStream>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace usdcc::usd;
PXR_NAMESPACE_USING_DIRECTIVE
namespace audio = usdcc::audio;

namespace {
// The header of a WAV file with `size` bytes of 48 kHz stereo in 16 bits.
QByteArray wavHeader(quint32 size) {
    QByteArray header;
    QDataStream out(&header, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << quint32{36 + size};
    out.writeRawData("WAVEfmt ", 8);
    out << quint32{16} << quint16{1} << quint16{2} << quint32{audio::kSampleRate} << quint32{audio::kSampleRate * 4} << quint16{4} << quint16{16};
    out.writeRawData("data", 4);
    out << size;
    return header;
}

// The samples of a file that writeStageSound() wrote, and nothing for any other. Not with
// audio::decode(), which would link a second miniaudio into this program (tests/CMakeLists.txt).
std::shared_ptr<const audio::Sound> readBack(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return nullptr;
    const QByteArray header = file.read(44);
    const qint64 size = file.size() - 44;
    if (size < 0 || header != wavHeader(static_cast<quint32>(size))) return nullptr;
    auto sound = std::make_shared<audio::Sound>();
    sound->samples.resize(static_cast<std::size_t>(size / 2));
    QDataStream in(&file);
    in.setByteOrder(QDataStream::LittleEndian);
    for (std::int16_t& sample : sound->samples) in >> sample;
    return in.status() == QDataStream::Ok ? sound : nullptr;
}

// Writes a second of sound to `path`, nearly every sample another one, and returns it.
std::shared_ptr<const audio::Sound> writeSteps(const QString& path) {
    auto sound = std::make_shared<audio::Sound>();
    for (int i = 0; i < audio::kSampleRate; ++i) {
        sound->samples.push_back(static_cast<std::int16_t>(i * 7 % 65536 - 32768));
        sound->samples.push_back(static_cast<std::int16_t>(32767 - i * 11 % 65536));
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return nullptr;
    file.write(wavHeader(static_cast<quint32>(sound->samples.size() * 2)));
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    for (const std::int16_t sample : sound->samples) out << sample;
    return out.status() == QDataStream::Ok ? sound : nullptr;
}

UsdMediaSpatialAudio addSound(const StageRefPtr& stage, const char* path, const std::string& file, double start) {
    const UsdMediaSpatialAudio sound = UsdMediaSpatialAudio::Define(stage->usdStage(), SdfPath(path));
    sound.CreateFilePathAttr().Set(SdfAssetPath(file));
    sound.CreateAuralModeAttr().Set(UsdMediaTokens->nonSpatial);
    sound.CreateStartTimeAttr().Set(SdfTimeCode(start));
    return sound;
}

// Writes down the warnings of sounds while it lives.
struct Warnings : usdcc::core::LogSink {
    void onRecord(const usdcc::core::LogRecord& record) override {
        if (record.toast && record.category == "usdcc.audio") told.push_back(record.message);
    }
    std::vector<std::string> told;
};
}  // namespace

USDCC_TEST(playblast_files_and_frames) {
    CHECK(playblastFile(QStringLiteral("C:/out/frame.####.png"), 12.0) == QStringLiteral("C:/out/frame.0012.png"), "####");
    CHECK(playblastFile(QStringLiteral("out/s_<frame>.jpg"), 7.0) == QStringLiteral("out/s_0007.jpg"), "<frame>");
    CHECK(playblastFile(QStringLiteral("out/s.$F4.tif"), 120.0) == QStringLiteral("out/s.0120.tif"), "$F4");
    CHECK(playblastFile(QStringLiteral("out/shot.png"), 3.0) == QStringLiteral("out/shot.0003.png"),
          "no token: the frame before the extension");
    CHECK(playblastFile(QStringLiteral("out.v2/shot"), 3.0) == QStringLiteral("out.v2/shot.0003"),
          "a dot in a folder isn't an extension");
    CHECK(playblastFile(QStringLiteral("f.####.png"), 12.5) == QStringLiteral("f.0012.5.png"), "a fraction kept");
    CHECK(playblastFile(QStringLiteral("f.####.png"), -3.0) == QStringLiteral("f.-0003.png"), "negative frames");

    PlayblastOptions options;
    options.frames = {1.0, 6.0};
    options.step = 2.0;
    CHECK(playblastFrames(options) == std::vector<double>({1.0, 3.0, 5.0}), "every second frame");
    options.frames = {10.0, 8.0};
    options.step = 1.0;
    CHECK(playblastFrames(options) == std::vector<double>({8.0, 9.0, 10.0}), "a range the wrong way round");
}

USDCC_TEST(playblast_sound_file) {
    const auto named = [](const char* pattern) { return playblastSoundFile(QString::fromLatin1(pattern)).toStdString(); };
    CHECK(named("C:/out/frame.####.png") == "C:/out/frame.wav", "beside the images: %s", named("C:/out/frame.####.png").c_str());
    CHECK(named("out/s_<frame>.jpg") == "out/s.wav" && named("out\\s.$F4.tif") == "out\\s.wav" && named("s $F.png") == "s.wav",
          "whatever the number looks like, and what goes before it");
    CHECK(named("out/shot.png") == "out/shot.wav" && named("out.v2/shot") == "out.v2/shot.wav", "no number in the pattern");
    CHECK(named("shot.v2.####.png") == "shot.v2.wav" && named("shot.####.beauty.png") == "shot.beauty.wav", "the rest of the name stays");
    CHECK(named("####_shot.png") == "shot.wav" && named("out/####.png") == "out/playblast.wav", "the number first, or alone");
    CHECK(named("out/f_####/shot.png") == "out/shot.wav" && named("####/shot.png") == "shot.wav", "a folder for each frame: beside those");
    CHECK(soundFits("a.png", 1.0) && !soundFits("a.png", 2.0) && !soundFits("a.png", 0.5), "every frame, or it doesn't fit");
    CHECK(soundFits("a.mp4", 2.0) && soundFits("a.mp4", 0.5), "a video has it at any step");
    CHECK(isPlayblastVideo("a.####.MP4") && !isPlayblastVideo("mp4.####.png"), "a video by its extension");
    CHECK(playblastVideoFile("/x/shot.####.mp4") == "/x/shot.mp4" && playblastVideoFile("shot.mp4") == "shot.mp4", "one file for all frames");
    CHECK(isPlayblastVideo("a.mov") && isPlayblastVideo("a.MKV") && playblastVideoFile("shot.####.mov") == "shot.mov" && playblastVideoFile("shot.MKV") == "shot.mkv",
          "the other videos keep their extension");
}

// What is written is what the timeline plays, to the sample.
USDCC_TEST(playblast_sound_of_a_stage) {
    const TestSettings settings;
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("a/b/shot.wav"));
    const QString steps = folder.filePath(QStringLiteral("steps.wav"));
    const std::shared_ptr<const audio::Sound> sound = writeSteps(steps);
    CHECK(sound, "the test's sound");
    if (!sound) return;
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    stage->setPlaybackRange({1.0, 10.0});
    CHECK(!hasSound(*stage), "a stage without a sound");
    addSound(stage, "/Sound", steps.toStdString(), 5.0);
    CHECK(hasSound(*stage), "and with one");

    // From frame 3, two frames of 2000 samples before the sound. Neither the user's volume nor
    // the playback range has a say.
    setAudioMuted(true);
    setAudioVolume(10);
    QString error;
    CHECK(writeStageSound(*stage, 3.0, 24, file, &error), "written: %s", qPrintable(error));
    std::shared_ptr<const audio::Sound> read = readBack(file);
    CHECK(read && read->frames() == 24 * 2000, "as long as its frames");
    if (!read) return;
    constexpr std::ptrdiff_t before = std::ptrdiff_t{2} * 2000 * 2;
    CHECK(std::all_of(read->samples.begin(), read->samples.begin() + before, [](std::int16_t value) { return value == 0; }), "silent before it");
    const std::ptrdiff_t shared = std::min<std::ptrdiff_t>(std::ssize(sound->samples), std::ssize(read->samples) - before);
    CHECK(shared > 0 && std::equal(sound->samples.begin(), sound->samples.begin() + shared, read->samples.begin() + before),
          "then each sample of it, in its place");

    // Begun in the middle of the sound, as a playblast of a later part is.
    CHECK(writeStageSound(*stage, 8.0, 5, file), "over the one before");
    read = readBack(file);
    CHECK(read && read->frames() == 5 * 2000 &&
              std::equal(read->samples.begin(), read->samples.end(), sound->samples.begin() + std::ptrdiff_t{3} * 2000 * 2),
          "from the middle of it");

    // 29.97 a second: a frame isn't a whole number of samples.
    stage->usdStage()->SetTimeCodesPerSecond(30000.0 / 1001.0);
    CHECK(writeStageSound(*stage, 1.0, 100, file), "at another rate");
    read = readBack(file);
    CHECK(read && read->frames() == std::llround(100 * 48000 * 1001.0 / 30000.0), "to the nearest sample");
}

USDCC_TEST(playblast_sound_gain_past_the_range) {
    const TestSettings settings;
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("shot.wav"));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    stage->setPlaybackRange({1.0, 2.0});
    const std::string burst = USDCC_TEST_DATA_DIR "/audio/burst_48000.flac";
    const UsdMediaSpatialAudio sound = addSound(stage, "/Sound", burst, 5.0);
    const auto loudest = [&]() {
        writeStageSound(*stage, 5.0, 24, file);
        const std::shared_ptr<const audio::Sound> read = readBack(file);
        int most = 0;
        if (read) {
            for (const std::int16_t value : read->samples) most = std::max(most, std::abs(int{value}));
        }
        return most;
    };
    const int full = loudest();
    const UsdAttribute gain = sound.CreateGainAttr();
    gain.Set(1.0, UsdTimeCode(2.0));
    gain.Set(0.5, UsdTimeCode(4.0));
    gain.Set(0.5, UsdTimeCode(40.0));
    CHECK(full > 1000 && std::abs(loudest() * 2 - full) <= 2, "the gain is that of the frames written, outside the playback range too");
}

USDCC_TEST(playblast_sound_problems) {
    const TestSettings settings;
    const QTemporaryDir folder;
    const QString song = folder.filePath(QStringLiteral("shot.wav"));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    addSound(stage, "/Sound", USDCC_TEST_DATA_DIR "/audio/burst_48000.flac", 1.0);
    CHECK(writeStageSound(*stage, 1.0, 10, song), "a sound of the user's");

    // The stage plays it: a playblast named the same would replace it.
    addSound(stage, "/Song", song.toStdString(), 1.0);
    CHECK(playsFile(*stage, song) && playsFile(*stage, folder.path() + QStringLiteral("/./shot.wav")),
          "it knows its own files, however they are written");
    CHECK(!playsFile(*stage, folder.filePath(QStringLiteral("other.wav"))), "and others");

    // Files that aren't there or aren't sounds: the rest is written, and they are named.
    addSound(stage, "/Missing", folder.filePath(QStringLiteral("missing.wav")).toStdString(), 1.0);
    addSound(stage, "/Text", USDCC_TEST_DATA_DIR "/audio/README.md", 1.0);
    const auto warnings = std::make_shared<Warnings>();
    usdcc::core::LogHub::instance().addSink(warnings, false);
    const QString out = folder.filePath(QStringLiteral("out.wav"));
    CHECK(writeStageSound(*stage, 1.0, 10, out) && readBack(out), "without them");
    usdcc::core::LogHub::instance().removeSink(warnings.get());
    CHECK(warnings->told.size() == 2 && warnings->told[0].starts_with("/Missing: ") && warnings->told[1].starts_with("/Text: "),
          "and says which (%zu)", warnings->told.size());

    // A folder is in the way.
    QDir(folder.path()).mkpath(QStringLiteral("taken.wav"));
    QString error;
    CHECK(!writeStageSound(*stage, 1.0, 10, folder.filePath(QStringLiteral("taken.wav")), &error) && error.contains(QStringLiteral("taken.wav")),
          "one that can't be written: %s", qPrintable(error));
}

USDCC_TEST(playblast_sound_in_space) {
    const TestSettings settings;
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("shot.wav"));
    const std::string burst = USDCC_TEST_DATA_DIR "/audio/burst_48000.flac";
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    UsdGeomSetStageMetersPerUnit(stage->usdStage(), 1.0);
    // The first, by its path, has no file: the places are still those of the second.
    addSound(stage, "/A", folder.filePath(QStringLiteral("missing.wav")).toStdString(), 1.0).GetAuralModeAttr().Set(UsdMediaTokens->spatial);
    const UsdMediaSpatialAudio sound = addSound(stage, "/B", burst, 1.0);
    sound.GetAuralModeAttr().Set(UsdMediaTokens->spatial);
    UsdGeomXformable(sound).AddTranslateOp().Set(GfVec3d(2.0, 0.0, 0.0));
    const auto loudest = [&](const std::vector<std::optional<GfMatrix4d>>& listeners) {
        writeStageSound(*stage, 1.0, 24, file, nullptr, listeners);
        const std::shared_ptr<const audio::Sound> read = readBack(file);
        std::pair<int, int> most;
        for (std::size_t i = 0; read && i < read->samples.size(); i += 2) {
            most.first = std::max(most.first, std::abs(int{read->samples[i]}));
            most.second = std::max(most.second, std::abs(int{read->samples[i + 1]}));
        }
        return most;
    };
    const auto [left, right] = loudest({});
    CHECK(left > 1000 && left == right, "without a camera: the same on both sides (%d, %d)", left, right);
    const auto [farLeft, farRight] = loudest(std::vector<std::optional<GfMatrix4d>>(24, GfMatrix4d(1.0)));
    CHECK(farLeft <= 1 && std::abs(farRight * 2 - right) <= 2, "two metres to the right: there alone, half as loud (%d, %d)", farLeft, farRight);
}

// What a video gets, frame by frame, is what the .wav has.
USDCC_TEST(playblast_sound_in_pieces) {
    const TestSettings settings;
    const QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("shot.wav"));
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    UsdGeomSetStageMetersPerUnit(stage->usdStage(), 1.0);
    const UsdMediaSpatialAudio sound = addSound(stage, "/Sound", USDCC_TEST_DATA_DIR "/audio/burst_48000.flac", 3.0);
    sound.GetAuralModeAttr().Set(UsdMediaTokens->spatial);
    const UsdGeomXformOp move = UsdGeomXformable(sound).AddTranslateOp();
    move.Set(GfVec3d(-2.0, 0.0, -1.0), UsdTimeCode(1.0));
    move.Set(GfVec3d(2.0, 0.0, -1.0), UsdTimeCode(24.0));
    const std::vector<StageSound::Listener> listeners(24, GfMatrix4d(1.0));
    CHECK(writeStageSound(*stage, 1.0, 24, file, nullptr, listeners), "written whole");
    const std::shared_ptr<const audio::Sound> whole = readBack(file);
    if (!whole) return;

    const StageSound pieces(*stage, {1.0, 24.0});
    std::vector<std::int16_t> joined;
    for (int i = 0; i < 24; ++i) {
        // The last one's place stays, as in the file.
        const double end = i < 23 ? 2.0 + i : 24.0;
        const std::vector<std::int16_t> piece = pieces.between(1.0 + i, listeners[0], end, listeners[0], std::int64_t{i} * 2000, 2000);
        joined.insert(joined.end(), piece.begin(), piece.end());
    }
    int most = 0;
    for (std::size_t i = 0; i < std::min(joined.size(), whole->samples.size()); ++i) most = std::max(most, std::abs(joined[i] - whole->samples[i]));
    CHECK(joined.size() == whole->samples.size() && most <= 1, "the same but for rounding (%d)", most);
    CHECK(std::any_of(joined.begin(), joined.end(), [](std::int16_t level) { return level > 1000; }), "and not silence");
}

// The dialog's format, file and quality. Its ffmpeg is one that has HEVC and ProRes alone, but for
// Windows, where the one installed decides and those checks are left out.
USDCC_TEST(playblast_dialog_formats) {
    const TestSettings settings;
    defineViewportDisplaySettings();
    const QTemporaryDir folder;
    const usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), folder.filePath(QStringLiteral("ui.ini")));
    QFile program(folder.filePath(QStringLiteral("ffmpeg")));
    CHECK(program.open(QIODevice::WriteOnly) && program.write("#!/bin/sh\ncase \"$*\" in *-encoders*) echo ' V....D libx265 a'; echo ' VF...D prores_ks b';; esac\n") > 0 &&
              program.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
          "the test's ffmpeg");
    program.close();
    usdcc::core::Settings::instance().setValue(kFfmpegFolderKey, folder.path().toStdString());
    StageManager stages;
    const StageRefPtr stage = stages.createStage();

    {
        PlayblastDialog dialog(*stage, std::nullopt, {641, 480});
        auto* video = dialog.findChild<QCheckBox*>(QStringLiteral("playblastVideo"));
        auto* format = dialog.findChild<QComboBox*>(QStringLiteral("playblastFormat"));
        auto* quality = dialog.findChild<QComboBox*>(QStringLiteral("playblastQuality"));
        auto* bitrate = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("playblastBitrate"));
        auto* options = dialog.findChild<QLineEdit*>(QStringLiteral("playblastOptions"));
        auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("playblastReset"));
        auto* file = dialog.findChild<QLineEdit*>(QStringLiteral("playblastFile"));
        const auto* problem = dialog.findChild<QLabel*>(QStringLiteral("playblastProblem"));
        const QPushButton* start = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        CHECK(video && format && quality && bitrate && options && reset && file && problem && start, "its parts");
        if (!video || !format || !quality || !bitrate || !options || !reset || !file || !problem || !start) return;
        CHECK(!video->isChecked() && !format->isEnabled() && !quality->isEnabled() && !bitrate->isEnabled() && !options->isEnabled() && !reset->isEnabled(),
              "images at first, with what is a video's switched off");
        CHECK(dialog.options().codec.isEmpty() && dialog.options().ffmpegOptions.isEmpty() && start->isEnabled(), "and no codec asked for");

        const auto choose = [](QComboBox* box, const char* name) { box->setCurrentIndex(box->findData(QString::fromLatin1(name))); };
        file->setText(QStringLiteral("/x/shot.####.jpg"));
        video->setChecked(true);
        CHECK(file->text() == "/x/shot.mp4" && format->isEnabled() && dialog.options().codec == "h264", "one file: %s", qPrintable(file->text()));
        CHECK(!quality->isEnabled() && !options->isEnabled(), "H.264 is as the system writes it");
        choose(format, "prores4444");
        CHECK(file->text() == "/x/shot.mov" && !quality->isEnabled() && options->isEnabled() && options->text().contains(QStringLiteral("prores_ks")), "another extension, and its options: %s",
              qPrintable(options->text()));
        video->setChecked(false);
        CHECK(file->text() == "/x/shot.####.jpg" && !options->isEnabled(), "images again, with their number: %s", qPrintable(file->text()));

        file->setText(QStringLiteral("/x/shot.mov"));
        CHECK(video->isChecked() && dialog.options().codec == "prores4444", "the codec chosen before, when it fits the extension");
        file->setText(QStringLiteral("/x/shot.mkv"));
        CHECK(dialog.options().codec == "ffv1", "else the extension's own");
        file->setText(QStringLiteral("/x/shot.mp4"));
        CHECK(dialog.options().codec == "h264", "H.264 for .mp4");

        QEventLoop loop;
        QObject::connect(&dialog, &PlayblastDialog::codecsKnown, &loop, &QEventLoop::quit);
        QTimer::singleShot(60'000, &loop, &QEventLoop::quit);
        loop.exec();
#ifndef _WIN32
        choose(format, "av1");
        CHECK(!start->isEnabled() && !problem->isHidden() && problem->text().contains(QStringLiteral("libsvtav1")), "one it can't write, and why: %s", qPrintable(problem->text()));
#endif
        choose(format, "hevc");
        choose(quality, "high");
#ifndef _WIN32
        CHECK(start->isEnabled() && problem->isHidden(), "and one it can");
#endif
        const QString high = options->text();
        CHECK(high.contains(QStringLiteral("-crf 18")) && !reset->isEnabled() && dialog.options().ffmpegOptions.isEmpty() && dialog.options().quality == "high",
              "usdcc's options: %s", qPrintable(high));

        // As the user types: a changed text is sent, the same one isn't.
        const auto type = [options](const QString& text) {
            options->setText(text);
            Q_EMIT options->textEdited(text);
        };
        type(high + QStringLiteral(" -preset slow"));
        CHECK(reset->isEnabled() && dialog.options().ffmpegOptions.endsWith(QStringLiteral("-preset slow")), "edited");
        choose(quality, "low");
        CHECK(options->text().contains(QStringLiteral("-crf 28")) && dialog.options().ffmpegOptions.isEmpty(), "for that quality alone");
        choose(quality, "high");
        CHECK(options->text().endsWith(QStringLiteral("-preset slow")), "where it stays");
        reset->click();
        CHECK(options->text() == high && !reset->isEnabled() && dialog.options().ffmpegOptions.isEmpty(), "until it is reset");

        choose(quality, "bitrate");
        bitrate->setValue(12.0);
        CHECK(bitrate->isEnabled() && dialog.options().bitrate == 12.0 && options->text().contains(QStringLiteral("-b:v 12000k")), "two passes: %s", qPrintable(options->text()));
        type(options->text() + QStringLiteral(" -preset slow"));
        bitrate->setValue(8.0);
        CHECK(options->text().contains(QStringLiteral("-b:v 8000k")) && options->text().endsWith(QStringLiteral("-preset slow")), "edited options follow the bitrate: %s",
              qPrintable(options->text()));
        dialog.accept();
    }
    const PlayblastDialog again(*stage, Resolution{.width = 1920, .height = 1080}, {641, 480});
    const PlayblastOptions options = again.options();
    CHECK(options.codec == "hevc" && options.bitrate == 8.0 && options.ffmpegOptions.endsWith(QStringLiteral("-preset slow")) && options.pattern == "/x/shot.mp4",
          "the next one begins with what was accepted");
}

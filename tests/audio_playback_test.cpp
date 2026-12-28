// A stage's sounds with the timeline (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.4), on an audio
// output made up here: it says where it is when the test tells it to, and shows what it was given.
#include "made_up_device.h"
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/log.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/audio_playback.h"
#include "usdcc/usd/curve_editor_view_panel.h"
#include "usdcc/usd/dope_sheet_view_panel.h"
#include "usdcc/usd/playback_controller.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/time_ruler.h"
#include "usdcc/usd/timeline_bar.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <QAction>
#include <QApplication>
#include <QImage>
#include <QMenu>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace usdcc::usd;
using namespace std::chrono_literals;
PXR_NAMESPACE_USING_DIRECTIVE
namespace audio = usdcc::audio;

namespace {
// A stage with a sound, from 1 to 1000 at 24 frames a second, and the transport in Real Time.
struct Fixture {
    TestSettings settings;
    StageManager stages;
    StageRefPtr stage = stages.createStage();
    PlaybackController playback{&stages};
    Speaker speaker;
    std::unique_ptr<AudioPlayback> sounds;

    explicit Fixture(bool hasSound = true, PlaybackMode mode = PlaybackMode::RealTime) {
        stage->setPlaybackRange({1.0, 1000.0});
        stage->setTime(1.0);
        if (hasSound) add("/Sound", "burst_48000.flac");
        playback.setMode(mode);
        sounds = std::make_unique<AudioPlayback>(&playback, [this] { return std::make_unique<MadeUpDevice>(speaker); });
    }

    UsdMediaSpatialAudio add(const char* path, const std::string& file) {
        const UsdMediaSpatialAudio sound = UsdMediaSpatialAudio::Define(stage->usdStage(), SdfPath(path));
        sound.CreateFilePathAttr().Set(SdfAssetPath(USDCC_TEST_DATA_DIR "/audio/" + file));
        return sound;
    }
    bool loaded() const {
        return QTest::qWaitFor([&]() { return !sounds->isLoading(); }, 10000);
    }
    bool shows(double time) const {
        return QTest::qWaitFor([&]() { return stage->time() == time; }, 5000);
    }
};

// Writes down the toasts shown while it lives.
struct Toasts {
    struct Sink : usdcc::core::LogSink {
        explicit Sink(std::vector<std::string>& messages) : told(messages) {}
        void onRecord(const usdcc::core::LogRecord& record) override {
            if (record.toast && record.category == "usdcc.audio") told.push_back(record.message);
        }
        std::vector<std::string>& told;
    };
    explicit Toasts(std::vector<std::string>& told) : sink(std::make_shared<Sink>(told)) {
        usdcc::core::LogHub::instance().addSink(sink, false);
    }
    ~Toasts() { usdcc::core::LogHub::instance().removeSink(sink.get()); }
    Toasts(const Toasts&) = delete;
    Toasts& operator=(const Toasts&) = delete;
    std::shared_ptr<Sink> sink;
};

// The middle of the frame `frames` after the first, in seconds.
double middle(int frames) { return (frames + 0.5) / 24.0; }
}  // namespace

USDCC_TEST(audio_playback_is_the_clock) {
    Fixture f;
    CHECK(f.sounds->canBeHeard() && f.sounds->isLoading(), "Real Time: its file is read before Play");
    CHECK(f.loaded(), "and is there");
    CHECK(f.speaker.made == 0, "with no output yet");

    f.playback.play();
    CHECK(f.speaker.made == 1 && f.speaker.opened == 1, "Play opens the output");
    CHECK(f.speaker.tracks() == 1 && f.speaker.playing->tracks[0].sound, "and gives it the sound");
    const audio::Timeline line = f.speaker.playing->timeline;
    CHECK(line.startTime == 1.0 && line.firstFrame == 1.0 && line.lastFrame == 1000.0 && line.timeCodesPerSecond == 24.0 && line.loops,
          "with the transport's times");
    CHECK(!f.speaker.playing->began && f.speaker.playing->volume == 1.0f, "from the start, at full volume");
    QTest::qWait(120);
    CHECK(f.stage->time() == 1.0, "the first frame stays while the output opens (%g)", f.stage->time());
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(-0.03);
    QTest::qWait(100);
    CHECK(f.stage->time() == 1.0, "and while nothing is heard of it yet (%g)", f.stage->time());
    f.speaker.hears(middle(3));
    CHECK(f.shows(4.0), "then the frame is the sound's (%g)", f.stage->time());
    f.speaker.hears(middle(300));
    CHECK(f.shows(301.0), "wherever that goes (%g)", f.stage->time());

    // Settings and the range, while it plays: the same run goes on.
    const std::uint64_t run = f.speaker.playing->run;
    usdcc::core::Settings::instance().setValue("Audio/volume", 50);
    CHECK(f.speaker.playing->volume == 0.5f && f.speaker.playing->run == run, "the volume changes at once");
    f.playback.setLoops(false);
    CHECK(!f.speaker.playing->timeline.loops && f.speaker.playing->run == run, "so does Loop");
    f.stage->setPlaybackRange({1.0, 900.0});
    CHECK(f.speaker.playing->timeline.lastFrame == 900.0 && f.speaker.playing->run == run, "and the range");

    f.playback.stop();
    CHECK(f.speaker.tracks() == 0 && f.speaker.playing->run != run, "Stop: silence");
    CHECK(f.speaker.closed == 0, "the output stays open for the next Play");
    f.playback.setTime(50.0);
    f.playback.play();
    CHECK(f.speaker.opened == 1 && f.speaker.playing->timeline.startTime == 50.0, "which begins where the timeline is");
    QTest::qWait(100);
    CHECK(f.stage->time() == 50.0, "what the output said of the last run doesn't count (%g)", f.stage->time());
    f.playback.stop();
    CHECK(QTest::qWaitFor([&]() { return f.speaker.closed == 1; }, 8000), "some seconds later it closes");
}

USDCC_TEST(audio_playback_output_late) {
    Fixture f;
    CHECK(f.loaded(), "read");
    f.playback.play();
    // Nothing for 300 ms: the timer goes on.
    CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 4.0; }, 5000), "an output that is late: the frames go on (%g)", f.stage->time());
    CHECK(f.speaker.playing->began.has_value() && f.speaker.opened == 1, "and the sound is to come in where they are");
    const double due = std::chrono::duration<double>(std::chrono::steady_clock::now() - *f.speaker.playing->began).count() * 24.0;
    CHECK(std::abs(1.0 + due - f.stage->time()) < 3.0, "within a frame or so (%g, frame %g)", 1.0 + due, f.stage->time());
    const std::uint64_t run = f.speaker.playing->run;
    QTest::qWait(200);
    CHECK(f.speaker.playing->run == run, "it is asked for that once");
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(100));
    CHECK(f.shows(101.0), "it comes: the frames follow it (%g)", f.stage->time());

    // It asks for nothing any more, without a word.
    f.speaker.heard.reset();
    CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 105.0; }, 5000), "it falls silent: the frames go on (%g)", f.stage->time());
    CHECK(f.speaker.playing->run != run && f.speaker.playing->began, "and it may come in again");
}

USDCC_TEST(audio_playback_output_fails) {
    Fixture f;
    CHECK(f.loaded(), "read");
    f.playback.play();
    f.speaker.state = audio::Device::State::Failed;
    CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 3.0; }, 5000), "no output: the timer (%g)", f.stage->time());
    f.playback.stop();

    f.playback.setTime(1.0);
    f.playback.play();
    CHECK(f.speaker.opened == 2, "the next Play tries again");
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(200));
    CHECK(f.shows(201.0), "and has it (%g)", f.stage->time());
    f.speaker.state = audio::Device::State::Failed;  // pulled out
    CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 204.0; }, 5000), "pulled out: the frames go on (%g)", f.stage->time());
    CHECK(f.stage->time() < 300.0 && f.playback.isPlaying(), "from the same place");
}

USDCC_TEST(audio_playback_leaves_the_output_alone) {
    {
        Fixture f(true, PlaybackMode::EveryFrame);
        CHECK(!f.sounds->canBeHeard() && !f.sounds->isLoading(), "Every Frame: no file is read");
        f.playback.play();
        QTest::qWait(100);
        CHECK(f.stage->time() > 1.0 && f.speaker.made == 0, "and no output opened");
        f.playback.setMode(PlaybackMode::RealTime);
        CHECK(f.speaker.opened == 1, "Real Time while playing: it is");
        f.playback.setMode(PlaybackMode::EveryFrame);
        CHECK(f.speaker.tracks() == 0, "and silent again in Every Frame");
    }
    {
        Fixture f(false);
        CHECK(!f.sounds->canBeHeard(), "a stage without sound");
        f.playback.play();
        CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 4.0; }, 5000), "plays by the timer (%g)", f.stage->time());
        CHECK(f.speaker.made == 0, "with no output");
    }
    {
        Fixture f;
        usdcc::core::Settings::instance().setValue("Audio/muted", true);
        CHECK(!f.sounds->canBeHeard() && f.loaded(), "muted");
        f.playback.play();
        CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 4.0; }, 5000), "it plays by the timer (%g)", f.stage->time());
        CHECK(f.speaker.made == 0, "with no output");
        // Heard from here on, and muted again.
        usdcc::core::Settings::instance().setValue("Audio/muted", false);
        CHECK(f.speaker.opened == 1 && f.speaker.playing->began, "unmuted: the sound joins in");
        f.speaker.state = audio::Device::State::Open;
        f.speaker.hears(middle(60));
        CHECK(f.shows(61.0), "and is the clock (%g)", f.stage->time());
        usdcc::core::Settings::instance().setValue("Audio/muted", true);
        CHECK(f.speaker.tracks() == 0, "muted: silence");
        CHECK(QTest::qWaitFor([&]() { return f.stage->time() >= 64.0; }, 5000) && f.stage->time() < 200.0, "the frames go on (%g)",
              f.stage->time());
    }
}

USDCC_TEST(audio_playback_files) {
    std::vector<std::string> told;
    const Toasts toasts(told);
    Fixture f(false);
    f.add("/Text", "README.md");
    f.add("/Missing", "none.wav");
    QTest::qWait(150);
    CHECK(f.loaded(), "read");
    CHECK(!f.sounds->canBeHeard(), "a file that is no sound, and one that isn't there: nothing to hear");
    f.playback.play();
    CHECK(f.speaker.made == 0, "and no output");
    CHECK(told.size() == 2, "each is told of (%d)", static_cast<int>(told.size()));
    for (const std::string& message : told) {
        const bool text = message.starts_with("/Text: ") && message.find("README.md can't be played. MD can't be decoded.") != std::string::npos;
        const bool missing = message.starts_with("/Missing: ") && message.find("none.wav can't be found") != std::string::npos;
        CHECK(text || missing, "with the prim, the file and why (%s)", message.c_str());
    }
    f.stage->setPlaybackRange({1.0, 999.0});
    QTest::qWait(150);
    f.playback.stop();
    f.playback.setTime(1.0);
    f.playback.play();
    CHECK(told.size() == 2, "once (%d)", static_cast<int>(told.size()));

    // Another stage with the same file: it is told of there too, though it isn't read again.
    f.playback.stop();
    const StageRefPtr first = f.stage;
    const UsdStageRefPtr other = UsdStage::CreateInMemory();
    UsdMediaSpatialAudio::Define(other, SdfPath("/Again")).CreateFilePathAttr().Set(SdfAssetPath(USDCC_TEST_DATA_DIR "/audio/README.md"));
    f.stages.setCurrentStage(f.stages.adoptStage(other));
    CHECK(QTest::qWaitFor([&]() { return told.size() == 3; }, 5000) && told.back().starts_with("/Again: "),
          "another stage's user hears of it too (%s)", told.back().c_str());
    f.stages.setCurrentStage(first);
    f.playback.setTime(1.0);
    f.playback.play();

    // A sound made while it plays.
    const UsdMediaSpatialAudio sound = f.add("/Sound", "burst_44100.mp3");
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 1; }, 10000), "a new sound is heard while it plays");
    CHECK(f.speaker.playing->began.has_value(), "where the frames are");
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(80));
    CHECK(f.shows(81.0), "as the clock (%g)", f.stage->time());
    const std::uint64_t run = f.speaker.playing->run;
    f.add("/Other", "burst_48000.flac");
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 2; }, 10000) && f.speaker.playing->run == run, "one more: nothing starts again");
    sound.CreateGainAttr().Set(0.25);
    sound.CreateStartTimeAttr().Set(SdfTimeCode(12.0));
    const auto edited = [&]() {
        for (const audio::Track& track : f.speaker.playing->tracks) {
            if (track.gain == std::vector<float>{0.25f} && track.start == 12.0) return true;
        }
        return false;
    };
    CHECK(QTest::qWaitFor(edited, 5000), "an edit is heard a moment later");
    f.stage->usdStage()->GetPrimAtPath(SdfPath("/Other")).SetActive(false);
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 1; }, 5000), "a deactivated one isn't any more");
    sound.GetPrim().SetActive(false);
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 0; }, 5000) && f.playback.isPlaying(), "nor the last one");
    const double before = f.stage->time();
    CHECK(QTest::qWaitFor([&]() { return f.stage->time() > before + 2.0; }, 5000), "and the timer goes on");
}

// A sound that three instances share, edited in what they share.
USDCC_TEST(audio_playback_instances) {
    Fixture f(false);
    const SdfLayerRefPtr shared = SdfLayer::CreateAnonymous("shared.usda");
    CHECK(shared->ImportFromString("#usda 1.0\ndef Xform \"Bell\" {\n    def SpatialAudio \"Ring\" {\n        uniform asset filePath = @" USDCC_TEST_DATA_DIR
                                   "/audio/burst_48000.flac@\n    }\n}\n"),
          "the shared layer");
    for (const char* path : {"/A", "/B", "/C"}) {
        const UsdPrim prim = f.stage->usdStage()->DefinePrim(SdfPath(path));
        prim.GetReferences().AddReference(shared->GetIdentifier(), SdfPath("/Bell"));
        prim.SetInstanceable(true);
    }
    f.playback.play();
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 3; }, 10000), "each of them sounds (%d)", static_cast<int>(f.speaker.tracks()));
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(20));
    UsdStage::Open(shared)->GetPrimAtPath(SdfPath("/Bell/Ring")).GetAttribute(TfToken("gain")).Set(0.5);
    CHECK(QTest::qWaitFor([&]() { return f.speaker.tracks() == 3 && f.speaker.playing->tracks[2].gain == std::vector<float>{0.5f}; }, 5000),
          "an edit reaches all three");
}

// The timeline's speaker (docs/in-progress/AUDIO.md §3.1): its three looks, what a click does,
// and its menu.
USDCC_TEST(audio_speaker_button) {
    const QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    Fixture f(false, PlaybackMode::EveryFrame);
    TimelineBar bar(&f.playback, std::make_shared<UndoManager>());
    QToolButton* button = bar.soundButton();
    CHECK(button->isHidden(), "without an AudioPlayback: none");
    bar.setAudioPlayback(f.sounds.get());
    CHECK(button->isHidden(), "a stage without sound: none");
    f.add("/Sound", "burst_48000.flac");
    CHECK(QTest::qWaitFor([&]() { return !button->isHidden(); }, 5000), "it comes with the first sound");
    const auto says = [&](const char* text) { return button->toolTip().contains(QLatin1String(text)); };

    CHECK(says("Real Time only"), "Every Frame: struck through (%s)", qPrintable(button->toolTip()));
    setAudioMuted(true);
    CHECK(says("Real Time only"), "muted too");
    button->click();
    CHECK(f.playback.mode() == PlaybackMode::RealTime && isAudioMuted() && says("are muted"), "a click: Real Time, still muted");
    button->click();
    CHECK(says("Click to mute"), "it's on (%s)", qPrintable(button->toolTip()));
    button->click();
    CHECK(isAudioMuted() && says("are muted"), "a click mutes (%s)", qPrintable(button->toolTip()));
    button->click();
    CHECK(!isAudioMuted() && says("Click to mute"), "and one more doesn't");

    setAudioVolume(40);
    QMenu menu;
    bar.populateSoundMenu(&menu);
    auto* volumes = menu.findChild<QMenu*>(QStringLiteral("timelineVolume"));
    CHECK(volumes && menu.findChild<QAction*>(QStringLiteral("timelineAudioSettings")), "its menu");
    QStringList shown;
    QString checked;
    for (const QAction* action : volumes->actions()) {
        shown << action->text();
        if (action->isChecked()) checked += action->text();
    }
    CHECK(shown.join(' ') == "100 % 75 % 50 % 40 % 25 % 10 %" && checked == "40 %", "the volumes, with the one it is at (%s)",
          qPrintable(shown.join(' ')));
    volumes->actions().at(2)->trigger();
    CHECK(audioVolume() == 50, "one sets it (%d)", audioVolume());
    CHECK(!setAudioVolume(101) && audioVolume() == 50, "no volume over 100");

    f.stage->usdStage()->RemovePrim(SdfPath("/Sound"));
    CHECK(QTest::qWaitFor([&]() { return button->isHidden(); }, 5000), "and it goes with the last sound");
}

// The sounds in a ruler (docs/in-progress/AUDIO.md §3.3): read once it is painted, in Every Frame
// too, the selected ones alone, and following edits.
USDCC_TEST(audio_waveform_in_a_ruler) {
    const QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    Fixture f(true, PlaybackMode::EveryFrame);
    f.stage->setPlaybackRange({1.0, 101.0});
    TimelineBar bar(&f.playback, std::make_shared<UndoManager>());
    bar.setAudioPlayback(f.sounds.get());
    QTest::qWait(150);
    const auto loud = [&]() {
        // One column for each frame.
        std::vector<int> frames;
        const std::vector<TimeRuler::Swing> swings = f.sounds->waveform({1.0, 101.0}, 100);
        for (std::size_t i = 0; i < swings.size(); ++i) {
            if (swings[i].high > 0.05f) frames.push_back(static_cast<int>(i) + 1);
        }
        return frames;
    };
    CHECK(!f.sounds->isLoading() && !f.sounds->canBeHeard(), "nothing is read for a ruler that isn't seen");
    bar.resize(1000, 52);
    bar.show();
    const QImage before = bar.ruler()->grab().toImage();  // which paints it
    CHECK(QTest::qWaitFor([&]() { return !loud().empty(); }, 10000), "painted, it is read");
    QTest::qWait(50);
    const QImage with = bar.ruler()->grab().toImage();
    CHECK(with != before, "and drawn");
    const std::vector<int> first = loud();
    CHECK(f.speaker.made == 0, "without an output");

    // An edit: from frame 11, not 0.
    const UsdMediaSpatialAudio sound(f.stage->usdStage()->GetPrimAtPath(SdfPath("/Sound")));
    sound.CreateStartTimeAttr().Set(SdfTimeCode(11.0));
    CHECK(QTest::qWaitFor([&]() { return !loud().empty() && loud().front() == first.front() + 11; }, 5000), "it follows edits (%d, was %d)",
          loud().empty() ? -1 : loud().front(), first.front());

    // Another, much later: both, and the selected one.
    f.add("/Late", "burst_48000.flac").CreateStartTimeAttr().Set(SdfTimeCode(71.0));
    CHECK(QTest::qWaitFor([&]() { return loud().back() > 70; }, 10000) && loud().front() < 30, "with nothing selected: both");
    f.stages.setSelectedPaths(f.stage, {SdfPath("/Late")});
    CHECK(loud().front() > 70, "a selected sound: that one (%d)", loud().front());
    f.stages.setSelectedPaths(f.stage, {SdfPath("/")});
    CHECK(loud().front() < 30 && loud().back() > 70, "anything else selected: both");

    // The menu, and another ruler.
    QMenu menu;
    bar.populateMenu(&menu);
    auto* show = menu.findChild<QAction*>(QStringLiteral("timelineWaveform"));
    CHECK(show && show->isChecked(), "Show Waveform, on");
    show->trigger();
    CHECK(!showsWaveform() && loud().empty(), "switches it off");
    setShowsWaveform(true);
    TimeRuler other;
    other.resize(500, 24);
    other.setRange({1.0, 101.0});
    StageRefPtr shown = f.stage;
    const auto connection = showWaveformOn(&other, [&shown]() { return shown; });
    const QImage filled = other.grab().toImage();
    shown = nullptr;
    other.refreshWaveform();
    CHECK(other.grab().toImage() != filled, "another ruler: only the transport's stage");
}

// Scrubbing and stepping (docs/in-progress/AUDIO.md §3.3): each new frame by itself, in any mode.
USDCC_TEST(audio_playback_scrubs) {
    const QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    Fixture f(true, PlaybackMode::EveryFrame);
    CHECK(!f.sounds->isLoading() && f.speaker.made == 0, "Every Frame: nothing is read or opened yet");
    f.playback.setTime(3.0);
    CHECK(f.sounds->isLoading() && f.speaker.opened == 1, "the first frame scrubbed to does both");
    CHECK(f.loaded(), "read");
    f.playback.setTime(4.0);
    CHECK(f.speaker.tracks() == 1, "the next one sounds");
    const auto starts = [&]() { return f.speaker.playing->timeline.startTime; };
    CHECK(starts() == 4.0 && !f.speaker.playing->began && !f.speaker.playing->timeline.loops, "from its start (%g)", starts());
    CHECK(f.speaker.playing->length == 2400, "for 50 ms, which is longer than a frame");
    const audio::Timeline line = f.speaker.playing->timeline;
    CHECK(audio::timeAt(line, 2399).has_value(), "all of it on the timeline it is given");

    std::uint64_t run = f.speaker.playing->run;
    const auto isNew = [&]() { return std::exchange(run, f.speaker.playing->run) != run; };
    f.playback.setTime(4.0);
    f.playback.setTime(4.6);
    CHECK(!isNew(), "the same frame again: nothing more");
    f.playback.stepForward();
    CHECK(isNew() && starts() == 5.0, "Next Frame (%g)", starts());
    f.playback.stepBackward();
    CHECK(isNew() && starts() == 4.0, "Previous Frame (%g)", starts());
    f.playback.goToEnd();
    CHECK(isNew() && starts() == 1000.0 && audio::timeAt(f.speaker.playing->timeline, 2399).has_value(), "the last frame isn't cut short");
    f.stage->setTime(7.0);
    CHECK(!isNew(), "a time set on the stage itself is silent");

    // A slow stage: as long as its frame.
    f.stage->usdStage()->SetTimeCodesPerSecond(8.0);
    f.playback.setTime(9.0);
    CHECK(isNew() && f.speaker.playing->length == 6000, "an eighth of a second");
    f.stage->usdStage()->SetTimeCodesPerSecond(24.0);

    // An edit is heard at once.
    UsdMediaSpatialAudio(f.stage->usdStage()->GetPrimAtPath(SdfPath("/Sound"))).CreateGainAttr().Set(0.25);
    f.playback.setTime(10.0);
    CHECK(isNew() && f.speaker.tracks() == 1 && f.speaker.playing->tracks[0].gain == std::vector<float>{0.25f}, "with the edit just made");

    // Muted, and switched off in the timeline's menu.
    setAudioMuted(true);
    CHECK(isNew() && f.speaker.tracks() == 0, "muting ends it");
    f.playback.setTime(11.0);
    CHECK(!isNew(), "muted: silent");
    setAudioMuted(false);
    TimelineBar bar(&f.playback, std::make_shared<UndoManager>());
    bar.setAudioPlayback(f.sounds.get());
    QMenu menu;
    bar.populateMenu(&menu);
    auto* action = menu.findChild<QAction*>(QStringLiteral("timelineScrubSound"));
    CHECK(action && action->isChecked(), "Sound While Scrubbing, on");
    action->trigger();
    f.playback.setTime(12.0);
    CHECK(!soundsWhileScrubbing() && !isNew(), "off: silent");
    setSoundsWhileScrubbing(true);

    // In Real Time: scrubbing stops the playback, and Play goes on from there.
    f.playback.setMode(PlaybackMode::RealTime);
    f.playback.play();
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(20));
    CHECK(f.shows(32.0), "it plays (%g)", f.stage->time());
    f.playback.setTime(50.0);
    CHECK(!f.playback.isPlaying() && starts() == 50.0 && f.speaker.playing->length, "scrubbed while it plays: that frame alone");
    f.playback.play();
    CHECK(starts() == 50.0 && !f.speaker.playing->length, "Play: all of it again");
    f.playback.stop();

    // An output that fails is tried again some seconds later, not for each frame.
    f.speaker.state = audio::Device::State::Failed;
    const int opened = f.speaker.opened;
    for (double time = 60.0; time < 70.0; time += 1.0) f.playback.setTime(time);
    CHECK(f.speaker.opened == opened, "a failed output is left alone (%d, %d)", f.speaker.opened, opened);
    CHECK(QTest::qWaitFor([&]() { return f.speaker.state == audio::Device::State::Closed; }, 8000), "for some seconds");
    f.playback.setTime(70.0);
    CHECK(f.speaker.opened == opened + 1 && f.speaker.playing->length, "then tried again");

    // Another stage.
    f.stages.setCurrentStage(f.stages.createStage());
    CHECK(f.speaker.tracks() == 0, "changing the stage ends it");
}

// Settings > Audio > Output device and Delay (docs/in-progress/AUDIO.md §3.4).
USDCC_TEST(audio_playback_output_and_delay) {
    Fixture f;
    auto& settings = usdcc::core::Settings::instance();
    const auto offered = [&]() { return settings.definition("Audio/output")->choices; };
    offerAudioOutputs({"Speakers", "Headphones", "Speakers"});
    CHECK(offered() == std::vector<std::string>({"System default", "Speakers", "Headphones"}), "the system's, and those that are there");
    CHECK(audioOutput().empty() && audioDelay() == 0, "the system's at first, with no delay");
    CHECK(settings.setValue("Audio/output", std::string("Headphones")) && audioOutput() == "Headphones", "one is chosen");
    int defined = 0;
    const auto counts = settings.defined.connect([&](const std::string& key) { defined += key == "Audio/output"; });
    offerAudioOutputs({"Speakers", "Headphones"});
    CHECK(defined == 0, "the same ones again: nothing to show anew");
    offerAudioOutputs({"Speakers"});
    CHECK(audioOutput() == "Headphones" && offered().back() == "Headphones", "unplugged, it is still the one chosen");

    CHECK(f.loaded(), "read");
    f.playback.play();
    CHECK(f.speaker.output == "Headphones", "the output is asked for by name");
    f.speaker.state = audio::Device::State::Open;
    f.speaker.hears(middle(20));
    CHECK(f.shows(21.0), "it plays (%g)", f.stage->time());
    const std::uint64_t run = f.speaker.playing->run;
    settings.reset("Audio/output");
    CHECK(f.speaker.output.empty() && f.speaker.playing->run != run && f.speaker.playing->began, "changed while it plays: it joins in on the other");

    // A quarter of a second is six frames.
    f.speaker.hears(middle(100));
    CHECK(f.shows(101.0), "without a delay (%g)", f.stage->time());
    CHECK(settings.setValue("Audio/delay", 250), "a delay");
    f.speaker.hears(middle(200));
    CHECK(f.shows(195.0), "heard later: the frame is an earlier one (%g)", f.stage->time());
    settings.setValue("Audio/delay", -250);
    f.speaker.hears(middle(300));
    CHECK(f.shows(307.0), "heard sooner: a later one (%g)", f.stage->time());
    CHECK(!settings.setValue("Audio/delay", 501), "half a second at most");

    // Coming in late, the sound is as much ahead of the frames.
    settings.setValue("Audio/delay", 500);
    f.speaker.hears(middle(400));
    CHECK(f.shows(389.0), "at half a second (%g)", f.stage->time());
    setAudioMuted(true);
    setAudioMuted(false);
    const double at = std::chrono::duration<double>(std::chrono::steady_clock::now() - *f.speaker.playing->began).count() * 24.0;
    CHECK(std::abs(1.0 + at - 12.0 - f.stage->time()) < 3.0, "ahead by the delay (%g, frame %g)", 1.0 + at, f.stage->time());
}

// The rulers of the Dope Sheet and the Curve Editor, which move the time of their own stage.
USDCC_TEST(audio_playback_panel_scrubs) {
    const QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    Fixture f(true, PlaybackMode::EveryFrame);
    const auto undo = std::make_shared<UndoManager>();
    const DopeSheetViewPanel dopeSheet(&f.stages, f.stage, undo, QStringLiteral("Dope Sheet"));
    const CurveEditorViewPanel curves(&f.stages, f.stage, undo, QStringLiteral("Curves"));
    double time = 10.0;
    for (const QWidget* panel : {static_cast<const QWidget*>(&dopeSheet), static_cast<const QWidget*>(&curves)}) {
        auto* ruler = panel->findChild<TimeRuler*>();
        CHECK(ruler, "it has a ruler");
        if (!ruler) continue;
        Q_EMIT ruler->timeScrubbed(time);
        CHECK(f.loaded(), "the first one reads the file");
        Q_EMIT ruler->timeScrubbed(time + 1.0);
        CHECK(f.stage->time() == time + 1.0 && f.speaker.tracks() == 1 && f.speaker.playing->length, "a scrub in it is heard");
        CHECK(f.speaker.playing->timeline.startTime == time + 1.0, "at its frame (%g)", f.speaker.playing->timeline.startTime);
        const std::uint64_t run = f.speaker.playing->run;
        Q_EMIT ruler->timeScrubbed(time + 1.5);
        CHECK(f.speaker.playing->run == run && f.stage->time() == time + 1.5, "the same frame again isn't");

        // While the timeline plays, its frames would take turns with it.
        f.playback.play();
        Q_EMIT ruler->timeScrubbed(time + 5.0);
        CHECK(f.speaker.playing->run == run, "nor while the timeline plays");
        f.playback.stop();
        time += 20.0;
    }

    // The panels' stage is another than the transport's now.
    const StageRefPtr shown = f.stage;
    f.stages.setCurrentStage(f.stages.createStage());
    const std::uint64_t run = f.speaker.playing->run;
    scrubTo(shown, 200.0);
    CHECK(shown->time() == 200.0 && f.speaker.playing->run == run, "a stage that isn't the current one: silent");
    scrubTo(nullptr, 1.0);
}

// Sounds from their prims' places (docs/in-progress/AUDIO.md §6).
USDCC_TEST(audio_playback_in_space) {
    Fixture f;
    UsdGeomSetStageMetersPerUnit(f.stage->usdStage(), 0.01);
    const UsdMediaSpatialAudio car = f.add("/Car", "burst_48000.flac");
    // Four metres ahead of a camera at the origin, from left to right over the first 101 frames.
    const UsdGeomXformOp move = UsdGeomXformable(car).AddTranslateOp();
    move.Set(GfVec3d(-300.0, 0.0, -400.0), UsdTimeCode(1.0));
    move.Set(GfVec3d(300.0, 0.0, -400.0), UsdTimeCode(101.0));
    f.stage->usdStage()->GetPrimAtPath(SdfPath("/Sound")).GetAttribute(UsdMediaTokens->auralMode).Set(UsdMediaTokens->nonSpatial);
    std::optional<GfMatrix4d> camera = GfMatrix4d(1.0);
    f.sounds->setListener([&camera](const StageRefPtr&) { return camera; });
    CHECK(f.loaded(), "read");
    f.playback.play();
    f.speaker.state = audio::Device::State::Open;
    CHECK(f.speaker.tracks() == 2 && f.speaker.playing->places && f.speaker.playing->places->size() == 2, "each sound has a place");
    if (!f.speaker.playing->places) return;
    const auto place = [&](std::size_t track) { return f.speaker.playing->places->wanted(track); };
    const auto goesTo = [&](const std::function<bool(audio::Place)>& there) { return QTest::qWaitFor([&]() { return there(place(0)); }, 5000); };
    const auto isNear = [](float a, double b) { return std::abs(a - b) < 0.01; };
    CHECK(isNear(place(0).left, 0.2) && place(0).right < 0.12f, "/Car begins five metres away on the left (%g, %g)", place(0).left, place(0).right);
    CHECK(place(1) == audio::Place{}, "the nonSpatial one stays as it is in the file");
    const std::uint64_t run = f.speaker.playing->run;
    f.speaker.hears(middle(50));
    CHECK(f.shows(51.0) && goesTo([&](audio::Place at) { return isNear(at.left, 0.25) && isNear(at.right, 0.25); }), "in the middle it is four metres ahead");
    f.speaker.hears(middle(100));
    CHECK(f.shows(101.0) && goesTo([&](audio::Place at) { return isNear(at.right, 0.2) && at.left < 0.12f; }), "then on the right");
    CHECK(f.speaker.playing->run == run, "all of it without a new start");

    // The camera turns round, with the same frame shown.
    camera = GfMatrix4d().SetRotate(GfRotation(GfVec3d(0.0, 1.0, 0.0), 180.0));
    f.sounds->listenerMoved();
    CHECK(goesTo([&](audio::Place at) { return isNear(at.left, 0.2) && at.right < 0.12f; }), "it is on the camera's other side");
    camera.reset();
    f.sounds->listenerMoved();
    CHECK(goesTo([](audio::Place at) { return at == audio::Place{}; }), "without a camera it is the same on both sides");

    // The switch in the timeline's menu.
    TimelineBar bar(&f.playback, std::make_shared<UndoManager>());
    bar.setAudioPlayback(f.sounds.get());
    QMenu menu;
    bar.populateMenu(&menu);
    auto* action = menu.findChild<QAction*>(QStringLiteral("timelineSoundInSpace"));
    CHECK(action && action->isChecked(), "Sound in Space, on");
    if (!action) return;
    action->trigger();
    CHECK(!soundsInSpace() && !f.speaker.playing->places && f.speaker.playing->run == run, "off: at once, without a new start");
    setSoundsInSpace(true);
    CHECK(f.speaker.playing->places, "and on again");

    // A frame that is scrubbed to is heard from where it is there.
    camera = GfMatrix4d(1.0);
    f.playback.setTime(1.0);
    CHECK(f.speaker.playing->length && isNear(place(0).left, 0.2) && place(0).right < 0.12f, "scrubbing too");
}

#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/settings.h"
#include "usdcc/core/signal.h"
#include "usdcc/usd/audio_tracks.h"
#include "usdcc/usd/playback_controller.h"
#include "usdcc/usd/stage.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace usdcc::audio {
class Device;
struct Playing;
struct Sound;
}  // namespace usdcc::audio

namespace usdcc::usd {

// Plays the sounds of the current stage with the timeline (docs/in-progress/AUDIO.md §5), in Real
// Time: the frames then follow the sound. In Every Frame, muted, with Simulate on, or with no
// sound on the stage, the transport goes by its own timer and no audio output is opened.
//
// Files are decoded in the background, from when they can be heard. One that isn't ready yet is
// silent and joins in; playing waits only for the output, at most 300 ms.
//
// Defines Settings > Audio: Audio/volume and Audio/muted.
class USDCC_USD_UI_API AudioPlayback : public QObject, private TransportClock {
    Q_OBJECT

public:
    using MakeDevice = std::function<std::unique_ptr<audio::Device>()>;

    // Plays to the system's audio output.
    explicit AudioPlayback(PlaybackController* playback, QObject* parent = nullptr);
    // Plays to what `makeDevice` gives, asked for once, at the first sound that is to be heard.
    AudioPlayback(PlaybackController* playback, MakeDevice makeDevice, QObject* parent = nullptr);
    ~AudioPlayback() override;

    // Whether playing the current stage is heard, or would be.
    bool canBeHeard() const;
    // Whether a file of the current stage is still being read.
    bool isLoading() const { return m_loading > 0; }

private:
    using Time = std::chrono::steady_clock::time_point;

    // One sound of the stage. Its track is read when it can be heard.
    struct Source {
        std::optional<AudioTrack> track;
        double gainStart = 0.0;  // the frame the first of the track's gains is for
    };
    struct File {
        std::shared_ptr<const audio::Sound> sound;
        bool asked = false;
        bool failed = false;
    };

    void started(double time) override;
    void stopped() override;
    std::optional<double> elapsed() override;

    void setStage(const StageRefPtr& stage);
    void onStageChanged(const StageChanges& changes);
    // Looks for sounds where edits were made since the last time.
    void readChanges();
    void readTracks();
    // Reads the files the tracks name, a few at a time, and lets go of the others.
    void readFiles();

    // Whether the user wants to hear what plays, whatever the stage has.
    bool wantsSound() const;
    // Whether a track has a file that can be played, as far as is known.
    bool hasSound() const;
    // After anything that says what is heard: while playing, it is heard at once.
    void update();

    // Hands the device what to play, in the run it is in.
    void hand();
    // Starts a run that comes in where the transport's timer is by now.
    void joinIn();
    void openDevice();
    void silence();

    QPointer<PlaybackController> m_playback;
    MakeDevice m_makeDevice;
    std::unique_ptr<audio::Device> m_device;  // none until there is something to hear
    QTimer m_closeTimer;

    StageRefPtr m_stage;
    std::map<PXR_NS::SdfPath, Source> m_sources;
    std::map<std::string, File> m_files;  // by resolved path: those the tracks name
    int m_loading = 0;                    // files being read, wanted or not
    bool m_tracksStale = true;
    std::set<PXR_NS::SdfPath> m_changed;  // prims to look for sounds below again
    QTimer m_changesTimer;

    bool m_playing = false;       // the transport plays, in Real Time
    bool m_heard = false;         // and the device was given something to play
    double m_startTime = 0.0;     // the time code playing began at
    std::uint64_t m_run = 0;      // audio::Playing::run
    std::optional<Time> m_began;  // audio::Playing::began
    bool m_reported = false;      // the device has said where it is in this run
    Time m_waitsUntil;            // for the device, holding the first frame
    // The last seconds elapsed() gave, and when: the transport's timer goes on from there.
    double m_seconds = 0.0;
    Time m_secondsAt;
    std::string m_problem;  // the output's, as last logged

    usdcc::core::Signal<const StageChanges&>::Connection m_changedConnection;
    usdcc::core::Signal<>::Connection m_rangeConnection;
    usdcc::core::Signal<const std::string&>::Connection m_settingsConnection;
};

}  // namespace usdcc::usd

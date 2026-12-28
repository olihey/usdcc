#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/settings.h"
#include "usdcc/core/signal.h"
#include "usdcc/usd/audio_tracks.h"
#include "usdcc/usd/playback_controller.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/time_ruler.h"

#include <pxr/base/gf/matrix4d.h>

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
#include <vector>

namespace usdcc::audio {
class Device;
class Placement;
struct Place;
struct Playing;
struct Sound;
struct Track;
}  // namespace usdcc::audio

namespace usdcc::usd {

inline constexpr int kFullAudioVolume = 100;
// The user's, for every stage. Setting one is false when the settings refuse it: a volume that
// isn't 0 to 100, or a setting that is locked.
USDCC_USD_UI_API int audioVolume();
USDCC_USD_UI_API bool setAudioVolume(int percent);
USDCC_USD_UI_API bool isAudioMuted();
USDCC_USD_UI_API bool setAudioMuted(bool muted);
// Whether the rulers show the sounds.
USDCC_USD_UI_API bool showsWaveform();
USDCC_USD_UI_API bool setShowsWaveform(bool shows);
// Whether the frames that are scrubbed or stepped to are heard.
USDCC_USD_UI_API bool soundsWhileScrubbing();
USDCC_USD_UI_API bool setSoundsWhileScrubbing(bool sounds);
// Whether `spatial` sounds are heard from their prims' places.
USDCC_USD_UI_API bool soundsInSpace();
USDCC_USD_UI_API bool setSoundsInSpace(bool inSpace);

// Offers `names` in Settings > Audio > Output device, beside the system's own, and the one that is
// chosen, whether it is there or not.
USDCC_USD_UI_API void offerAudioOutputs(const std::vector<std::string>& names);
// Looks for the outputs that are there, in the background, and offers those.
USDCC_USD_UI_API void findAudioOutputs();
// The name of the chosen one, empty for the system's.
USDCC_USD_UI_API std::string audioOutput();
// How much later than the output says it is heard, in milliseconds.
USDCC_USD_UI_API int audioDelay();

// Has `ruler` show the sounds of the stage that `stage` gives while that is the transport's, and
// follow them for as long as the connection is kept. The ruler's owner says when it shows
// another stage, with refreshWaveform().
[[nodiscard]] USDCC_USD_UI_API usdcc::core::Signal<>::Connection showWaveformOn(TimeRuler* ruler, std::function<StageRefPtr()> stage);

// Moves the time of `stage` for a ruler that has a stage of its own. A new frame is heard as
// one the transport is scrubbed to, when that is the transport's stage and isn't playing.
USDCC_USD_UI_API void scrubTo(const StageRefPtr& stage, double time);

// Plays the sounds of the current stage with the timeline (docs/in-progress/AUDIO.md §5), in Real
// Time: the frames then follow the sound. In Every Frame, muted, or with no sound on the stage,
// the transport goes by its own timer and no audio output is opened. With Simulate on, sound
// plays inside the cached frames, and not while the transport waits for the solver.
//
// Files are decoded in the background, from when they can be heard. One that isn't ready yet is
// silent and joins in; playing waits only for the output, at most 300 ms. One that can't be
// found or played is named in a toast, once for each stage.
//
// Scrubbing and stepping with the transport, and scrubTo(), play each new frame's sound, in any
// mode: as long as the frame, and at least 50 ms.
//
// A `spatial` sound is heard from where its prim is, by who looks through the camera of the
// viewport showing the stage, the active one first. Without such a viewport it is the same on
// both sides.
//
// The files are also read for the rulers that show them, in any mode, from the first time one of
// those is painted.
//
// Defines Settings > Audio: Audio/volume, Audio/muted, Audio/waveform, Audio/scrub, Audio/space,
// Audio/output and Audio/delay.
class USDCC_USD_UI_API AudioPlayback : public QObject, private TransportClock {
    Q_OBJECT

public:
    using MakeDevice = std::function<std::unique_ptr<audio::Device>()>;
    // From the world into the space of the camera that `stage` is heard from: listenerIn().
    using Listener = std::function<std::optional<PXR_NS::GfMatrix4d>(const StageRefPtr& stage)>;

    // Plays to the system's audio output, and listens from the viewports.
    explicit AudioPlayback(PlaybackController* playback, QObject* parent = nullptr);
    // Plays to what `makeDevice` gives, asked for once, at the first sound that is to be heard.
    AudioPlayback(PlaybackController* playback, MakeDevice makeDevice, QObject* parent = nullptr);
    ~AudioPlayback() override;

    // Whether the current stage has a sound, one that can't be played too.
    bool stageHasSound() const { return !m_sources.empty(); }
    // Whether playing the current stage is heard, or would be.
    bool canBeHeard() const;
    // Whether a file of the current stage is still being read.
    bool isLoading() const { return m_loading > 0; }

    // The stage's sounds over a range, for a ruler: the selected ones, all when none of them is.
    // What isn't read yet is missing, and changes later.
    std::vector<TimeRuler::Swing> waveform(const TimeRange& range, int columns);
    const StageRefPtr& stage() const { return m_stage; }

    // Listens from what `listener` gives, asked at each frame that plays and with listenerMoved().
    void setListener(Listener listener);
    void listenerMoved();

    // Plays the frame that `time` is in, by itself. Not while the transport plays.
    void playFrame(double time);

Q_SIGNALS:
    // stageHasSound(), the volume or the mute changed.
    void changed();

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
        std::string problem;  // why it failed, in words for the user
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
    // Whether the files are wanted, to hear or to see.
    bool wantsFiles() const { return wantsSound() || (m_seen && m_stage && showsWaveform()); }
    // The tracks whose files are read, for `only` or for all.
    std::vector<audio::Track> readyTracks(const std::set<PXR_NS::SdfPath>& only = {}, std::vector<PXR_NS::SdfPath>* prims = nullptr) const;
    // Whether a track has a file that can be played, as far as is known.
    bool hasSound() const;
    // Whether the frame after `shown` is one the simulation hasn't solved yet.
    bool waitsForSolver(double shown) const;
    // Names the stage's files that can't be played.
    void tellOfFailures();
    // Shows `message`, unless one about `file` was shown for this stage.
    void tellOnce(const std::string& file, const std::string& message);
    void readSelection();
    // After anything that says what is heard: while playing, it is heard at once.
    void update();

    // Logs why the output failed, unless that was the last thing it logged.
    void tellOfOutput();

    // What plays from the time code `startTime` on, in the run it is in.
    std::unique_ptr<audio::Playing> playingFrom(double startTime);
    // Where the prims of `m_placed` are heard from now, and putting what plays there.
    std::vector<audio::Place> placesNow() const;
    void place();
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

    std::map<long, std::set<std::string>> m_told;  // tellOnce()'s, by Stage::cacheId()

    bool m_seen = false;  // a ruler has asked for the waveform
    std::set<PXR_NS::SdfPath> m_selected;  // the sounds among the selected prims

    bool m_playing = false;       // the transport plays, in Real Time
    bool m_heard = false;         // and the device was given something to play
    double m_startTime = 0.0;     // the time code playing began at
    std::uint64_t m_run = 0;      // audio::Playing::run
    std::optional<Time> m_began;  // audio::Playing::began
    bool m_scrubbing = false;     // the device was last given a single frame
    Listener m_listener;
    std::shared_ptr<audio::Placement> m_places;  // of what the device was last given
    std::vector<PXR_NS::SdfPath> m_placed;       // the prim of each: none for one that has no place
    QTimer m_placeTimer;
    bool m_gaveUp = false;        // the output failed since playing began
    bool m_reported = false;      // the device has said where it is in this run
    Time m_waitsUntil;            // for the device, holding the first frame
    // The last seconds elapsed() gave, and when: the transport's timer goes on from there.
    double m_seconds = 0.0;
    Time m_secondsAt;
    std::string m_problem;  // the output's, as last logged

    usdcc::core::Signal<const StageChanges&>::Connection m_changedConnection;
    usdcc::core::Signal<>::Connection m_rangeConnection;
    usdcc::core::Signal<double>::Connection m_timeConnection;
    usdcc::core::Signal<>::Connection m_viewportConnection;
    usdcc::core::Signal<const std::string&>::Connection m_settingsConnection;
    usdcc::core::Signal<StageRefPtr, std::vector<PXR_NS::SdfPath>>::Connection m_selectionConnection;
};

}  // namespace usdcc::usd

#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <optional>

class QAction;
class QWidget;

namespace usdcc::usd {

class StageManager;

// What tells the transport the time in place of its own timer, while sound plays
// (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.3). Asked in Real Time only, on the UI thread.
class TransportClock {
public:
    virtual ~TransportClock() = default;
    // Playback runs from the time code `time`, and seconds count from this call: at play(), and
    // whenever the transport starts counting anew.
    virtual void started(double time) = 0;
    // Playback in Real Time is over.
    virtual void stopped() = 0;
    // Seconds since started(). 0 holds the first frame. Nothing: the transport's own timer
    // goes on from the time it was last told.
    virtual std::optional<double> elapsed() = 0;
};

// The app's one transport (docs/done/ANIMATION.md §4.2, §4.7): plays, stops and steps the
// time of the current stage, the stage of the view panel last focused. Each stage keeps
// its own time and range (Stage::time(), playbackRange()); this moves the current one's.
// Playing stops when the current stage changes.
//
// The clock is a timer on the UI thread: at the stage's frame rate in Every Frame, and set for
// each frame's edge in Real Time, where a TransportClock can tell the time instead. Whether
// playback loops and its mode are the user's, kept in usdcc.ini.
//
// With Simulate on (docs/done/PHYSICS.md §4.3), playing forward past the frames the stage's
// simulation has cached solves the next ones first, in order, never skipping one: in Real
// Time, playback waits for the solver. Inside the cache it is ordinary playback. Play with
// no simulation, or a stale one, solves anew from the playback range's first frame, and
// the timeline jumps there first. Simulate is app-wide and off at every start.
class USDCC_USD_UI_API PlaybackController : public QObject {
    Q_OBJECT

public:
    explicit PlaybackController(StageManager* stageManager, QObject* parent = nullptr);
    ~PlaybackController() override;

    // The stage it drives: StageManager's current one. Null with none open.
    StageRefPtr stage() const { return m_stage; }
    StageManager* stageManager() const { return m_stageManager; }

    bool isPlaying() const { return m_playing; }
    // From the time shown; from the first frame when that is the last one or outside the
    // range. Does nothing without a stage.
    void play();
    void stop();
    void togglePlaying();

    // Moves the current stage's time, as scrubbing does: stops playing first.
    void setTime(double time);
    // One frame on or back, to the first frame, to the last: these stop playing too.
    void stepForward();
    void stepBackward();
    void goToStart();
    void goToEnd();

    bool loops() const { return m_loops; }
    void setLoops(bool loops);
    PlaybackMode mode() const { return m_mode; }
    void setMode(PlaybackMode mode);

    bool simulates() const { return m_simulates; }
    void setSimulates(bool simulates);
    // Clears the current stage's simulation and goes to the range's first frame.
    void resetSimulation();

    // Advances playback as the timer does, as if `elapsedSeconds` had passed since
    // play(): for tests, which have no time to wait. Does nothing when stopped.
    void advance(double elapsedSeconds);

    // Takes Real Time's seconds from `clock`, which must outlive its use here: null goes back to
    // the timer. While playing, `clock` starts at the time shown.
    void setClock(TransportClock* clock);

    // Play/Stop, Next Frame and Previous Frame as actions on `window`, with keys from the
    // Shortcuts settings (Ctrl+Space, "." and ","), which this defines.
    void addActions(QWidget* window);

Q_SIGNALS:
    // The current stage changed; `stage()` is the new one.
    void stageChanged();
    void playingChanged(bool playing);
    // setTime() or a step went to another frame, which `time` is in. Not for playback, nor for
    // a time that is set on the stage itself.
    void scrubbed(double time);
    // loops(), mode() or simulates() changed.
    void optionsChanged();

private:
    void onCurrentStageChanged(const StageRefPtr& stage);
    void tick();
    // Counts the seconds from now, at the time code `time`.
    void restartClock(double time);
    // Seconds since restartClock(), from the TransportClock or else the timer's.
    double clockSeconds();
    // Sets the timer for the next tick.
    void scheduleTick();
    // Before playing: a simulation from the range's first frame, unless one is going.
    void startSimulation();

    StageManager* m_stageManager;
    StageRefPtr m_stage;
    usdcc::core::Signal<StageRefPtr>::Connection m_currentStageConnection;
    QTimer m_timer;
    TransportClock* m_transportClock = nullptr;
    QElapsedTimer m_clock;       // since `m_clockStart`, for Real Time
    double m_clockStart = 0.0;   // seconds played when `m_clock` started
    double m_shownSeconds = 0.0; // the last tick's, which none goes back behind
    double m_startTime = 0.0;    // the time code at restartClock()
    bool m_playing = false;
    bool m_loops = true;
    PlaybackMode m_mode = PlaybackMode::EveryFrame;
    bool m_simulates = false;
};

}  // namespace usdcc::usd

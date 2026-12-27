#include "usdcc/usd/playback_controller.h"

#include "usdcc/core/settings.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/physics_session.h"
#include "usdcc/usd/stage_manager.h"

#include <QAction>
#include <QSettings>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace usdcc::usd {

namespace {
constexpr auto kLoopKey = "Timeline/loop";
constexpr auto kEveryFrameKey = "Timeline/everyFrame";
constexpr auto kPlayShortcutKey = "Shortcuts/timeline.play";
constexpr auto kNextFrameShortcutKey = "Shortcuts/timeline.nextFrame";
constexpr auto kPreviousFrameShortcutKey = "Shortcuts/timeline.previousFrame";
constexpr auto kSubstepsKey = "Physics/substeps";

void defineSimulationSettings() {
    static const bool defined = [] {
        usdcc::core::Settings::instance().define({
            .key = kSubstepsKey,
            .category = "Physics",
            .group = "Simulation",
            .label = "Substeps per frame",
            .description = "How many steps the solver takes for each frame: more is steadier and slower.",
            .type = usdcc::core::SettingType::Int,
            .defaultValue = 4,
            .minimum = 1,
            .maximum = 64,
        });
        return true;
    }();
    (void)defined;
}
}  // namespace

PlaybackController::PlaybackController(StageManager* stageManager, QObject* parent)
    : QObject(parent), m_stageManager(stageManager), m_stage(stageManager->currentStage()) {
    {
        QSettings settings = usdcc::ui::appSettings();
        m_loops = settings.value(kLoopKey, true).toBool();
        m_mode = settings.value(kEveryFrameKey, true).toBool() ? PlaybackMode::EveryFrame : PlaybackMode::RealTime;
    }
    defineSimulationSettings();
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &PlaybackController::tick);
    m_currentStageConnection =
        stageManager->currentStageChanged.connect([this](const StageRefPtr& stage) { onCurrentStageChanged(stage); });
}

PlaybackController::~PlaybackController() = default;

void PlaybackController::onCurrentStageChanged(const StageRefPtr& stage) {
    if (stage == m_stage) return;
    stop();  // on the stage it was playing
    m_stage = stage;
    Q_EMIT stageChanged();
}

void PlaybackController::play() {
    if (m_playing || !m_stage) return;
    const TimeRange frames = playbackFrames(m_stage->playbackRange());
    // On the last frame, or anywhere outside the range: from the top.
    if (m_stage->time() >= frames.end || m_stage->time() < frames.start) m_stage->setTime(frames.start);
    if (m_simulates) startSimulation();
    m_playing = true;
    restartClock(m_stage->time());
    scheduleTick();
    Q_EMIT playingChanged(true);
}

void PlaybackController::stop() {
    if (!m_playing) return;
    m_playing = false;
    m_timer.stop();
    if (m_transportClock && m_mode == PlaybackMode::RealTime) m_transportClock->stopped();
    Q_EMIT playingChanged(false);
}

void PlaybackController::togglePlaying() {
    if (m_playing) {
        stop();
    } else {
        play();
    }
}

void PlaybackController::tick() {
    if (m_mode == PlaybackMode::EveryFrame) {
        advance(0.0);
        return;
    }
    // A clock that is behind the other one holds the frame until it has caught up.
    m_shownSeconds = std::max(m_shownSeconds, clockSeconds());
    advance(m_shownSeconds);
    if (m_playing && m_mode == PlaybackMode::RealTime) scheduleTick();
}

void PlaybackController::restartClock(double time) {
    m_startTime = time;
    m_shownSeconds = 0.0;
    m_clockStart = 0.0;
    m_clock.start();
    if (m_transportClock && m_mode == PlaybackMode::RealTime) m_transportClock->started(time);
}

double PlaybackController::clockSeconds() {
    if (m_transportClock) {
        if (const std::optional<double> seconds = m_transportClock->elapsed()) {
            m_clockStart = std::max(m_shownSeconds, *seconds);
            m_clock.start();
            return *seconds;
        }
    }
    return m_clockStart + static_cast<double>(m_clock.nsecsElapsed()) / 1e9;
}

void PlaybackController::scheduleTick() {
    const double rate = timeCodesPerSecond(m_stage->usdStage());
    m_timer.setSingleShot(m_mode == PlaybackMode::RealTime);
    if (m_mode == PlaybackMode::EveryFrame) {
        m_timer.start(std::max(1, static_cast<int>(std::lround(1000.0 / rate))));
        return;
    }
    // Counted from the frame shown, so that a tick that took longer than a frame is followed by
    // the next one at once. At most a frame: a clock from outside can be behind, or jump.
    const double due = m_shownSeconds + secondsToNextFrame(m_shownSeconds, rate);
    const double wait = std::clamp(due - clockSeconds(), 0.0, 1.0 / rate);
    m_timer.start(std::max(1, static_cast<int>(std::ceil(wait * 1000.0))));
}

void PlaybackController::setClock(TransportClock* clock) {
    if (clock == m_transportClock) return;
    const bool running = m_playing && m_mode == PlaybackMode::RealTime;
    if (running && m_transportClock) m_transportClock->stopped();
    m_transportClock = clock;
    if (!running || !clock) return;
    restartClock(m_stage->time());
    scheduleTick();
}

void PlaybackController::advance(double elapsedSeconds) {
    if (!m_playing || !m_stage) return;
    const TimeRange range = m_stage->playbackRange();
    PlaybackStep step =
        m_mode == PlaybackMode::EveryFrame
            ? nextFrame(m_stage->time(), range, m_loops)
            : frameAfter(m_startTime, elapsedSeconds, timeCodesPerSecond(m_stage->usdStage()), range, m_loops);
    if (m_simulates) {
        physics::PhysicsSession& session = m_stage->physics();
        const std::optional<TimeRange> cached = session.cachedRange();
        if (session.hasWorld() && cached && step.time > cached->end) {
            // Never past a frame the solver hasn't made: one more, and Real Time counts on
            // from there, as if it had waited.
            const double next = std::min(step.time, cached->end + 1.0);
            session.stepTo(next);
            if (next < step.time) {
                step = {next, false};
                restartClock(next);
            }
        }
    }
    m_stage->setTime(step.time);
    if (step.finished) stop();
}

void PlaybackController::startSimulation() {
    physics::PhysicsSession& session = m_stage->physics();
    if (session.hasWorld()) return;  // going on from where it is
    const double start = playbackFrames(m_stage->playbackRange()).start;
    m_stage->setTime(start);
    session.setSubsteps(usdcc::core::Settings::instance().get<int>(kSubstepsKey, 4));
    session.start(start);
}

void PlaybackController::setSimulates(bool simulates) {
    if (simulates == m_simulates) return;
    m_simulates = simulates;
    if (simulates && m_playing && m_stage) startSimulation();
    Q_EMIT optionsChanged();
}

void PlaybackController::resetSimulation() {
    if (!m_stage) return;
    stop();
    m_stage->physics().reset();
    m_stage->setTime(playbackFrames(m_stage->playbackRange()).start);
}

void PlaybackController::setTime(double time) {
    stop();
    if (!m_stage) return;
    const double before = m_stage->time();
    m_stage->setTime(time);
    if (std::floor(time) != std::floor(before)) Q_EMIT scrubbed(time);
}

void PlaybackController::stepForward() {
    if (m_stage) setTime(steppedFrame(m_stage->time(), 1, m_stage->playbackRange()));
}

void PlaybackController::stepBackward() {
    if (m_stage) setTime(steppedFrame(m_stage->time(), -1, m_stage->playbackRange()));
}

void PlaybackController::goToStart() {
    if (m_stage) setTime(playbackFrames(m_stage->playbackRange()).start);
}

void PlaybackController::goToEnd() {
    if (m_stage) setTime(playbackFrames(m_stage->playbackRange()).end);
}

void PlaybackController::setLoops(bool loops) {
    if (loops == m_loops) return;
    m_loops = loops;
    usdcc::ui::appSettings().setValue(kLoopKey, loops);
    Q_EMIT optionsChanged();
}

void PlaybackController::setMode(PlaybackMode mode) {
    if (mode == m_mode) return;
    m_mode = mode;
    usdcc::ui::appSettings().setValue(kEveryFrameKey, mode == PlaybackMode::EveryFrame);
    if (m_playing && m_stage) {
        if (m_transportClock && mode == PlaybackMode::EveryFrame) m_transportClock->stopped();
        // Real Time counts from where it is now, not from where Every Frame began.
        restartClock(m_stage->time());
        scheduleTick();
    }
    Q_EMIT optionsChanged();
}

void PlaybackController::addActions(QWidget* window) {
    struct Entry {
        const char* key;
        const char* label;
        const char* description;
        const char* defaultKey;
        const char* objectName;
        QString text;
        void (PlaybackController::*run)();
    };
    const Entry entries[] = {
        {kPlayShortcutKey, "Play or stop", "Start playing the current stage's animation, or stop it.", "Ctrl+Space",
         "timelinePlayAction", tr("Play / Stop"), &PlaybackController::togglePlaying},
        {kNextFrameShortcutKey, "Next frame", "Move the current stage one frame on.", ".", "timelineNextFrameAction",
         tr("Next Frame"), &PlaybackController::stepForward},
        {kPreviousFrameShortcutKey, "Previous frame", "Move the current stage one frame back.", ",",
         "timelinePreviousFrameAction", tr("Previous Frame"), &PlaybackController::stepBackward},
    };
    for (const Entry& entry : entries) {
        usdcc::core::Settings::instance().define({
            .key = entry.key,
            .category = "Shortcuts",
            .group = "Timeline",
            .label = entry.label,
            .description = entry.description,
            .type = usdcc::core::SettingType::Shortcut,
            .defaultValue = std::string(entry.defaultKey),
        });
        auto* action = new QAction(entry.text, window);
        action->setObjectName(QLatin1String(entry.objectName));
        // Application-wide, as the tool keys are: a floating viewport has them too, and a
        // text field still gets the character typed.
        action->setShortcutContext(Qt::ApplicationShortcut);
        usdcc::ui::bindShortcut(action, entry.key);
        window->addAction(action);
        connect(action, &QAction::triggered, this, entry.run);
    }
}

}  // namespace usdcc::usd

#include "usdcc/usd/audio_playback.h"

#include "sound_file.h"

#include "usdcc/assets/no_wait.h"
#include "usdcc/audio/device.h"
#include "usdcc/audio/peaks.h"
#include "usdcc/audio/sound.h"
#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/physics_session.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_sound.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xformCache.h>

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace usdcc::usd {

using PXR_NS::SdfPath;
using std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {
constexpr auto kCategory = "usdcc.audio";
constexpr auto kVolumeKey = "Audio/volume";
constexpr auto kMutedKey = "Audio/muted";
constexpr auto kWaveformKey = "Audio/waveform";
constexpr auto kScrubKey = "Audio/scrub";
constexpr auto kSpaceKey = "Audio/space";
constexpr auto kOutputKey = "Audio/output";
constexpr auto kDelayKey = "Audio/delay";

constexpr auto kSystemOutput = "System default";
constexpr int kMostDelay = 500;  // milliseconds

// How long playing waits for the output to begin (docs/in-progress/AUDIO_IMPLEMENTATION.md §2.2),
// and how long an output that asks for nothing is still taken for running.
constexpr auto kPatience = 300ms;
// How long the output stays open after the last sound: the next Play begins sooner.
constexpr auto kKeepsOpen = 5s;
constexpr auto kAfterEdits = 100ms;
// The shortest sound of a frame that is scrubbed to, in seconds: less is a click.
constexpr double kShortestScrub = 0.05;
// Files read at the same time: each takes a thread, and a long one some 100 MB.
constexpr int kReadsAtOnce = 4;

double secondsBetween(steady_clock::time_point from, steady_clock::time_point to) {
    return std::chrono::duration<double>(to - from).count();
}

void defineOutput(usdcc::core::Settings& settings, const std::vector<std::string>& names) {
    usdcc::core::SettingDefinition definition{
        .key = kOutputKey,
        .category = "Audio",
        .group = "Output",
        .label = "Output device",
        .description = "Where a stage's sounds play. While the chosen one isn't connected, they play on the system's.",
        .type = usdcc::core::SettingType::String,
        .defaultValue = std::string(kSystemOutput),
    };
    // A choice keeps no value but one of its own, so the stored one is read as a text first.
    if (!settings.contains(kOutputKey)) settings.define(definition);
    definition.type = usdcc::core::SettingType::Choice;
    definition.choices = {kSystemOutput};
    const auto add = [&](const std::string& name) {
        std::vector<std::string>& choices = definition.choices;
        if (!name.empty() && std::find(choices.begin(), choices.end(), name) == choices.end()) choices.push_back(name);
    };
    for (const std::string& name : names) add(name);
    add(settings.get<std::string>(kOutputKey));
    // Defining it again builds an open Settings dialog anew.
    const usdcc::core::SettingDefinition* offered = settings.definition(kOutputKey);
    if (offered->type != definition.type || offered->choices != definition.choices) settings.define(std::move(definition));
}

// The settings, with those of Settings > Audio defined.
usdcc::core::Settings& audioSettings() {
    static const bool defined = [] {
        auto& settings = usdcc::core::Settings::instance();
        settings.define({
            .key = kVolumeKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Volume",
            .description = "How loud a stage's sounds are when the timeline plays, in percent.",
            .type = usdcc::core::SettingType::Int,
            .defaultValue = kFullAudioVolume,
            .minimum = 0,
            .maximum = kFullAudioVolume,
        });
        settings.define({
            .key = kMutedKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Mute",
            .description = "Play without a stage's sounds. The audio output is left alone then.",
            .type = usdcc::core::SettingType::Bool,
            .defaultValue = false,
        });
        settings.define({
            .key = kWaveformKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Show Waveform",
            .description = "Draw a stage's sounds in the rulers of the timeline, the Dope Sheet and the Curve Editor.",
            .type = usdcc::core::SettingType::Bool,
            .defaultValue = true,
        });
        settings.define({
            .key = kScrubKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Sound While Scrubbing",
            .description = "Play the sound of each frame that is scrubbed or stepped to in the timeline.",
            .type = usdcc::core::SettingType::Bool,
            .defaultValue = true,
        });
        settings.define({
            .key = kSpaceKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Sound in Space",
            .description = "Hear a sound from its place in the scene, by the viewport's camera, unless it says it has none (auralMode nonSpatial). "
                           "Off, every sound is as loud as in its file.",
            .type = usdcc::core::SettingType::Bool,
            .defaultValue = true,
        });
        defineOutput(settings, {});
        settings.define({
            .key = kDelayKey,
            .category = "Audio",
            .group = "Output",
            .label = "Delay",
            .description = "How much later the sound is heard than the output says, in milliseconds. Raise it when the sound comes after the "
                           "picture, as with Bluetooth headphones, and lower it when it comes before.",
            .type = usdcc::core::SettingType::Int,
            .defaultValue = 0,
            .minimum = -kMostDelay,
            .maximum = kMostDelay,
        });
        return true;
    }();
    (void)defined;
    return usdcc::core::Settings::instance();
}
}  // namespace

int audioVolume() { return audioSettings().get<int>(kVolumeKey, kFullAudioVolume); }
bool setAudioVolume(int percent) { return audioSettings().setValue(kVolumeKey, percent); }
bool isAudioMuted() { return audioSettings().get<bool>(kMutedKey); }
bool setAudioMuted(bool muted) { return audioSettings().setValue(kMutedKey, muted); }

bool showsWaveform() { return audioSettings().get<bool>(kWaveformKey, true); }
bool setShowsWaveform(bool shows) { return audioSettings().setValue(kWaveformKey, shows); }
bool soundsWhileScrubbing() { return audioSettings().get<bool>(kScrubKey, true); }
bool setSoundsWhileScrubbing(bool sounds) { return audioSettings().setValue(kScrubKey, sounds); }
bool soundsInSpace() { return audioSettings().get<bool>(kSpaceKey, true); }
bool setSoundsInSpace(bool inSpace) { return audioSettings().setValue(kSpaceKey, inSpace); }

void offerAudioOutputs(const std::vector<std::string>& names) { defineOutput(audioSettings(), names); }

void findAudioOutputs() {
    usdcc::core::runOnWorker(
        QCoreApplication::instance(), {.category = kCategory, .what = "Looking for audio outputs", .ownThread = true}, [] { return audio::outputNames(); },
        [](std::optional<std::vector<std::string>> names) {
            if (names) offerAudioOutputs(*names);
        });
}

std::string audioOutput() {
    const std::string name = audioSettings().get<std::string>(kOutputKey);
    return name == kSystemOutput ? std::string() : name;
}

int audioDelay() { return audioSettings().get<int>(kDelayKey, 0); }

namespace {
// The app's one, which the panels' rulers ask. They can be made before it.
QPointer<AudioPlayback>& shownPlayback() {
    static QPointer<AudioPlayback> playback;
    return playback;
}
usdcc::core::Signal<>& waveformChanged() {
    static usdcc::core::Signal<> changed;
    return changed;
}
}  // namespace

usdcc::core::Signal<>::Connection showWaveformOn(TimeRuler* ruler, std::function<StageRefPtr()> stage) {
    ruler->setWaveform([shown = std::move(stage)](const TimeRange& range, int columns) {
        AudioPlayback* playback = shownPlayback();
        const bool has = playback && playback->stage() && playback->stage() == shown();
        return has ? playback->waveform(range, columns) : std::vector<TimeRuler::Swing>();
    });
    return waveformChanged().connect([ruler]() { ruler->refreshWaveform(); });
}

void scrubTo(const StageRefPtr& stage, double time) {
    if (!stage) return;
    const double before = stage->time();
    stage->setTime(time);
    AudioPlayback* playback = shownPlayback();
    if (playback && playback->stage() == stage && std::floor(time) != std::floor(before)) playback->playFrame(time);
}

AudioPlayback::AudioPlayback(PlaybackController* playback, QObject* parent)
    : AudioPlayback(playback, [] { return audio::makeDevice(); }, parent) {
    setListener([](const StageRefPtr& stage) -> std::optional<PXR_NS::GfMatrix4d> {
        const ViewportViewPanel* viewport = ViewportViewPanel::viewportFor(stage);
        if (!viewport || !viewport->hydraWindow()) return std::nullopt;
        return listenerIn(*viewport->hydraWindow());
    });
    m_viewportConnection = ViewportViewPanel::activeViewportChanged().connect([this]() { listenerMoved(); });
}

AudioPlayback::AudioPlayback(PlaybackController* playback, MakeDevice makeDevice, QObject* parent)
    : QObject(parent), m_playback(playback), m_makeDevice(std::move(makeDevice)) {
    m_changesTimer.setSingleShot(true);
    m_changesTimer.setInterval(kAfterEdits);
    connect(&m_changesTimer, &QTimer::timeout, this, [this]() {
        readChanges();
        update();
    });
    m_closeTimer.setSingleShot(true);
    m_closeTimer.setInterval(kKeepsOpen);
    connect(&m_closeTimer, &QTimer::timeout, this, [this]() {
        if (m_device && !m_heard) m_device->close();
    });
    // Once the viewports have the new time too, and once for several changes.
    m_placeTimer.setSingleShot(true);
    m_placeTimer.setInterval(0);
    connect(&m_placeTimer, &QTimer::timeout, this, &AudioPlayback::place);
    connect(playback, &PlaybackController::stageChanged, this, [this]() { setStage(m_playback->stage()); });
    connect(playback, &PlaybackController::optionsChanged, this, &AudioPlayback::update);
    connect(playback, &PlaybackController::scrubbed, this, &AudioPlayback::playFrame);
    connect(&AssetAnswers::instance(), &AssetAnswers::changed, this, [this]() {
        if (m_sources.empty()) return;
        m_tracksStale = true;
        m_changesTimer.start();
    });
    m_settingsConnection = audioSettings().changed.connect([this](const std::string& key) {
        if (key == kWaveformKey) waveformChanged()();
        if (key == kOutputKey && m_device) {
            m_device->setOutput(audioOutput());
            if (m_heard) joinIn();
        }
        if (key == kSpaceKey && m_heard) hand();
        if (key != kVolumeKey && key != kMutedKey) return;
        update();
        Q_EMIT changed();
    });
    if (StageManager* stages = playback->stageManager()) {
        m_selectionConnection = stages->selectionChanged.connect([this](const StageRefPtr& stage, const std::vector<SdfPath>&) {
            if (stage == m_stage && !m_sources.empty()) readSelection();
        });
    }
    shownPlayback() = this;
    setStage(playback->stage());
    playback->setClock(this);
}

AudioPlayback::~AudioPlayback() {
    if (m_playback) m_playback->setClock(nullptr);
}

// --- What the stage has ---------------------------------------------------------------

void AudioPlayback::setStage(const StageRefPtr& stage) {
    m_changedConnection = {};
    m_rangeConnection = {};
    m_timeConnection = {};
    m_changesTimer.stop();
    m_changed.clear();
    m_sources.clear();
    m_files.clear();
    m_tracksStale = true;
    m_stage = stage;
    if (m_scrubbing) silence();
    if (!stage) {
        waveformChanged()();
        Q_EMIT changed();
        return;
    }
    m_changedConnection = stage->changed.connect([this](const StageChanges& changes) { onStageChanged(changes); });
    m_rangeConnection = stage->playbackRangeChanged.connect([this]() {
        if (m_sources.empty()) return;
        // The gains are read over the range: a moment later, as it may be dragged.
        m_tracksStale = true;
        m_changesTimer.start();
        if (m_heard) hand();
    });
    m_timeConnection = stage->timeChanged.connect([this](double) { listenerMoved(); });
    for (const SdfPath& path : audioPrims(stage->usdStage())) m_sources.try_emplace(path);
    readSelection();
    update();
    waveformChanged()();
    Q_EMIT changed();
}

void AudioPlayback::onStageChanged(const StageChanges& changes) {
    bool looks = false;
    // A sound inside an instance is known by its path there, an edit may name the prototype's.
    const auto isKnown = [this](const SdfPath& path) {
        return m_sources.contains(path.GetPrimPath()) || PXR_NS::UsdPrim::IsPathInPrototype(path);
    };
    for (const SdfPath& path : changes.resyncedPaths) {
        if (path.IsPropertyPath()) {
            if (!m_sources.empty() && isKnown(path)) m_tracksStale = looks = true;
        } else {
            m_changed.insert(PXR_NS::UsdPrim::IsPathInPrototype(path) ? SdfPath::AbsoluteRootPath() : path);
            looks = true;
        }
    }
    if (!m_sources.empty()) {
        for (const SdfPath& path : changes.changedInfoOnlyPaths) {
            // The stage's own frame rate and range are in every track.
            if (path.IsAbsoluteRootPath() || isKnown(path)) m_tracksStale = looks = true;
        }
    }
    if (looks) m_changesTimer.start();
}

void AudioPlayback::readChanges() {
    m_changesTimer.stop();
    const std::set<SdfPath> edited = std::exchange(m_changed, {});
    const bool hadSound = stageHasSound();
    SdfPath done;
    for (const SdfPath& path : edited) {
        // In order, a prim comes before what is below it.
        if (!done.IsEmpty() && path.HasPrefix(done)) continue;
        done = path;
        std::erase_if(m_sources, [&](const auto& source) { return source.first.HasPrefix(path); });
        for (const SdfPath& found : audioPrims(m_stage->usdStage(), path)) {
            m_sources.try_emplace(found);
        }
        m_tracksStale = true;
    }
    if (!edited.empty()) readSelection();
    if (stageHasSound() != hadSound) Q_EMIT changed();
}

void AudioPlayback::readSelection() {
    std::set<SdfPath> selected;
    if (StageManager* stages = m_playback ? m_playback->stageManager() : nullptr) {
        for (const SdfPath& path : stages->selectedPaths(m_stage)) {
            if (m_sources.contains(path)) selected.insert(path);
        }
    }
    if (selected == m_selected) return;
    m_selected = std::move(selected);
    waveformChanged()();
}

void AudioPlayback::readTracks() {
    m_tracksStale = false;
    // A server is asked meanwhile, and AssetAnswers says when it has answered.
    const usdcc::assets::NoWait noWait;
    const TimeRange range = m_stage->playbackRange();
    for (auto& [path, source] : m_sources) {
        const std::size_t unanswered = usdcc::assets::NoWait::unanswered();
        source.track = audioTrack(m_stage->usdStage()->GetPrimAtPath(path), range);
        source.gainStart = playbackFrames(range).start;
        const bool missing = source.track && source.track->file.empty();
        if (missing && usdcc::assets::NoWait::unanswered() == unanswered) {
            tellOnce(source.track->authoredPath, path.GetString() + ": " + source.track->authoredPath + " can't be found, so it isn't heard.");
        }
    }
    std::set<std::string> named;
    for (const auto& [path, source] : m_sources) {
        if (source.track && !source.track->file.empty()) named.insert(source.track->file);
    }
    std::erase_if(m_files, [&](const auto& file) { return !named.contains(file.first); });
    for (const std::string& file : named) m_files.try_emplace(file);
    tellOfFailures();
    readFiles();
    waveformChanged()();
}

void AudioPlayback::readFiles() {
    if (!m_stage) return;
    for (auto& [name, file] : m_files) {
        if (m_loading >= kReadsAtOnce) return;
        if (file.asked) continue;
        file.asked = true;
        ++m_loading;
        usdcc::core::runOnWorker(
            this, {.category = kCategory, .what = "Reading a sound", .ownThread = true},
            [path = name, context = m_stage->usdStage()->GetPathResolverContext()] { return readSound(path, context); },
            [this, path = name](std::optional<ReadSound> read) {
                --m_loading;
                const auto found = m_files.find(path);
                if (found != m_files.end() && !found->second.sound) {
                    File& done = found->second;
                    done.asked = true;
                    done.sound = read ? read->sound : nullptr;
                    done.failed = !done.sound;
                    if (read && done.failed) done.problem = read->problem;
                    tellOfFailures();
                    waveformChanged()();
                }
                readFiles();
                update();
            });
    }
}

void AudioPlayback::tellOfFailures() {
    for (const auto& [path, source] : m_sources) {
        if (!source.track) continue;
        const auto file = m_files.find(source.track->file);
        if (file == m_files.end() || file->second.problem.empty()) continue;
        tellOnce(file->first, path.GetString() + ": " + source.track->authoredPath + " can't be played. " + file->second.problem);
    }
}

void AudioPlayback::tellOnce(const std::string& file, const std::string& message) {
    if (!m_told[m_stage->cacheId()].insert(file).second) return;
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, kCategory, (usdcc::core::ToastRequest{.title = "Sound"}), "{}", message);
}

// --- Whether it is heard --------------------------------------------------------------

bool AudioPlayback::wantsSound() const {
    return m_playback && m_stage && m_playback->mode() == PlaybackMode::RealTime && !isAudioMuted();
}

bool AudioPlayback::hasSound() const {
    return std::any_of(m_sources.begin(), m_sources.end(), [this](const auto& source) {
        if (!source.second.track) return false;
        const auto file = m_files.find(source.second.track->file);
        return file != m_files.end() && !file->second.failed;
    });
}

bool AudioPlayback::waitsForSolver(double shown) const {
    if (!m_playback->simulates()) return false;
    const physics::PhysicsSession* session = m_stage->physicsIfStarted();
    if (!session || !session->hasWorld()) return false;
    const std::optional<TimeRange> cached = session->cachedRange();
    return cached && nextFrame(shown, m_stage->playbackRange(), m_playback->loops()).time > cached->end;
}

bool AudioPlayback::canBeHeard() const { return wantsSound() && (m_tracksStale ? !m_sources.empty() : hasSound()); }

void AudioPlayback::update() {
    const bool wanted = wantsSound();
    if (wantsFiles() && m_tracksStale) readTracks();
    if (m_scrubbing && isAudioMuted()) silence();
    if (!m_playing) return;
    if (!wanted || !hasSound() || waitsForSolver(m_stage->time())) {
        if (m_heard) silence();
    } else if (m_heard) {
        hand();
    } else {
        joinIn();
    }
}

// --- The transport's clock ------------------------------------------------------------

void AudioPlayback::started(double time) {
    m_playing = true;
    m_scrubbing = false;
    m_startTime = time;
    m_seconds = 0.0;
    m_secondsAt = steady_clock::now();
    m_gaveUp = false;
    if (m_changesTimer.isActive()) readChanges();
    if (wantsSound() && m_tracksStale) readTracks();
    if (!wantsSound() || !hasSound() || waitsForSolver(time)) {
        if (m_heard) silence();
        return;
    }
    openDevice();
    ++m_run;
    m_began.reset();
    m_reported = false;
    m_waitsUntil = steady_clock::now() + kPatience;
    m_heard = true;
    hand();
}

void AudioPlayback::stopped() {
    m_playing = false;
    if (m_heard) silence();
}

std::optional<double> AudioPlayback::elapsed() {
    if (m_playback->simulates()) {
        // The transport says nothing when it comes to the end of the cached frames, or, looping,
        // back to them.
        const bool waits = waitsForSolver(m_stage->time());
        if (waits && m_heard) silence();
        if (!waits && !m_heard && !m_gaveUp && wantsSound() && hasSound()) joinIn();
    }
    if (!m_heard) return std::nullopt;
    const Time now = steady_clock::now();
    if (m_device->state() == audio::Device::State::Failed) {
        tellOfOutput();
        m_gaveUp = true;
        m_heard = false;
        m_device->close();
        return std::nullopt;
    }
    const std::optional<audio::Position> at = m_device->position();
    if (at && at->run == m_run && now - at->asked < kPatience) {
        m_reported = true;
        m_problem.clear();
        const double heard = static_cast<double>(at->sample) / audio::kSampleRate + secondsBetween(at->asked, now) - at->delay - audioDelay() / 1000.0;
        // The transport doesn't go back, so its timer doesn't either.
        m_seconds = std::max(m_seconds, heard);
        m_secondsAt = now;
        return std::max(0.0, heard);
    }
    if (!m_reported && !m_began && now < m_waitsUntil) {
        m_secondsAt = now;
        return 0.0;
    }
    // Late, or it asks for nothing any more: the timer goes on, and it comes in when it can.
    if (m_reported || !m_began) joinIn();
    return std::nullopt;
}

// --- Scrubbing ------------------------------------------------------------------------

void AudioPlayback::playFrame(double time) {
    if (!m_stage || !m_playback || m_playback->isPlaying() || isAudioMuted() || !soundsWhileScrubbing()) return;
    if (m_changesTimer.isActive()) readChanges();
    // A file that isn't read yet is heard from a later frame on.
    if (m_tracksStale) readTracks();
    if (!hasSound()) return;
    if (m_device && m_device->state() == audio::Device::State::Failed) {
        tellOfOutput();
        // Closed by the timer, and tried again after that: not for every frame of a drag.
        if (m_closeTimer.isActive()) return;
    }
    openDevice();
    ++m_run;
    m_began.reset();
    m_scrubbing = true;
    std::unique_ptr<audio::Playing> playing = playingFrom(time);
    audio::Timeline& line = playing->timeline;
    const double seconds = std::max(kShortestScrub, 1.0 / line.timeCodesPerSecond);
    // Past the playback range as well: the sound is there, and the last frame isn't cut short.
    line.firstFrame = std::floor(time);
    line.lastFrame = line.firstFrame + std::ceil(seconds * line.timeCodesPerSecond);
    line.loops = false;
    playing->length = std::llround(seconds * audio::kSampleRate);
    m_device->play(std::move(playing));
    m_closeTimer.start();
}

// --- In space -------------------------------------------------------------------------

void AudioPlayback::setListener(Listener listener) {
    m_listener = std::move(listener);
    listenerMoved();
}

void AudioPlayback::listenerMoved() {
    if ((m_heard || m_scrubbing) && m_places) m_placeTimer.start();
}

std::vector<audio::Place> AudioPlayback::placesNow() const {
    std::vector<audio::Place> places(m_placed.size());
    const std::optional<PXR_NS::GfMatrix4d> listener = m_listener ? m_listener(m_stage) : std::nullopt;
    if (!listener) return places;
    PXR_NS::UsdGeomXformCache transforms(m_stage->time());
    for (std::size_t i = 0; i < places.size(); ++i) {
        if (!m_placed[i].IsEmpty()) places[i] = placeOf(m_stage->usdStage()->GetPrimAtPath(m_placed[i]), transforms, *listener);
    }
    return places;
}

void AudioPlayback::place() {
    if (!m_places || !m_stage) return;
    const std::vector<audio::Place> places = placesNow();
    for (std::size_t i = 0; i < places.size(); ++i) m_places->set(i, places[i]);
}

// --- The device -----------------------------------------------------------------------

void AudioPlayback::openDevice() {
    if (!m_device) {
        m_device = m_makeDevice();
        m_device->setOutput(audioOutput());
    }
    m_closeTimer.stop();
    m_device->open();
}

std::vector<audio::Track> AudioPlayback::readyTracks(const std::set<SdfPath>& only, std::vector<SdfPath>* prims) const {
    std::vector<audio::Track> tracks;
    for (const auto& [path, source] : m_sources) {
        if (!source.track || (!only.empty() && !only.contains(path))) continue;
        const auto file = m_files.find(source.track->file);
        if (file == m_files.end() || !file->second.sound) continue;
        tracks.push_back(trackToMix(*source.track, source.gainStart, file->second.sound));
        if (prims) prims->push_back(source.track->spatial ? path : SdfPath());
    }
    return tracks;
}

std::vector<TimeRuler::Swing> AudioPlayback::waveform(const TimeRange& range, int columns) {
    if (!showsWaveform() || m_sources.empty()) return {};
    m_seen = true;
    // Not from inside a ruler's painting.
    if (m_tracksStale && !m_changesTimer.isActive()) m_changesTimer.start();
    std::vector<TimeRuler::Swing> swings;
    for (const audio::Swing& swing :
         audio::outline(readyTracks(m_selected), timeCodesPerSecond(m_stage->usdStage()), range.start, range.end, columns)) {
        swings.push_back({swing.low, swing.high});
    }
    return swings;
}

void AudioPlayback::tellOfOutput() {
    const std::string problem = m_device->problem();
    if (problem != m_problem) USDCC_LOG_WARNING(kCategory, "The timeline plays without sound. {}", problem);
    m_problem = problem;
}

std::unique_ptr<audio::Playing> AudioPlayback::playingFrom(double startTime) {
    auto playing = std::make_unique<audio::Playing>();
    m_placed.clear();
    playing->tracks = readyTracks({}, &m_placed);
    // They begin where they are, rather than on their way there.
    m_places = soundsInSpace() ? std::make_shared<audio::Placement>(placesNow()) : nullptr;
    playing->places = m_places;
    const TimeRange frames = playbackFrames(m_stage->playbackRange());
    playing->timeline = {.startTime = startTime,
                         .timeCodesPerSecond = timeCodesPerSecond(m_stage->usdStage()),
                         .firstFrame = frames.start,
                         .lastFrame = frames.end,
                         .loops = m_playback->loops()};
    playing->volume = static_cast<float>(audioVolume()) / static_cast<float>(kFullAudioVolume);
    playing->run = m_run;
    playing->began = m_began;
    return playing;
}

void AudioPlayback::hand() { m_device->play(playingFrom(m_startTime)); }

void AudioPlayback::joinIn() {
    openDevice();
    ++m_run;
    // Ahead by the delay that the device doesn't know of.
    const double ahead = m_seconds + audioDelay() / 1000.0;
    m_began = m_secondsAt - std::chrono::duration_cast<Time::duration>(std::chrono::duration<double>(ahead));
    m_reported = false;
    m_heard = true;
    hand();
}

void AudioPlayback::silence() {
    m_heard = false;
    m_scrubbing = false;
    auto nothing = std::make_unique<audio::Playing>();
    nothing->run = ++m_run;
    m_device->play(std::move(nothing));
    m_closeTimer.start();
}

}  // namespace usdcc::usd

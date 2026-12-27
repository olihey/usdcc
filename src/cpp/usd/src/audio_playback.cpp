#include "usdcc/usd/audio_playback.h"

#include "usdcc/assets/no_wait.h"
#include "usdcc/audio/device.h"
#include "usdcc/audio/sound.h"
#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/playback.h"

#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <algorithm>
#include <cstddef>
#include <span>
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

// How long playing waits for the output to begin (docs/in-progress/AUDIO_IMPLEMENTATION.md §2.2),
// and how long an output that asks for nothing is still taken for running.
constexpr auto kPatience = 300ms;
// How long the output stays open after the last sound: the next Play begins sooner.
constexpr auto kKeepsOpen = 5s;
constexpr auto kAfterEdits = 100ms;
// Files read at the same time: each takes a thread, and a long one some 100 MB.
constexpr int kReadsAtOnce = 4;

double secondsBetween(steady_clock::time_point from, steady_clock::time_point to) {
    return std::chrono::duration<double>(to - from).count();
}

void defineAudioSettings() {
    static const bool defined = [] {
        auto& settings = usdcc::core::Settings::instance();
        settings.define({
            .key = kVolumeKey,
            .category = "Audio",
            .group = "Timeline",
            .label = "Volume",
            .description = "How loud a stage's sounds are when the timeline plays, in percent.",
            .type = usdcc::core::SettingType::Int,
            .defaultValue = 100,
            .minimum = 0,
            .maximum = 100,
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
        return true;
    }();
    (void)defined;
}

struct ReadSound {
    std::shared_ptr<const audio::Sound> sound;
    std::string problem;
};

// On a worker: a server can take its time.
ReadSound readSound(const std::string& file, const PXR_NS::ArResolverContext& context) {
    const PXR_NS::ArResolverContextBinder binder(context);
    PXR_NS::ArResolver& resolver = PXR_NS::ArGetResolver();
    ReadSound read;
    const std::shared_ptr<PXR_NS::ArAsset> asset = resolver.OpenAsset(PXR_NS::ArResolvedPath(file));
    const std::shared_ptr<const char> bytes = asset ? asset->GetBuffer() : nullptr;
    if (!bytes) {
        read.problem = "The file can't be read.";
        return read;
    }
    read.sound = audio::decode(std::as_bytes(std::span(bytes.get(), asset->GetSize())), resolver.GetExtension(file), read.problem);
    return read;
}
}  // namespace

AudioPlayback::AudioPlayback(PlaybackController* playback, QObject* parent)
    : AudioPlayback(playback, [] { return audio::makeDevice(); }, parent) {}

AudioPlayback::AudioPlayback(PlaybackController* playback, MakeDevice makeDevice, QObject* parent)
    : QObject(parent), m_playback(playback), m_makeDevice(std::move(makeDevice)) {
    defineAudioSettings();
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
    connect(playback, &PlaybackController::stageChanged, this, [this]() { setStage(m_playback->stage()); });
    connect(playback, &PlaybackController::optionsChanged, this, &AudioPlayback::update);
    connect(&AssetAnswers::instance(), &AssetAnswers::changed, this, [this]() {
        if (m_sources.empty()) return;
        m_tracksStale = true;
        m_changesTimer.start();
    });
    m_settingsConnection = usdcc::core::Settings::instance().changed.connect([this](const std::string& key) {
        if (key == kVolumeKey || key == kMutedKey) update();
    });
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
    m_changesTimer.stop();
    m_changed.clear();
    m_sources.clear();
    m_files.clear();
    m_tracksStale = true;
    m_stage = stage;
    if (!stage) return;
    m_changedConnection = stage->changed.connect([this](const StageChanges& changes) { onStageChanged(changes); });
    m_rangeConnection = stage->playbackRangeChanged.connect([this]() {
        if (m_sources.empty()) return;
        // The gains are read over the range: a moment later, as it may be dragged.
        m_tracksStale = true;
        m_changesTimer.start();
        if (m_heard) hand();
    });
    for (const SdfPath& path : audioPrims(stage->usdStage())) m_sources.try_emplace(path);
    update();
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
    const std::set<SdfPath> changed = std::exchange(m_changed, {});
    SdfPath done;
    for (const SdfPath& path : changed) {
        // In order, a prim comes before what is below it.
        if (!done.IsEmpty() && path.HasPrefix(done)) continue;
        done = path;
        std::erase_if(m_sources, [&](const auto& source) { return source.first.HasPrefix(path); });
        for (const SdfPath& found : audioPrims(m_stage->usdStage(), path)) {
            m_sources.try_emplace(found);
        }
        m_tracksStale = true;
    }
}

void AudioPlayback::readTracks() {
    m_tracksStale = false;
    // A server is asked meanwhile, and AssetAnswers says when it has answered.
    const usdcc::assets::NoWait noWait;
    const TimeRange range = m_stage->playbackRange();
    for (auto& [path, source] : m_sources) {
        source.track = audioTrack(m_stage->usdStage()->GetPrimAtPath(path), range);
        source.gainStart = playbackFrames(range).start;
    }
    std::set<std::string> named;
    for (const auto& [path, source] : m_sources) {
        if (source.track && !source.track->file.empty()) named.insert(source.track->file);
    }
    std::erase_if(m_files, [&](const auto& file) { return !named.contains(file.first); });
    for (const std::string& file : named) m_files.try_emplace(file);
    readFiles();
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
                    if (read && done.failed) USDCC_LOG_WARNING(kCategory, "{} can't be played. {}", path, read->problem);
                }
                readFiles();
                update();
            });
    }
}

// --- Whether it is heard --------------------------------------------------------------

bool AudioPlayback::wantsSound() const {
    return m_playback && m_stage && m_playback->mode() == PlaybackMode::RealTime && !m_playback->simulates() &&
           !usdcc::core::Settings::instance().get<bool>(kMutedKey);
}

bool AudioPlayback::hasSound() const {
    return std::any_of(m_sources.begin(), m_sources.end(), [this](const auto& source) {
        if (!source.second.track) return false;
        const auto file = m_files.find(source.second.track->file);
        return file != m_files.end() && !file->second.failed;
    });
}

bool AudioPlayback::canBeHeard() const { return wantsSound() && (m_tracksStale ? !m_sources.empty() : hasSound()); }

void AudioPlayback::update() {
    const bool wanted = wantsSound();
    if (wanted && m_tracksStale) readTracks();
    if (!m_playing) return;
    if (!wanted || !hasSound()) {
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
    m_startTime = time;
    m_seconds = 0.0;
    m_secondsAt = steady_clock::now();
    if (m_changesTimer.isActive()) readChanges();
    if (wantsSound() && m_tracksStale) readTracks();
    if (!wantsSound() || !hasSound()) {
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
    if (!m_heard) return std::nullopt;
    const Time now = steady_clock::now();
    if (m_device->state() == audio::Device::State::Failed) {
        const std::string problem = m_device->problem();
        if (problem != m_problem) USDCC_LOG_WARNING(kCategory, "The timeline plays without sound. {}", problem);
        m_problem = problem;
        m_heard = false;
        m_device->close();
        return std::nullopt;
    }
    const std::optional<audio::Position> at = m_device->position();
    if (at && at->run == m_run && now - at->asked < kPatience) {
        m_reported = true;
        m_problem.clear();
        const double heard = static_cast<double>(at->sample) / audio::kSampleRate + secondsBetween(at->asked, now) - at->delay;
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

// --- The device -----------------------------------------------------------------------

void AudioPlayback::openDevice() {
    if (!m_device) m_device = m_makeDevice();
    m_closeTimer.stop();
    m_device->open();
}

void AudioPlayback::hand() {
    auto playing = std::make_unique<audio::Playing>();
    for (const auto& [path, source] : m_sources) {
        if (!source.track) continue;
        const auto file = m_files.find(source.track->file);
        if (file == m_files.end() || !file->second.sound) continue;
        audio::Track track;
        track.sound = file->second.sound;
        track.start = source.track->start;
        track.end = source.track->end.value_or(audio::kNoEnd);
        track.loops = source.track->loops;
        track.mediaOffset = source.track->mediaOffset;
        track.mono = source.track->spatial;
        track.gain.assign(source.track->gain.begin(), source.track->gain.end());
        track.gainStart = source.gainStart;
        playing->tracks.push_back(std::move(track));
    }
    const TimeRange frames = playbackFrames(m_stage->playbackRange());
    playing->timeline = {.startTime = m_startTime,
                         .timeCodesPerSecond = timeCodesPerSecond(m_stage->usdStage()),
                         .firstFrame = frames.start,
                         .lastFrame = frames.end,
                         .loops = m_playback->loops()};
    playing->volume = static_cast<float>(usdcc::core::Settings::instance().get<int>(kVolumeKey, 100)) / 100.0f;
    playing->run = m_run;
    playing->began = m_began;
    m_device->play(std::move(playing));
}

void AudioPlayback::joinIn() {
    openDevice();
    ++m_run;
    m_began = m_secondsAt - std::chrono::duration_cast<Time::duration>(std::chrono::duration<double>(m_seconds));
    m_reported = false;
    m_heard = true;
    hand();
}

void AudioPlayback::silence() {
    m_heard = false;
    auto nothing = std::make_unique<audio::Playing>();
    nothing->run = ++m_run;
    m_device->play(std::move(nothing));
    m_closeTimer.start();
}

}  // namespace usdcc::usd

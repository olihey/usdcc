#include "usdcc/usd/stage_sound.h"

#include "sound_file.h"

#include "usdcc/assets/no_wait.h"
#include "usdcc/audio/mix.h"
#include "usdcc/audio/wav.h"
#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/audio_tracks.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xformCache.h>

#include <QDeadlineTimer>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

using namespace std::chrono_literals;

namespace {
constexpr auto kCategory = "usdcc.audio";
// For servers to say where the files are.
constexpr auto kPatience = 30s;

struct StageTracks {
    std::vector<AudioTrack> tracks;
    bool complete = true;  // false while a server hasn't answered yet
};

// What sounds as it does in the timeline, with the gains of `frames`, which can lie outside
// the playback range.
StageTracks tracksOver(const Stage& stage, const TimeRange& frames) {
    const usdcc::assets::NoWait noWait;
    const std::size_t unanswered = usdcc::assets::NoWait::unanswered();
    StageTracks found;
    for (const PXR_NS::SdfPath& path : audioPrims(stage.usdStage())) {
        const PXR_NS::UsdPrim prim = stage.usdStage()->GetPrimAtPath(path);
        std::optional<AudioTrack> track = audioTrack(prim, stage.playbackRange());
        const std::optional<AudioTrack> written = audioTrack(prim, frames);
        if (!track || !written) continue;
        track->gain = written->gain;
        found.tracks.push_back(std::move(*track));
    }
    found.complete = usdcc::assets::NoWait::unanswered() == unanswered;
    return found;
}

StageTracks waitForTracks(const Stage& stage, const TimeRange& frames) {
    const QDeadlineTimer deadline(kPatience);
    for (;;) {
        StageTracks found = tracksOver(stage, frames);
        if (found.complete || deadline.hasExpired()) return found;
        QEventLoop loop;
        QObject::connect(&AssetAnswers::instance(), &AssetAnswers::changed, &loop, &QEventLoop::quit);
        QTimer::singleShot(deadline.remainingTimeAsDuration(), &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
}

void tell(const AudioTrack& track, const std::string& problem) {
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, kCategory, (usdcc::core::ToastRequest{.title = "Sound"}),
                       "{}: {} {}", track.prim.GetString(), track.authoredPath, problem);
}

// What can be heard of some tracks.
struct ReadTracks {
    std::vector<audio::Track> mixed;
    std::vector<const AudioTrack*> prims;         // of each of `mixed`
    std::map<std::string, std::string> problems;  // of the files that can't be played
};

// On a worker. `tracks` stays where it is.
ReadTracks readTracks(const std::vector<AudioTrack>& tracks, const PXR_NS::ArResolverContext& context, double gainStart) {
    ReadTracks read;
    std::map<std::string, ReadSound> files;
    for (const AudioTrack& track : tracks) {
        if (track.file.empty()) continue;
        const auto [file, isNew] = files.try_emplace(track.file);
        if (isNew) file->second = readSound(track.file, context);
        if (file->second.sound) {
            read.mixed.push_back(trackToMix(track, gainStart, file->second.sound));
            read.prims.push_back(&track);
        } else {
            read.problems[track.file] = file->second.problem;
        }
    }
    return read;
}

// Runs `work` on a worker, while the window goes on without taking input.
template <typename Work>
auto waitForWorker(const char* what, Work work) {
    std::optional<decltype(work())> result;
    QEventLoop loop;
    usdcc::core::runOnWorker(&loop, {.category = kCategory, .what = what, .ownThread = true}, std::move(work),
                             [&result, &loop](decltype(result) done) {
                                 result = std::move(done);
                                 loop.quit();
                             });
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return result;
}

audio::Timeline timelineOf(const Stage& stage, const TimeRange& frames) {
    return {.startTime = frames.start,
            .timeCodesPerSecond = timeCodesPerSecond(stage.usdStage()),
            .firstFrame = frames.start,
            .lastFrame = frames.end,
            .loops = false};
}
}  // namespace

std::optional<PXR_NS::GfMatrix4d> listenerIn(const HydraViewportWindow& window) {
    const PXR_NS::GfFrustum frustum = window.frustum();
    if (frustum.GetProjectionType() != PXR_NS::GfFrustum::Perspective) return std::nullopt;
    return frustum.ComputeViewMatrix();
}

bool hasSound(const Stage& stage) { return !audioPrims(stage.usdStage()).empty(); }

bool playsFile(const Stage& stage, const QString& file) {
    const QString path = QFileInfo(file).canonicalFilePath();
    if (path.isEmpty()) return false;  // it isn't there
    const std::vector<AudioTrack> tracks = tracksOver(stage, stage.playbackRange()).tracks;
    return std::any_of(tracks.begin(), tracks.end(), [&path](const AudioTrack& track) {
        return !track.file.empty() && QFileInfo(QString::fromStdString(track.file)).canonicalFilePath() == path;
    });
}

struct StageSound::Data {
    const Stage& stage;
    std::vector<AudioTrack> tracks;
    ReadTracks read;
    audio::Timeline timeline;

    std::vector<audio::Place> placesAt(double time, const Listener& listener) const {
        std::vector<audio::Place> places(read.prims.size());
        if (!listener) return places;
        PXR_NS::UsdGeomXformCache transforms(time);
        for (std::size_t i = 0; i < places.size(); ++i) {
            if (read.prims[i]->spatial) places[i] = placeOf(stage.usdStage()->GetPrimAtPath(read.prims[i]->prim), transforms, *listener);
        }
        return places;
    }
};

StageSound::StageSound(const Stage& stage, const TimeRange& frames)
    : m_data(std::make_unique<Data>(Data{.stage = stage, .tracks = waitForTracks(stage, frames).tracks, .read = {}, .timeline = timelineOf(stage, frames)})) {
    std::optional<ReadTracks> read = waitForWorker(
        "Reading the sounds", [&tracks = m_data->tracks, context = stage.usdStage()->GetPathResolverContext(), gainStart = playbackFrames(frames).start] {
            return readTracks(tracks, context, gainStart);
        });
    if (read) m_data->read = std::move(*read);
    for (const AudioTrack& track : m_data->tracks) {
        const auto problem = m_data->read.problems.find(track.file);
        if (track.file.empty()) {
            tell(track, "can't be found, so it isn't in the file.");
        } else if (problem != m_data->read.problems.end()) {
            tell(track, "can't be played, so it isn't in the file. " + problem->second);
        }
    }
}

StageSound::~StageSound() = default;

std::vector<std::int16_t> StageSound::between(double begin, const Listener& atBegin, double end, const Listener& atEnd, std::int64_t first, std::int64_t samples) const {
    const audio::Timeline& timeline = m_data->timeline;
    const std::vector<audio::Place> from = m_data->placesAt(begin, atBegin);
    const std::vector<audio::Place> to = m_data->placesAt(end, atEnd);
    std::vector<float> mixed(static_cast<std::size_t>(samples) * 2);
    audio::mix(m_data->read.mixed, timeline, first, mixed, {from, to});
    std::vector<std::int16_t> levels(mixed.size());
    std::transform(mixed.begin(), mixed.end(), levels.begin(), audio::toFile);
    return levels;
}

bool StageSound::write(const QString& file, int frames, const std::vector<Listener>& listeners) const {
    const audio::Timeline& timeline = m_data->timeline;
    std::vector<std::vector<audio::Place>> places;
    for (std::size_t frame = 0; frame < listeners.size(); ++frame) {
        places.push_back(m_data->placesAt(timeline.startTime + static_cast<double>(frame), listeners[frame]));
    }
    const std::int64_t samples = std::llround(frames * audio::kSampleRate / timeline.timeCodesPerSecond);
    const std::optional<bool> written = waitForWorker("Writing the sound", [&data = *m_data, &places, samples, file] {
        QDir().mkpath(QFileInfo(file).absolutePath());
        // One that is there stays until the new one is whole.
        QSaveFile saved(file);
        if (!saved.open(QIODevice::WriteOnly)) return false;
        const auto save = [&saved](std::span<const std::byte> bytes) {
            const auto size = static_cast<qint64>(bytes.size());
            return saved.write(reinterpret_cast<const char*>(bytes.data()), size) == size;
        };
        return audio::writeWav(data.read.mixed, data.timeline, samples, save, places) && saved.commit();
    });
    return written.value_or(false);
}

bool writeStageSound(const Stage& stage, double first, int frames, const QString& file, QString* error,
                     const std::vector<std::optional<PXR_NS::GfMatrix4d>>& listeners) {
    if (StageSound(stage, {first, first + std::max(0, frames - 1)}).write(file, frames, listeners)) return true;
    if (error) *error = QObject::tr("couldn't write %1").arg(QDir::toNativeSeparators(file));
    return false;
}

}  // namespace usdcc::usd

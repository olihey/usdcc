#include "usdcc/usd/stage_sound.h"

#include "sound_file.h"

#include "usdcc/assets/no_wait.h"
#include "usdcc/audio/wav.h"
#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/asset_answers.h"
#include "usdcc/usd/audio_tracks.h"
#include "usdcc/usd/playback.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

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

struct Written {
    bool ok = false;
    std::map<std::string, std::string> problems;  // of the files that can't be played
};

// On a worker.
Written readAndWrite(const std::vector<AudioTrack>& tracks, const PXR_NS::ArResolverContext& context, double gainStart,
                     const audio::Timeline& timeline, std::int64_t samples, const QString& path) {
    Written written;
    std::map<std::string, ReadSound> files;
    std::vector<audio::Track> mixed;
    for (const AudioTrack& track : tracks) {
        if (track.file.empty()) continue;
        const auto [file, isNew] = files.try_emplace(track.file);
        if (isNew) file->second = readSound(track.file, context);
        if (file->second.sound) {
            mixed.push_back(trackToMix(track, gainStart, file->second.sound));
        } else {
            written.problems[track.file] = file->second.problem;
        }
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    // One that is there stays until the new one is whole.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return written;
    const bool all = audio::writeWav(mixed, timeline, samples, [&file](std::span<const std::byte> bytes) {
        const auto size = static_cast<qint64>(bytes.size());
        return file.write(reinterpret_cast<const char*>(bytes.data()), size) == size;
    });
    written.ok = all && file.commit();
    return written;
}
}  // namespace

bool hasSound(const Stage& stage) { return !audioPrims(stage.usdStage()).empty(); }

bool playsFile(const Stage& stage, const QString& file) {
    const QString path = QFileInfo(file).canonicalFilePath();
    if (path.isEmpty()) return false;  // it isn't there
    const std::vector<AudioTrack> tracks = tracksOver(stage, stage.playbackRange()).tracks;
    return std::any_of(tracks.begin(), tracks.end(), [&path](const AudioTrack& track) {
        return !track.file.empty() && QFileInfo(QString::fromStdString(track.file)).canonicalFilePath() == path;
    });
}

bool writeStageSound(const Stage& stage, double first, int frames, const QString& file, QString* error) {
    const TimeRange range{first, first + std::max(0, frames - 1)};
    const std::vector<AudioTrack> tracks = waitForTracks(stage, range).tracks;
    const double rate = timeCodesPerSecond(stage.usdStage());
    const audio::Timeline timeline{
        .startTime = range.start, .timeCodesPerSecond = rate, .firstFrame = range.start, .lastFrame = range.end, .loops = false};
    const std::int64_t samples = std::llround(frames * audio::kSampleRate / rate);

    std::optional<Written> written;
    QEventLoop loop;
    usdcc::core::runOnWorker(
        &loop, {.category = kCategory, .what = "Writing the sound", .ownThread = true},
        [tracks, context = stage.usdStage()->GetPathResolverContext(), gainStart = playbackFrames(range).start, timeline, samples, file] {
            return readAndWrite(tracks, context, gainStart, timeline, samples, file);
        },
        [&written, &loop](std::optional<Written> done) {
            written = std::move(done);
            loop.quit();
        });
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    if (written) {
        for (const AudioTrack& track : tracks) {
            const auto problem = written->problems.find(track.file);
            if (track.file.empty()) {
                tell(track, "can't be found, so it isn't in the file.");
            } else if (problem != written->problems.end()) {
                tell(track, "can't be played, so it isn't in the file. " + problem->second);
            }
        }
        if (written->ok) return true;
    }
    if (error) *error = QObject::tr("couldn't write %1").arg(QDir::toNativeSeparators(file));
    return false;
}

}  // namespace usdcc::usd

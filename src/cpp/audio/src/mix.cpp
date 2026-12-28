#include "usdcc/audio/mix.h"

#include "runs.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace usdcc::audio {
namespace {

// The timeline in samples. Each time is worked out from the round's number and rounded once,
// so a frame that isn't a whole number of samples long (29.97 a second) adds up to no drift.
class Rounds {
public:
    explicit Rounds(const Timeline& timeline)
        : m_rate(timeline.timeCodesPerSecond),
          m_first(timeline.firstFrame),
          m_count(std::max(0.0, timeline.lastFrame - timeline.firstFrame) + 1.0),
          m_skipped(std::clamp(std::floor(timeline.startTime), m_first, m_first + m_count - 1.0) - m_first),
          m_loops(timeline.loops) {}

    // False for a rate that is no rate, and for rounds shorter than a sample.
    bool valid() const { return m_rate > 0.0 && std::isfinite(m_rate) && m_count * kSampleRate / m_rate >= 1.0; }
    bool loops() const { return m_loops; }

    // The sample at which time code `time` is due in `round`. The first round's can be
    // before 0, as playback started on a later frame.
    std::int64_t sampleOf(double time, std::int64_t round) const {
        return wholeSamples((framesBefore(round) + (time - m_first)) * kSampleRate / m_rate);
    }
    // The time code at `sample`, unrounded.
    double timeOf(std::int64_t sample, std::int64_t round) const {
        return m_first + (static_cast<double>(sample) * m_rate / kSampleRate - framesBefore(round));
    }

    std::int64_t begin(std::int64_t round) const { return round <= 0 ? 0 : sampleOf(m_first, round); }
    std::int64_t end(std::int64_t round) const { return sampleOf(m_first, round + 1); }

    // The round that `sample` lies in, when looping.
    std::int64_t roundAt(std::int64_t sample) const {
        const double played = static_cast<double>(sample) * m_rate / kSampleRate + m_skipped;
        auto round = static_cast<std::int64_t>(played / m_count);
        // The ends are rounded to samples, `played` isn't.
        while (round > 0 && sample < begin(round)) --round;
        while (sample >= end(round)) ++round;
        return round;
    }

private:
    // From the start of playback to the first frame of `round`.
    double framesBefore(std::int64_t round) const { return static_cast<double>(round) * m_count - m_skipped; }

    double m_rate;
    double m_first;
    double m_count;    // frames in a round
    double m_skipped;  // frames before the one playback started on
    bool m_loops;
};

// A track's place across the block, which begins at the sample `begin`.
struct Way {
    Place from;
    Place step;  // with each sample
    std::int64_t begin = 0;

    Way(const PlaceStep& places, std::size_t track, std::int64_t first, std::int64_t count) : step{0.0f, 0.0f}, begin(first) {
        if (track >= places.from.size() || track >= places.to.size()) return;
        from = places.from[track];
        const Place to = places.to[track];
        step = {(to.left - from.left) / static_cast<float>(count), (to.right - from.right) / static_cast<float>(count)};
    }
    Place at(std::int64_t sample) const {
        const auto gone = static_cast<float>(sample - begin);
        return {from.left + step.left * gone, from.right + step.right * gone};
    }
};

// Adds `count` frames of the sound from `position` on, which sound from `sample` on.
void addRun(const Track& track, const Way& way, const Rounds& rounds, std::int64_t round, std::int64_t sample, std::int64_t position,
            std::int64_t count, float* out) {
    constexpr float scale = 1.0f / 32768.0f;
    const std::int16_t* in = track.sound->samples.data() + position * 2;
    const bool animated = track.gain.size() > 1;
    float gain = track.gain.empty() ? 1.0f : gainAt(track.gain, 0.0);
    for (std::int64_t i = 0; i < count; ++i) {
        if (animated) gain = gainAt(track.gain, rounds.timeOf(sample + i, round) - track.gainStart);
        float left = static_cast<float>(in[i * 2]) * scale;
        float right = static_cast<float>(in[i * 2 + 1]) * scale;
        if (track.mono) left = right = (left + right) * 0.5f;
        const Place place = way.at(sample + i);
        out[i * 2] += left * gain * place.left;
        out[i * 2 + 1] += right * gain * place.right;
    }
}

// Adds what sounds of `track` from `from` to `to`, all of it in `round`.
void addTrack(const Track& track, const Way& way, const Rounds& rounds, std::int64_t round, std::int64_t from, std::int64_t to, float* out) {
    forEachRun(track, rounds.sampleOf(track.start, round), rounds.sampleOf(track.end, round), from, to,
               [&](std::int64_t sample, std::int64_t position, std::int64_t count) {
                   addRun(track, way, rounds, round, sample, position, count, out + (sample - from) * 2);
               });
}

}  // namespace

std::optional<double> timeAt(const Timeline& timeline, std::int64_t sample) {
    const double first = timeline.firstFrame;
    const double last = std::max(first, timeline.lastFrame);
    // Worked out as `frameAfter()` does it, to the same rounding.
    const double seconds = static_cast<double>(std::max<std::int64_t>(0, sample)) / kSampleRate;
    const double played = seconds * timeline.timeCodesPerSecond;
    const double whole = std::floor(played);
    double frame = std::clamp(std::floor(timeline.startTime), first, last) + whole;
    if (frame > last) {
        if (!timeline.loops) return std::nullopt;
        frame = first + std::fmod(frame - first, last - first + 1.0);
    }
    // The sum can round up to the next frame, and a compiler that joins the multiplication
    // above with the subtraction can get a little less than 0.
    return std::min(frame + std::max(0.0, played - whole), std::nextafter(frame + 1.0, frame));
}

void mix(std::span<const Track> tracks, const Timeline& timeline, std::int64_t from, std::span<float> stereo, const PlaceStep& places) {
    std::fill(stereo.begin(), stereo.end(), 0.0f);
    const Rounds rounds(timeline);
    if (!rounds.valid() || from >= kFar) return;

    const std::int64_t to = from + static_cast<std::int64_t>(stereo.size() / 2);
    for (std::int64_t sample = std::max<std::int64_t>(0, from); sample < to;) {
        const std::int64_t round = rounds.loops() ? rounds.roundAt(sample) : 0;
        const std::int64_t end = std::min(to, rounds.end(round));
        if (sample >= end) break;  // played once, and over
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const Way way(places, i, from, to - from);
            addTrack(tracks[i], way, rounds, round, sample, end, stereo.data() + (sample - from) * 2);
        }
        sample = end;
    }
    // A gain that is no number, or endless, is silence rather than noise.
    for (float& value : stereo) value = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
}

}  // namespace usdcc::audio

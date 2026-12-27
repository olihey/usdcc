#include "usdcc/audio/mix.h"

#include <algorithm>
#include <cmath>

namespace usdcc::audio {
namespace {

// Farther than any playback gets, in samples (some 600 years), and far from overflowing.
constexpr std::int64_t kFar = 1'000'000'000'000'000;

// `samples` to the nearest whole one, inside -kFar..kFar. Not a number is -kFar.
std::int64_t wholeSamples(double samples) {
    constexpr auto limit = static_cast<double>(kFar);
    if (!(samples > -limit)) return -kFar;
    return samples < limit ? std::llround(samples) : kFar;
}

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

float gainAt(const std::vector<float>& gain, double frame) {
    float value = gain.back();
    if (!(frame > 0.0)) {
        value = gain.front();
    } else if (frame < static_cast<double>(gain.size() - 1)) {
        const auto before = static_cast<std::size_t>(frame);
        const auto part = static_cast<float>(frame - static_cast<double>(before));
        value = gain[before] + (gain[before + 1] - gain[before]) * part;
    }
    return std::max(0.0f, value);
}

// Adds `count` frames of the sound from `position` on, which sound from `sample` on.
void addRun(const Track& track, const Rounds& rounds, std::int64_t round, std::int64_t sample, std::int64_t position,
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
        out[i * 2] += left * gain;
        out[i * 2 + 1] += right * gain;
    }
}

// Adds what sounds of `track` from `from` to `to`, all of it in `round`.
void addTrack(const Track& track, const Rounds& rounds, std::int64_t round, std::int64_t from, std::int64_t to, float* out) {
    const std::int64_t length = track.sound ? track.sound->frames() : 0;
    if (length == 0) return;
    const std::int64_t start = rounds.sampleOf(track.start, round);
    const std::int64_t offset = std::max<std::int64_t>(0, wholeSamples(track.mediaOffset * kSampleRate));
    // The first run is what the offset leaves of the file. The later ones are all of it.
    const std::int64_t firstRun = std::max<std::int64_t>(0, length - offset);
    std::int64_t end = std::min(to, rounds.sampleOf(track.end, round));
    if (!track.loops) end = std::min(end, start + firstRun);

    for (std::int64_t sample = std::max(from, start); sample < end;) {
        const std::int64_t played = sample - start;
        const std::int64_t position = played < firstRun ? offset + played : (played - firstRun) % length;
        const std::int64_t count = std::min(end - sample, length - position);
        addRun(track, rounds, round, sample, position, count, out + (sample - from) * 2);
        sample += count;
    }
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

void mix(std::span<const Track> tracks, const Timeline& timeline, std::int64_t from, std::span<float> stereo) {
    std::fill(stereo.begin(), stereo.end(), 0.0f);
    const Rounds rounds(timeline);
    if (!rounds.valid() || from >= kFar) return;

    const std::int64_t to = from + static_cast<std::int64_t>(stereo.size() / 2);
    for (std::int64_t sample = std::max<std::int64_t>(0, from); sample < to;) {
        const std::int64_t round = rounds.loops() ? rounds.roundAt(sample) : 0;
        const std::int64_t end = std::min(to, rounds.end(round));
        if (sample >= end) break;  // played once, and over
        for (const Track& track : tracks) addTrack(track, rounds, round, sample, end, stereo.data() + (sample - from) * 2);
        sample = end;
    }
    // A gain that is no number, or endless, is silence rather than noise.
    for (float& value : stereo) value = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
}

}  // namespace usdcc::audio

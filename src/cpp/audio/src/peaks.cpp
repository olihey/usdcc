#include "usdcc/audio/peaks.h"

#include "runs.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace usdcc::audio {
namespace {

void widen(Range16& range, Range16 by) {
    range.low = std::min(range.low, by.low);
    range.high = std::max(range.high, by.high);
}

Range16 rangeOf(std::span<const std::int16_t> samples) {
    Range16 range;
    for (const std::int16_t sample : samples) widen(range, {sample, sample});
    return range;
}

// The range of `count` frames from `position` on. A long stretch is read from the peaks, those
// at its ends included whole.
Range16 rangeOf(const Sound& sound, std::int64_t position, std::int64_t count) {
    const std::int64_t first = position / kPeakFrames;
    const std::int64_t last = (position + count - 1) / kPeakFrames;
    if (count < 2 * kPeakFrames || static_cast<std::size_t>(last) >= sound.peaks.size()) {
        return rangeOf(std::span(sound.samples).subspan(static_cast<std::size_t>(position) * 2, static_cast<std::size_t>(count) * 2));
    }
    Range16 range;
    for (std::int64_t i = first; i <= last; ++i) widen(range, sound.peaks[static_cast<std::size_t>(i)]);
    return range;
}

}  // namespace

std::vector<Range16> peaksOf(std::span<const std::int16_t> samples) {
    constexpr auto block = static_cast<std::size_t>(kPeakFrames) * 2;
    std::vector<Range16> peaks;
    peaks.reserve(samples.size() / block + 1);
    for (std::size_t at = 0; at < samples.size(); at += block) {
        peaks.push_back(rangeOf(samples.subspan(at, std::min(block, samples.size() - at))));
    }
    return peaks;
}

std::vector<Swing> outline(std::span<const Track> tracks, double timeCodesPerSecond, double from, double to, int columns) {
    std::vector<Swing> swings(static_cast<std::size_t>(std::max(0, columns)));
    const double perColumn = (to - from) / columns;
    const double samplesPerTime = kSampleRate / timeCodesPerSecond;
    if (swings.empty() || !(perColumn > 0.0) || !std::isfinite(perColumn) || !(samplesPerTime > 0.0) || !std::isfinite(samplesPerTime)) {
        return swings;
    }
    // Samples count from `from`.
    const auto sampleOf = [&](double time) { return wholeSamples((time - from) * samplesPerTime); };
    for (const Track& track : tracks) {
        if (!track.sound) continue;
        const std::int64_t start = sampleOf(track.start);
        const std::int64_t end = sampleOf(track.end);
        for (std::size_t column = 0; column < swings.size(); ++column) {
            const double time = from + static_cast<double>(column) * perColumn;
            const std::int64_t begins = sampleOf(time);
            // A column narrower than a sample shows the one it is in.
            const std::int64_t ends = std::max(begins + 1, sampleOf(time + perColumn));
            Range16 range;
            std::int64_t seen = 0;
            forEachRun(track, start, end, begins, ends, [&](std::int64_t, std::int64_t position, std::int64_t count) {
                // A short loop is all of it, once it has been round.
                if (seen > track.sound->frames()) return;
                seen += count;
                widen(range, rangeOf(*track.sound, position, count));
            });
            if (seen == 0) continue;
            float gain = track.gain.empty() ? 1.0f : gainAt(track.gain, time + perColumn / 2.0 - track.gainStart);
            if (!std::isfinite(gain)) gain = 0.0f;
            constexpr float scale = 1.0f / 32768.0f;
            Swing& swing = swings[column];
            swing.low = std::min(swing.low, std::max(-1.0f, static_cast<float>(range.low) * scale * gain));
            swing.high = std::max(swing.high, std::min(1.0f, static_cast<float>(range.high) * scale * gain));
        }
    }
    return swings;
}

}  // namespace usdcc::audio

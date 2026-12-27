#include "resample.h"

#include "usdcc/audio/sound.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>

namespace usdcc::audio {
namespace {

// Zero crossings of the sinc on each side, and the shape of its Kaiser window: images some
// 80 dB down, and flat to about 19 kHz from a 44.1 kHz file.
constexpr int kCrossings = 24;
constexpr double kKaiserBeta = 8.0;

// The modified Bessel function of order 0. std::cyl_bessel_i() isn't in libc++.
double bessel0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; term > sum * 1e-12; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

double windowedSinc(double x) {
    const double edge = x / kCrossings;
    if (std::abs(edge) >= 1.0) return 0.0;
    const double window = bessel0(kKaiserBeta * std::sqrt(1.0 - edge * edge)) / bessel0(kKaiserBeta);
    const double angle = std::numbers::pi * x;
    return std::abs(x) < 1e-9 ? window : window * std::sin(angle) / angle;
}

std::int16_t toSample(float value) {
    return static_cast<std::int16_t>(std::lround(std::clamp(value, -32768.0f, 32767.0f)));
}

}  // namespace

std::vector<std::int16_t> resampled(std::vector<std::int16_t> stereo, std::int64_t rate) {
    const auto frames = static_cast<std::int64_t>(stereo.size() / 2);
    if (rate == kSampleRate || frames == 0) return stereo;

    // One sample on in the result is down / up samples on in the file. So the result falls
    // between the file's samples in `up` ways, each with its own row of weights.
    const std::int64_t common = std::gcd<std::int64_t>(rate, kSampleRate);
    const std::int64_t up = kSampleRate / common;
    const std::int64_t down = rate / common;
    // Going down, the sinc is as much wider as there are fewer samples to hold the sound.
    const double cutoff = std::min(1.0, static_cast<double>(kSampleRate) / static_cast<double>(rate));
    const auto reach = static_cast<std::int64_t>(std::ceil(kCrossings / cutoff));
    // In fours, for the sums below.
    const std::int64_t taps = (2 * reach + 3) / 4 * 4;
    std::vector<float> weights(static_cast<std::size_t>(up * taps));
    for (std::int64_t way = 0; way < up; ++way) {
        float* row = weights.data() + way * taps;
        const double part = static_cast<double>(way) / static_cast<double>(up);
        double sum = 0.0;
        for (std::int64_t tap = 0; tap < taps; ++tap) {
            const double weight = windowedSinc((static_cast<double>(tap - reach + 1) - part) * cutoff);
            row[tap] = static_cast<float>(weight);
            sum += weight;
        }
        for (std::int64_t tap = 0; tap < taps; ++tap) row[tap] = static_cast<float>(row[tap] / sum);
    }

    // Past its ends the file goes on as it ends, so that a loop has no dip at its seam.
    const auto clampedFrame = [frames](std::int64_t frame) { return std::clamp<std::int64_t>(frame, 0, frames - 1); };
    const std::int64_t length = (frames * up + down / 2) / down;
    std::vector<std::int16_t> result(static_cast<std::size_t>(length * 2));
    std::vector<std::int16_t> edge(static_cast<std::size_t>(taps * 2));
    for (std::int64_t n = 0; n < length; ++n) {
        const std::int64_t position = n * down;
        const std::int64_t first = position / up - reach + 1;
        const float* row = weights.data() + position % up * taps;
        const std::int16_t* in = nullptr;
        if (first >= 0 && first + taps <= frames) {
            in = stereo.data() + first * 2;
        } else {
            for (std::int64_t tap = 0; tap < taps; ++tap) {
                const std::int16_t* from = stereo.data() + clampedFrame(first + tap) * 2;
                std::copy_n(from, 2, edge.data() + tap * 2);
            }
            in = edge.data();
        }
        // Four sums side by side, which the compiler can do at once.
        float sums[8] = {};
        for (std::int64_t tap = 0; tap < taps; tap += 4) {
            for (std::int64_t lane = 0; lane < 4; ++lane) {
                const float weight = row[tap + lane];
                sums[lane * 2] += weight * static_cast<float>(in[(tap + lane) * 2]);
                sums[lane * 2 + 1] += weight * static_cast<float>(in[(tap + lane) * 2 + 1]);
            }
        }
        result[static_cast<std::size_t>(n * 2)] = toSample(sums[0] + sums[2] + sums[4] + sums[6]);
        result[static_cast<std::size_t>(n * 2 + 1)] = toSample(sums[1] + sums[3] + sums[5] + sums[7]);
    }
    return result;
}

}  // namespace usdcc::audio

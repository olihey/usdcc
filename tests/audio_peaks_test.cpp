// What a ruler draws of a sound (docs/in-progress/AUDIO.md §3.3): the peaks, and the swing in each
// column, on sounds the test makes. Runs in usdcc_audio_tests.
#include "test_harness.h"

#include "usdcc/audio/peaks.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

using namespace usdcc::audio;

namespace {
// Silent but for one frame, `high` on the left and `low` on the right.
std::shared_ptr<Sound> spike(std::int64_t frames, std::int64_t at, std::int16_t low, std::int16_t high) {
    auto sound = std::make_shared<Sound>();
    sound->samples.assign(static_cast<std::size_t>(frames) * 2, 0);
    sound->samples[static_cast<std::size_t>(at) * 2] = high;
    sound->samples[static_cast<std::size_t>(at) * 2 + 1] = low;
    sound->peaks = peaksOf(sound->samples);
    return sound;
}

// The first column that isn't silent, and how many aren't.
struct Found {
    int first = -1;
    int count = 0;
};
Found found(const std::vector<Swing>& swings) {
    Found result;
    for (std::size_t i = 0; i < swings.size(); ++i) {
        if (swings[i].low == 0.0f && swings[i].high == 0.0f) continue;
        if (result.first < 0) result.first = static_cast<int>(i);
        ++result.count;
    }
    return result;
}

bool about(float a, double b) { return std::abs(static_cast<double>(a) - b) < 1e-3; }
}  // namespace

USDCC_TEST(audio_peaks_of_samples) {
    const auto sound = spike(1000, 600, -100, 200);
    CHECK(sound->peaks.size() == 4, "one for every 256 frames, the last one shorter (%zu)", sound->peaks.size());
    CHECK(sound->peaks[2].low == -100 && sound->peaks[2].high == 200, "left and right together");
    CHECK(sound->peaks[1].low == 0 && sound->peaks[1].high == 0 && sound->peaks[3].high == 0, "and nothing beside it");
    CHECK(peaksOf({}).empty(), "none of nothing");
}

// At 24 a second a frame is 2000 samples.
USDCC_TEST(audio_outline_places_a_sound) {
    // Ten frames of sound with a spike in the middle of the fifth, from frame 11 on: at 15.5.
    Track track{.sound = spike(20000, 9000, -8192, 16384), .start = 11.0};
    std::vector<Swing> swings = outline({&track, 1}, 24.0, 1.0, 101.0, 100);
    CHECK(swings.size() == 100 && found(swings).first == 14 && found(swings).count == 1, "in its column (%d)", found(swings).first);
    CHECK(about(swings[14].high, 0.5) && about(swings[14].low, -0.25), "as far as it swings (%g, %g)", swings[14].low, swings[14].high);

    // Closer in, from the samples themselves: 100 columns of 20 samples.
    swings = outline({&track, 1}, 24.0, 15.0, 16.0, 100);
    CHECK(found(swings).first == 50 && found(swings).count == 1, "to the column, however close (%d, %d)", found(swings).first, found(swings).count);
    // Closer than a sample.
    swings = outline({&track, 1}, 24.0, 15.4995, 15.5005, 100);
    CHECK(found(swings).count > 0, "and closer than a sample");

    track.mediaOffset = 500.0 / kSampleRate;
    CHECK(found(outline({&track, 1}, 24.0, 1.0, 101.0, 200)).first == 28, "an offset into the file brings it forward: to 15.25");
    track.mediaOffset = 0.0;
    track.end = 15.0;
    CHECK(found(outline({&track, 1}, 24.0, 1.0, 101.0, 100)).count == 0, "after the end: nothing");
    track.end = kNoEnd;

    // The gain, its frames counted from gainStart.
    track.gain = {0.0f, 1.0f, 2.0f, 4.0f};
    track.gainStart = 13.5;
    swings = outline({&track, 1}, 24.0, 1.0, 101.0, 100);
    CHECK(about(swings[14].high, 1.0) && about(swings[14].low, -0.5), "with its gain, never past 1 (%g, %g)", swings[14].low, swings[14].high);
}

USDCC_TEST(audio_outline_of_loops_and_several) {
    // A frame long, round and round to frame 21.
    Track loop{.sound = spike(2000, 1000, 0, 16384), .start = 11.0, .end = 21.0, .loops = true};
    std::vector<Swing> swings = outline({&loop, 1}, 24.0, 1.0, 101.0, 100);
    CHECK(found(swings).first == 10 && found(swings).count == 10, "every round (%d, %d)", found(swings).first, found(swings).count);
    swings = outline({&loop, 1}, 24.0, 1.0, 101.0, 2);
    CHECK(about(swings[0].high, 0.5) && swings[1].high == 0.0f, "many rounds in a column");

    const Track tracks[] = {{.sound = spike(2000, 1000, -16384, 3277), .start = 5.0}, {.sound = spike(2000, 1000, -3277, 16384), .start = 5.0}, {}};
    swings = outline(tracks, 24.0, 1.0, 11.0, 10);
    CHECK(about(swings[4].low, -0.5) && about(swings[4].high, 0.5), "of several the widest (%g, %g)", swings[4].low, swings[4].high);

    CHECK(outline(tracks, 24.0, 1.0, 11.0, 0).empty(), "no columns");
    CHECK(found(outline(tracks, 24.0, 11.0, 1.0, 10)).count == 0 && found(outline(tracks, 0.0, 1.0, 11.0, 10)).count == 0 &&
              found(outline(tracks, NAN, 1.0, 11.0, 10)).count == 0,
          "and no range or rate: silence");
}

// The same with the peaks and without: only the ends of a column can be wider.
USDCC_TEST(audio_outline_from_peaks) {
    auto sound = std::make_shared<Sound>();
    for (int i = 0; i < 480000; ++i) {
        const auto value = static_cast<std::int16_t>(std::lround(std::sin(i * 0.05) * 30000.0 * (i / 480000.0)));
        sound->samples.insert(sound->samples.end(), {value, value});
    }
    auto withPeaks = std::make_shared<Sound>(*sound);
    withPeaks->peaks = peaksOf(withPeaks->samples);
    const Track plain{.sound = sound};
    const Track fast{.sound = withPeaks};
    const std::vector<Swing> exact = outline({&plain, 1}, 24.0, 0.0, 240.0, 300);
    const std::vector<Swing> quick = outline({&fast, 1}, 24.0, 0.0, 240.0, 300);
    float most = 0.0f;
    for (std::size_t i = 0; i < exact.size(); ++i) {
        CHECK(quick[i].high >= exact[i].high && quick[i].low <= exact[i].low, "never less than there is (%zu)", i);
        most = std::max(most, quick[i].high - exact[i].high);
    }
    CHECK(most < 0.01f, "nor much more (%g)", most);
}

// The sound's timeline and the picture's (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.1):
// timeAt() has to be inside the frame that frameAfter() shows, whenever it's asked.
#include "test_harness.h"

#include "usdcc/audio/mix.h"
#include "usdcc/usd/playback.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

using namespace usdcc;

USDCC_TEST(audio_timeline_is_the_pictures) {
    for (const double rate : {24.0, 24000.0 / 1001.0, 30000.0 / 1001.0, 29.97, 60.0, 1000.0}) {
        for (const double start : {1.0, 17.5, 48.0, 200.0}) {
            for (const bool loops : {true, false}) {
                const usd::TimeRange range{1.0, 48.0};
                const audio::Timeline timeline{start, rate, 1.0, 48.0, loops};
                int wrong = 0;
                std::string first;
                const auto compare = [&](std::int64_t sample) {
                    const double seconds = static_cast<double>(sample) / audio::kSampleRate;
                    const usd::PlaybackStep picture = usd::frameAfter(start, seconds, rate, range, loops);
                    const std::optional<double> sound = audio::timeAt(timeline, sample);
                    const bool same = sound ? !picture.finished && std::floor(*sound) == picture.time : picture.finished;
                    if (same) return;
                    if (wrong++ == 0) {
                        first = "sample " + std::to_string(sample) + ": frame " + std::to_string(picture.time) + ", sound " +
                                (sound ? std::to_string(*sound) : "over");
                    }
                };
                // Steps that fall anywhere in a frame, for an hour's worth of rounds.
                for (std::int64_t i = 0; i < 4000; ++i) compare(i * 43201);
                // And the samples around each frame's edge, where rounding would show.
                for (int frame = 1; frame < 1000; ++frame) {
                    const std::int64_t edge = std::llround(frame * audio::kSampleRate / rate);
                    for (std::int64_t sample = edge - 1; sample <= edge + 1; ++sample) compare(sample);
                }
                CHECK(wrong == 0, "%g a second from frame %g, %s: %d differ, the first at %s", rate, start,
                      loops ? "looping" : "once", wrong, first.c_str());
            }
        }
    }
}

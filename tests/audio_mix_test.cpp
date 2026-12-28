// What sounds at a time (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.1), on sounds made here whose
// every sample says where in the file it is. No device and no files.
#include "test_harness.h"

#include "usdcc/audio/mix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace usdcc::audio;

namespace {

// A sound of `frames` whose frame n is n + 1 on the left and -(n + 1) on the right.
std::shared_ptr<const Sound> numbered(int frames) {
    auto sound = std::make_shared<Sound>();
    for (int n = 1; n <= frames; ++n) {
        sound->samples.push_back(static_cast<std::int16_t>(n));
        sound->samples.push_back(static_cast<std::int16_t>(-n));
    }
    return sound;
}

std::shared_ptr<const Sound> constant(int frames, std::int16_t left, std::int16_t right) {
    auto sound = std::make_shared<Sound>();
    for (int n = 0; n < frames; ++n) {
        sound->samples.push_back(left);
        sound->samples.push_back(right);
    }
    return sound;
}

std::vector<float> mixed(const std::vector<Track>& tracks, const Timeline& timeline, std::int64_t from, std::int64_t count) {
    // Not zeros, which mix() has to write itself.
    std::vector<float> stereo(static_cast<std::size_t>(count * 2), 0.77f);
    mix(tracks, timeline, from, stereo);
    return stereo;
}

// The number of a numbered() sound's frame at `sample`: 0 for silence, -1 when left and right
// don't belong together.
int numberAt(const std::vector<Track>& tracks, const Timeline& timeline, std::int64_t sample) {
    const std::vector<float> stereo = mixed(tracks, timeline, sample, 1);
    return stereo[0] == -stereo[1] ? static_cast<int>(stereo[0] * 32768.0f) : -1;
}

// Checks what is heard at `sample`, and names it when it's something else.
#define CHECK_NUMBER(tracks, timeline, sample, expected, what)                          \
    do {                                                                                \
        const int number = numberAt(tracks, timeline, sample);                          \
        CHECK(number == (expected), "%s: %d at sample %lld, expected %d", what, number, \
              static_cast<long long>(sample), static_cast<int>(expected));              \
    } while (0)

// 24 frames a second are 2000 samples a frame.
constexpr std::int64_t kFrame = 2000;

Timeline frames(double first, double last, bool loops = true) { return {first, 24.0, first, last, loops}; }

}  // namespace

USDCC_TEST(audio_mix_once) {
    const Timeline timeline = frames(1.0, 100.0);
    const std::vector<Track> tracks{{.sound = numbered(5000), .start = 11.0}};
    const std::int64_t start = 10 * kFrame;
    CHECK_NUMBER(tracks, timeline, start - 1, 0, "before its start");
    CHECK_NUMBER(tracks, timeline, start, 1, "the first sample on its frame");
    CHECK_NUMBER(tracks, timeline, start + 1234, 1235, "from the middle");
    CHECK_NUMBER(tracks, timeline, start + 4999, 5000, "its last sample");
    CHECK_NUMBER(tracks, timeline, start + 5000, 0, "after its end");

    std::vector<Track> toAnEnd = tracks;
    toAnEnd[0].end = 12.0;
    CHECK_NUMBER(toAnEnd, timeline, start + kFrame - 1, 2000, "to an end: up to it");
    CHECK_NUMBER(toAnEnd, timeline, start + kFrame, 0, "to an end: not on it");
    toAnEnd[0].end = 90.0;
    CHECK_NUMBER(toAnEnd, timeline, start + 5000, 0, "an end after the file's: the file's");
    toAnEnd[0].end = 11.0;
    CHECK_NUMBER(toAnEnd, timeline, start, 0, "an end at the start: nothing");

    const std::vector<Track> between{{.sound = numbered(5000), .start = 11.25}};
    CHECK_NUMBER(between, timeline, start + 500, 1, "a start between two frames");
    const std::vector<Track> early{{.sound = numbered(5000), .start = 0.0}};
    CHECK_NUMBER(early, timeline, 0, 2001, "a start before the range: already on its way");
}

USDCC_TEST(audio_mix_loops) {
    const Timeline timeline = frames(1.0, 100.0);
    std::vector<Track> tracks{{.sound = numbered(3000), .start = 3.0, .loops = true}};
    const std::int64_t start = 2 * kFrame;
    CHECK_NUMBER(tracks, timeline, start - 1, 0, "before its start");
    CHECK_NUMBER(tracks, timeline, start + 2999, 3000, "the end of the first run");
    CHECK_NUMBER(tracks, timeline, start + 3000, 1, "the second run without a gap");
    CHECK_NUMBER(tracks, timeline, start + 7 * 3000 + 5, 6, "the eighth run");
    CHECK_NUMBER(tracks, timeline, 100 * kFrame - 1, (98 * kFrame - 1) % 3000 + 1, "to the last sample of the last frame");
    CHECK_NUMBER(tracks, timeline, 100 * kFrame, 0, "the next round: before its start again");

    tracks[0].end = 6.0;
    CHECK_NUMBER(tracks, timeline, start + 3 * kFrame - 1, 3000, "to an end: up to it");
    CHECK_NUMBER(tracks, timeline, start + 3 * kFrame, 0, "to an end: silent from there");
}

USDCC_TEST(audio_mix_media_offset) {
    const Timeline timeline = frames(1.0, 100.0);
    // 1000 samples into the file.
    Track track{.sound = numbered(3000), .start = 3.0, .mediaOffset = 1000.0 / kSampleRate};
    const std::int64_t start = 2 * kFrame;
    CHECK_NUMBER({track}, timeline, start, 1001, "it begins inside the file");
    CHECK_NUMBER({track}, timeline, start + 1999, 3000, "and ends with it");
    CHECK_NUMBER({track}, timeline, start + 2000, 0, "sooner than without");
    track.loops = true;
    CHECK_NUMBER({track}, timeline, start + 2000, 1, "looping: the second run is the whole file");
    CHECK_NUMBER({track}, timeline, start + 5000, 1, "and the third");

    track.mediaOffset = -1.0;
    CHECK_NUMBER({track}, timeline, start, 1, "below 0 is 0");
    track.mediaOffset = 3000.0 / kSampleRate;
    CHECK_NUMBER({track}, timeline, start, 1, "at the file's end, looping: the second run");
    track.mediaOffset = 60.0;
    CHECK_NUMBER({track}, timeline, start + 3001, 2, "past it, looping");
    track.loops = false;
    CHECK_NUMBER({track}, timeline, start, 0, "past it, once: silent");
}

USDCC_TEST(audio_mix_playback) {
    const std::vector<Track> tracks{{.sound = numbered(9000), .start = 3.0}};
    CHECK_NUMBER(tracks, frames(1.0, 10.0), -1, 0, "before playback started");
    const std::vector<float> across = mixed(tracks, {5.0, 24.0, 1.0, 10.0, true}, -10, 20);
    CHECK(across[18] == 0.0f && across[20] * 32768.0f == 4001.0f, "a call from before the start into it");

    // From frame 5 of 1 to 10: six frames, then whole rounds of ten.
    const Timeline middle{5.0, 24.0, 1.0, 10.0, true};
    CHECK_NUMBER(tracks, middle, 0, 2 * kFrame + 1, "from a frame in the middle of the sound");
    CHECK_NUMBER(tracks, middle, 6 * kFrame + 2 * kFrame, 1, "the next round has it from its start");
    CHECK_NUMBER(tracks, middle, 16 * kFrame + 2 * kFrame + 7, 8, "and the one after");
    Timeline part = middle;
    part.startTime = 5.9;
    CHECK_NUMBER(tracks, part, 0, 2 * kFrame + 1, "playback starts on whole frames, as frameAfter() does");

    Timeline once = middle;
    once.loops = false;
    const std::vector<Track> looping{{.sound = numbered(1000), .start = 0.0, .loops = true}};
    CHECK_NUMBER(looping, once, 6 * kFrame - 1, 1000, "once: to the end of the last frame");
    CHECK_NUMBER(looping, once, 6 * kFrame, 0, "once: silent after it");
    CHECK(timeAt(once, 6 * kFrame - 1) && !timeAt(once, 6 * kFrame), "and there is no time any more");
    CHECK(timeAt(middle, 6 * kFrame) == 1.0 && timeAt(middle, 6 * kFrame + 500) == 1.25, "looping: the time goes round");
    CHECK(timeAt(middle, -5) == 5.0, "before the start: the first");
}

USDCC_TEST(audio_mix_rounds_do_not_drift) {
    struct Rate {
        std::int64_t top, bottom;  // frames a second, as a fraction
    };
    for (const Rate rate : {Rate{24, 1}, Rate{24000, 1001}, Rate{30000, 1001}, Rate{2997, 100}, Rate{60, 1}}) {
        const double perSecond = static_cast<double>(rate.top) / static_cast<double>(rate.bottom);
        const Timeline timeline{1.0, perSecond, 1.0, 25.0, true};
        // One loud sample, on frame 8.
        const std::vector<Track> tracks{{.sound = constant(1, 16384, 16384), .start = 8.0}};
        // Three rounds, and one after some five hours.
        for (const std::int64_t round : {0, 1, 2, 20000}) {
            const std::int64_t frame = round * 25 + 7;
            const std::int64_t due = (frame * kSampleRate * rate.bottom * 2 + rate.top) / (rate.top * 2);
            const std::vector<float> around = mixed(tracks, timeline, due - 2, 5);
            CHECK(around == (std::vector<float>{0, 0, 0, 0, 0.5f, 0.5f, 0, 0, 0, 0}), "%g a second, round %lld: at sample %lld",
                  perSecond, static_cast<long long>(round), static_cast<long long>(due));
        }
    }
}

USDCC_TEST(audio_mix_same_in_pieces) {
    // Everything at once: a loop, an offset, animated gain, a start between samples.
    const std::vector<Track> tracks{
        {.sound = numbered(7001), .start = 2.3, .loops = true, .mediaOffset = 0.01, .gain = {0.2f, 1.0f, 0.0f, 0.7f}, .gainStart = 3.0},
        {.sound = constant(30000, 9000, -20000), .start = 5.1, .end = 11.7, .mono = true},
        {.sound = numbered(20000), .start = -3.0},
    };
    for (const double rate : {24.0, 24000.0 / 1001.0, 29.97, 60.0}) {
        const Timeline timeline{4.0, rate, 1.0, 12.0, true};
        const std::int64_t count = std::llround(3 * 12 * kSampleRate / rate);
        const std::vector<float> whole = mixed(tracks, timeline, 0, count);
        CHECK(std::any_of(whole.begin(), whole.end(), [](float value) { return value != 0.0f; }), "there is something");
        for (const std::int64_t size : {1, 480, 4801}) {
            std::vector<float> pieces;
            for (std::int64_t from = 0; from < count; from += size) {
                const std::vector<float> piece = mixed(tracks, timeline, from, std::min(size, count - from));
                pieces.insert(pieces.end(), piece.begin(), piece.end());
            }
            CHECK(pieces == whole, "%g a second, three rounds in calls of %lld", rate, static_cast<long long>(size));
        }
    }
    // Rounds shorter than a call: one frame at 1000 a second is 48 samples.
    const Timeline tiny{1.0, 1000.0, 1.0, 1.0, true};
    const std::vector<Track> tick{{.sound = numbered(10), .start = 1.0}};
    const std::vector<float> ticks = mixed(tick, tiny, 0, 480);
    int heard = 0;
    for (std::size_t n = 0; n < 480; ++n) heard += ticks[n * 2] * 32768.0f == 1.0f && n % 48 == 0;
    CHECK(heard == 10, "ten rounds in one call: %d", heard);
}

USDCC_TEST(audio_mix_gain_and_mono) {
    const Timeline timeline = frames(1.0, 100.0);
    Track track{.sound = constant(200000, 16384, 8192), .start = 1.0};
    const auto left = [&](double frame) {
        return mixed({track}, timeline, std::llround((frame - 1.0) * static_cast<double>(kFrame)), 1)[0];
    };
    CHECK(left(1.0) == 0.5f, "gain 1 is the file as it is");
    track.gain = {0.25f};
    CHECK(left(40.0) == 0.125f, "one gain, for all of it");
    track.gain = {};
    CHECK(left(40.0) == 0.5f, "none: 1");
    track.gain = {-2.0f};
    CHECK(left(40.0) == 0.0f, "never below 0");

    track.gain = {1.0f, 0.5f, 0.0f, 0.5f, -0.5f};
    track.gainStart = 10.0;
    CHECK(left(2.0) == 0.5f && left(10.0) == 0.5f, "held before the first");
    CHECK(left(11.0) == 0.25f && left(12.0) == 0.0f && left(13.0) == 0.25f, "on the frames");
    CHECK(left(10.5) == 0.375f && left(11.25) == 0.1875f, "straight between them");
    CHECK(left(13.25) == 0.125f && left(13.75) == 0.0f, "cut off at 0 on the way below");
    track.gain.back() = 0.5f;
    CHECK(left(14.0) == 0.25f && left(60.0) == 0.25f, "held after the last");
    // The gain is over the stage's time: in the next round it's the same again.
    CHECK(left(101.0 + 9.5) == 0.375f, "the same in the next round");

    track.gain = {1.0f};
    track.mono = true;
    const std::vector<float> both = mixed({track}, timeline, 0, 1);
    CHECK(both[0] == 0.375f && both[1] == 0.375f, "mono: the mean, on both");
}

USDCC_TEST(audio_mix_several) {
    const Timeline timeline = frames(1.0, 10.0);
    const Track loud{.sound = constant(5000, 16384, -32768), .start = 1.0};
    const Track quiet{.sound = constant(5000, 4096, 4096), .start = 1.0};
    const std::vector<float> two = mixed({loud, quiet}, timeline, 0, 1);
    CHECK(two[0] == 0.625f && two[1] == -0.875f, "added: %g %g", static_cast<double>(two[0]), static_cast<double>(two[1]));
    const std::vector<float> many = mixed({loud, loud, loud}, timeline, 0, 1);
    CHECK(many[0] == 1.0f && many[1] == -1.0f, "clamped: %g %g", static_cast<double>(many[0]), static_cast<double>(many[1]));
}

USDCC_TEST(audio_mix_odd_input) {
    const Timeline timeline = frames(1.0, 10.0);
    const auto silent = [](const std::vector<float>& stereo) {
        return std::all_of(stereo.begin(), stereo.end(), [](float value) { return value == 0.0f; });
    };
    CHECK(silent(mixed({}, timeline, 0, 100)), "no tracks");
    CHECK(silent(mixed({Track{}, Track{.sound = std::make_shared<Sound>(), .loops = true}}, timeline, 0, 100)), "no sound, an empty one");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const std::shared_ptr<const Sound> sound = numbered(100);
    CHECK(silent(mixed({{.sound = sound, .start = nan}}, timeline, 0, 100)), "a start that is no number");
    CHECK(silent(mixed({{.sound = sound, .start = 1.0, .end = nan}}, timeline, 0, 100)), "an end that is no number");
    CHECK(silent(mixed({{.sound = sound, .start = 1e300}, {.sound = sound, .start = -1e300}}, timeline, 0, 100)), "far away");
    const float endless = std::numeric_limits<float>::infinity();
    const std::vector<float> loud = mixed({{.sound = constant(100, 0, 1), .start = 1.0, .gain = {endless}}}, timeline, 0, 100);
    CHECK(std::all_of(loud.begin(), loud.end(), [](float value) { return std::isfinite(value); }), "an endless gain gives numbers");
    for (const double rate : {0.0, -24.0, nan, 1e300}) {
        Timeline broken = timeline;
        broken.timeCodesPerSecond = rate;
        CHECK(silent(mixed({{.sound = sound, .start = 1.0}}, broken, 0, 100)), "%g frames a second", rate);
    }
    CHECK_NUMBER((std::vector<Track>{{.sound = sound, .start = 5.0}}), frames(5.0, 1.0), 1, 2, "a range the wrong way round: one frame");
    CHECK(silent(mixed({{.sound = sound}}, timeline, std::numeric_limits<std::int64_t>::max() - 5, 100)), "past any playback");
}

// Where a sound is heard from (docs/in-progress/AUDIO.md §6).
USDCC_TEST(audio_place_of_a_sound) {
    const auto is = [](Place place, double left, double right) { return std::abs(place.left - left) < 1e-3 && std::abs(place.right - right) < 1e-3; };
    CHECK(is(placeAt(0.0, 0.0, -1.0), 1.0, 1.0), "straight ahead, a metre away: as it is in the file");
    CHECK(is(placeAt(0.0, 0.0, -2.0), 0.5, 0.5) && is(placeAt(0.0, 8.0, 0.0), 0.125, 0.125), "half as loud at twice the distance");
    CHECK(is(placeAt(0.0, 0.0, 3.0), 1.0 / 3.0, 1.0 / 3.0), "behind as in front");
    CHECK(is(placeAt(1.0, 0.0, 0.0), 0.0, 1.0) && is(placeAt(-4.0, 0.0, 0.0), 0.25, 0.0), "to the side: on that side alone");
    const Place halfRight = placeAt(0.5, 0.0, -std::sqrt(0.75));
    CHECK(halfRight.right == 1.0f && halfRight.left > 0.5f && halfRight.left < 0.6f, "between: the far side is quieter (%g)", halfRight.left);
    CHECK(is(placeAt(0.0, 0.0, 0.0), 1.0, 1.0), "at the camera: on both sides");
    // Through the camera from left to right: no jump.
    float most = 0.0f;
    Place last = placeAt(-1.0, 0.0, 0.0);
    for (int i = -99; i <= 100; ++i) {
        const Place next = placeAt(i / 100.0, 0.0, 0.0);
        most = std::max({most, std::abs(next.left - last.left), std::abs(next.right - last.right)});
        last = next;
    }
    CHECK(most < 0.1f, "through the camera without a jump (%g)", most);
    CHECK(is(placeAt(std::nan(""), 0.0, 0.0), 0.0, 0.0), "no place at all: silent");
}

USDCC_TEST(audio_mix_moves_between_places) {
    auto sound = std::make_shared<Sound>();
    sound->samples.assign(96000, 16384);
    Track track;
    track.sound = sound;
    const Timeline timeline{.startTime = 0.0, .timeCodesPerSecond = 24.0, .firstFrame = 0.0, .lastFrame = 100.0, .loops = false};
    const std::vector<Track> tracks = {track, track};
    const std::vector<Place> left = {{1.0f, 0.0f}};
    const std::vector<Place> right = {{0.0f, 1.0f}};
    std::vector<float> out(2000);
    mix(std::span(tracks).first(1), timeline, 5000, out, {left, right});
    CHECK(out[0] == 0.5f && out[1] == 0.0f && std::abs(out[1000] - 0.25f) < 1e-4f && std::abs(out[1001] - 0.25f) < 1e-4f && out[1999] > 0.499f,
          "from the one side to the other over the block");
    mix(tracks, timeline, 5000, out, {left, left});
    CHECK(out[0] == 1.0f && out[1] == 0.5f, "a track without a place is as it is");
    std::vector<float> plain(2000);
    mix(tracks, timeline, 5000, plain);
    CHECK(plain[0] == 1.0f && plain[1] == 1.0f, "and all of them without any");
}

USDCC_TEST(audio_placement_follows) {
    Placement places({{1.0f, 0.0f}, {}});
    PlaceStep step = places.advance(480);
    CHECK(step.from[0] == step.to[0] && step.to[0] == (Place{1.0f, 0.0f}), "it begins where it is");
    places.set(0, {0.0f, 1.0f});
    Place at = step.to[0];
    float most = 0.0f;
    int blocks = 0;
    while (std::abs(at.right - 1.0f) > 0.05f && blocks < 100) {
        step = places.advance(480);
        CHECK(step.from[0] == at, "each block goes on from the one before");
        most = std::max(most, step.to[0].right - at.right);
        at = step.to[0];
        ++blocks;
    }
    CHECK(blocks > 5 && blocks <= 10 && most < 0.3f, "there within 0.1 s, in steps (%d blocks, %g at most)", blocks, most);
    CHECK(step.to[1] == Place{}, "the other one stays");
}

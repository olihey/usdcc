// A mix as a WAV file (docs/in-progress/AUDIO.md §7.1).
#include "test_harness.h"

#include "usdcc/audio/wav.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace usdcc::audio;

namespace {
// Every sample another one, the lowest and the highest too.
std::shared_ptr<const Sound> steps(int frames) {
    auto sound = std::make_shared<Sound>();
    for (int i = 0; i < frames; ++i) {
        sound->samples.push_back(static_cast<std::int16_t>(i * 7 % 65536 - 32768));
        sound->samples.push_back(static_cast<std::int16_t>(32767 - i * 11 % 65536));
    }
    return sound;
}

struct File {
    std::vector<std::byte> bytes;
    int pieces = 0;
    bool written = false;

    File(const std::vector<Track>& tracks, const Timeline& timeline, std::int64_t samples, int most = 1000) {
        written = writeWav(tracks, timeline, samples, [&](std::span<const std::byte> piece) {
            bytes.insert(bytes.end(), piece.begin(), piece.end());
            return ++pieces < most;
        });
    }
    std::uint32_t number(std::size_t at, int count) const {
        std::uint32_t value = 0;
        for (int i = 0; i < count; ++i) value |= std::to_integer<std::uint32_t>(bytes[at + i]) << (8 * i);
        return value;
    }
    std::string text(std::size_t at) const {
        std::string letters;
        for (int i = 0; i < 4; ++i) letters += static_cast<char>(bytes[at + i]);
        return letters;
    }
};
}  // namespace

USDCC_TEST(audio_wav_of_a_mix) {
    Track track;
    track.sound = steps(100000);
    const Timeline timeline{.startTime = 0.0, .timeCodesPerSecond = 24.0, .firstFrame = 0.0, .lastFrame = 59.0, .loops = false};
    const File file({track}, timeline, 120000);
    CHECK(file.written && file.bytes.size() == 44 + 120000 * 4, "two seconds and a half (%zu bytes)", file.bytes.size());
    CHECK(file.text(0) == "RIFF" && file.text(8) == "WAVE" && file.text(12) == "fmt " && file.text(36) == "data", "a WAV file");
    CHECK(file.number(4, 4) == file.bytes.size() - 8 && file.number(40, 4) == 480000, "which says how long it is");
    CHECK(file.number(16, 4) == 16 && file.number(20, 2) == 1 && file.number(22, 2) == 2 && file.number(24, 4) == 48000 &&
              file.number(28, 4) == 192000 && file.number(32, 2) == 4 && file.number(34, 2) == 16,
          "and what is in it");

    std::string problem;
    const std::shared_ptr<const Sound> read = decode(file.bytes, "wav", problem);
    CHECK(read && read->frames() == 120000, "it is read again: %s", problem.c_str());
    if (!read) return;
    const auto& in = track.sound->samples;
    CHECK(std::equal(in.begin(), in.end(), read->samples.begin()), "each sample is the sound's own, over the pieces' ends");
    CHECK(std::all_of(read->samples.begin() + 200000, read->samples.end(), [](std::int16_t value) { return value == 0; }), "then silence");
}

USDCC_TEST(audio_wav_ends) {
    const Timeline timeline{.startTime = 1.0, .timeCodesPerSecond = 24.0, .firstFrame = 1.0, .lastFrame = 100.0, .loops = false};
    CHECK(File({}, timeline, 0).bytes.size() == 44, "no samples: the header alone");
    const File full({}, timeline, 200000, 2);
    CHECK(!full.written && full.pieces == 2, "a full disk ends it");
    int asked = 0;
    const auto count = [&asked](std::span<const std::byte>) { return ++asked < 0; };
    CHECK(!writeWav({}, timeline, kMostWavSamples + 1, count) && !writeWav({}, timeline, -1, count) && asked == 0,
          "longer than such a file can be: nothing is written");
    writeWav({}, timeline, kMostWavSamples, count);
    CHECK(asked == 1, "the longest is begun");

    // Two loud ones together stay at the loudest.
    Track loud;
    auto sound = std::make_shared<Sound>();
    sound->samples.assign(2000, 32767);
    std::fill_n(sound->samples.begin(), 1000, std::int16_t{-32768});
    loud.sound = sound;
    loud.start = 1.0;
    std::string problem;
    const std::shared_ptr<const Sound> read = decode(File({loud, loud}, timeline, 1000).bytes, "wav", problem);
    CHECK(read && read->samples.front() == -32768 && read->samples.back() == 32767, "too loud is as loud as can be");
}

USDCC_TEST(audio_wav_places) {
    auto sound = std::make_shared<Sound>();
    sound->samples.assign(std::size_t{48000} * 6, 16384);
    Track track;
    track.sound = sound;
    const auto levels = [&](double rate, std::int64_t samples, const std::vector<std::vector<Place>>& places) {
        const Timeline timeline{.startTime = 0.0, .timeCodesPerSecond = rate, .firstFrame = 0.0, .lastFrame = 10.0, .loops = false};
        std::vector<std::byte> bytes;
        const std::vector<Track> tracks = {track};
        writeWav(tracks, timeline, samples, [&](std::span<const std::byte> piece) {
            bytes.insert(bytes.end(), piece.begin(), piece.end());
            return true; }, places);
        std::string problem;
        return decode(bytes, "wav", problem)->samples;
    };
    const std::vector<std::vector<Place>> across = {{{1.0f, 0.0f}}, {{0.0f, 1.0f}}, {{0.0f, 0.5f}}};
    const std::vector<std::int16_t> out = levels(24.0, 6000, across);
    const auto isNear = [](int a, int b) { return std::abs(a - b) <= 20; };
    CHECK(out.size() == 12000 && out[0] == 16384 && out[1] == 0, "the first frame's place at its start");
    CHECK(isNear(out[2000], 8192) && isNear(out[2001], 8192), "halfway in its middle");
    CHECK(isNear(out[4000], 0) && isNear(out[4001], 16384), "the second's at its start");
    CHECK(isNear(out[8001], 8192) && isNear(out[11999], 8192), "the last one's stays");
    // A frame that takes two seconds is written in pieces, and moves evenly all the same.
    const std::vector<std::int16_t> slow = levels(0.5, 144000, across);
    int step = 0;
    for (std::size_t i = 2; i < std::size_t{96000} * 2; i += 2) step = std::max(step, std::abs(slow[i] - slow[i - 2]));
    CHECK(isNear(slow[96000], 8192) && step <= 1, "slow frames too (%d)", step);
}

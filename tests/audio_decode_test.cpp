// Sound files into memory (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.1): a short tone has to
// come out where it was put in, from every format and rate. WAVs are made here, the others are
// in test_data/audio.
#include "test_harness.h"

#include "../src/cpp/audio/src/mp4.h"
#include "../src/cpp/audio/src/system_decoder.h"
#include "usdcc/audio/sound.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace usdcc::audio;

namespace {

using Bytes = std::vector<std::byte>;

// The tone, as test_data/audio/make_bursts.py has it: 1 kHz for 10 ms, loudest at a quarter of a
// second. On the left; the right is half of it.
constexpr double kCentre = 0.25;
constexpr double kHalf = 0.005;

double burst(double time) {
    const double away = time - kCentre;
    if (std::abs(away) >= kHalf) return 0.0;
    const double fade = 0.5 + 0.5 * std::cos(std::numbers::pi * away / kHalf);
    return 0.5 * fade * std::cos(2.0 * std::numbers::pi * 1000.0 * away);
}

void put(Bytes& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) bytes.push_back(static_cast<std::byte>(value >> (8 * i) & 0xff));
}
void put(Bytes& bytes, std::string_view text) {
    for (const char c : text) bytes.push_back(static_cast<std::byte>(c));
}

// A WAV of `frames` frames; `value` gives one from its frame and its channel, -1 to 1.
template <typename Value>
Bytes wav(std::uint32_t rate, std::uint32_t channels, std::uint32_t bits, std::uint32_t frames, const Value& value) {
    const std::uint32_t size = frames * channels * bits / 8;
    Bytes bytes;
    put(bytes, "RIFF");
    put(bytes, 36 + size, 4);
    put(bytes, "WAVEfmt ");
    put(bytes, 16, 4);
    put(bytes, 1, 2);  // whole numbers
    put(bytes, channels, 2);
    put(bytes, rate, 4);
    put(bytes, rate * channels * bits / 8, 4);
    put(bytes, channels * bits / 8, 2);
    put(bytes, bits, 2);
    put(bytes, "data");
    put(bytes, size, 4);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        for (std::uint32_t channel = 0; channel < channels; ++channel) {
            const double full = std::pow(2.0, bits - 1) - 1.0;
            const auto number = static_cast<std::int32_t>(std::lround(value(frame, channel) * full));
            // 8 bits are without a sign, around 128.
            put(bytes, static_cast<std::uint32_t>(bits == 8 ? number + 128 : number), static_cast<int>(bits / 8));
        }
    }
    return bytes;
}

Bytes burstWav(std::uint32_t rate, std::uint32_t channels = 2, std::uint32_t bits = 16) {
    return wav(rate, channels, bits, rate, [rate](std::uint32_t frame, std::uint32_t channel) {
        return burst(static_cast<double>(frame) / rate) * (channel == 0 ? 1.0 : 0.5);
    });
}

Bytes sample(const std::string& name) {
    std::ifstream in(std::string(USDCC_TEST_DATA_DIR) + "/audio/" + name, std::ios::binary);
    Bytes bytes;
    for (std::istreambuf_iterator<char> it(in), end; it != end; ++it) bytes.push_back(static_cast<std::byte>(*it));
    return bytes;
}

struct Found {
    double late = 0.0;   // samples after where it belongs
    double level = 0.0;  // 1: as loud as it was
};

// Where the tone is in a channel: the place at which it fits best, to a twentieth of a sample.
Found findBurst(const Sound& sound, int channel) {
    Found found;
    double best = 0.0;
    for (int step = -600; step <= 600; ++step) {
        const double late = step / 20.0;
        double fit = 0.0;
        double full = 0.0;
        for (std::int64_t n = 11600; n < 12400; ++n) {
            const double wanted = burst((static_cast<double>(n) - late) / kSampleRate);
            fit += wanted * sound.samples[static_cast<std::size_t>(n * 2 + channel)] / 32768.0;
            full += wanted * wanted;
        }
        if (fit > best) {
            best = fit;
            found = {late, fit / full};
        }
    }
    return found;
}

// Decodes a second with the tone in it and checks that it's where it belongs.
void checkBurst(const Bytes& file, const char* extension, const std::string& what, double rightLevel = 0.5) {
    std::string problem = "left over";
    const std::shared_ptr<const Sound> sound = decode(file, extension, problem);
    CHECK(sound && problem.empty(), "%s: %s", what.c_str(), problem.c_str());
    if (!sound) return;
    CHECK(sound->frames() == kSampleRate, "%s: a second is %lld samples", what.c_str(), static_cast<long long>(sound->frames()));
    if (sound->frames() < 12400) return;
    const Found left = findBurst(*sound, 0);
    const Found right = findBurst(*sound, 1);
    CHECK(std::abs(left.late) <= 0.1 && std::abs(right.late) <= 0.1, "%s: %g and %g samples late", what.c_str(), left.late, right.late);
    CHECK(std::abs(left.level - 1.0) < 0.02 && std::abs(right.level - rightLevel) < 0.02, "%s: levels %g and %g", what.c_str(),
          left.level, right.level);
}

std::string problemOf(const Bytes& file, const char* extension) {
    std::string problem;
    const std::shared_ptr<const Sound> sound = decode(file, extension, problem);
    CHECK(!sound, "there is no sound in it");
    return problem;
}

Bytes text(std::string_view content) {
    Bytes bytes;
    put(bytes, content);
    return bytes;
}

}  // namespace

USDCC_TEST(audio_decode_formats) {
    for (const char* name : {"burst_48000.mp3", "burst_44100.mp3", "burst_48000.flac", "burst_44100.flac"}) {
        const std::string file = name;
        checkBurst(sample(file), file.ends_with("mp3") ? "mp3" : "flac", file);
    }
    checkBurst(burstWav(48000), "wav", "a WAV");
    checkBurst(burstWav(48000, 1), "wav", "one channel, on both sides", 1.0);
    checkBurst(burstWav(48000, 2, 8), "wav", "8 bits");
    checkBurst(burstWav(48000, 2, 24), "wav", "24 bits");
    checkBurst(burstWav(48000, 2, 32), "wav", "32 bits");
}

// AAC through the system's decoder: from FFmpeg, from Apple's encoder, which writes its padding
// down in another way, and with one channel.
USDCC_TEST(audio_decode_m4a) {
    for (const char* name : {"burst_48000.m4a", "burst_44100.m4a", "burst_mono.m4a"}) {
        const Bytes file = sample(name);
        CHECK(isMp4(file), "%s is there", name);
        if constexpr (kSystemDecodesM4a) {
            checkBurst(file, "m4a", name, std::string_view(name) == "burst_mono.m4a" ? 1.0 : 0.5);
        } else {
            CHECK(problemOf(file, "m4a") == "M4A can't be decoded. Convert it to MP3, WAV or FLAC.", "%s: no decoder here", name);
        }
    }
    if constexpr (kSystemDecodesM4a) checkBurst(sample("burst_48000.m4a"), "mp3", "an M4A called .mp3");
}

USDCC_TEST(audio_mp4_padding) {
    const auto says = [](const char* name, double start) {
        const std::optional<HeardPart> part = heardPart(sample(name));
        CHECK(part && std::abs(part->start - start) < 1e-6 && std::abs(part->length - 1.0) < 1e-6, "%s: a second from %g on (%g, %g)", name, start,
              part ? part->start : -1.0, part ? part->length : -1.0);
    };
    says("burst_48000.m4a", 1024.0 / 48000.0);
    says("burst_44100.m4a", 2112.0 / 44100.0);

    // What decoders give: everything, without what is in front, and as it should be.
    const HeardPart part{0.02, 0.1};
    for (const auto& [before, behind] : {std::pair{960, 300}, {0, 300}, {0, 0}, {960, 0}}) {
        std::vector<std::int16_t> stereo(static_cast<std::size_t>(before) * 2, 1);
        stereo.insert(stereo.end(), 4800 * 2, 2);
        stereo.insert(stereo.end(), static_cast<std::size_t>(behind) * 2, 3);
        takePaddingOff(stereo, 48000, part);
        CHECK(stereo.size() == 4800 * 2 && std::ranges::all_of(stereo, [](std::int16_t value) { return value == 2; }), "%d in front, %d behind",
              before, behind);
    }
    std::vector<std::int16_t> few(1000, 2);
    takePaddingOff(few, 48000, part);
    CHECK(few.size() == 1000, "less than there should be: as it is");

    // Whatever is in the file, reading it ends, inside of it.
    std::uint32_t random = 1;
    for (const char* name : {"burst_48000.m4a", "burst_44100.m4a"}) {
        const Bytes whole = sample(name);
        for (int i = 0; i < 2000; ++i) {
            Bytes bytes = whole;
            for (int k = 0; k < 4; ++k) {
                random = random * 1664525U + 1013904223U;
                bytes[(random >> 8) % bytes.size()] = static_cast<std::byte>(random & 0xff);
            }
            if (i % 2 == 0) bytes.resize((random >> 8) % bytes.size());
            std::vector<std::int16_t> stereo(2000, 1);
            if (const std::optional<HeardPart> found = heardPart(bytes)) takePaddingOff(stereo, 48000, *found);
            CHECK(stereo.size() <= 2000, "damaged at random");
        }
    }
}

USDCC_TEST(audio_decode_rates) {
    for (const std::uint32_t rate : {8000U, 11025U, 22050U, 32000U, 44056U, 44100U, 88200U, 96000U, 192000U}) {
        checkBurst(burstWav(rate), "wav", std::to_string(rate) + " Hz");
    }
}

USDCC_TEST(audio_decode_exact_at_48_khz) {
    const Bytes file = wav(48000, 2, 16, 5000, [](std::uint32_t frame, std::uint32_t channel) {
        return (channel == 0 ? 1.0 : -1.0) * (frame + 1) / 32767.0;
    });
    std::string problem;
    const std::shared_ptr<const Sound> sound = decode(file, "wav", problem);
    CHECK(sound && sound->frames() == 5000, "every frame: %s", problem.c_str());
    if (!sound) return;
    int wrong = 0;
    for (int n = 0; n < 5000; ++n) wrong += sound->samples[n * 2] != n + 1 || sound->samples[n * 2 + 1] != -(n + 1);
    CHECK(wrong == 0, "as it is in the file: %d differ", wrong);
}

USDCC_TEST(audio_decode_resampled_tones) {
    // Tones over the whole of what is heard, whole periods in the file, against the same at 48 kHz.
    for (const std::uint32_t rate : {22050U, 44100U, 96000U}) {
        for (const double hertz : {100.0, 5000.0, 10000.0, 17000.0}) {
            if (hertz > rate * 0.4) continue;
            const auto tone = [hertz](double time) { return 0.5 * std::sin(2.0 * std::numbers::pi * hertz * time); };
            const Bytes file = wav(rate, 1, 16, rate / 2, [&](std::uint32_t frame, std::uint32_t) { return tone(static_cast<double>(frame) / rate); });
            std::string problem;
            const std::shared_ptr<const Sound> sound = decode(file, "wav", problem);
            CHECK(sound && sound->frames() == kSampleRate / 2, "half a second: %s", problem.c_str());
            if (!sound) continue;
            // Away from the ends, past which the file has nothing to go by.
            double worst = 0.0;
            for (std::size_t n = 500; n < 23500; ++n) {
                worst = std::max(worst, std::abs(sound->samples[n * 2] / 32768.0 - tone(static_cast<double>(n) / kSampleRate)));
            }
            CHECK(worst < 0.001, "%g Hz from %u: off by up to %g", hertz, rate, worst);
        }
    }
    // Going down, what 48 kHz can't hold is left out, not folded back into what is heard.
    const Bytes high = wav(96000, 1, 16, 48000, [](std::uint32_t frame, std::uint32_t) { return 0.5 * std::sin(std::numbers::pi * 2.0 * 35000.0 * frame / 96000.0); });
    std::string problem;
    const std::shared_ptr<const Sound> sound = decode(high, "wav", problem);
    CHECK(sound != nullptr, "%s", problem.c_str());
    if (!sound) return;
    int loudest = 0;
    for (std::size_t n = 500; n < 23500; ++n) loudest = std::max(loudest, std::abs(int{sound->samples[n * 2]}));
    CHECK(loudest <= 16, "35 kHz at 96: %d left of 16384", loudest);
}

USDCC_TEST(audio_decode_holds_its_ends) {
    // A steady level is that level to the last sample: a loop of it has no dip at the seam.
    const Bytes file = wav(44100, 2, 16, 441, [](std::uint32_t, std::uint32_t channel) { return channel == 0 ? 0.5 : -0.25; });
    std::string problem;
    const std::shared_ptr<const Sound> sound = decode(file, "wav", problem);
    CHECK(sound && sound->frames() == 480, "10 ms: %s", problem.c_str());
    if (!sound) return;
    const auto [low, high] = std::minmax_element(sound->samples.begin(), sound->samples.end());
    int wrong = 0;
    for (std::size_t n = 0; n < 480; ++n) wrong += sound->samples[n * 2] != *high || sound->samples[n * 2 + 1] != *low;
    CHECK(wrong == 0 && *high == 16384 && *low == -8192, "%d differ, from %d to %d", wrong, int{*low}, int{*high});
}

USDCC_TEST(audio_decode_the_extension_is_a_hint) {
    checkBurst(burstWav(48000), "", "no extension");
    checkBurst(burstWav(48000), ".WAV", "a dot and capitals");
    checkBurst(burstWav(48000), "mp3", "a WAV called .mp3");
    checkBurst(sample("burst_48000.mp3"), "wav", "an MP3 called .wav");
    checkBurst(sample("burst_48000.flac"), "m4a", "a FLAC called .m4a");
}

USDCC_TEST(audio_decode_problems) {
    const std::string damaged =
        kSystemDecodesM4a ? "The file is damaged, or not a WAV, MP3, FLAC or M4A file." : "The file is damaged, or not a WAV, MP3 or FLAC file.";
    CHECK(problemOf({}, "wav") == "The file is empty.", "an empty file");
    const std::string prose = "This is a text file, and nothing in it sounds. ";
    std::string longer;
    for (int i = 0; i < 2000; ++i) longer += prose;
    for (const char* extension : {"wav", "mp3", "flac", ""}) {
        CHECK(problemOf(text(prose), extension) == damaged, "a short text as .%s", extension);
        CHECK(problemOf(text(longer), extension) == damaged, "a long text as .%s", extension);
    }
    CHECK(problemOf(text(longer), "ogg") == "OGG can't be decoded. Convert it to MP3, WAV or FLAC.", "a format there is no decoder for");
    if constexpr (kSystemDecodesM4a) {
        CHECK(problemOf(text(longer), "m4a") == damaged, "a text as .m4a");
        Bytes hollow = sample("burst_48000.m4a");
        std::fill(hollow.begin() + 16, hollow.end(), std::byte{0x55});
        CHECK(problemOf(hollow, "m4a").starts_with("The file is damaged, protected"), "an M4A, overwritten");
    }

    // The first bytes gone, or overwritten.
    for (const char* name : {"burst_48000.flac", "burst_48000.mp3"}) {
        const std::string file = name;
        Bytes bytes = sample(file);
        CHECK(bytes.size() > 5000, "%s is there", name);
        std::fill(bytes.begin(), bytes.end(), std::byte{0x55});
        CHECK(problemOf(bytes, file.ends_with("mp3") ? "mp3" : "flac") == damaged, "%s, overwritten", name);
    }
    Bytes header = burstWav(48000);
    header.resize(20);
    CHECK(problemOf(header, "wav") == damaged, "a WAV cut off in its header");
    header = burstWav(48000);
    header.resize(44);
    CHECK(!problemOf(header, "wav").empty(), "a WAV with its header only");

    CHECK(problemOf(burstWav(1000), "wav") == "Its sample rate of 1000 Hz can't be played.", "a rate too low");
}

USDCC_TEST(audio_decode_cut_short) {
    // What a copy that stopped in the middle leaves: it plays as far as it goes.
    Bytes file = burstWav(48000);
    file.resize(44 + 30000 * 4);
    std::string problem;
    std::shared_ptr<const Sound> sound = decode(file, "wav", problem);
    CHECK(sound && sound->frames() == 30000 && std::abs(findBurst(*sound, 0).late) <= 0.1, "a WAV: %s", problem.c_str());
    for (const char* name : {"burst_48000.flac", "burst_48000.mp3"}) {
        const std::string encoded = name;
        file = sample(encoded);
        // A FLAC of silence is a few bytes a block, after 8 KB of padding.
        file.resize(encoded.ends_with("mp3") ? file.size() * 3 / 4 : file.size() - 50);
        sound = decode(file, encoded.ends_with("mp3") ? "mp3" : "flac", problem);
        CHECK(sound && sound->frames() > 12400 && sound->frames() < kSampleRate && std::abs(findBurst(*sound, 0).late) <= 0.1, "%s: %s",
              name, problem.c_str());
    }
}

USDCC_TEST(audio_decode_too_long) {
    // 8 kHz, one channel, 8 bits: the smallest file there is of half an hour.
    const std::uint32_t frames = 8000U * 60 * kLongestMinutes;
    const auto silence = [](std::uint32_t, std::uint32_t) { return 0.0; };
    CHECK(problemOf(wav(8000, 1, 8, frames + 1, silence), "wav") == "It is longer than 30 minutes.", "a sample over");
}

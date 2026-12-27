#include "usdcc/audio/peaks.h"
#include "usdcc/audio/sound.h"

#include "resample.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace usdcc::audio {
namespace {

// The rates a file may have. miniaudio reads any number that is in the header.
constexpr ma_uint32 kLowestRate = 8000;
constexpr ma_uint32 kHighestRate = 384000;

// Closes the decoder with the scope.
struct OpenDecoder {
    ma_decoder decoder{};
    bool open = false;

    OpenDecoder() = default;
    OpenDecoder(const OpenDecoder&) = delete;
    OpenDecoder& operator=(const OpenDecoder&) = delete;
    ~OpenDecoder() {
        if (open) ma_decoder_uninit(&decoder);
    }
};

std::string upperCase(std::string_view extension) {
    if (extension.starts_with('.')) extension.remove_prefix(1);
    std::string upper(extension);
    for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return upper;
}

ma_encoding_format formatOf(const std::string& extension) {
    if (extension == "WAV") return ma_encoding_format_wav;
    if (extension == "MP3") return ma_encoding_format_mp3;
    if (extension == "FLAC") return ma_encoding_format_flac;
    return ma_encoding_format_unknown;
}

}  // namespace

std::shared_ptr<const Sound> decode(std::span<const std::byte> file, std::string_view extension, std::string& problem) {
    problem.clear();
    if (file.empty()) {
        problem = "The file is empty.";
        return nullptr;
    }

    // Stereo, at the file's own rate: resampled() does the rest.
    ma_decoder_config config = ma_decoder_config_init(ma_format_s16, 2, 0);
    const std::string type = upperCase(extension);
    config.encodingFormat = formatOf(type);
    OpenDecoder opened;
    ma_result result = ma_decoder_init_memory(file.data(), file.size(), &config, &opened.decoder);
    if (result != MA_SUCCESS && config.encodingFormat != ma_encoding_format_unknown) {
        // Not what its name says: any of the others.
        config.encodingFormat = ma_encoding_format_unknown;
        result = ma_decoder_init_memory(file.data(), file.size(), &config, &opened.decoder);
    }
    if (result != MA_SUCCESS) {
        if (!type.empty() && formatOf(type) == ma_encoding_format_unknown) {
            problem = type + " can't be decoded. Convert it to MP3, WAV or FLAC.";
        } else {
            problem = "The file is damaged, or not a WAV, MP3 or FLAC file.";
        }
        return nullptr;
    }
    opened.open = true;

    const ma_uint32 rate = opened.decoder.outputSampleRate;
    if (rate < kLowestRate || rate > kHighestRate) {
        problem = "Its sample rate of " + std::to_string(rate) + " Hz can't be played.";
        return nullptr;
    }

    // Read until there is no more: the length in the header can be missing or wrong.
    const std::size_t longest = std::size_t{kLongestMinutes} * 60 * rate;
    std::vector<std::int16_t> samples;
    std::array<std::int16_t, 2 * 4096> block{};
    for (;;) {
        ma_uint64 read = 0;
        result = ma_decoder_read_pcm_frames(&opened.decoder, block.data(), block.size() / 2, &read);
        samples.insert(samples.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(read * 2));
        if (samples.size() / 2 > longest) {
            problem = "It is longer than " + std::to_string(kLongestMinutes) + " minutes.";
            return nullptr;
        }
        if (result != MA_SUCCESS || read == 0) break;
    }
    if (samples.empty()) {
        problem = "The file has no sound in it, or is damaged.";
        return nullptr;
    }

    auto sound = std::make_shared<Sound>();
    sound->samples = resampled(std::move(samples), rate);
    sound->samples.shrink_to_fit();
    sound->peaks = peaksOf(sound->samples);
    return sound;
}

}  // namespace usdcc::audio

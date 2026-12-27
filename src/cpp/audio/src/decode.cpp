#include "usdcc/audio/peaks.h"
#include "usdcc/audio/sound.h"

#include "mp4.h"
#include "resample.h"
#include "system_decoder.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

std::string cannotPlayRate(std::uint32_t rate) { return "Its sample rate of " + std::to_string(rate) + " Hz can't be played."; }
std::string tooLong() { return "It is longer than " + std::to_string(kLongestMinutes) + " minutes."; }

std::shared_ptr<const Sound> finished(std::vector<std::int16_t> samples, std::uint32_t rate) {
    auto sound = std::make_shared<Sound>();
    sound->samples = resampled(std::move(samples), rate);
    sound->samples.shrink_to_fit();
    sound->peaks = peaksOf(sound->samples);
    return sound;
}

// `type` is the extension, in capitals.
std::shared_ptr<const Sound> decodeMp4(std::span<const std::byte> file, const std::string& type, std::string& problem) {
    const std::string name = type.empty() ? "M4A" : type;
    if constexpr (!kSystemDecodesM4a) {
        problem = name + " can't be decoded. Convert it to MP3, WAV or FLAC.";
        return nullptr;
    }
    Decoded decoded;
    if (!decodeWithSystem(file, kLongestMinutes * 60.0 + 1.0, decoded, problem)) {
        if (problem.empty()) problem = "The file is damaged, protected, or has no sound that can be decoded. Convert it to MP3, WAV or FLAC.";
        return nullptr;
    }
    if (decoded.channels > 2) {
        problem = name + " with " + std::to_string(decoded.channels) + " channels can't be decoded. Convert it to stereo.";
        return nullptr;
    }
    if (decoded.rate < kLowestRate || decoded.rate > kHighestRate) {
        problem = cannotPlayRate(decoded.rate);
        return nullptr;
    }
    std::vector<std::int16_t> stereo = std::move(decoded.samples);
    if (decoded.channels == 1) {
        const std::size_t frames = stereo.size();
        stereo.resize(frames * 2);
        for (std::size_t i = frames; i-- > 0;) stereo[i * 2] = stereo[i * 2 + 1] = stereo[i];
    }
    if (const std::optional<HeardPart> part = heardPart(file)) takePaddingOff(stereo, decoded.rate, *part);
    if (stereo.size() / 2 > std::size_t{kLongestMinutes} * 60 * decoded.rate) {
        problem = tooLong();
        return nullptr;
    }
    if (stereo.empty()) {
        problem = "The file has no sound in it, or is damaged.";
        return nullptr;
    }
    return finished(std::move(stereo), decoded.rate);
}

}  // namespace

std::shared_ptr<const Sound> decode(std::span<const std::byte> file, std::string_view extension, std::string& problem) {
    problem.clear();
    if (file.empty()) {
        problem = "The file is empty.";
        return nullptr;
    }

    const std::string type = upperCase(extension);
    // First: in one of these, miniaudio can find what looks like an MP3.
    if (isMp4(file)) return decodeMp4(file, type, problem);

    // Stereo, at the file's own rate: resampled() does the rest.
    ma_decoder_config config = ma_decoder_config_init(ma_format_s16, 2, 0);
    config.encodingFormat = formatOf(type);
    OpenDecoder opened;
    ma_result result = ma_decoder_init_memory(file.data(), file.size(), &config, &opened.decoder);
    if (result != MA_SUCCESS && config.encodingFormat != ma_encoding_format_unknown) {
        // Not what its name says: any of the others.
        config.encodingFormat = ma_encoding_format_unknown;
        result = ma_decoder_init_memory(file.data(), file.size(), &config, &opened.decoder);
    }
    if (result != MA_SUCCESS) {
        const bool known = formatOf(type) != ma_encoding_format_unknown || (kSystemDecodesM4a && type == "M4A");
        if (!type.empty() && !known) {
            problem = type + " can't be decoded. Convert it to MP3, WAV or FLAC.";
        } else {
            problem = kSystemDecodesM4a ? "The file is damaged, or not a WAV, MP3, FLAC or M4A file."
                                        : "The file is damaged, or not a WAV, MP3 or FLAC file.";
        }
        return nullptr;
    }
    opened.open = true;

    const ma_uint32 rate = opened.decoder.outputSampleRate;
    if (rate < kLowestRate || rate > kHighestRate) {
        problem = cannotPlayRate(rate);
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
            problem = tooLong();
            return nullptr;
        }
        if (result != MA_SUCCESS || read == 0) break;
    }
    if (samples.empty()) {
        problem = "The file has no sound in it, or is damaged.";
        return nullptr;
    }

    return finished(std::move(samples), rate);
}

}  // namespace usdcc::audio

#pragma once

// What an MP4 file says about its sound, which is all this reads of one: the systems' decoders do
// the rest (system_decoder.h).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace usdcc::audio {

// Whether it is an MP4 file, as an .m4a is.
bool isMp4(std::span<const std::byte> file);

// The part of the decoded sound that was there before encoding, in seconds. An encoder puts a
// few hundredths of a second in front, and fills the last block up.
struct HeardPart {
    double start = 0.0;
    double length = 0.0;
};

// From the edit list, as most encoders write it, or from iTunes' own tag, as Apple's do. Nothing
// when the file has neither, or is edited in a way that isn't padding.
std::optional<HeardPart> heardPart(std::span<const std::byte> file);

// Takes the padding off what a decoder made of the file. Some do so themselves, in front or at
// both ends: that is told by how much there is.
void takePaddingOff(std::vector<std::int16_t>& stereo, std::uint32_t rate, const HeardPart& part);

}  // namespace usdcc::audio

// Linux: no decoder of the system's that can be counted on (docs/in-progress/AUDIO.md §4.1).

#include "system_decoder.h"

namespace usdcc::audio {

bool decodeWithSystem(std::span<const std::byte> /*file*/, double /*longestSeconds*/, Decoded& /*decoded*/, std::string& /*problem*/) {
    return false;
}

}  // namespace usdcc::audio

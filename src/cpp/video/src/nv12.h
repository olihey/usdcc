#pragma once

// The picture as an encoder takes it: brightness for each pixel, then color for each four.

#include "usdcc/video/writer.h"

#include <cstddef>
#include <cstdint>

namespace usdcc::video {

constexpr std::size_t nv12Size(int width, int height) {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3 / 2;
}

// BT.709 in video range, as the files say. `to` has room for nv12Size().
void toNv12(const Picture& picture, int width, int height, std::uint8_t* to);

}  // namespace usdcc::video

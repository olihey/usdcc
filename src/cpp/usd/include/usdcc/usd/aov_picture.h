#pragma once

// An AOV's data as a picture for the viewport (docs/done/VIEWPORT_DISPLAY.md §8): depth from black
// at the nearest surface to white at the farthest, an id as a color of its own, a normal's -1..1 as
// 0..1, and anything else as it is. Where the renderer hit nothing it's transparent.

#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/types.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace usdcc::usd {

// `width` x `height` RGBA pixels, 8 bits a channel, rows in the data's order. `data` is a render
// buffer's, mapped: pixels of `format` without gaps. `primIds`, one a pixel if given, says where
// something was hit: the data of a pixel whose id is below 0 isn't shown. Empty for a format it
// can't read.
std::vector<std::uint8_t> aovPicture(const PXR_NS::TfToken& aov, PXR_NS::HdFormat format, const void* data,
                                     std::size_t width, std::size_t height,
                                     const std::int32_t* primIds = nullptr);

}  // namespace usdcc::usd

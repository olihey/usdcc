#pragma once

// Lines in mirrors, from a layer that draws them over a renderer's picture
// (docs/in-progress/VIEWPORT_LAYERS.md §3.1): a line there hides what the mirror reflects and
// nothing else, so it is taken out of that light, in the renderer's own linear color and before
// the view transform. Laid over the finished picture it would darken the mirror's own color and
// glow as well.

#include "usdcc/core/export.h"

#include <pxr/imaging/hd/types.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace usdcc::usd {

// How much of each pixel is covered by lines in mirrors, 0 to 1, rows as render buffers have
// them. Without any coverage no mirror in view shows a line.
struct MirrorLines {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<float> coverage;
    bool operator==(const MirrorLines&) const = default;
};

// Those of one layer, at the layer's opacity.
struct MirrorLinesLayer {
    std::shared_ptr<const MirrorLines> lines;
    float opacity = 1.0f;
    bool operator==(const MirrorLinesLayer&) const = default;  // the same ones, not equal ones
};

// The coverage in the alpha of a picture of `format`, four halves or floats. None for another.
USDCC_USD_UI_API MirrorLines mirrorLinesOf(PXR_NS::HdFormat format, const void* data, std::size_t width, std::size_t height);

// Takes the lines out of `color`, premultiplied and linear. `reflected` is the part of it that came
// by a mirror, with the picture's coverage in its alpha. Where that is 0 the renderer doesn't know
// yet (usdcc Render while the camera moves), and half of the color goes. Both are four halves or
// floats. False, with nothing done, for another format. `layers` needn't have the picture's size.
USDCC_USD_UI_API bool takeMirrorLines(PXR_NS::HdFormat colorFormat, void* color, PXR_NS::HdFormat reflectedFormat,
                                      const void* reflected, std::size_t width, std::size_t height,
                                      const std::vector<MirrorLinesLayer>& layers);

}  // namespace usdcc::usd

#pragma once

// Which pixels of a renderer's frame show something selected, from the ids it renders
// (docs/done/VIEWPORT_SELECTION.md §3). The selection's lines are drawn from Storm's surfaces,
// and a renderer's own can differ from those: a subdivision surface it draws smooth is in
// front of the coarse one in places, and the lines there would count as hidden.

#include "usdcc/core/export.h"

#include <pxr/base/vt/array.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace usdcc::usd {

// 255 where a pixel shows something selected, 0 elsewhere, rows as render buffers have them.
// Without any, none does.
struct SelectedPixels {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<std::uint8_t> shown;
    bool operator==(const SelectedPixels&) const = default;
};

// Those of a frame with the ids `primIds`, `instanceIds` and `elementIds`, one a pixel, the
// last two null for a renderer without them. `offsets` is Hydra's selection as
// HdxSelectionTracker::GetSelectionOffsetBuffer() lays it out, which is read as
// HdxColorizeSelectionTask reads it: a prim, one of its instances, or one of its faces.
USDCC_USD_UI_API SelectedPixels selectedPixelsOf(const PXR_NS::VtIntArray& offsets, const std::int32_t* primIds,
                                                 const std::int32_t* instanceIds, const std::int32_t* elementIds,
                                                 std::size_t width, std::size_t height);

}  // namespace usdcc::usd

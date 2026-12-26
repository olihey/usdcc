// An AOV's data as the picture the viewport shows (docs/done/VIEWPORT_DISPLAY.md §8).

#include "test_harness.h"

#include "usdcc/usd/aov_picture.h"

#include <pxr/imaging/hd/tokens.h>

#include <cstdint>
#include <vector>

using PXR_NS::HdAovTokens;
using usdcc::usd::aovPicture;

namespace {
std::vector<int> pixel(const std::vector<std::uint8_t>& picture, std::size_t index) {
    if (picture.size() < (index + 1) * 4) return {};
    return {picture[index * 4], picture[index * 4 + 1], picture[index * 4 + 2], picture[index * 4 + 3]};
}
const std::vector<int> kNothing{0, 0, 0, 0};
}  // namespace

USDCC_TEST(aov_picture_depth) {
    // Both values a renderer leaves where it hit nothing: neither is in the range.
    const std::vector<float> depth{0.90f, 0.95f, 1.0f, 0.0f};
    const auto picture = aovPicture(HdAovTokens->depth, PXR_NS::HdFormatFloat32, depth.data(), 2, 2);
    CHECK((pixel(picture, 0) == std::vector<int>{0, 0, 0, 255}), "the nearest is black");
    CHECK((pixel(picture, 1) == std::vector<int>{255, 255, 255, 255}), "the farthest is white");
    CHECK(pixel(picture, 2) == kNothing && pixel(picture, 3) == kNothing, "nothing hit is transparent");
    // A depth left over where the ids say nothing is hit: not shown, nor in the range.
    const std::vector<float> stale{0.10f, 0.90f, 0.95f};
    const std::vector<std::int32_t> ids{-1, 0, 4};
    const auto masked = aovPicture(HdAovTokens->depth, PXR_NS::HdFormatFloat32, stale.data(), 3, 1, ids.data());
    CHECK(pixel(masked, 0) == kNothing && (pixel(masked, 1) == std::vector<int>{0, 0, 0, 255}), "masked by the ids");
    const std::vector<float> flat{0.5f, 0.5f};
    CHECK((pixel(aovPicture(HdAovTokens->depth, PXR_NS::HdFormatFloat32, flat.data(), 2, 1), 0) ==
           std::vector<int>{128, 128, 128, 255}),
          "one depth everywhere is grey");
}

USDCC_TEST(aov_picture_ids) {
    const std::vector<std::int32_t> ids{-1, 0, 1, 1};
    const auto picture = aovPicture(HdAovTokens->primId, PXR_NS::HdFormatInt32, ids.data(), 4, 1);
    CHECK(pixel(picture, 0) == kNothing, "no prim is transparent");
    CHECK(pixel(picture, 1) != pixel(picture, 2) && pixel(picture, 2) == pixel(picture, 3), "a color for each prim");
    CHECK(pixel(picture, 1)[3] == 255, "prim 0 is a prim");
    CHECK(aovPicture(HdAovTokens->primId, PXR_NS::HdFormatFloat32, ids.data(), 4, 1).empty(), "ids are integers");
}

USDCC_TEST(aov_picture_vectors) {
    const std::vector<float> normals{0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f};
    const auto picture = aovPicture(HdAovTokens->normal, PXR_NS::HdFormatFloat32Vec3, normals.data(), 2, 1);
    CHECK(pixel(picture, 0) == kNothing, "no normal is transparent");
    CHECK((pixel(picture, 1) == std::vector<int>{0, 128, 255, 255}), "-1..1 as 0..1");
    const std::vector<std::uint8_t> eye{51, 0, 255, 255};
    CHECK((pixel(aovPicture(HdAovTokens->Neye, PXR_NS::HdFormatUNorm8Vec4, eye.data(), 1, 1), 0) ==
           std::vector<int>{51, 0, 255, 255}),
          "Storm's, unsigned, as it is");
    CHECK(aovPicture(HdAovTokens->normal, PXR_NS::HdFormatFloat32Vec3, nullptr, 2, 1).empty(), "no data, no picture");
}

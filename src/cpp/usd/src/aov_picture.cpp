#include "usdcc/usd/aov_picture.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/work/loops.h>
#include <pxr/base/work/reduce.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/tokens.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace usdcc::usd {

namespace {

using Pixel = std::array<std::uint8_t, 4>;
constexpr Pixel kNothing{0, 0, 0, 0};

std::uint8_t toByte(float value) {
    // The comparison is false for a NaN too.
    if (!(value > 0.0f)) return 0;
    return static_cast<std::uint8_t>(std::lround(std::min(value, 1.0f) * 255.0f));
}

template <typename T>
T read(const std::byte* from) {
    T value{};
    std::memcpy(&value, from, sizeof(T));
    return value;
}

// One component as a number; a normalized format's as 0..1 or -1..1.
float component(PXR_NS::HdFormat format, const std::byte* from) {
    switch (format) {
        case PXR_NS::HdFormatUNorm8: return static_cast<float>(read<std::uint8_t>(from)) / 255.0f;
        case PXR_NS::HdFormatSNorm8: return std::max(-1.0f, static_cast<float>(read<std::int8_t>(from)) / 127.0f);
        case PXR_NS::HdFormatFloat16: return static_cast<float>(read<PXR_NS::GfHalf>(from));
        case PXR_NS::HdFormatFloat32: return read<float>(from);
        case PXR_NS::HdFormatInt16: return static_cast<float>(read<std::int16_t>(from));
        case PXR_NS::HdFormatUInt16: return static_cast<float>(read<std::uint16_t>(from));
        case PXR_NS::HdFormatInt32: return static_cast<float>(read<std::int32_t>(from));
        default: return 0.0f;
    }
}

bool readable(PXR_NS::HdFormat component) {
    switch (component) {
        case PXR_NS::HdFormatUNorm8:
        case PXR_NS::HdFormatSNorm8:
        case PXR_NS::HdFormatFloat16:
        case PXR_NS::HdFormatFloat32:
        case PXR_NS::HdFormatInt16:
        case PXR_NS::HdFormatUInt16:
        case PXR_NS::HdFormatInt32: return true;
        default: return false;
    }
}

// A renderer leaves 1 (the far plane) or 0 where it hit nothing.
bool isSurfaceDepth(float depth) { return depth > 0.0f && depth < 1.0f; }

// Neighbouring ids in colors far apart, none of them near black. Below 0 is no prim.
Pixel idColor(std::int32_t id) {
    if (id < 0) return kNothing;
    auto hash = static_cast<std::uint32_t>(id) + 1u;
    hash = (hash ^ (hash >> 16)) * 0x45d9f3bu;
    hash = (hash ^ (hash >> 16)) * 0x45d9f3bu;
    hash ^= hash >> 16;
    const auto channel = [hash](int shift) { return static_cast<std::uint8_t>(64 + ((hash >> shift) & 0xffu) * 3 / 4); };
    return {channel(0), channel(8), channel(16), 255};
}

bool isIdAov(const PXR_NS::TfToken& aov) {
    const auto& tokens = PXR_NS::HdAovTokens;
    return aov == tokens->primId || aov == tokens->instanceId || aov == tokens->elementId || aov == tokens->edgeId ||
           aov == tokens->pointId;
}

}  // namespace

std::vector<std::uint8_t> aovPicture(const PXR_NS::TfToken& aov, PXR_NS::HdFormat format, const void* data,
                                     std::size_t width, std::size_t height,
                                     const std::int32_t* primIds) {
    const std::size_t count = width * height;
    if (!data || count == 0) return {};
    const auto* const bytes = static_cast<const std::byte*>(data);
    const std::size_t stride = PXR_NS::HdDataSizeOfFormat(format);

    const auto isHit = [primIds](std::size_t i) { return !primIds || primIds[i] >= 0; };
    std::vector<std::uint8_t> picture;
    const auto fill = [&](auto&& pixelOf) {
        picture.resize(count * 4);
        PXR_NS::WorkParallelForN(count, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const Pixel pixel = isHit(i) ? pixelOf(bytes + i * stride) : kNothing;
                std::copy(pixel.begin(), pixel.end(), picture.begin() + static_cast<std::ptrdiff_t>(i * 4));
            }
        });
    };

    if (isIdAov(aov)) {
        if (format != PXR_NS::HdFormatInt32) return {};
        fill([](const std::byte* from) { return idColor(read<std::int32_t>(from)); });
        return picture;
    }

    if (PXR_NS::HdAovHasDepthSemantic(aov) || PXR_NS::HdAovHasDepthStencilSemantic(aov)) {
        // With a stencil, the depth comes first.
        if (format != PXR_NS::HdFormatFloat32 && format != PXR_NS::HdFormatFloat32UInt8) return {};
        using Range = std::pair<float, float>;
        const Range none{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
        const Range range = PXR_NS::WorkParallelReduceN(
            none, count,
            [&](std::size_t begin, std::size_t end, Range found) {
                for (std::size_t i = begin; i < end; ++i) {
                    const float depth = read<float>(bytes + i * stride);
                    if (!isHit(i) || !isSurfaceDepth(depth)) continue;
                    found = {std::min(found.first, depth), std::max(found.second, depth)};
                }
                return found;
            },
            [](const Range& a, const Range& b) { return Range{std::min(a.first, b.first), std::max(a.second, b.second)}; });
        const float span = range.second - range.first;
        fill([&](const std::byte* from) {
            const float depth = read<float>(from);
            if (!isSurfaceDepth(depth)) return kNothing;
            const std::uint8_t grey = toByte(span > 0.0f ? (depth - range.first) / span : 0.5f);
            return Pixel{grey, grey, grey, 255};
        });
        return picture;
    }

    const PXR_NS::HdFormat type = PXR_NS::HdGetComponentFormat(format);
    const std::size_t components = std::min<std::size_t>(PXR_NS::HdGetComponentCount(format), 3);
    if (!readable(type) || components == 0) return {};
    const std::size_t size = PXR_NS::HdDataSizeOfFormat(type);
    // An unsigned format holds no negative half to move up.
    const bool isNormal = (aov == PXR_NS::HdAovTokens->normal || aov == PXR_NS::HdAovTokens->Neye) &&
                          type != PXR_NS::HdFormatUNorm8;
    fill([&](const std::byte* from) {
        std::array<float, 3> value{};
        for (std::size_t c = 0; c < components; ++c) value[c] = component(type, from + c * size);
        if (components == 1) value[1] = value[2] = value[0];
        if (value[0] == 0.0f && value[1] == 0.0f && value[2] == 0.0f) return kNothing;
        if (isNormal) {
            for (float& v : value) v = 0.5f * v + 0.5f;
        }
        return Pixel{toByte(value[0]), toByte(value[1]), toByte(value[2]), 255};
    });
    return picture;
}

}  // namespace usdcc::usd

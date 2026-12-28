#include "mirror_lines.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/work/loops.h>

#include <algorithm>
#include <atomic>
#include <type_traits>
#include <utility>

namespace usdcc::usd {

namespace {

// What a line takes of a color whose reflected part isn't known.
constexpr float kUnknownReflection = 0.5f;

// Calls `use` with the data as its type, false for a format other than the two.
template <typename Data, typename Use>
bool asFourNumbers(PXR_NS::HdFormat format, Data* data, Use&& use) {
    constexpr bool isConst = std::is_const_v<Data>;
    using Half = std::conditional_t<isConst, const PXR_NS::GfHalf, PXR_NS::GfHalf>;
    using Float = std::conditional_t<isConst, const float, float>;
    if (format == PXR_NS::HdFormatFloat16Vec4) {
        use(static_cast<Half*>(data));
        return true;
    }
    if (format == PXR_NS::HdFormatFloat32Vec4) {
        use(static_cast<Float*>(data));
        return true;
    }
    return false;
}

// The coverage at the middle of a pixel of a picture of another size, between the four nearest.
class Coverage {
public:
    Coverage(const MirrorLinesLayer& layer, std::size_t width, std::size_t height)
        : m_lines(*layer.lines), m_opacity(std::clamp(layer.opacity, 0.0f, 1.0f)), m_same(m_lines.width == width && m_lines.height == height), m_scaleX(static_cast<float>(m_lines.width) / static_cast<float>(width)), m_scaleY(static_cast<float>(m_lines.height) / static_cast<float>(height)), m_width(width) {}

    float at(std::size_t x, std::size_t y) const {
        if (m_same) return m_opacity * m_lines.coverage[y * m_width + x];
        const auto split = [](std::size_t pixel, float scale, std::size_t size, std::size_t& low, std::size_t& high) {
            const float place = std::max((static_cast<float>(pixel) + 0.5f) * scale - 0.5f, 0.0f);
            low = std::min(static_cast<std::size_t>(place), size - 1);
            high = std::min(low + 1, size - 1);
            return std::min(place - static_cast<float>(low), 1.0f);
        };
        std::size_t left = 0, right = 0, below = 0, above = 0;
        const float u = split(x, m_scaleX, m_lines.width, left, right);
        const float v = split(y, m_scaleY, m_lines.height, below, above);
        const auto row = [&](std::size_t at) {
            const float* from = m_lines.coverage.data() + at * m_lines.width;
            return from[left] * (1.0f - u) + from[right] * u;
        };
        return m_opacity * (row(below) * (1.0f - v) + row(above) * v);
    }

private:
    const MirrorLines& m_lines;
    float m_opacity;
    bool m_same;
    float m_scaleX, m_scaleY;
    std::size_t m_width;
};

}  // namespace

MirrorLines mirrorLinesOf(PXR_NS::HdFormat format, const void* data, std::size_t width, std::size_t height) {
    MirrorLines lines;
    if (!data || width == 0 || height == 0) return lines;
    std::vector<float> coverage(width * height);
    std::atomic<bool> any = false;
    const bool known = asFourNumbers(format, data, [&](const auto* pixels) {
        PXR_NS::WorkParallelForN(coverage.size(), [&](std::size_t begin, std::size_t end) {
            bool found = false;
            for (std::size_t i = begin; i < end; ++i) {
                const float alpha = static_cast<float>(pixels[i * 4 + 3]);
                // The comparison is false for a NaN too.
                coverage[i] = alpha > 0.0f ? std::min(alpha, 1.0f) : 0.0f;
                found = found || coverage[i] > 0.0f;
            }
            if (found) any = true;
        });
    });
    if (!known || !any) return lines;
    return {width, height, std::move(coverage)};
}

bool takeMirrorLines(PXR_NS::HdFormat colorFormat, void* color, PXR_NS::HdFormat reflectedFormat, const void* reflected,
                     std::size_t width, std::size_t height, const std::vector<MirrorLinesLayer>& layers) {
    if (!color || !reflected || width == 0 || height == 0) return false;
    std::vector<Coverage> covers;
    for (const MirrorLinesLayer& layer : layers) {
        if (layer.lines && !layer.lines->coverage.empty()) covers.emplace_back(layer, width, height);
    }
    const auto take = [&](auto* to, const auto* light) {
        PXR_NS::WorkParallelForN(height, [&](std::size_t begin, std::size_t end) {
            for (std::size_t y = begin; y < end; ++y) {
                for (std::size_t x = 0; x < width; ++x) {
                    float open = 1.0f;
                    for (const Coverage& cover : covers) open *= 1.0f - cover.at(x, y);
                    if (open >= 1.0f) continue;
                    const std::size_t i = (y * width + x) * 4;
                    const bool known = static_cast<float>(light[i + 3]) > 0.0f;
                    for (std::size_t c = 0; c < 3; ++c) {
                        const float all = static_cast<float>(to[i + c]);
                        if (!(all > 0.0f)) continue;
                        // With noise there may be more of it than there is light.
                        float part = known ? static_cast<float>(light[i + c]) : kUnknownReflection * all;
                        part = part > 0.0f ? std::min(part, all) : 0.0f;
                        to[i + c] = all - (1.0f - open) * part;
                    }
                }
            }
        });
    };
    bool done = false;
    asFourNumbers(reflectedFormat, reflected, [&](const auto* light) {
        done = asFourNumbers(colorFormat, color, [&](auto* to) {
            if (!covers.empty()) take(to, light);
        });
    });
    return done;
}

}  // namespace usdcc::usd

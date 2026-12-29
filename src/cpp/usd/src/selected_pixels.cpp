#include "selected_pixels.h"

#include <pxr/base/work/loops.h>

#include <atomic>

namespace usdcc::usd {

namespace {

// What follows a prim's entry in the offsets: its instances, or its faces.
constexpr int kElements = 0;
constexpr int kInstances = 3;

// Hydra's selection offsets, for the selection itself: the first of its highlight modes.
class Offsets {
public:
    explicit Offsets(const PXR_NS::VtIntArray& offsets)
        : m_data(offsets.cdata()), m_size(static_cast<int>(offsets.size())) {
        // The number of modes, then where each one's entries start, 0 for a mode without any.
        if (m_size < 2 || m_data[0] < 1) return;
        const int start = m_data[1];
        if (start <= 0 || start + 1 >= m_size) return;
        m_start = start;
        m_low = m_data[start];
        m_high = m_data[start + 1];
    }

    bool empty() const { return m_start == 0 || m_high <= m_low; }

    bool selected(int prim, int instance, int element) const {
        if (prim < m_low || prim >= m_high) return false;
        // An entry is whether it is selected, and above that bit where its parts follow.
        int entry = at(m_start + 2 + prim - m_low);
        bool selected = (entry & 1) != 0;
        int next = entry >> 1;
        if (selected || next <= 0) return selected;
        if (at(next) == kInstances && inRange(next, instance)) {
            entry = at(next + 3 + instance - at(next + 1));
            selected = (entry & 1) != 0;
            next = entry >> 1;
        }
        if (next > 0 && at(next) == kElements && inRange(next, element)) {
            entry = at(next + 3 + element - at(next + 1));
            selected = selected || (entry & 1) != 0;
        }
        return selected;
    }

private:
    // 0 outside the array: an entry that selects nothing, and parts without an id.
    int at(int index) const { return index >= 0 && index < m_size ? m_data[index] : 0; }
    // Whether the parts at `list` have an entry for `id`: after their kind come their first id
    // and the one after their last.
    bool inRange(int list, int id) const { return id >= at(list + 1) && id < at(list + 2); }

    const int* m_data = nullptr;
    int m_size = 0;
    int m_start = 0;
    int m_low = 0;
    int m_high = 0;
};

}  // namespace

SelectedPixels selectedPixelsOf(const PXR_NS::VtIntArray& offsets, const std::int32_t* primIds,
                                const std::int32_t* instanceIds, const std::int32_t* elementIds, std::size_t width,
                                std::size_t height) {
    SelectedPixels pixels;
    pixels.width = width;
    pixels.height = height;
    const Offsets selection(offsets);
    if (!primIds || width == 0 || height == 0 || selection.empty()) return pixels;

    pixels.shown.assign(width * height, 0);
    std::atomic<bool> any{false};
    PXR_NS::WorkParallelForN(height, [&](std::size_t from, std::size_t to) {
        bool found = false;
        for (std::size_t y = from; y < to; ++y) {
            // Neighbours mostly show the same thing: the last answer stands for them.
            int lastPrim = -1, lastInstance = -1, lastElement = -1;
            bool last = false;
            for (std::size_t i = y * width; i < (y + 1) * width; ++i) {
                const int prim = primIds[i];
                if (prim < 0) continue;
                const int instance = instanceIds ? instanceIds[i] : -1;
                const int element = elementIds ? elementIds[i] : -1;
                if (prim != lastPrim || instance != lastInstance || element != lastElement) {
                    last = selection.selected(prim, instance, element);
                    lastPrim = prim;
                    lastInstance = instance;
                    lastElement = element;
                }
                if (last) {
                    pixels.shown[i] = 255;
                    found = true;
                }
            }
        }
        if (found) any = true;
    });
    if (!any) pixels.shown.clear();
    return pixels;
}

}  // namespace usdcc::usd

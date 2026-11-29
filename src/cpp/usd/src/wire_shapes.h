#pragma once

// Line segments in some frame of their own, with the arcs and circles wireframes are made
// of: what the collider overlay (physics_overlay.cpp) and the lights (light_gizmos.cpp)
// build their shapes from before placing them in the stage's world.

#include <pxr/base/gf/vec3d.h>

#include <cmath>
#include <utility>
#include <vector>

namespace usdcc::usd::wire {

inline constexpr double kPi = 3.14159265358979323846;

struct Lines {
    std::vector<std::pair<PXR_NS::GfVec3d, PXR_NS::GfVec3d>> segments;

    void add(const PXR_NS::GfVec3d& a, const PXR_NS::GfVec3d& b) { segments.emplace_back(a, b); }
    // An arc round `centre` in the plane of `u` and `v`, from angle `from` to `to`.
    void arc(const PXR_NS::GfVec3d& centre, const PXR_NS::GfVec3d& u, const PXR_NS::GfVec3d& v, double radius, double from,
             double to, int steps) {
        PXR_NS::GfVec3d previous = centre + radius * (std::cos(from) * u + std::sin(from) * v);
        for (int i = 1; i <= steps; ++i) {
            const double angle = from + (to - from) * i / steps;
            const PXR_NS::GfVec3d point = centre + radius * (std::cos(angle) * u + std::sin(angle) * v);
            add(previous, point);
            previous = point;
        }
    }
    void circle(const PXR_NS::GfVec3d& centre, const PXR_NS::GfVec3d& u, const PXR_NS::GfVec3d& v, double radius,
                int steps = 24) {
        arc(centre, u, v, radius, 0.0, 2.0 * kPi, steps);
    }
};

}  // namespace usdcc::usd::wire

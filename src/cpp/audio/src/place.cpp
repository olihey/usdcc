#include "usdcc/audio/place.h"

#include "usdcc/audio/sound.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace usdcc::audio {
namespace {
constexpr double kFullLevel = 1.0;  // metres
// Nearer than that it is at both ears more and more, or it would jump from one to the other as it
// goes through the camera.
constexpr double kNear = 0.2;  // metres
// The time in which a place comes 63 % nearer to what is wanted: about a frame.
constexpr double kFollows = 0.03;  // seconds
}  // namespace

Place placeAt(double x, double y, double z) {
    const double distance = std::hypot(x, y, z);
    if (!std::isfinite(distance)) return {0.0f, 0.0f};
    const double level = kFullLevel / std::max(kFullLevel, distance);
    // From 0, all left, to a quarter turn, all right: the same power together at each angle, but
    // for what is above straight ahead's.
    const double angle = (x / std::max(kNear, distance) + 1.0) * std::numbers::pi / 4.0;
    const auto side = [level](double part) { return static_cast<float>(level * std::clamp(part * std::numbers::sqrt2, 0.0, 1.0)); };
    return {side(std::cos(angle)), side(std::sin(angle))};
}

Placement::Placement(const std::vector<Place>& places) : m_wanted(places.size()), m_from(places), m_to(places) {
    for (std::size_t i = 0; i < places.size(); ++i) set(i, places[i]);
}

PlaceStep Placement::advance(std::size_t frames) {
    const auto part = static_cast<float>(1.0 - std::exp(-static_cast<double>(frames) / (kFollows * kSampleRate)));
    m_from.swap(m_to);
    for (std::size_t i = 0; i < m_to.size(); ++i) {
        const Place goal = wanted(i);
        m_to[i] = {m_from[i].left + (goal.left - m_from[i].left) * part, m_from[i].right + (goal.right - m_from[i].right) * part};
    }
    return {m_from, m_to};
}

}  // namespace usdcc::audio

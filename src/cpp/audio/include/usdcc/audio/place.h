#pragma once

// Where a sound is heard from (docs/in-progress/AUDIO.md §6): how loud it is on each side.

#include <atomic>
#include <cstddef>
#include <span>
#include <vector>

namespace usdcc::audio {

// Factors for left and right. This one leaves a track as it is.
struct Place {
    float left = 1.0f;
    float right = 1.0f;
    bool operator==(const Place&) const = default;
};

// For a sound at a place in a camera's space, in metres: x to the right, y up, the camera
// looking along -z. Half as loud at twice the distance, from one metre on. The side it is on
// stays as loud as straight ahead, the other gets quieter, down to silence.
Place placeAt(double x, double y, double z);

// The places of some tracks across a block: they move evenly from the one to the other. A track
// past the ends of these is as it is.
struct PlaceStep {
    std::span<const Place> from;
    std::span<const Place> to;
};

// The places of what a device plays: one thread sets them, the callback follows.
class Placement {
public:
    explicit Placement(const std::vector<Place>& places);

    void set(std::size_t track, Place place) { m_wanted[track].store(place, std::memory_order_relaxed); }
    Place wanted(std::size_t track) const { return m_wanted[track].load(std::memory_order_relaxed); }
    std::size_t size() const { return m_wanted.size(); }

    // For the callback: the step over its next `frames` samples, most of the way to what is
    // wanted within 0.1 s. Good until the next call.
    PlaceStep advance(std::size_t frames);

private:
    static_assert(std::atomic<Place>::is_always_lock_free);
    std::vector<std::atomic<Place>> m_wanted;
    std::vector<Place> m_from;
    std::vector<Place> m_to;
};

}  // namespace usdcc::audio

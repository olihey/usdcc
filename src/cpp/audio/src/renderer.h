#pragma once

// What the device's callback does, apart from the device: takes what to play from the UI thread
// without a lock, mixes it, and writes down where it is.

#include "usdcc/audio/device.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace usdcc::audio {

// 5 ms, over which one thing played gives way to the next.
inline constexpr std::size_t kFadeFrames = kSampleRate / 200;

class Renderer {
public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    // No callback may be running any more.
    ~Renderer();

    // For the UI thread.
    void play(std::unique_ptr<const Playing> playing);
    std::optional<Position> position() const;

    // For the device's callback: fills `stereo`, which it asks for at `now` and which is heard
    // `delay` seconds later. Allocates, frees and locks nothing.
    void render(std::span<float> stereo, SteadyTime now, double delay);

    // Lets go of what is played, while no callback runs. What play() gave since stays.
    void clear();

private:
    // What play() was given, on its way to the callback and back.
    struct Handed {
        std::unique_ptr<const Playing> playing;
        Handed* before = nullptr;  // given back before this one, in `m_done`
    };

    void report(const Position& position);
    void giveBack(Handed* handed);
    void freeDone();

    // Handed over from one thread to the other: `m_next` to the callback, `m_done` back from it,
    // the last of a list. The callback adds to that and never waits for it to be emptied, so it
    // always takes what is next.
    std::atomic<Handed*> m_next{nullptr};
    std::atomic<Handed*> m_done{nullptr};

    // The callback's own.
    Handed* m_playing = nullptr;
    std::int64_t m_sample = 0;
    std::array<float, kFadeFrames * 2> m_fading{};

    // The last report. `m_reports` is odd while one is being written.
    std::atomic<std::uint64_t> m_reports{0};
    std::atomic<std::uint64_t> m_run{0};
    std::atomic<std::int64_t> m_first{0};
    std::atomic<std::int64_t> m_asked{0};  // the steady clock's ticks
    std::atomic<double> m_delay{0.0};
};

}  // namespace usdcc::audio

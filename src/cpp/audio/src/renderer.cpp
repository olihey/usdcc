#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace usdcc::audio {
namespace {

void mixPlaying(const Playing& playing, std::int64_t from, std::span<float> stereo) {
    if (playing.length && from >= *playing.length) {
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        return;
    }
    mix(playing.tracks, playing.timeline, from, stereo, playing.places ? playing.places->advance(stereo.size() / 2) : PlaceStep{});
    for (float& value : stereo) value *= playing.volume;
    if (!playing.length) return;
    constexpr auto fade = static_cast<std::int64_t>(kFadeFrames);
    for (std::size_t i = 0; i < stereo.size() / 2; ++i) {
        const std::int64_t sample = from + static_cast<std::int64_t>(i);
        const std::int64_t toEdge = std::clamp<std::int64_t>(std::min(sample + 1, *playing.length - sample), 0, fade);
        const float part = static_cast<float>(toEdge) / static_cast<float>(fade);
        stereo[i * 2] *= part;
        stereo[i * 2 + 1] *= part;
    }
}

}  // namespace

Renderer::~Renderer() {
    clear();
    delete m_next.load();
}

void Renderer::play(std::unique_ptr<const Playing> playing) {
    auto handed = std::make_unique<Handed>();
    handed->playing = std::move(playing);
    delete m_next.exchange(handed.release(), std::memory_order_acq_rel);
    freeDone();
}

void Renderer::clear() {
    delete m_playing;
    m_playing = nullptr;
    m_sample = 0;
    freeDone();
}

void Renderer::giveBack(Handed* handed) {
    // Tried again only when freeDone() emptied the list in between.
    handed->before = m_done.load(std::memory_order_relaxed);
    while (!m_done.compare_exchange_weak(handed->before, handed, std::memory_order_release, std::memory_order_relaxed)) {
    }
}

void Renderer::freeDone() {
    const Handed* done = m_done.exchange(nullptr, std::memory_order_acquire);
    while (done) delete std::exchange(done, done->before);
}

void Renderer::render(std::span<float> stereo, SteadyTime now, double delay) {
    Handed* before = nullptr;
    std::int64_t beforeSample = 0;
    bool fadesIn = false;
    if (Handed* handed = m_next.exchange(nullptr, std::memory_order_acq_rel)) {
        const Playing& next = *handed->playing;
        before = m_playing;
        beforeSample = m_sample;
        const bool goesOn = before && before->playing->run == next.run;
        m_playing = handed;
        if (!goesOn) {
            m_sample = 0;
            if (next.began) {
                const double played = std::chrono::duration<double>(now - *next.began).count() + delay;
                m_sample = std::max<std::int64_t>(0, std::llround(played * kSampleRate));
            }
        }
        // From its first sample on it is played as it is: that may be the click someone
        // checks the picture against.
        fadesIn = goesOn || next.began.has_value();
    }

    if (!m_playing) {
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        return;
    }
    mixPlaying(*m_playing->playing, m_sample, stereo);
    if (before || fadesIn) {
        const std::size_t frames = std::min(kFadeFrames, stereo.size() / 2);
        const std::span<float> old(m_fading.data(), frames * 2);
        if (before) {
            mixPlaying(*before->playing, beforeSample, old);
        } else {
            std::fill(old.begin(), old.end(), 0.0f);
        }
        for (std::size_t i = 0; i < frames; ++i) {
            const float in = static_cast<float>(i + 1) / static_cast<float>(frames);
            for (std::size_t side = i * 2; side < i * 2 + 2; ++side) {
                const float sum = stereo[side] * (fadesIn ? in : 1.0f) + old[side] * (1.0f - in);
                stereo[side] = std::clamp(sum, -1.0f, 1.0f);
            }
        }
    }
    report({m_playing->playing->run, m_sample, now, delay});
    m_sample += static_cast<std::int64_t>(stereo.size() / 2);
    if (before) giveBack(before);
}

void Renderer::report(const Position& position) {
    // Each part is stored with release and read with acquire, so a reader that got a part of
    // this report also sees that `m_reports` has moved on.
    const std::uint64_t reports = m_reports.load(std::memory_order_relaxed);
    m_reports.store(reports + 1, std::memory_order_relaxed);
    m_run.store(position.run, std::memory_order_release);
    m_first.store(position.sample, std::memory_order_release);
    m_asked.store(position.asked.time_since_epoch().count(), std::memory_order_release);
    m_delay.store(position.delay, std::memory_order_release);
    m_reports.store(reports + 2, std::memory_order_release);
}

std::optional<Position> Renderer::position() const {
    for (;;) {
        const std::uint64_t before = m_reports.load(std::memory_order_acquire);
        if (before == 0) return std::nullopt;
        Position position;
        position.run = m_run.load(std::memory_order_acquire);
        position.sample = m_first.load(std::memory_order_acquire);
        position.asked = SteadyTime(SteadyTime::duration(m_asked.load(std::memory_order_acquire)));
        position.delay = m_delay.load(std::memory_order_acquire);
        // Written meanwhile: a few nanoseconds of the callback's, so the next try has it.
        if (before % 2 == 0 && m_reports.load(std::memory_order_relaxed) == before) return position;
    }
}

}  // namespace usdcc::audio

#pragma once

// An audio output for tests of AudioPlayback: it says where it is when the test tells it to, and
// shows what it was given.

#include "usdcc/audio/device.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

// What the test sees of the output after AudioPlayback has it.
struct Speaker {
    int made = 0;
    int opened = 0;
    int closed = 0;
    usdcc::audio::Device::State state = usdcc::audio::Device::State::Closed;
    std::string output;  // the name it was given last
    std::unique_ptr<const usdcc::audio::Playing> playing;
    // Seconds heard of the run it plays; nothing while it hasn't begun.
    std::optional<double> heard;
    std::uint64_t heardRun = 0;

    // It asks for sound, and what is heard now is `seconds` into the run it was given.
    void hears(double seconds) {
        heard = seconds;
        heardRun = playing ? playing->run : 0;
    }
    std::size_t tracks() const { return playing ? playing->tracks.size() : 0; }
};

struct MadeUpDevice : usdcc::audio::Device {
    explicit MadeUpDevice(Speaker& shown) : speaker(shown) { ++speaker.made; }
    void setOutput(const std::string& name) override { speaker.output = name; }
    void open() override {
        if (speaker.state == State::Open || speaker.state == State::Opening) return;
        ++speaker.opened;
        speaker.state = State::Opening;
    }
    void close() override {
        ++speaker.closed;
        speaker.state = State::Closed;
    }
    State state() const override { return speaker.state; }
    std::string problem() const override { return speaker.state == State::Failed ? "Made up." : ""; }
    void play(std::unique_ptr<const usdcc::audio::Playing> playing) override { speaker.playing = std::move(playing); }
    std::optional<usdcc::audio::Position> position() const override {
        if (!speaker.heard) return std::nullopt;
        return usdcc::audio::Position{speaker.heardRun, std::llround(*speaker.heard * usdcc::audio::kSampleRate),
                                      std::chrono::steady_clock::now(), 0.0};
    }
    Speaker& speaker;
};

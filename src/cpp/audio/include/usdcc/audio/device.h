#pragma once

// The audio output (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.4): plays what mix() gives, and
// says where it is, which is the clock of a playback with sound.

#include "usdcc/audio/mix.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::audio {

using SteadyTime = std::chrono::steady_clock::time_point;

// What a device plays, from the moment it takes it.
struct Playing {
    std::vector<Track> tracks;  // none: silence
    Timeline timeline;
    // Where each track is heard from, which can change while it plays. None: as they are.
    std::shared_ptr<Placement> places;
    float volume = 1.0f;
    // One with the run of the one before goes on from the same sample. A new run begins at
    // sample 0, or where it would be by now had it been heard from `began` on.
    std::uint64_t run = 0;
    std::optional<SteadyTime> began;
    // Only so many samples of it are heard, faded at both ends.
    std::optional<std::int64_t> length;
};

// Where a device is: `sample` of run `run` is the first of the block it asked for at `asked`,
// and is heard `delay` seconds after that.
struct Position {
    std::uint64_t run = 0;
    std::int64_t sample = 0;
    SteadyTime asked;
    double delay = 0.0;
};

// Used from one thread, the UI's. Nothing here waits for the hardware.
class Device {
public:
    enum class State {
        Closed,
        Opening,
        Open,
        Failed,  // it couldn't be opened, or stopped by itself: open() tries again
    };

    virtual ~Device() = default;
    // Which output to open, by its name in outputNames(): the system's own for an empty name, and
    // for one that isn't there. One that is open is closed, and what it plays goes on on the
    // other.
    virtual void setOutput(const std::string& name) = 0;
    virtual void open() = 0;
    virtual void close() = 0;
    virtual State state() const = 0;
    // Why it is Failed: a sentence for the log.
    virtual std::string problem() const = 0;
    // Replaces what is played, and frees what was. Before the device is open it is kept for then.
    virtual void play(std::unique_ptr<const Playing> playing) = 0;
    // Of the last block asked for: maybe of an earlier run, or long ago. Nothing before the first.
    virtual std::optional<Position> position() const = 0;
};

enum class Output {
    System,   // the system's default output, wherever the user moves it
    Nothing,  // a thread that asks for sound as hardware does, and drops it: for tests
};

// Opens nothing yet. Its destructor waits for the output to close.
std::unique_ptr<Device> makeDevice(Output output = Output::System);

// The outputs that are there now, each name once. Asks the system, which can take a while: for a
// worker.
std::vector<std::string> outputNames(Output output = Output::System);

}  // namespace usdcc::audio

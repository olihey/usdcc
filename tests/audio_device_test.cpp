// The audio output (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.4): what its callback plays and
// where it says it is, call by call with times made up here, then a device with a thread of its
// own and no hardware.
#include "test_harness.h"

#include "../src/cpp/audio/src/renderer.h"
#include "usdcc/audio/device.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace usdcc::audio;
using namespace std::chrono_literals;

namespace {
// A second at half of full level, on both sides.
std::shared_ptr<const Sound> steadySound() {
    auto sound = std::make_shared<Sound>();
    sound->samples.assign(std::size_t{kSampleRate} * 2, 16384);
    return sound;
}

std::unique_ptr<Playing> playing(std::uint64_t run, const std::shared_ptr<const Sound>& sound, float volume = 1.0f) {
    auto made = std::make_unique<Playing>();
    if (sound) {
        Track track;
        track.sound = sound;
        track.loops = true;
        made->tracks.push_back(track);
    }
    made->timeline.lastFrame = 1000.0;
    made->volume = volume;
    made->run = run;
    return made;
}

struct Calls {
    Renderer renderer;
    SteadyTime now{10s};
    std::vector<float> block;

    // Asks for `frames` frames, a period after the last call.
    const std::vector<float>& ask(std::size_t frames = 480, double delay = 0.0) {
        now += 10ms;
        block.assign(frames * 2, 9.0f);
        renderer.render(block, now, delay);
        return block;
    }
    float left(std::size_t frame) const { return block[frame * 2]; }
};

bool isNear(float a, float b) { return std::abs(a - b) < 1e-4f; }

bool waitFor(const std::function<bool()>& holds) {
    for (int i = 0; i < 1000; ++i) {
        if (holds()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}
}  // namespace

USDCC_TEST(audio_renderer_plays) {
    Calls calls;
    calls.ask();
    CHECK(calls.left(0) == 0.0f && calls.left(479) == 0.0f, "nothing to play is silence");
    CHECK(!calls.renderer.position(), "and nowhere");

    const auto sound = steadySound();
    calls.renderer.play(playing(1, sound));
    calls.ask(480, 0.03);
    CHECK(isNear(calls.left(0), 0.5f) && isNear(calls.left(479), 0.5f), "from sample 0 as it is, with no fade (%g)", calls.left(0));
    std::optional<Position> at = calls.renderer.position();
    CHECK(at && at->run == 1 && at->sample == 0 && at->asked == calls.now && at->delay == 0.03, "it says where it is");
    calls.ask(100);
    calls.ask(1000);
    at = calls.renderer.position();
    CHECK(at && at->sample == 580 && at->asked == calls.now, "blocks of any size: it counts on (%lld)",
          at ? static_cast<long long>(at->sample) : -1);

    // Another volume in the same run: no step, and no other place.
    calls.renderer.play(playing(1, sound, 0.5f));
    calls.ask();
    CHECK(calls.left(0) < 0.5f && calls.left(0) > 0.49f, "the volume moves (%g)", calls.left(0));
    CHECK(isNear(calls.left(kFadeFrames), 0.25f), "and is there after 5 ms (%g)", calls.left(kFadeFrames));
    at = calls.renderer.position();
    CHECK(at && at->sample == 1580, "the same run goes on");

    // Silence: it fades out.
    calls.renderer.play(playing(2, nullptr));
    calls.ask();
    CHECK(calls.left(0) > 0.24f && calls.left(kFadeFrames / 2) > 0.1f && calls.left(kFadeFrames) == 0.0f, "a stop fades out in 5 ms");
    bool falls = true;
    for (std::size_t i = 1; i <= kFadeFrames; ++i) falls = falls && calls.left(i) <= calls.left(i - 1);
    CHECK(falls, "steadily");
    at = calls.renderer.position();
    CHECK(at && at->run == 2 && at->sample == 0, "a new run starts at 0");
}

USDCC_TEST(audio_renderer_joins) {
    Calls calls;
    const auto sound = steadySound();
    // Playback began a second before the device first asks, which hears 20 ms late.
    auto late = playing(1, sound);
    late->began = calls.now + 10ms - 1s;
    calls.renderer.play(std::move(late));
    calls.ask(480, 0.02);
    const std::optional<Position> at = calls.renderer.position();
    CHECK(at && at->sample == 48960, "it joins in where it should be by now, the delay ahead (%lld)",
          at ? static_cast<long long>(at->sample) : -1);
    CHECK(calls.left(0) < 0.01f && isNear(calls.left(kFadeFrames), 0.5f), "and fades in");

    // From a time to come: from the start.
    auto early = playing(2, sound);
    early->began = calls.now + 5s;
    calls.renderer.play(std::move(early));
    calls.ask();
    CHECK(calls.renderer.position()->sample == 0, "never before the first sample");
}

// One frame's sound, and a drag, which is one after the other.
USDCC_TEST(audio_renderer_scrubs) {
    Calls calls;
    const auto sound = steadySound();
    const auto frame = [&](std::uint64_t run) {
        auto made = playing(run, sound);
        made->length = 2400;
        return made;
    };
    calls.renderer.play(frame(1));
    calls.ask(3000);
    CHECK(calls.left(0) < 0.01f && isNear(calls.left(kFadeFrames), 0.5f), "it fades in");
    CHECK(isNear(calls.left(2400 - kFadeFrames - 1), 0.5f) && calls.left(2399) < 0.01f, "and out at its end");
    CHECK(calls.left(2400) == 0.0f && calls.left(2999) == 0.0f, "then silence");
    calls.ask();
    CHECK(calls.left(0) == 0.0f && calls.left(479) == 0.0f, "for good");

    // A new one every 20 ms, and at last none: nowhere a step, which would click.
    float last = 0.0f;
    float step = 0.0f;
    float loudest = 0.0f;
    for (int block = 0; block < 30; ++block) {
        if (block < 20 && block % 2 == 0) calls.renderer.play(frame(static_cast<std::uint64_t>(block) + 2));
        calls.ask();
        for (std::size_t i = 0; i < 480; ++i) {
            step = std::max(step, std::abs(calls.left(i) - last));
            last = calls.left(i);
            loudest = std::max(loudest, last);
        }
    }
    CHECK(step < 0.01f && isNear(loudest, 0.5f) && last == 0.0f, "a drag has no steps (%g), and ends silent", step);
}

USDCC_TEST(audio_renderer_frees) {
    auto sound = steadySound();
    const std::weak_ptr<const Sound> watched = sound;
    Calls calls;
    calls.renderer.play(playing(1, sound));
    calls.ask();
    calls.renderer.play(playing(1, sound));
    calls.renderer.play(playing(1, sound));  // the one before was never taken
    calls.ask();
    CHECK(watched.use_count() == 3, "played and replaced (%ld)", static_cast<long>(watched.use_count()));
    calls.renderer.play(playing(2, nullptr));
    CHECK(watched.use_count() == 2, "the replaced one goes with the next play() (%ld)", static_cast<long>(watched.use_count()));
    calls.ask();
    calls.renderer.play(playing(3, nullptr));
    sound.reset();
    CHECK(watched.expired(), "and all of them in the end");

    // Let go of while nothing runs, but for what is still waiting.
    sound = steadySound();
    calls.ask();
    calls.renderer.play(playing(4, sound));
    calls.ask();
    calls.renderer.clear();
    calls.ask();
    CHECK(calls.left(0) == 0.0f, "cleared: silence");
    calls.renderer.play(playing(5, sound));
    calls.renderer.clear();
    calls.ask();
    CHECK(isNear(calls.left(0), 0.5f), "what was given but not taken stays");
}

// Two handed over close together, so that the second one often comes while the callback takes the
// first. Nothing follows it that would help it along.
USDCC_TEST(audio_renderer_takes_the_last_one) {
    Renderer renderer;
    std::atomic<bool> ends{false};
    std::thread callback([&] {
        std::vector<float> block(std::size_t{480} * 2);
        while (!ends) renderer.render(block, std::chrono::steady_clock::now(), 0.0);
    });
    const auto sound = steadySound();
    std::uint64_t run = 0;
    bool taken = true;
    for (int i = 0; i < 2000 && taken; ++i) {
        renderer.play(playing(++run, sound));
        const auto until = std::chrono::steady_clock::now() + std::chrono::nanoseconds(i % 100 * 100);
        while (std::chrono::steady_clock::now() < until) {
        }
        renderer.play(playing(++run, sound));
        const auto limit = std::chrono::steady_clock::now() + 5s;
        const auto isPlayed = [&] {
            const std::optional<Position> at = renderer.position();
            return at && at->run == run;
        };
        while (!isPlayed() && std::chrono::steady_clock::now() < limit) std::this_thread::yield();
        taken = isPlayed();
    }
    ends = true;
    callback.join();
    CHECK(taken, "each last one is played (%d)", static_cast<int>(run));
}

USDCC_TEST(audio_device_runs) {
    const std::unique_ptr<Device> device = makeDevice(Output::Nothing);
    CHECK(device->state() == Device::State::Closed && !device->position(), "closed at first");
    const auto sound = steadySound();
    device->open();
    device->play(playing(1, sound));
    CHECK(waitFor([&] { return device->state() == Device::State::Open; }), "it opens: %s", device->problem().c_str());
    CHECK(waitFor([&] { return device->position() && device->position()->sample > 4800; }), "and plays");
    const Position a = *device->position();
    CHECK(a.run == 1 && a.delay > 0.0 && a.delay < 1.0, "with a delay (%g s)", a.delay);

    // Closed while it plays, and opened again: what it is given meanwhile is played.
    device->close();
    CHECK(device->state() == Device::State::Closed, "closed");
    device->play(playing(2, sound));
    device->open();
    CHECK(waitFor([&] { return device->position()->run == 2; }), "opened again: it takes the new one");
    // Asked for and called off, many times over.
    for (int i = 0; i < 20; ++i) {
        device->close();
        device->open();
    }
    device->play(playing(3, sound));
    CHECK(waitFor([&] { return device->state() == Device::State::Open && device->position()->run == 3; }), "it ends up as last asked");
}

USDCC_TEST(audio_device_outputs) {
    const std::vector<std::string> names = outputNames(Output::Nothing);
    CHECK(names.size() == 1 && !names[0].empty(), "miniaudio's output to nobody has a name (%d)", static_cast<int>(names.size()));
    if (names.empty()) return;

    const std::unique_ptr<Device> device = makeDevice(Output::Nothing);
    const auto sound = steadySound();
    device->setOutput(names[0]);
    CHECK(device->state() == Device::State::Closed, "choosing one opens nothing");
    device->open();
    device->play(playing(1, sound));
    const auto plays = [&](std::int64_t beyond) {
        return waitFor([&] { return device->state() == Device::State::Open && device->position() && device->position()->sample > beyond; });
    };
    CHECK(plays(960), "by its name: %s", device->problem().c_str());

    // One that isn't there, while it plays: the system's goes on from the same place.
    std::int64_t sample = device->position()->sample;
    device->setOutput("Not there");
    CHECK(device->state() == Device::State::Opening, "another one is opened");
    CHECK(plays(sample + 960) && device->position()->run == 1, "and goes on with what plays");
    // Changed over and over, also while it opens.
    for (int i = 0; i < 20; ++i) device->setOutput(i % 2 == 0 ? names[0] : "");
    device->play(playing(2, sound));
    CHECK(waitFor([&] { return device->state() == Device::State::Open && device->position()->run == 2; }), "it ends up as last asked");
    device->close();
    device->setOutput(names[0]);
    CHECK(device->state() == Device::State::Closed, "a closed one stays closed");
}

// What ThreadSanitizer looks at: two threads, one changing what the other plays.
USDCC_TEST(audio_device_changes) {
    const std::unique_ptr<Device> device = makeDevice(Output::Nothing);
    device->open();
    std::uint64_t run = 0;
    bool forward = true;
    std::optional<Position> last;
    for (int i = 0; i < 1000; ++i) {
        if (i % 3 == 0) ++run;
        auto next = playing(run, i % 5 == 0 ? nullptr : steadySound(), 0.5f);
        if (i % 7 == 0) next->began = std::chrono::steady_clock::now() - 1s;
        device->play(std::move(next));
        const std::optional<Position> at = device->position();
        if (at && last) forward = forward && at->run >= last->run && at->asked >= last->asked && (at->run != last->run || at->sample >= last->sample);
        last = at;
        std::this_thread::sleep_for(1ms);
    }
    CHECK(forward, "a report is never half of one and half of another");
    CHECK(waitFor([&] { return device->position() && device->position()->run == run; }), "the last one given is played");
}

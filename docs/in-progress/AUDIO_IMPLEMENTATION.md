# Audio: implementation plan

How [AUDIO.md](AUDIO.md) gets built: what reading the code added to it, then phases 1 and 2 as pull
requests with their files, rules and tests, phases 3 and 4, and phase 5 in outline. The design isn't repeated
here; "the design's §n" is a section of that page.

**Status:** written 2026-12-27. PRs 1 to 10 are built (§3.1 to §3.5, §4.1 to §4.5), the numbers of PRs 3 and 4
measured in the app (§2.1, §3.4). Phases 3 and 4 are built (§5.1, §5.2). Phase 1 still needs its check by eye
and ear on three systems (§3.5). "Checked" means read that day in this repository at `7beb3d76` or in OpenUSD
26.11. "Measured" means a small program ran it that day on one Apple silicon Mac. "Computed" means arithmetic,
not a run. Everything else is an assumption until it's tried.

## 1. The order

| PR | What | Needs | Size | After it |
|---|---|---|---|---|
| **1** | `usdcc_audio`: decoding and `mix()` | | M | Tests only |
| **2** | `audioTracks()`: prims to tracks, and Python | | M | A script lists what sounds and when |
| **3** | The transport shows frames when they are due, and can take its clock from elsewhere | | S | Real Time is steadier, with or without sound |
| **4** | The device and `AudioPlayback` | 1, 2, 3 | L | **A stage's sounds play** |
| **5** | The speaker button, edits while playing, Simulate, messages | 4 | M | **Phase 1 is done** |
| **6** | Dropping sound files | 2 | M | |
| **7** | The waveform | 4 | M | |
| **8** | Sound while scrubbing | 4 | S | |
| **9** | M4A on macOS and Windows | 1 | M | |
| **10** | Output device and delay | 4 | S | **Phase 2 is done** |

- **1, 2 and 3 don't touch each other's files,** apart from a line each in `tests/CMakeLists.txt`, so they
  can be written at the same time. 6 to 10 don't need each other, but share files: 6 and 7 the timeline
  bar, 7 and 8 its menu, 8 and 10 `AudioPlayback`. 9 is apart from all of them.
- **Each has an issue and a branch of its own** ([CLAUDE.md](../../CLAUDE.md)), the label `enhancement`, and
  leaves `master` usable: until PR 5 there is no button, but Settings > Audio can mute.

## 2. What reading the code added

The design is right in the main. These points change it or fill a gap. Where AUDIO.md said otherwise, it
has been corrected.

### 2.1 A timer at the frame rate shows frames up to a frame late

Until PR 3, `play()` started a repeating timer of `lround(1000 / rate)` ms, and each tick showed the frame the
clock said. The ticks don't fall on the frames' edges, and the whole milliseconds don't fit the rate:

| Rate | Timer | A frame is late by, on average | At most | Skipped in a minute |
|---|---|---|---|---|
| 24 | 42 ms | 20 ms | 41 ms | 12 of 1440 |
| 30 | 33 ms | 17 ms | 33 ms | 0 of 1800 |
| 60 | 17 ms | 8 ms | 17 ms | 71 of 3600 |

Computed, for a timer that is exactly on time and a scene that takes no time to draw. Nobody sees that
without sound. With it, the picture would wander against the sound by up to a frame, whatever the
clock. So in Real Time each tick asks for the next one at the next frame's edge (PR 3).

**Measured in the app,** before and after PR 3, on an Apple silicon Mac with a 120 Hz display and a stage of one
moving cube: 72 seconds of playing at 24 and at 30, 120 seconds at 60, in runs of 12 to 20 seconds that
took turns.

| Rate | | Moved to the frame late by, on average | 95% within | Skipped | Drawn late by, on average |
|---|---|---|---|---|---|
| 24 | before | 20 ms | 39 ms | 15 of 1724 | 31 ms |
| | **after** | 0.6 ms | 1.0 ms | 0 of 1724 | 10 ms |
| 30 | before | 17 ms | 31 ms | 0 of 2156 | 26 ms |
| | **after** | 0.6 ms | 1.0 ms | 1 of 2156 | 9 ms |
| 60 | before | 8 ms | 16 ms | 165 of 7192 | 17 ms |
| | **after** | 0.6 ms | 1.6 ms | 62 of 7193 | 10 ms |

- **What was computed is what happens.** The half millisecond left is the rounding up to a whole one.
- **Of the 62 skipped at 60, 60 were in one run,** while other programs loaded the Mac. The other seven skipped 0 or
  1 each; before, each skipped 14 to 32.
- **"Drawn" is when the viewport has rendered the frame,** which includes the wait for the display. That is
  left for the sound's delay to deal with (§6). It leaves out the runs in which another window
  covered the viewport, as macOS draws nothing then.
- **Not measured:** Windows, Linux, and a scene that is slow to draw.

### 2.2 Play waits for the device

Measured, the system's default output, from asking for it to its first callback: **111 ms** the first time
in a process, **18 to 40 ms** after that. Bluetooth isn't measured and is likely slower.

If the picture didn't wait, the first 111 ms of sound would be missing: the click on frame 1 that
someone uses to check that it is in time. So **time starts when the device first asks for sound, or
after 300 ms, whichever is sooner.** The start frame is on screen already, so the wait looks like
nothing. If the device comes later, the sound joins in at the right place.

The opening is on a thread of the device's own: 100 ms is too long for the UI thread.

### 2.3 A sound that loops to the stage's end includes the last frame

The design's §5.1 says that frames 1 to 100 last 100 frames, so playback runs until 101. A loop that stops
at `endTimeCode` 100, read literally, is silent for the last frame: a 42 ms hole in an ambience, every
round. So where the end is **the stage's**, it is `endTimeCode + 1`. An `endTime` written on the prim is
taken as written.

### 2.4 One static library, linked by one other

`usdcc_audio` is static and private to `usdcc_usd_ui`, as `hvt` is (checked). So there's no new DLL for
`tools/deploy.py`, no export macro and nothing new in the plugin SDK. The tests link it as they do
`usdcc_physics_jolt_backend`.

It follows that `usdcc_usd` doesn't know it: `audioTracks()` gives paths and times, and `AudioPlayback` puts
the decoded sounds to them. `usdcc_node` gets no audio code.

### 2.5 Finding the sounds is cheap

- **A walk over 300,000 plain prims,** asking each for its type: 5 ms (measured, OpenUSD 26.11). It can run
  on the UI thread when a stage opens.
- **Inside instances:** a plain walk doesn't go there. A sound with three instances of its parent is found
  once in a plain walk, 4 times with instance proxies, once in the prototypes (measured). So the
  prototypes are walked first, and instance proxies only when one of them has a sound.
- **Layer offsets work as the design says:** `startTime` 10 and `endTime` 20 under an offset of 100 and a
  scale of 2 read 120 and 140; 10 in a 24 fps layer reads 20 in a 48 fps stage (measured). The keys of
  `gain` move the same way. So `Get<SdfTimeCode>()` is all that is needed.

### 2.6 Smaller ones

- **The `filePath` field takes a dropped file already:** an asset field takes any one file (checked,
  [property_editors.cpp](../../src/cpp/usd/src/properties/property_editors.cpp)). PR 6 only tests it.
- **Reading `filePath` resolves it,** which for a server's path waits for the server. The UI thread reads it
  under `assets::NoWait` and again after `AssetAnswers::changed`, as the Attribute Editor does (checked).
- **`TimelineBar` has no volume control in the design.** Volume is in Settings > Audio, and in the menu of a
  right click on the speaker button.
- **Several loud sounds** are added and clamped. So one sound at gain 1 and full volume comes out exactly as
  it is in the file, which the tests use.

## 3. Phase 1: hear it

### 3.1 PR 1: decoding and mixing

**Built** 2026-12-27, issue [#388](https://github.com/olihey/usdcc/issues/388).

**New:** `src/cpp/audio` (`include/usdcc/audio/sound.h`, `mix.h`; `src/decode.cpp`, `resample.cpp`, `mix.cpp`,
`miniaudio_impl.cpp`), `test_data/audio`, `tests/audio_mix_test.cpp`, `tests/audio_decode_test.cpp`,
`tests/audio_timeline_test.cpp`.
**Changed:** `vcpkg.json`, `CMakeLists.txt`, `tests/CMakeLists.txt`, [RELEASE.md](../RELEASE.md) §6.

```cpp
namespace usdcc::audio {

inline constexpr int kSampleRate = 48000;

struct Sound {                          // a whole file, 48 kHz stereo
    std::vector<std::int16_t> samples;  // left, right, left, ...
    std::int64_t frames() const;
};
// `problem` says why when there is none. `extension` is a hint, as in "mp3".
std::shared_ptr<const Sound> decode(std::span<const std::byte> file, std::string_view extension, std::string& problem);

struct Track {
    std::shared_ptr<const Sound> sound;
    double start = 0.0;                 // time codes
    double end = kNoEnd;                // the file's end, unless it loops
    bool loops = false;
    double mediaOffset = 0.0;           // seconds
    bool mono = false;                  // auralMode "spatial", until phase 4
    std::vector<float> gain{1.0f};      // one, or one per whole frame from `gainStart` on
    double gainStart = 0.0;
};

// What frameAfter() takes, as plain numbers.
struct Timeline {
    double startTime = 0.0;
    double timeCodesPerSecond = 24.0;
    double firstFrame = 0.0, lastFrame = 0.0;
    bool loops = true;
};
// The time code `sample` samples after playback started; none once it is over.
std::optional<double> timeAt(const Timeline& timeline, std::int64_t sample);

// Adds nothing up over calls: the same `from` always gives the same samples.
void mix(std::span<const Track> tracks, const Timeline& timeline, std::int64_t from, std::span<float> stereo);

}
```

**Rules for `mix()`:**

- **Counted in whole samples, not in seconds.** Round `k` of the loop starts at sample
  `round(k * frames * 48000 / rate)`, taken from `k` each time, so 29.97 frames a second don't drift. A track's
  start is rounded once per round; from there the file goes on sample by sample.
- **A call may lie across the end of a round,** or several. It is mixed in pieces.
- **`mediaOffset`** below 0 is 0. At or past the file's end, a looping track begins with its second run and
  any other is silent.
- **Gain** is linear between frames, held at both ends, and never below 0.
- **`mono`** is the mean of left and right, on both.
- **It fills its buffer** rather than adding to it, and gives silence for what makes no sense: a frame rate of
  0, a time or a gain that is no number.

**Rules for `decode()`:**

- **The bytes decide,** not the extension: an MP3 called `.wav` plays.
- **miniaudio decodes at the file's own rate, and `resampled()` brings it to 48 kHz.** Its converter is made for a
  stream, and it isn't good enough for a file. Measured with 0.11.25, on tones:

  | File | Late by | 8 kHz comes out at | 15 kHz comes out at |
  |---|---|---|---|
  | 44.1 kHz | 1.25 samples | 90 % | 67 % |
  | 22.05 kHz | 3.65 samples | 63 % | |
  | 8 kHz | 10.9 samples | | |

  The delay is no whole number, so cutting it off would leave up to half a sample. Without its filter 44.1 kHz is
  still 1.1 late, and as dull. `resampled()` has the whole file, so it weighs 24 samples or more on each side of
  a place (a windowed sinc): no delay, and tones up to 17 kHz within 0.1 % of full level, which the tests check.
  Four minutes of 44.1 kHz stereo take 0.4 s from a WAV and 0.7 s from an MP3, with the decoding.
- **Rates** from 8 to 384 kHz.
- **Over 30 minutes** (`kLongestMinutes`) it stops and gives a `problem`. Only the decoder knows how long a file
  is, before it has filled the memory.
- **A file cut short** plays as far as it goes.

**The library:** `miniaudio` in `vcpkg.json`. The baseline has 0.11.25 (checked). `miniaudio_impl.cpp` is the
only file with its code, compiled as C++ because the project enables no C, with
`USDCC_NO_WARNINGS` as ufbx has. `decode.cpp` includes the header for its declarations, with the same
defines: `MA_NO_ENCODING`, `MA_NO_GENERATION`, `MA_NO_ENGINE`, `MA_NO_NODE_GRAPH`, `MA_NO_RESOURCE_MANAGER`, and
`MA_NO_RUNTIME_LINKING` on macOS. `tools/deploy.py` takes the licence along by itself (checked); RELEASE.md §6
gets the name.

**Tests,** a program of their own, `usdcc_audio_tests`, with neither USD nor Qt, so that ThreadSanitizer can
run it from PR 4 on:

- A burst at a known sample, for once, once to an end, looping, looping to an end; with `mediaOffset`; from
  a time in the middle; before the start.
- Three rounds at 24, 23.976, 29.97 and 60: the burst is where `k` says, to the sample. A mix in one call
  equals the same in calls of 1, 480 and 4801 samples.
- `floor(timeAt())` equals `frameAfter()` over a few thousand times, looping and not, and at the samples around
  each frame's edge. In `usdcc_tests`, which has both (`audio_timeline_test.cpp`).
- WAV written by the test; MP3 and FLAC as small files of a burst in `test_data/audio`, with a README that says
  how they were made. A damaged file, an empty one and a text file give a `problem`.
- Files from 8 to 192 kHz, 44.1 kHz among them: the burst within 0.1 samples of where it belongs, and a second is
  48,000 samples. Tones from 100 Hz to 17 kHz come out as they went in.

### 3.2 PR 2: prims to tracks

**Built** 2026-12-27, issue [#389](https://github.com/olihey/usdcc/issues/389).

**New:** `audio_tracks.h` and `.cpp` in `usdcc_usd`, `tests/audio_tracks_test.cpp` and
`tests/audio_tracks_python_test.cpp`. **Changed:** `bind_usd.cpp`,
`src/python/usdcc/usd.py`, `src/python/stubs/_usdcc_app.pyi` (by `tools/app_stub.py`).

```cpp
struct AudioTrack {
    PXR_NS::SdfPath prim;
    std::string authoredPath;    // its variables filled in
    std::string file;            // resolved; empty when it doesn't
    double start = 0.0;          // time codes, in order
    std::optional<double> end;   // none: the end of the file
    bool loops = false;
    double mediaOffset = 0.0;
    bool spatial = true;
    std::vector<double> gain;    // 0 or more: one, or one per whole frame of `range`
};
// The prims that sound: active, loaded and defined, in instances too.
std::vector<PXR_NS::SdfPath> audioPrims(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& under = {});
std::optional<AudioTrack> audioTrack(const PXR_NS::UsdPrim& prim, const TimeRange& range);
```

| `playbackMode` | `start` | `end` | `loops` |
|---|---|---|---|
| `onceFromStart` | `startTime` | none | no |
| `onceFromStartToEnd` | The smaller of the two | The larger | no |
| `loopFromStart` | `startTime` | Stage's end + 1 | yes |
| `loopFromStartToEnd` | The smaller | The larger | yes |
| `loopFromStage` | Stage's start | Stage's end + 1 | yes |

- **"Stage's"** is `stageTimeRange()` if both ends are authored, else `range`, the playback range.
- **`gain`** is one number unless it might vary over time. Then it is read at every whole frame of `range`,
  which covers time samples, splines and Held Between Keys alike. The first is at
  `playbackFrames(range).start`. A single key counts too: the one number is read at that frame, not at the
  default time. At most a million frames are read, so that a range written by mistake doesn't fill the
  memory; the last value holds.
- **`end` is never before `start`.** A `loopFromStart` that begins after the stage's end lasts no time; its ends
  aren't swapped.
- **Not a number, or infinite,** counts as 0, for `gain` too. Negative gain is 0 here already.
- **Instances** are entered one by one, only those whose prototype has a sound (§2.5).
- **An empty `filePath`** is no track and no message: Create has just made the prim.

**Python:** `usdcc.usd.audio_tracks(stage)`, a list of dicts (`prim`, `path`, `file`, `start`, `end`, `loops`,
`media_offset`, `spatial`, `gain`) over the playback range, or the stage's own for one that isn't open. Moved
here from phase 2 since it is what makes this PR testable from the Script Editor.

**Tests:** each mode; the ends the wrong way round; a stage with and without a range; a sublayer with an
offset, with a scale and with another frame rate; animated gain; an inactive prim, an unloaded payload, an
invisible prim (it sounds, the design's §9); one sound in three instances.

### 3.3 PR 3: the transport's clock

**Changed:** `playback_controller.h` and `.cpp`, `playback.h` and `.cpp`, `tests/stage_time_test.cpp`,
`tests/timeline_test.cpp`, [ANIMATION.md](../done/ANIMATION.md) §4.7.

**Built** 2026-12-27, issue [#390](https://github.com/olihey/usdcc/issues/390).

- **Ticks at the frames' edges, in Real Time** (§2.1): the timer fires once, and each tick sets it again for
  `secondsToNextFrame()`, a function in `playback.h`, rounded up to a millisecond. Every Frame has the
  repeating timer it had.
- **Counted from the frame shown, not from the end of the tick.** When a tick takes longer than a frame, the
  next one comes at once. Set for the next edge after it, Simulate with a solver slower than the frame rate
  would wait up to a frame after each solve.
- **One place that starts the clock,** `restartClock()`: at `play()`, `setMode()`, in `advance()` with Simulate on,
  and when a clock is given while playing.
- **A clock from outside:**

```cpp
// What tells the transport the time in place of its own timer, while sound plays.
class TransportClock {
public:
    virtual ~TransportClock() = default;
    // Playback runs from the time code `time`: at play(), and when it starts counting anew.
    virtual void started(double time) = 0;
    virtual void stopped() = 0;
    // Seconds since started(). 0 holds the first frame. Nothing: go by the timer.
    virtual std::optional<double> elapsed() = 0;
};
void PlaybackController::setClock(TransportClock* clock);
```

- **`started()` is told the time.** With Simulate on, counting starts anew before the stage is moved to the
  frame just solved, so `Stage::time()` would still be the one before.
- **It is asked in Real Time only.** Changing to Every Frame while playing is a `stopped()`, changing back a
  `started()`.
- **Waiting for a device is a 0,** not nothing: with nothing, the timer runs (§3.4).
- **Changing from one to the other never goes back.** The transport keeps the last time it used. When the
  sound's clock ends, the timer goes on from there. When it comes back behind that, the frame is held
  until it has caught up.
- **A tick at least once a frame,** so a clock that jumps is followed within a frame.

**Tests:** `secondsToNextFrame()` at each rate, on an edge and just before it; a made-up clock that runs, jumps,
stops, and comes back behind: the frames follow, and never go back within a round.

### 3.4 PR 4: the device

**Built** 2026-12-27, issue [#396](https://github.com/olihey/usdcc/issues/396).

**New:** `usdcc/audio/device.h`, `device.cpp`, `renderer.h` and `.cpp` in `usdcc_audio`; `audio_playback.h` and `.cpp` in
`usdcc_usd_ui`; `tests/audio_device_test.cpp`, `tests/audio_playback_test.cpp`; `test_data/audio/flash_and_click.usda`.
**Changed:** `setup_window.cpp`, which makes an `AudioPlayback` beside the `PlaybackController`;
`settings_dialog.cpp`, for the page's place; the `CMakeLists.txt` of both libraries and of the tests.

**`Device`,** an interface with one real implementation; the tests of `AudioPlayback` have one of their own:

- **Opened, started, stopped and closed on one thread of its own.** miniaudio blocks in all four.
- **The callback allocates nothing, locks nothing, and frees nothing** (`Renderer`). What to play reaches it as
  one pointer in an atomic: tracks, timeline, volume. It takes the new one and puts the old one onto a list,
  which the UI thread empties and frees with the next one it gives. A list, because with room for a single one
  the callback had to leave the new one lying until that was freed, and the last one given was sometimes never
  played.
- **It writes down where it is:** the first sample of the block it was just asked for, and the steady clock's
  time. The two belong together, so a counter around them tells the reader when to read again.
- **As many samples as the hardware asks for.** By default miniaudio cuts them into equal blocks; several then
  come at once, and the time of each says nothing (`noFixedSizedCallback`).
- **What it plays has a run number.** The same number: it goes on from the same sample, so an edit, the volume or
  Loop doesn't start anything again. A new one starts at sample 0, or, coming in late, where it would be by
  now (`Playing::began`).
- **Fades of 5 ms** from one thing played to the next: that is a stop, a mute, an edit and the volume alike. Only
  the first sample of a playback isn't faded in, as it may be the click someone checks the picture with.
- **Not miniaudio's null output,** which is the last in its own list: on a computer without sound it would play to
  nobody, rather than fail and leave the clock to the timer.

**`AudioPlayback`,** which is the `TransportClock`:

- **The time** is `(first sample of the last block) / 48000 + (now - when it was asked for) - delay`. The delay is
  the device's buffer (period × periods, from miniaudio). Before the first block: 0, and after 300 ms
  nothing, so that the timer runs (§2.2).
- **It keeps the time the transport's timer has,** so a sound that comes in late (the output, an unmute, a file made
  while playing) comes in at the frame shown. An output that asks for nothing for 300 ms, without a word,
  is treated as one that is late.
- **Which sounds:** `audioPrims()` when the current stage changes, then only what lies under the paths that
  `Stage::changed` names, 100 ms after the last edit, as the timeline does for keys. An edit of what instances
  share names the prototype, and everything is looked at again.
- **Decoding** with `core::runOnWorker()`, `ownThread` on, since a server can take its time; four files at a time. It
  opens the file with `ArGetResolver().OpenAsset()`, under the stage's resolver context, bound on that thread.
  Kept by resolved path, for the current stage: another one's are decoded again when it is back.
  `decode()` refuses more than 30 minutes (§3.1). A file that can't be played is one line in the log.
- **It decodes when sound can play:** Real Time, not muted, and the stage is the current one. In Every Frame, the
  default, a stage with sound costs the walk and nothing else.
- **With Simulate on it is silent,** and the timer is the clock, until PR 5.
- **The device opens** at the first play with sound, and closes 5 seconds after the last.
- **When it can't open, or stops by itself** (unplugged): one line in the log, and the timer goes on. The next
  Play tries again.
- **Settings > Audio:** `Audio/volume`, 0 to 100, and `Audio/muted`, both defined here.

**Tests:** the callback on its own, call by call: where it is, the fades, a run that goes on, a new one, one that comes
in late, and what is freed when. `Device` on miniaudio's null backend, which has a real thread and no hardware: a
thousand changes of what plays, under ThreadSanitizer once by hand (CI has no such job,
[STABILITY.md](STABILITY.md)); no finding. `AudioPlayback` with the made-up device: the frame follows it; the device
comes late; it never comes; it stops; Every Frame, muted and a stage without sound never open it; edits while it
plays; three instances of one sound.

**Measured** on one Apple silicon Mac, its own output, 48 kHz:

- **The clock is even.** Read every 3 ms for 20 s, it is within 0.16 ms of the steady clock and never goes back. The
  delay it takes off is 30 ms (three periods of 10).
- **The first block comes** 127 ms after the first `open()`, and 45 ms after a later one.
- **In the app,** `flash_and_click.usda` for 9 s: frames change 0.5 ms after they are due (median, the most
  1.0), none skipped, the same as muted. Playing begins 116 ms after the first Play, 35 ms after the
  next one with the output still open.

**Still to do, by hand, on macOS, Windows and Linux:** `flash_and_click.usda`, a flash and a click on frame 1 and on
frame 48, looping over 1 to 96. Filmed with a phone at 240 frames a second, the offset can be read off.
Whether the 30 ms are what is really heard isn't known until then. Written down here for each system.

### 3.5 PR 5: the button and the rough edges

Built. **Changed:** `timeline_bar.h` and `.cpp`, `tools/gen_theme_icons.py` (three icons), `audio_playback.h` and
`.cpp`, `setup_window.cpp`, `app_module.cpp`, `usdcc/app.py`, [ANIMATION.md](../done/ANIMATION.md) §3 and §9.

- **The button** of the design's §3.1, after Loop, hidden when the stage has no sound. Right click: the volume in
  steps, and Audio Settings.
- **An edit while playing** is a new set of tracks with the same timeline, so nothing starts again. A change of the
  range, of Loop or of the frame rate is a new timeline from the same start, as `frameAfter()` has it. Built with
  PR 4 (§3.4).
- **Simulate:** while the next frame isn't cached, `elapsed()` gives nothing and the device plays silence. Inside
  the cache it plays. The transport doesn't say when it reaches the end of the cache, or loops back into it, so
  `elapsed()` looks.
- **Messages** (the design's §3.1), once per file and stage. A file already found broken is named again for
  another stage that has it, without being read again.
- **Python:** the four functions of `usdcc.app` in the design's §8.1.

**Tests:** the button's three looks and what a click does; a prim added, deactivated and given another file while
the made-up device runs; Simulate past the cache, and looping back into it. The made-up device is in
`tests/made_up_device.h`.

**Phase 1 is done when** the design's §8.2 says so, on all three systems, with the numbers of §3.4 written down.

## 4. Phase 2: work with it

### 4.1 PR 6: dropping sound files

Built. **Changed:** `file_drop.h` and `.cpp`, `time_ruler.h` and `.cpp`, `timeline_bar.cpp`,
`mesh_import_actions.h` and `.cpp`, `tests/file_drop_test.cpp`, `tests/viewport_file_drop_test.cpp`,
`tests/timeline_test.cpp`, [FILE_DROP.md](../done/FILE_DROP.md) §2, §5 and §8.1.

- **`File::Kind::Sound`,** for `wav`, `mp3`, `flac` and `m4a`, told by the name. An `.m4a` goes in before PR 9 can
  play it: the message of §3.5 says so.
- **`Target` has an optional `time`.** Without one the sound starts at the frame shown. With a `point` it is
  `spatial`, on it through `moveTo()`; without one `nonSpatial`.
- **The ruler** has a drop handler of its own, as the viewport's window has, rather than `acceptFiles()`: it marks
  the frame under the cursor while the files are over it. It takes a drag with a sound in it. One without is the
  window's still, which opens the files.
- **The drop menu** (Alt) offers for a sound only "Add as child"; a sound isn't an arc.
- **Mixed drops** work: a model and its sound are one undo step.

**Tests** send the drag's events. A real drag from the file manager hasn't been tried.

### 4.2 PR 7: the waveform

Built. **New:** `usdcc/audio/peaks.h` and `peaks.cpp`, `runs.h` (which part of a file sounds when, shared with `mix()`),
`tests/audio_peaks_test.cpp`. **Changed:** `sound.h`, `decode.cpp`, `time_ruler.h` and `.cpp`, `audio_playback.h` and
`.cpp`, `timeline_bar.cpp`, `dope_sheet_view_panel.cpp`, `curve_editor_view_panel.cpp`.

- **Peaks per sound,** the lowest and highest of every 256 frames, made with the decoding on the worker: 0.75 KB
  a second. `outline()` gives a column for each pixel from them, and from the samples themselves when a column is
  narrower than two peaks, so a click is where it is however close the ruler is zoomed.
- **Several sounds** in one place show the widest of them. What they add up to can't be told from peaks.
- **`TimeRuler` still knows no stage:** it asks a function for the columns when it is painted with another range or
  width, or after `refreshWaveform()`. `showWaveformOn()` connects a ruler to `AudioPlayback`, whichever of the two
  is made first. A panel that shows another stage than the transport's has none.
- **It needs the file decoded, in Every Frame too.** The first painting of a ruler is what starts that. So a file that
  can't be played is now told of in every mode.
- **At 24 pixels** the beats are easy to see. In the numbers' own grey it blurred them; a dim accent doesn't.
- **What it costs,** measured on one Mac: under 0.1 ms for the columns, for 30 minutes of sound too. Drawing them took
  1.3 ms of each repaint, which playing does for every frame, so they are kept as a picture: 0.27 ms for the ruler,
  0.26 without a waveform.

### 4.3 PR 8: scrubbing

Built. **Changed:** `device.h`, `renderer.cpp`, `playback_controller.h` and `.cpp`, `audio_playback.h` and `.cpp`,
`timeline_bar.cpp`.

- **`PlaybackController::scrubbed()`** says that `setTime()` or a step went to another frame. `AudioPlayback` plays
  `max(one frame, 50 ms)` from that frame's start. The same frame again is silent.
- **`Playing::length`** is how much of it is heard, faded at both ends by the renderer. A new frame during it fades
  over, as any new run does, so a drag has no clicks.
- **Past the playback range too:** the frame has a timeline of its own, so the last one isn't cut short.
- **Works in Every Frame too,** since scrubbing has no speed. The files are read at the first frame scrubbed to, if no
  waveform has asked for them, so the first ones can be silent. Off in the timeline's menu, `Audio/scrub`.
- **An output that failed** is tried again when it has been left alone for five seconds, not for each frame of a drag.
- **The rulers of the Dope Sheet and the Curve Editor too,** through `scrubTo()`, when they show the current stage. They
  don't stop the timeline when it plays, so they are silent then.
- **Only what is scrubbed by hand:** a script's `set_current_time()` and a followed peer stay silent.

### 4.4 PR 9: M4A

Built. **New:** `system_decoder.h`, `decode_mac.cpp`, `decode_win.cpp`, `decode_none.cpp`, `mp4.h` and `.cpp`, three files in
`test_data/audio`. **Changed:** `decode.cpp`.

- **macOS:** `ExtAudioFile` over `AudioFileOpenWithCallbacks`, which reads from memory.
- **Windows:** Media Foundation's source reader over an `IMFByteStream`. Its DLLs are loaded when the first M4A is read:
  the N editions of Windows don't have them, and usdcc wouldn't start there if they were linked.
- **Linux** gives the `problem` the design words.
- **The padding is read from the file,** by `heardPart()`. FFmpeg writes it as an edit list, Apple's encoder in a tag of
  iTunes', `iTunSMPB` (both looked at). macOS takes either off by itself, to the exact sample, for AAC, HE-AAC and
  Apple Lossless (tried). `takePaddingOff()` does it where a decoder hasn't, which it tells by the length.
- **One and two channels.** More are refused, with "Convert it to stereo".
- **An MP4 is told by its content,** whatever its name, before miniaudio looks for an MP3 in it.
- **Not tried:** HE-AAC and Apple Lossless on Windows, and protected files.

### 4.5 PR 10: output device and delay

Built. **Changed:** `device.h` and `.cpp`, `audio_playback.h` and `.cpp`, `setup_core.cpp`.

- **Settings > Audio > Output device,** `Audio/output`, the system's by default. A choice's options are fixed when it
  is defined, so it is defined again when the Settings dialog opens, with the outputs a worker finds meanwhile.
- **Kept by name.** One that isn't there falls back to the system's at the next Play, and stays the chosen one: a
  choice only keeps a value it offers, so the stored name is always among them. Two of one name can't be told
  apart; the first is taken.
- **`Device::setOutput()`** while it plays closes the one and opens the other on the device's thread, and the sound
  joins in where the frames are.
- **Delay,** `Audio/delay`, -500 to 500 ms, added in the formula of §3.4. 0 by default: what the output says is
  believed, until someone has measured it (§3.4).
- **Tried in the app** on one Mac, at volume 0: an output by its name, one that isn't there, after a restart too, and a
  delay of 250 ms, which held the frames back by six at 24 a second.
- **Not tried:** Windows, Linux, Bluetooth, and an output that is unplugged while it plays.

## 5. Phases 3 to 5

### 5.1 Phase 3: a playblast's sound

Built, as one pull request. The design's §7.1. **New:** `wav.h` and `wav.cpp` in `usdcc_audio`; `stage_sound.h` and
`.cpp`, `sound_file.h` and `.cpp` in `usdcc_usd_ui`; `tests/audio_wav_test.cpp`. **Changed:** `playblast.h` and
`.cpp`, the dialog in `viewport_view_panel.cpp`, `Viewport.playblast()`, `tests/playblast_test.cpp`.

- **`writeWav()`** gives the file piece by piece, a second at a time: 48 kHz, stereo, 16 bits. A sample that isn't
  changed by a gain comes out as it was in its own file.
- **`writeStageSound()`** reads what the timeline plays, the same tracks from the same playback range. Only the gains
  are read over the playblast's frames, which can lie outside that. Reading the files, mixing and writing are a
  worker's; the event loop runs meanwhile, without the user's input. A server gets 30 s to say where a file is.
- **As long as the frames written,** to the nearest sample. A cancelled playblast has the sound of the frames it
  wrote; one that failed has none.
- **The name** is the pattern without its number, and `playblast.wav` when nothing else is left. The dialog shows it,
  as a file is replaced without asking, as the images are.
- **Never over the stage's own sound.** `shot.####.png` beside the `shot.wav` that the stage plays would have replaced
  it. Such a playblast doesn't begin.
- **A sound that can't be found or read** is named in a toast and missing in the file.

**Tests:** the file's header, and its samples read again by `decode()`; a stage's sound compared with its file to the
sample, from before it, from its middle, and at 29.97 a second; a gain outside the playback range; the names; the
refusal; files that aren't there.

**Tried in the app** on one Mac with `flash_and_click.usda`: 50 frames and their sound, with the click in the same two
frames as the flash, 1 and 48; the dialog; cancelled after 20 frames, a sound of 20 frames. Not tried: Windows,
Linux, a sound on a server, and the images and the sound put together by another program.

### 5.2 Phase 4: sound in space

Built, as one pull request. The design's §6. **New:** `place.h` and `place.cpp` in `usdcc_audio`. **Changed:** `mix.h`,
`device.h`, `renderer.cpp`, `wav.h`; `audio_playback.h`, `stage_sound.h`, `sound_file.h`, `playblast.cpp`, `timeline_bar.cpp`.

- **`placeAt()`** gives a factor for left and one for right from a place in the camera's space. Nearer than 0.2 m a
  sound comes to both sides, so that one going through the camera doesn't jump from ear to ear.
- **`mix()` takes a step,** each track's place at the start and at the end of the block, and moves evenly between them.
- **Playing:** the camera isn't known ahead, as someone may be turning it. The UI thread writes each track's place
  into a `Placement`, two floats in one atomic, and the callback goes after it, 63 % of the way in 30 ms. Asked for
  with each frame, and when the viewport's camera moves.
- **A playblast** knows every frame's camera, so its file goes evenly from one frame's place to the next one's. It is the
  same each time.
- **`Audio/space`** is on by default. Off, there are no places, and the mix is that of phase 1.

**Tests:** the arithmetic, all round and through the camera; the steps; that a place is followed without a jump; the
file, with frames longer than its blocks; a moving prim, a turning camera, none, the switch, and scrubbing; the
threads, under ThreadSanitizer once by hand.

**Tried in the app** on one Mac, at volume 0: a ball that crosses a still camera from left to right, playblasted. Its
sound was as loud on each side as the ball's place in the scene says, to three digits. Playing it skipped
no frame. **Not tried:** listening to it, Windows, Linux.

### 5.3 Phase 5, in outline

| Phase | What there is to build on | What to find out first |
|---|---|---|
| **5. Video** (a plan of its own) | Phase 3's samples | Whether `AVAssetWriter` and Media Foundation's sink writer do what the design's §7.2 says: a spike, before the plan |

## 6. Risks

| Risk | What shows it | Then |
|---|---|---|
| The delay the device reports isn't the real one | The filmed flash and click (§3.4) | The setting of PR 10 moves into phase 1, with a default per system |
| Drawing and the display add their own delay: the picture is late, not the sound | The same film | A fixed part in the delay, measured |
| A PipeWire or a WASL machine with an odd or absent device | Playing by hand on Linux; the made-up device that never comes | The timer, which is today's behaviour |
| Clicks when an edit changes a sound that is playing | Ears, in PR 5 | A short fade between the old tracks and the new |
| miniaudio's converter moves 44.1 kHz files | It did, by 1.25 samples | `decode()` has its own (§3.1) |

## 7. To confirm

Each has a recommendation, and this page assumes it.

| # | Question | Recommended |
|---|---|---|
| 1 | Play waits up to 300 ms for the device (§2.2)? | Yes. Otherwise the first tenth of a second is missing from the first play |
| 2 | A loop to the stage's end includes the last frame (§2.3)? | Yes. Read literally, every round has a hole |
| 3 | PR 3 changes Real Time for stages without sound too (§2.1). As a pull request of its own? | Yes, and first: it is small, and it is an improvement by itself |
| 4 | The five questions of the design's §9 | As recommended there |
| 5 | Issues: one per pull request, or one for all? | One for the feature with this table as a list, and one for each pull request when it starts |

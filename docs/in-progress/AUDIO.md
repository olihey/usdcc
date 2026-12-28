# Audio (plan)

Play the sound a stage has. OpenUSD describes it with `SpatialAudio` prims; usdcc plays them with the
timeline: in time with the picture, from any frame, looped with the playback range, and later while
scrubbing, from a place in the scene, and in a playblast.

**Status:** planned 2026-12-27. Built: a stage's sounds play with the timeline in Real Time, with the
speaker button, the messages and Python (§2, §3.1, §4, §5, §8.1). Nobody has checked sound against picture
by eye and ear yet, on any system, so phase 1 isn't done (§8.2). Phase 2 is built too: sound files can be
dropped (§3.2), the rulers show a waveform and scrubbing is heard (§3.3), M4A files play on macOS and
Windows (§4.1), and the output and its delay can be set (§3.4). So is phase 3: a playblast writes the sound
beside its images (§7.1). Phase 4 is built: a sound is heard from its prim's place (§6). Phase 5 isn't
built. "Checked" below means read that day in this repository at `c1cb49d0` or in OpenUSD 26.11's source.
"Measured" means a small test program ran it that day, on one Mac (§4); Windows and Linux aren't tried.
Everything else is an assumption until it is. How it gets built, pull request by pull request, is in
[AUDIO_IMPLEMENTATION.md](AUDIO_IMPLEMENTATION.md).

## 1. Decisions

- **USD's own prim, nothing of ours.** What plays is what `SpatialAudio` says (§2). No usdcc metadata,
  no sound that only usdcc knows about.
- **The sound is the clock.** While sound plays, the frame shown is the one the sound has reached.
  Sound can't wait for a picture without a gap that is heard; a picture can skip a frame (§5.2).
- **In Real Time only.** Every Frame is as slow as the scene, so there is no speed at which sound would
  be right. It is silent there, and the timeline says so (§3.1).
- **What sounds at a time is arithmetic,** as `playback.h` is for frames: from a list of tracks and a time
  to samples, with no device, no Qt and no clock (§5.1). Playing, scrubbing, a playblast's sound and
  the tests all use the same function.
- **miniaudio plays and decodes** (§4): one header, public domain or MIT-0, in our vcpkg baseline. No
  Qt Multimedia, no FFmpeg.
- **M4A through the system's decoder,** on macOS and Windows. Not on Linux (§4.1).
- **Decoded whole, into memory,** on a worker thread. Four minutes of stereo take 46 MB and well under
  a second. That makes scrubbing, looping and the waveform simple (§5.3).
- **`spatial` starts as mono.** The schema allows that where there is no spatial audio. Direction and
  distance are phase 4 (§6).
- **In the app itself, not a plugin.** It changes the transport's clock, which plugins can't.

## 2. What OpenUSD offers

Checked in `pxr/usd/usdMedia/schema.usda`. It is a description only: OpenUSD has no decoder and no
playback, and Hydra never sees the prim.

| Attribute | Default | What it says |
|---|---|---|
| `filePath` | empty | The file. `.usdz` takes M4A, MP3 and WAV, in that order of preference; elsewhere any format |
| `auralMode` | `spatial` | `spatial`: from the prim's place, or mono where that can't be done. `nonSpatial`: as it is in the file, for music and ambience |
| `playbackMode` | `onceFromStart` | When it starts, stops and loops (below) |
| `startTime`, `endTime` | 0 | Time codes. Layer offsets move them with the animation |
| `mediaOffset` | 0 | Seconds into the file at which it begins. When looping, for the first run only |
| `gain` | 1 | A factor. The only one that can be animated; negative is 0 |

| `playbackMode` | From | To |
|---|---|---|
| `onceFromStart` | `startTime` | The end of the file |
| `onceFromStartToEnd` | `startTime` | `endTime`, or the end of the file if that is sooner |
| `loopFromStart` | `startTime` | The stage's `endTimeCode` |
| `loopFromStartToEnd` | `startTime` | `endTime` |
| `loopFromStage` | The stage's `startTimeCode` | The stage's `endTimeCode` |

What follows from the schema, or has to be decided because it is silent:

- **A layer offset with a scale never stretches the sound.** It moves `startTime` and `endTime`; the
  file plays at its own speed. A shot retimed by a sublayer's scale therefore runs out of step with its
  sound. The schema says so on purpose; usdcc does the same.
- **`endTime` before `startTime`:** the schema expects the sound "from endTime to startTime". Read here
  as the two swapped, not as playing backwards.
- **A mode that needs the stage's range, on a stage without one:** the playback range's ends.
- **The stage's `endTimeCode` as an end includes that frame:** the sound goes on until `endTimeCode + 1`, as the
  picture does (§5.1). Otherwise a loop would be silent for the last frame of every round. An `endTime`
  on the prim is taken as written.
- **The default is `spatial`.** A prim made without a thought, a soundtrack included, is spatial. So
  usdcc writes `nonSpatial` where it can tell (§3.2).
- **Which prims sound:** those that are active, loaded and defined, inside instances too. Visibility
  doesn't count (§9 question 2).

### 2.1 What usdcc has today

Checked:

- **Create > Other > SpatialAudio** makes the prim and the Outliner has an icon for it. The Attribute
  Editor shows its attributes.
- **File > Package Stage** takes sound along: the file is an asset path like any other.
- **`PlaybackController`** is the one transport. In Real Time it asks `frameAfter()` for the frame at
  `elapsedSeconds`, which `tick()` takes from a `QElapsedTimer`. That number is the only thing sound
  has to supply.
- **A playblast** is a sequence of images. H.264 is encoded elsewhere, for broadcasts (§7.2).

## 3. For the user

### 3.1 Playing

- **Play in Real Time** plays every sound of the current stage, from the frame shown.
- **A speaker button** on the timeline, after Loop, shown for a stage that has sound:

  | It shows | When | A click |
  |---|---|---|
  | On | Sound plays | Mutes |
  | Muted | The user muted it | Unmutes |
  | Struck through | **Play Every Frame** is on: "Playing has sound in Real Time only" | Switches to Play in Real Time |

  Every Frame is the default mode, so this is what someone sees first. A stage that seems to have no
  sound for no reason would be the first bug report.
- **Volume and Mute** are the user's, in `usdcc.ini`, not the stage's. Volume is in Settings > Audio and in
  the speaker button's right-click menu. How loud a sound is in the stage
  is `gain`.
- **Loop** jumps back without a gap, at the exact sample at which the picture does.
- **Stopping, scrubbing and changing the current stage** stop the sound at once, with a fade of a few
  milliseconds so that it doesn't click.
- **An edit while playing** is heard: `gain`, `startTime`, another file, a prim deactivated.
- **With Simulate on,** sound plays inside the cached frames only. Beyond them playback waits for the
  solver ([PHYSICS.md](../done/PHYSICS.md) §4.3), and the sound would stutter with it.
- **A file that can't be played** is one line in the log and one toast per file, with the prim, the file
  and what to do: "/World/Music: song.ogg can't be played. OGG can't be decoded. Convert it to MP3, WAV or
  FLAC." One that isn't there is named the same way. They come once the file is
  wanted, to be heard or for the waveform. The other sounds play.

### 3.2 Adding a sound (phase 2)

`.wav`, `.mp3`, `.flac` and `.m4a` files become something [FILE_DROP.md](../done/FILE_DROP.md) knows:

| Dropped onto | What it makes |
|---|---|
| The timeline's ruler | A prim under the default prim, `nonSpatial`, `startTime` at the frame under the cursor |
| An Outliner row, or between rows | The same as a child of that prim or at that place, at the frame shown |
| A viewport | `spatial`, at the point under the cursor, at the frame shown |
| The `filePath` field of a `SpatialAudio` prim | Sets the path, as for any asset field. Works today (checked) |

The prim is named after the file and the path is relative where it can be. One undo step. No range is
changed: a song longer than the shot stays longer.

### 3.3 Seeing it (phase 2)

- **A waveform in the ruler,** behind the ticks: of the selected `SpatialAudio` prim, or of everything that
  sounds when none is selected. It follows edits, and **Show Waveform** in the timeline's menu hides it, as in
  Settings > Audio.
- The ruler is 24 pixels high (checked), which is enough to see a beat but little to work with. The
  same waveform goes into the ruler of the Dope Sheet and the Curve Editor, which use the same widget.
- **Scrubbing sounds:** each new frame plays its own length of sound, at least 50 ms, faded at both
  ends. Next Frame and Previous Frame do the same, and the rulers of the Dope Sheet and the Curve
  Editor. **Sound While Scrubbing** in the timeline's menu switches it off, as in Settings > Audio.

### 3.4 Settings

Settings > Audio: **Volume**, **Mute**, **Show Waveform**, **Sound While Scrubbing**, **Sound in Space**, **Output device**
(the system's by default), and **Delay** in milliseconds, for headphones and speakers that play later
than they say. Bluetooth does. While the chosen output isn't connected, the system's is used.

## 4. The library

| | miniaudio | Qt Multimedia | PortAudio or SDL, with decoders |
|---|---|---|---|
| Licence | Public domain or MIT-0 | LGPL 3, and FFmpeg's | MIT, zlib, and each decoder's |
| In our vcpkg baseline | Yes, 0.11.25, one header | Yes, a new Qt module | Yes |
| To ship | Nothing | A Qt library, its plugins and FFmpeg's libraries | One or more libraries |
| Formats | WAV, MP3, FLAC; own decoders can be added | Many, M4A among them | Whatever is added |
| Samples in our hands | Yes, the callback asks for them | With `QAudioSink`; `QMediaPlayer` plays files by itself | Yes |

**miniaudio.** The deciding point is the last row. `QMediaPlayer` can't loop a range to the sample or
mix ten sounds from any frame, so usdcc would mix by itself with either, and then Qt brings only the
formats, at the price of FFmpeg in every download.

**Measured** with 0.11.25 on an Apple silicon Mac: four minutes (239 s) of 44.1 kHz stereo, silent but
for a burst at 1 s and at 200 s:

| File | Decoded whole | Jump to 199.9 s | Bursts found |
|---|---|---|---|
| WAV | 24 ms | 0.04 ms | At the exact sample |
| FLAC | 10 ms | 0.06 ms | At the exact sample |
| MP3 (LAME, 256 kbit/s) | 53 ms | 31 ms | At the exact sample |
| M4A (AAC) | Refused: "Invalid file" | | |
| M4A, macOS' decoder | 25 ms | 0.13 ms | At the exact sample |

Mostly silence decodes faster than music, so these are the best case. That MP3 and AAC start at the
right sample matters: both encoders add silence in front, and a decoder that doesn't take it off
again is late.

| Device | Measured |
|---|---|
| It asks for sound | Every 10 ms (480 samples at 48 kHz), three periods deep |
| Its clock against the system's, over 20 s | From 8.8 ms behind to 1.3 ms ahead: the 10 ms steps, and no drift to be seen |
| Mixing 2 s without a device | 0.7 ms, one sound |

**Two things to know:**

- **miniaudio's engine has a clock that stands still until its first sound plays** (measured: 0 after
  half a second). usdcc uses the layer below, the device's callback, and counts samples itself.
- **On macOS, build it with `MA_NO_RUNTIME_LINKING`** and link CoreAudio and AudioToolbox. The header
  says that loading them at runtime may fail Apple's notarization, which our releases don't have yet but
  should ([RELEASE.md](../RELEASE.md)).

On Linux it finds PulseAudio, ALSA or JACK when it runs, so there is no new package to install and none
to depend on. Without any there is no sound, and everything else works.

### 4.1 M4A

`.usdz` prefers it, and miniaudio doesn't decode it.

- **macOS:** `ExtAudioFile`, from AudioToolbox (measured above, with a file on disk).
- **Windows:** Media Foundation's source reader. The broadcast plugin already uses Media Foundation for
  H.264. The editions without media features don't have it: the message names the Media Feature Pack.
- **Linux:** none. The decoders there are GPL, or under licences or patents we'd have to look into, or
  FFmpeg. The message says what to convert to.

Both read from memory or a callback, not only from a path: the bytes come from the resolver (§5.3).

## 5. How it works

### 5.1 From the stage to samples

```
SpatialAudio prims ──> tracks ──> mix(tracks, from, count) ──> the device, a scrub, a .wav
   UI thread          a snapshot        any thread
```

- **A track** is plain data: the decoded sound, its start and end in seconds of stage time, whether it
  loops, `mediaOffset`, and the gain over time. Times become seconds with the stage's
  `timeCodesPerSecond`, as frames do in `frameAfter()`.
- **`mix()`** gives `count` samples from a time on. For each track: is it on, and where in the file is
  that? In the first run at `mediaOffset + (t - start)`; after it, wrapped over the file's length.
- **Everything is 48 kHz stereo** from the decoder on. A file at another rate is converted by usdcc's own code,
  as miniaudio's moves it ([AUDIO_IMPLEMENTATION.md](AUDIO_IMPLEMENTATION.md) §3.1). The device is opened at 48 kHz,
  and miniaudio converts if the hardware runs otherwise.
- **Looping the playback range is part of the mix.** `frameAfter()` counts both ends: frames 1 to 100 are
  100 frames long, not 99. The sound must wrap after the same time, or it drifts by a frame each round.
- **Several loud sounds** are added and limited to what the device takes. No automatic levelling.

### 5.2 The clock

`PlaybackController::tick()` takes `elapsedSeconds` from the sound instead of the `QElapsedTimer`, when
sound plays:

```
elapsed = first sample of the last block / 48000 + time since that block was asked for - delay
```

- **The time since it last asked** (at most one period) smooths the 10 ms steps, which would show as
  uneven frames at 60 a second.
- **The delay** is the device's buffer plus the setting (§3.4). What is really heard, and when, isn't
  measured yet: it takes a microphone, or a tester with good ears.
- **Play waits for the device,** 300 ms at most: opening it takes 20 to 110 ms (measured), and the start of
  the sound would be missing. The start frame is on screen meanwhile. After that the timer runs, and the
  sound joins in at the right place.
- **Frames change when they are due** (built, [AUDIO_IMPLEMENTATION.md](AUDIO_IMPLEMENTATION.md) §2.1): the
  timer is set for each frame's edge. A steady timer ticks beside the edges and shows a frame up to a
  frame late, which with sound would be seen.
- **A slow scene** skips frames, as Real Time does now. The sound runs on.
- **A stage without sound, a muted one, no device, or one pulled out while playing:** the
  `QElapsedTimer`, from the same point.

Muting switches the clock rather than playing silence, so a machine that has trouble with its audio
can always be made to play as it does today.

### 5.3 Files and threads

- **Opening goes through Ar:** `ArGetResolver().OpenAsset()` on the resolved path. So sound in a `.usdz`, on
  an asset server or behind `http` works as a texture does.
- **Decoding runs on a worker thread,** kept by resolved path and shared by the tracks that use it. Until a
  file is ready its track is silent; playing doesn't wait.
- **As 16-bit samples:** 11.5 MB a minute. **Over 30 minutes** (about 350 MB) a file isn't played, and the
  log says so. Reading along from the file instead can be added when someone has one that long.
- **The device's thread never touches USD, Qt or a lock.** It reads a snapshot of the tracks that the UI
  thread replaces whole; the old one is freed on the UI thread.
- **`Stage::changed` says when to look again.** Only prims under the changed paths are read, a moment after
  edits stop, as the timeline does for its key marks. Finding the prims the first time walks the stage
  once: 5 ms for 300,000 plain prims (measured).
- **The device opens with the first sound that plays,** and closes a few seconds after the last. usdcc
  without sound never opens one.

## 6. Sound in space (phase 4)

Built.

- **The listener is the camera of a viewport:** the active one when it shows the stage, else the oldest open one
  that does. Its place and direction at the frame shown. With none, or in a view without perspective, whose
  camera is nowhere in particular, a sound is the same on both sides.
- **The source is the prim's place** at that frame, animation included. Read on the UI thread with each
  frame and moved smoothly between.
- **A stereo file becomes mono** before it is placed. That is what a sound from one point is.
- **Left and right only.** Straight ahead at one metre a sound is as in its file. To the side, the near side
  stays as loud and the far one gets quieter, down to silence. Behind sounds as in front: telling them apart
  takes filters for the shape of a head, which is a library's work and fits headphones alone.
- **How it fades with distance** isn't in the schema: no reference distance, no cone. usdcc takes the usual
  rule, half as loud at twice the distance, from one metre on by the stage's `metersPerUnit`. It is
  the same for every sound, and other applications will differ.
- **Sound in Space** in the timeline's menu and in Settings > Audio switches all of it off. `spatial` is what a prim is
  that doesn't say, so a song written without `auralMode` would be quiet and to one side. `nonSpatial` on the
  prim is the lasting answer (§2).
- **A playblast's `.wav`** (§7.1) is heard from the camera it was drawn with.
- **No Doppler effect, echo or occlusion.** A preview of where a sound is, not of how a room sounds. A prim that
  Simulate moves is heard from where the stage has it.

## 7. Sound in what is written

### 7.1 A playblast's sound (phase 3)

Built. A `.wav` beside the images, with the same name and exactly as long as the frames written, for whatever
puts the images together: `shot.wav` for `shot.####.png`. `mix()` writes it without a device, so it is right in
either playback mode, muted, and on a machine with no sound; the volume in Settings doesn't count. A check box
in the Playblast dialog, ticked when the stage has sound; `sound=True` in Python. With a step other than 1
there is none: the frames wouldn't fit it.

### 7.2 One video file (phase 5)

An `.mp4` or `.mov` with picture and sound, from Playblast.

- **macOS and Windows can do all of it themselves:** `AVAssetWriter` and Media Foundation's sink writer
  take images and samples, and write H.264 and AAC into the file. Nothing to ship. Neither is tried.
- **The broadcast's `VideoEncoder` isn't it.** It exists (`src/plugins/viewport_broadcast`, checked) but is
  made for live pictures: a plugin's own, no file around the stream, a low rate, no B-frames.
- **Linux:** the user's own `ffmpeg`, started as a program if it is installed. Images and a `.wav`
  otherwise.

Video is worth having without sound too, so this phase can become a plan of its own. A final render
([FINAL_RENDER.md](../done/FINAL_RENDER.md)) would use the same writer.

## 8. Building it

### 8.1 Code

| Piece | Where | What it is |
|---|---|---|
| Decoding, `mix()`, the device | New `src/cpp/audio`, `usdcc_audio` | A static library, private to `usdcc_usd_ui`. No USD, no Qt. miniaudio is compiled in one file there and seen nowhere outside it |
| M4A | There too, `_mac.cpp` and `_win.cpp` | Phase 2, behind the same decoder interface |
| Prims to tracks | `audio_tracks.h` in `usdcc_usd` | Qt-free. §2's rules, tested without a sound |
| Playing with the transport | `AudioPlayback` in `usdcc_usd_ui` | Owns the device and the snapshot; listens to the stage |
| The clock | `PlaybackController::tick()` | Asks `AudioPlayback` first. `frameAfter()` and `advance()` stay as they are |
| Button, waveform, drops | `TimelineBar`, `TimeRuler`, `file_drop` | |
| The library | `vcpkg.json`, `RELEASE.md` §6's licences | |

**Python:** `usdcc.usd.audio_tracks(stage)` lists what sounds and when; `usdcc.app.audio_volume()`,
`set_audio_volume()`, `is_audio_muted()` and `set_audio_muted()`.

### 8.2 Phases

[AUDIO_IMPLEMENTATION.md](AUDIO_IMPLEMENTATION.md) has phases 1 and 2 as pull requests.

| Phase | What | Done when |
|---|---|---|
| **1. Hear it** | WAV, MP3 and FLAC; every `playbackMode`; the clock; Loop; the speaker button and volume; messages for files that don't play; Python. `spatial` as mono | A stage with a song plays in time from any frame and round the loop, on all three systems. A stage without one behaves as before |
| **2. Work with it** | Dropping files, the waveform, sound while scrubbing, M4A, the output device and the delay | A sound is dropped onto the ruler, seen, scrubbed and lined up with a movement without typing a number |
| **3. Playblast** | The `.wav` beside the images | Its length and its sounds fit the frames to the sample |
| **4. In space** | §6 | A sound on a moving prim passes from left to right in a still camera |
| **5. Video** | §7.2, or a plan of its own | A playblast is one file that plays with its sound elsewhere |

Phase 1 is worth having alone. 3, 4 and 5 don't need each other, and only 5 needs 3's `.wav` writer.

### 8.3 Tests

- **Without a device,** since CI has none: `mix()` on sounds the test makes, a burst at a known place, for
  every mode, `mediaOffset`, a layer offset with and without a scale, animated gain, `endTime` before
  `startTime`, a start before the range, and three rounds of a loop against `frameAfter()`.
- **The decoders,** each on a burst encoded in its format: at the right sample, from the start and after a
  jump. So a new version of the library that gets an encoder's padding wrong is noticed.
- **The transport** with a made-up device: the frame follows it, a jump in it skips frames, and one that
  stops hands over to the timer without the time going back.
- **Test files are generated tones.** No music goes into the repository.
- **By hand,** on each system: a stage with a flash and a click on the same frame, on built-in speakers and
  on Bluetooth headphones; a device unplugged while playing.

## 9. Open questions

| # | Question | Recommended |
|---|---|---|
| 1 | Should a stage with sound start in Real Time, though Every Frame is the default? | No. The speaker button switches in one click, and a mode that changes by itself surprises |
| 2 | Is a sound on an invisible prim heard? The schema doesn't say, but the prim has `visibility` | Yes: hiding a character to work on the set shouldn't end the dialogue. Deactivate it, or set `gain` to 0 |
| 3 | Mute or solo single sounds? | Not at first. A solo per prim, kept with the session, once stages have many |
| 4 | Warn when a layer offset has a scale and there is sound under it? | A rule in the Validation panel ([VALIDATION.md](../done/VALIDATION.md)), later |
| 5 | Should a viewport broadcast carry the sound? | Later, and only once someone asks |

## 10. Out of scope

- **Editing sound:** cutting, fades, effects, levels, a mixer. `gain` and the times are what USD has.
- **Recording.** usdcc never opens an input, so no system asks for the microphone.
- **Animation from sound:** lip sync, or lights that follow a beat. With `audio_tracks()` and the samples in
  Python a script could write keys from it; that is a plan for another day.
- **Sound for a time that something else sets:** a script, a followed peer, a playblast while it runs. Only
  the transport plays.

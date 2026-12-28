# A playblast as a video

**Status:** built (issue #425), for the viewport's Playblast. Phase 5 of
[AUDIO.md](../in-progress/AUDIO.md), and a page of its own because a video is worth having without sound too.
Not looked at by a person in a player on Windows or Linux (§5).

## 1. What it does

- **Playblast to a name with `.mp4`** writes one video, H.264 with AAC sound. In the dialog and in Python:
  `viewport.playblast("shot.mp4", sound=True)`.
- **In the stage's frame rate.** With a step the pictures stay longer, so that a video at step 2 lasts as long and keeps its
  sound. Images can't have it at any step but 1 ([AUDIO.md](../in-progress/AUDIO.md) §7.1).
- **The sound is the one the `.wav` has,** heard from the camera each picture was drawn with.
- **Cancelled, it keeps the pictures so far.** After an error there is no file, and one that was there stays.
- **As large as the viewport,** without its last row or column when their number is odd: H.264 takes even sizes.
  Above 4096 × 2304 it is scaled down, as some of Windows' encoders take no more. When the viewport changes its size
  meanwhile, the later pictures are fitted in.

## 2. Who writes it

| System | Writer | Needs |
|---|---|---|
| macOS | AVFoundation's `AVAssetWriter` | nothing |
| Windows | Media Foundation's sink writer | nothing; an edition without media features falls back to `ffmpeg` |
| Linux | the user's own `ffmpeg`, started as a program | `ffmpeg` with `libx264` or `libopenh264`. Without it, a message says so, and images and a `.wav` still work |

usdcc ships no encoder, so there is no licence and nothing to deploy. The broadcast's `VideoEncoder`
([VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md)) isn't used: it is made for live pictures and writes no file.

## 3. How it is built

`usdcc_video` (`src/cpp/video`), a static library without USD, for `usdcc_usd_ui` and the tests.

- **`Writer::add(picture, sound)`** takes a picture together with the sound while it shows. No track is ever ahead by more than a
  frame, and nothing has to be put together afterwards.
- **A picture waits for the next one** in `playblast.cpp`: the sound between them goes from this camera's place to that one's.
- **`StageSound`** (`stage_sound.h`) reads the stage's files once and mixes any piece. `writeStageSound()` uses it as well.
- **`makeWriter()`** writes to a hidden file beside the one wanted, and moves it there at the end.
- **The rate is a fraction:** 23.976 is 24000/1001, 24 at a step of 7 is 24/7. So a long video doesn't drift.

## 4. What the systems do that isn't in their manuals

Found by writing files with a flash and a click in one picture, and reading them with `ffprobe` and `ffmpeg`.

- **macOS:** `expectsMediaDataInRealTime` has to be on. Off, the writer wants sound further ahead than the pictures and waits
  for ever. `shouldOptimizeForNetworkUse` left a second file behind, so it is off, and the index is at the end.
- **Windows:** no B-frames. With them the pictures began one frame late, and the file didn't say so.
- **Windows:** the first 10 ms of the sound are silent, which is its AAC encoder's way to begin.
- **Windows Server 2022** doesn't write into the file which colors it has (BT.709); Windows 11 does. Players take that for granted from
  720 rows on; below, one may show the colors a little off.

## 5. Tests

- `tests/video_writer_test.cpp`: rates, colors, a file with its pictures and its click, slow and long ones, none left when it
  isn't finished. On Linux without `ffmpeg` it checks the message.
- `tests/playblast_test.cpp`: names, and that the pieces are the `.wav`'s sound.
- **By hand:** flash and click in the same picture, at 24, 23.976, 25, 60, 2.4 and 0.5 a second and up to 4096 × 2304, with
  each of the three writers: on macOS, on Windows on x64 and Arm, and with `ffmpeg` on Linux and macOS.
- **In the app** on one Mac: a video of the test stage, one at step 2, one cancelled, from the dialog and from Python.
- **Not tried:** the app itself on Windows and Linux; other players; a Windows without media features; an hour of video.

## 6. Later

- **A final render** ([FINAL_RENDER.md](FINAL_RENDER.md)) could write its frames the same way.
- **ProRes or H.265,** when someone needs a file to work on rather than to look at.

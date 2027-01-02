# A playblast as a video

**Status:** built (issue #425; the codecs of `ffmpeg` since), for the viewport's Playblast. Phase 5 of
[AUDIO.md](../in-progress/AUDIO.md), and a page of its own because a video is worth having without sound too.
Not looked at by a person in a player on Windows or Linux (§5).

## 1. What it does

- **Playblast to a name with `.mp4`, `.mov` or `.mkv`** writes one video, in place of the images. In the dialog
  **Create a video** does it: off, Format, Quality, Bitrate and FFmpeg options are switched off. Those and the file's
  extension follow each other. In Python: `viewport.playblast("shot.mp4", sound=True)`.
- **H.264 is the default. With `ffmpeg` installed there are more:**

  | Format | `codec=` | File | Sound | For |
  |---|---|---|---|---|
  | H.264 | `"h264"` | `.mp4` | AAC | playing anywhere |
  | H.264, x264 | `"x264"` | `.mp4` | AAC | H.264 with a quality, a bitrate or options of one's own |
  | H.265/HEVC, 10 bits | `"hevc"` | `.mp4` | AAC | a smaller file |
  | AV1, 10 bits | `"av1"` | `.mp4` | AAC | a smaller file |
  | ProRes 422 HQ, ProRes 4444 | `"prores422"`, `"prores4444"` | `.mov` | PCM | editing |
  | DNxHR HQ | `"dnxhr"` | `.mov` | PCM | editing |
  | FFV1 | `"ffv1"` | `.mkv` | FLAC | the pictures without any loss |

- **Quality** is Low, Medium or High (`quality="high"`), for x264, HEVC and AV1. The others have one.
- **Bitrate, in two passes** (`bitrate=20`, in Mbit/s) in place of a quality, for the same three: the first pass finds
  out where the bits are needed, the second spends them. Until the end the pictures are kept in a lossless file beside
  the video, about 5 MB a second in a test at 1080p.
- **Progress:** once the frames are drawn, the dialog counts those encoded: "Encoding: frame 120 of 480", or "Encoding, pass
  1 of 2: frame 120 of 480" with one bar for both passes. Cancel then gives the video up. The system's H.264 writer
  tells nothing, and has no more than the last few frames left by then.
- **FFmpeg options** shows what `ffmpeg` is given for the picture, such as
  `-c:v libx264 -pix_fmt yuv420p -crf 20`, and can be edited (`ffmpeg_options=`). An edited text is kept for its format
  and quality until **Reset**. It may name another encoder, or have a `-vf` in place of usdcc's conversion to BT.709.
  What `ffmpeg` has against it is said before the first frame is encoded. Input, sound, `-pass` and the file are usdcc's.
- **The dialog offers what this machine can write** (§3). The rest is greyed, with the reason as its tooltip.
- **Afterwards** a toast says how many frames were written, with **Open in Finder** (Explorer, File Manager) for their
  folder. Images have it too. Python shows none: it gets the files' names.
- **In the stage's frame rate.** With a step the pictures stay longer, so that a video at step 2 lasts as long and keeps its
  sound. Images can't have it at any step but 1 ([AUDIO.md](../in-progress/AUDIO.md) §7.1).
- **The sound is the one the `.wav` has,** heard from the camera each picture was drawn with.
- **Cancelled while it draws, it keeps the pictures so far.** After an error there is no file, and one that was there stays.
- **As large as the viewport,** without its last row or column when their number is odd: H.264 takes even sizes.
  Above 4096 × 2304 it is scaled down, as some of Windows' encoders take no more; the other codecs go up to 7680 × 4320. When the viewport changes its size
  meanwhile, the later pictures are fitted in.

## 2. Who writes it

H.264:

| System | Writer | Needs |
|---|---|---|
| macOS | AVFoundation's `AVAssetWriter` | nothing |
| Windows | Media Foundation's sink writer | nothing; an edition without media features falls back to `ffmpeg` |
| Linux | the user's own `ffmpeg`, started as a program | `ffmpeg` with `libx264` or `libopenh264`. Without it, a message says so, and images and a `.wav` still work |

Every other codec is the user's own `ffmpeg`'s, on each system: `libx265` or macOS's `hevc_videotoolbox`, `libsvtav1`,
`prores_ks`, `dnxhd` and `ffv1`.

**Where `ffmpeg` is looked for** (`findFfmpeg()`): in the folder of Settings > Viewport > **FFmpeg folder**
(`Viewport/ffmpegFolder`), on the `PATH`, then in `/opt/homebrew/bin`, `/usr/local/bin` and `/opt/local/bin`. An app started
from the Dock has a `PATH` without those.

usdcc ships no encoder, so there is no licence and nothing to deploy. The broadcast's `VideoEncoder`
([VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md)) isn't used: it is made for live pictures and writes no file.

## 3. How it is built

`usdcc_video` (`src/cpp/video`), a static library without USD, for `usdcc_usd_ui` and the tests.

- **`Writer::add(picture, sound)`** takes a picture together with the sound while it shows. No track is ever ahead by more than a
  frame, and nothing has to be put together afterwards.
- **A picture waits for the next one** in `playblast.cpp`: the sound between them goes from this camera's place to that one's.
- **`StageSound`** (`stage_sound.h`) reads the stage's files once and mixes any piece. `writeStageSound()` uses it as well.
- **`makeWriter()`** writes to a hidden file beside the one wanted, and moves it there at the end.
- **An encoder is tried before it is used.** `ffmpeg -encoders` lists what was built in, not what works: on a Mac
  `h264_videotoolbox` is listed and fails at 5120 × 2880. So `codecStates()` has each one encode a black picture of the
  playblast's size, on a thread of the dialog's: about a second for all at 1080p, 7 at 7680 × 4320. `makeWriter()` does it again for the one chosen.
- **`PlayblastDialog`** (`playblast_dialog.h`) remembers the last choices and the edited options (`usdcc.ini`).
- **Two passes** read the stored pictures with their rate given again, as Matroska has times in whole milliseconds.
  `-pass` works for `libx264`, `libx265` and `libsvtav1` in ffmpeg 9.1. AV1 at 2 Mbit/s came out at 2.0, and at 3.4 in one pass.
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
  Each codec the installed `ffmpeg` has; and with a made-up `ffmpeg`, encoders that are missing or fail (not on Windows).
- `tests/playblast_test.cpp`: names, that the pieces are the `.wav`'s sound, and the dialog's formats.
- **By hand:** flash and click in the same picture, at 24, 23.976, 25, 60, 2.4 and 0.5 a second and up to 4096 × 2304, with
  each of the three writers: on macOS, on Windows on x64 and Arm, and with `ffmpeg` on Linux and macOS.
- **In the app** on one Mac: a video of the test stage, one at step 2, one cancelled, from the dialog and from Python.
- **The codecs of `ffmpeg`,** in the app on one Mac with ffmpeg 9.1: each from Python, HEVC from the dialog,
  in two passes and cancelled in them, and the toast.
- **Not tried:** those codecs on Windows and Linux; the app itself on Windows and Linux; other players; a Windows without media features; an hour of video.

## 6. Later

- **A final render** ([FINAL_RENDER.md](FINAL_RENDER.md)) could write its frames the same way.
- **Encoders on the graphics card** of Windows and Linux (NVENC, Quick Sync, AMF), when the processor's are too slow.

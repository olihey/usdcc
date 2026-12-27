# Sound samples

A second of 16-bit stereo, silent but for a 1 kHz tone of 10 ms that is loudest at exactly 0.25 s, on the
left at half of full level and on the right at a quarter. `tests/audio_decode_test.cpp` looks for the tone:
MP3 encoders put silence in front, and a decoder that leaves it in is late.

| File | Made with |
|---|---|
| `burst_44100.mp3`, `burst_48000.mp3` | LAME 4.1, 128 kbit/s |
| `burst_44100.flac`, `burst_48000.flac` | FFmpeg 9.1's FLAC encoder |

`flash_and_click.usda` plays one of them with a white flash, to hear and see whether sound and picture are in time
(`docs/in-progress/AUDIO_IMPLEMENTATION.md` §3.4).

[make_bursts.py](make_bursts.py) wrote them, from numbers alone: there is no recording and no music in this
folder, and none should come into it. It needs `lame` and `ffmpeg`; the tests don't.

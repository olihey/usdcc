"""Makes the sound samples of this folder: a short tone at a known place, in silence.

Run by hand (`python make_bursts.py`), with `lame` and `ffmpeg` on the PATH. The tests read
what it wrote, so they need neither.
"""

import math
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

SECONDS = 1.0
CENTRE = 0.25  # seconds: where the tone is loudest
HALF = 0.005  # seconds, on each side
HERTZ = 1000.0


def burst(time: float) -> float:
    """The left channel at `time`. The right one is half of it."""
    away = time - CENTRE
    if abs(away) >= HALF:
        return 0.0
    return 0.5 * (0.5 + 0.5 * math.cos(math.pi * away / HALF)) * math.cos(2 * math.pi * HERTZ * away)


def write_wav(path: Path, rate: int) -> None:
    """Writes the burst as 16-bit stereo."""
    with wave.open(str(path), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(rate)
        for n in range(int(SECONDS * rate)):
            left = round(burst(n / rate) * 32767)
            out.writeframesraw(struct.pack("<hh", left, round(left / 2)))


def main() -> None:
    """Encodes the burst at both rates."""
    folder = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory() as temporary:
        for rate in (44100, 48000):
            wav = Path(temporary) / f"burst_{rate}.wav"
            write_wav(wav, rate)
            # At 128 kbit/s lame turns the level down to 95%, which --scale takes back.
            subprocess.run(
                ["lame", "--silent", "-b", "128", "--scale", str(1 / 0.95), wav, folder / f"burst_{rate}.mp3"], check=True
            )
            subprocess.run(
                ["ffmpeg", "-v", "error", "-y", "-i", wav, "-fflags", "+bitexact", "-map_metadata", "-1",
                 "-flags:a", "+bitexact", folder / f"burst_{rate}.flac"],
                check=True,
            )


if __name__ == "__main__":
    main()

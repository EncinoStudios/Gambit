#!/usr/bin/env python3
"""Generates the audio test content (T16): GambitTests/Assets/Audio and Projects/FeatureTest/Assets/Audio.

    python3 tools/gen_test_audio.py

The signals are known, so tests check what the engine decodes against them: `signal()` here and its C++ twin in
GambitTests/src/Audio/AudioTestSignals.h. WAV files are written by this script; FLAC, Ogg Vorbis and MP3 are encoded
from them by ffmpeg (with libvorbis and libmp3lame), whose output differs a little from version to version. The files are
checked in, so ffmpeg is only needed to change them.
"""

from __future__ import annotations

import math
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TEST_OUTPUT = REPO_ROOT / "GambitTests/Assets/Audio"
FEATURE_OUTPUT = REPO_ROOT / "Projects/FeatureTest/Assets/Audio"

RAMP_RATE = 8000
RAMP_FRAMES = 2000
TONE_RATE = 8000
TONE_FRAMES = 4000
CLICK_FRAMES = 1000
CLICKS = (100, 500, 900)


def ramp() -> list[int]:
    """Every frame says where it is: a test reads the frame number off the sample."""
    return [(i - RAMP_FRAMES // 2) * 16 for i in range(RAMP_FRAMES)]


def sine(rate: int, frames: int, frequency: float, amplitude: float) -> list[int]:
    return [round(32767 * amplitude * math.sin(2.0 * math.pi * frequency * i / rate)) for i in range(frames)]


def clicks() -> list[int]:
    return [24576 if i in CLICKS else 0 for i in range(CLICK_FRAMES)]


def wav(rate: int, *channels: list[int]) -> bytes:
    frames = len(channels[0])
    data = b"".join(struct.pack("<h", channel[i]) for i in range(frames) for channel in channels)
    count = len(channels)
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(data), b"WAVE", b"fmt ", 16, 1, count, rate,
                         rate * 2 * count, 2 * count, 16, b"data", len(data))
    return header + data


def encode(source: bytes, target: Path, *arguments: str) -> None:
    with tempfile.TemporaryDirectory() as directory:
        input_path = Path(directory) / "input.wav"
        input_path.write_bytes(source)
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-i", str(input_path), "-map_metadata", "-1",
                        "-fflags", "+bitexact", "-flags:a", "+bitexact", *arguments, str(target)], check=True)


def test_content() -> None:
    TEST_OUTPUT.mkdir(parents=True, exist_ok=True)
    ramp_wav = wav(RAMP_RATE, ramp())
    (TEST_OUTPUT / "Ramp.wav").write_bytes(ramp_wav)
    (TEST_OUTPUT / "RampStereo.wav").write_bytes(wav(RAMP_RATE, ramp(), [-value for value in ramp()]))
    encode(ramp_wav, TEST_OUTPUT / "Ramp.flac", "-c:a", "flac")
    tone_wav = wav(TONE_RATE, sine(TONE_RATE, TONE_FRAMES, 440.0, 0.5))
    (TEST_OUTPUT / "Tone.wav").write_bytes(tone_wav)
    encode(tone_wav, TEST_OUTPUT / "Tone.flac", "-c:a", "flac")
    encode(tone_wav, TEST_OUTPUT / "Tone.ogg", "-c:a", "libvorbis", "-q:a", "5")
    encode(tone_wav, TEST_OUTPUT / "Tone.mp3", "-c:a", "libmp3lame", "-b:a", "32k")
    stereo = wav(TONE_RATE, sine(TONE_RATE, TONE_FRAMES, 440.0, 0.5), sine(TONE_RATE, TONE_FRAMES, 880.0, 0.25))
    encode(stereo, TEST_OUTPUT / "ToneStereo.ogg", "-c:a", "libvorbis", "-q:a", "5")
    (TEST_OUTPUT / "Click.wav").write_bytes(wav(RAMP_RATE, clicks()))


def music(rate: int, seconds: int, chords: list[tuple[float, ...]]) -> list[int]:
    """Soft chords, one after the other, each fading in and out: nothing clicks, also not where the piece loops."""
    frames = rate * seconds
    length = frames // len(chords)
    edge = rate // 4
    samples = []
    for i in range(frames):
        chord = chords[min(i // length, len(chords) - 1)]
        within = i % length
        envelope = min(1.0, within / edge, (length - within) / edge)
        value = sum(math.sin(2.0 * math.pi * frequency * i / rate) for frequency in chord) / len(chord)
        samples.append(round(32767 * 0.35 * envelope * value))
    return samples


def step(rate: int) -> list[int]:
    """A footstep: a short thump of low tones that dies away."""
    frames = rate // 10
    samples = []
    for i in range(frames):
        t = i / rate
        envelope = min(1.0, i / 32.0) * math.exp(-t * 45.0) * min(1.0, (frames - 1 - i) / 64.0)
        value = math.sin(2.0 * math.pi * 110.0 * t) + 0.5 * math.sin(2.0 * math.pi * 233.0 * t + 1.0)
        samples.append(round(32767 * 0.45 * envelope * value))
    return samples


def feature_content() -> None:
    FEATURE_OUTPUT.mkdir(parents=True, exist_ok=True)
    day = [(220.0, 277.18, 329.63), (246.94, 293.66, 369.99), (196.0, 246.94, 293.66), (220.0, 277.18, 329.63)]
    night = [(146.83, 174.61, 220.0), (130.81, 155.56, 196.0), (116.54, 146.83, 174.61), (146.83, 174.61, 220.0)]
    for name, chords in (("Day", day), ("Night", night)):
        encode(wav(11025, music(11025, 12, chords)), FEATURE_OUTPUT / f"{name}.ogg", "-c:a", "libvorbis", "-q:a", "1")
    (FEATURE_OUTPUT / "Step.wav").write_bytes(wav(22050, step(22050)))
    # A whole number of periods, so that it loops without a seam.
    (FEATURE_OUTPUT / "Hum.wav").write_bytes(wav(8000, sine(8000, 8000, 330.0, 0.5)))


def main() -> int:
    if shutil.which("ffmpeg") is None:
        print("gen_test_audio: ffmpeg with libvorbis and libmp3lame is needed", file=sys.stderr)
        return 1
    test_content()
    feature_content()
    return 0


if __name__ == "__main__":
    sys.exit(main())

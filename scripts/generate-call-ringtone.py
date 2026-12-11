#!/usr/bin/env python3
"""Generate MatterLeast's original, two-pulse incoming-call sound."""
import math
import struct
import wave
from pathlib import Path

RATE = 24000
DURATION = 2.4
PULSE = 0.38


def sample(time):
    value = 0.0
    for start in (0.035, 0.52):
        t = time - start
        if not 0 <= t < PULSE:
            continue
        attack = min(1.0, t / 0.025)
        release = min(1.0, (PULSE - t) / 0.055)
        envelope = attack * release * math.exp(-2.5 * t)
        phase = 2 * math.pi * t
        value += envelope * (
            0.27 * math.sin(phase * 440)
            + 0.17 * math.sin(phase * 659.255)
            + 0.06 * math.sin(phase * 880)
            + 0.025 * math.sin(phase * 1318.51)
        )
    return math.floor(value * 32767 + 0.5)


if __name__ == "__main__":
    path = Path(__file__).resolve().parents[1] / "resources" / "incoming-call.wav"
    pcm = b"".join(
        struct.pack("<h", sample(i / RATE)) for i in range(round(RATE * DURATION))
    )
    with wave.open(str(path), "wb") as output:
        output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        output.writeframes(pcm)

#!/usr/bin/env python3
"""Check native miximage samples against fixed FreeImage reference pixels."""

import pathlib
import sys

POINTS = [(605, 241), (672, 241), (782, 158), (489, 352), (578, 352), (793, 379)]
BASELINES = [
    [(220, 30, 20), (20, 40, 220), (250, 160, 20), (20, 200, 50), (180, 30, 200), (50, 50, 50)],
    [(220, 31, 20), (20, 40, 220), (249, 161, 20), (21, 200, 51), (181, 30, 201), (50, 50, 50)],
    [(220, 30, 20), (20, 40, 220), (250, 160, 20), (20, 180, 210), (180, 30, 200), (50, 50, 50)],
    [(220, 31, 20), (20, 40, 220), (249, 161, 20), (21, 180, 211), (181, 30, 201), (50, 50, 50)],
]
NAMES = ["miximage-all-overlays-png", "miximage-all-overlays-webp85",
         "miximage-cover-fallback-png", "miximage-cover-fallback-webp85"]


def check(directory):
    for index, expected in enumerate(BASELINES):
        data = (directory / f"mix-{index}.ppm").read_bytes()
        magic, dimensions, maximum, pixels = data.split(b"\n", 3)
        assert magic == b"P6" and dimensions == b"1280 720" and maximum == b"255"
        assert len(pixels) == 1280 * 720 * 3
        observed = [tuple(pixels[(y * 1280 + x) * 3:(y * 1280 + x) * 3 + 3])
                    for x, y in POINTS]
        for sample, (actual, wanted) in enumerate(zip(observed, expected)):
            tolerance = 1 if sample == 5 else (16 if index % 2 else 0)
            if any(abs(a - b) > tolerance for a, b in zip(actual, wanted)):
                raise AssertionError(f"{NAMES[index]} sample {sample}: expected {wanted} "
                                     f"+/-{tolerance}; got {actual}")
        print(f"PASS {NAMES[index]}: {observed}")


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))

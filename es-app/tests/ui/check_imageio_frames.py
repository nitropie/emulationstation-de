#!/usr/bin/env python3
"""Check preselected native ImageIO artwork pixels against the FreeImage baseline."""

import pathlib
import sys

CASES = {
    "gamelist-first": ([(500, 190), (775, 190), (500, 330), (775, 330)],
                       [(230, 25, 40), (25, 200, 70), (25, 55, 225), (235, 185, 20)], 0),
    "gamelist-second": ([(500, 190), (775, 190), (500, 330), (775, 330)],
                        [(230, 25, 40), (38, 125, 60), (25, 55, 225), (96, 83, 42)], 1),
    "system-view": ([(42, 165), (52, 187), (520, 240), (760, 240)],
                    [(9, 233, 186), (50, 50, 50), (231, 0, 19), (231, 0, 19)], 0),
}


def check(directory):
    for name, (points, expected, tolerance) in CASES.items():
        data = (directory / (name + ".ppm")).read_bytes()
        magic, dimensions, maximum, pixels = data.split(b"\n", 3)
        assert magic == b"P6" and dimensions == b"1280 720" and maximum == b"255"
        assert len(pixels) == 1280 * 720 * 3
        observed = [tuple(pixels[(y * 1280 + x) * 3 : (y * 1280 + x) * 3 + 3])
                    for x, y in points]
        if any(abs(a - b) > tolerance for actual, wanted in zip(observed, expected)
               for a, b in zip(actual, wanted)):
            raise AssertionError(f"{name}: expected {expected} +/-{tolerance}; got {observed}")
        print(f"PASS {name}: {observed} (tolerance {tolerance})")


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))

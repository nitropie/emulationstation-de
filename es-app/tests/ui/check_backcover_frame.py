#!/usr/bin/env python3
"""Check selected game art created by a valid local backcover response."""

import pathlib
import sys

raw = (pathlib.Path(sys.argv[1]) / "gamelist-first.ppm").read_bytes()
magic, dimensions, maximum, pixels = raw.split(b"\n", 3)
assert (magic, dimensions, maximum) == (b"P6", b"1280 720", b"255")
assert len(pixels) == 1280 * 720 * 3
points = [(550, 200), (725, 320)]
expected = [(230, 0, 0), (0, 0, 200)]
observed = [tuple(pixels[(y * 1280 + x) * 3:(y * 1280 + x) * 3 + 3]) for x, y in points]
assert observed == expected, f"expected {expected}, observed {observed}"
print(f"PASS screenscraper-backcover-valid native: {observed}")

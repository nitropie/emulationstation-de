#!/usr/bin/env python3
"""Check that every glyph board cell renders ink distinct from the missing-glyph box."""

import pathlib
import sys

WIDTH = 1280
HEIGHT = 720
CELL_X = 40
CELL_Y = 40
CELL_WIDTH = 200
CELL_HEIGHT = 120
CELL_PITCH = 240
CELLS = ("user", "shield", "disc", "controller", "missing")


def load(path):
    data = path.read_bytes()
    magic, dimensions, maximum, pixels = data.split(b"\n", 3)
    assert (magic, dimensions, maximum) == (b"P6", b"1280 720", b"255")
    assert len(pixels) == WIDTH * HEIGHT * 3
    return pixels


def pixel(pixels, x, y):
    offset = (y * WIDTH + x) * 3
    return tuple(pixels[offset:offset + 3])


def cell_shape(pixels, background, index):
    x0 = CELL_X + index * CELL_PITCH
    y0 = CELL_Y
    ink = []
    min_x = CELL_WIDTH
    min_y = CELL_HEIGHT
    max_x = -1
    max_y = -1
    for y in range(CELL_HEIGHT):
        for x in range(CELL_WIDTH):
            if pixel(pixels, x0 + x, y0 + y) != background:
                ink.append((x, y))
                min_x = min(min_x, x)
                min_y = min(min_y, y)
                max_x = max(max_x, x)
                max_y = max(max_y, y)
    if not ink:
        return 0, (0, 0, b"")

    width = max_x - min_x + 1
    height = max_y - min_y + 1
    rows = [bytearray(width * 3) for _ in range(height)]
    for x, y in ink:
        source = ((y0 + y) * WIDTH + x0 + x) * 3
        target = rows[y - min_y]
        offset = (x - min_x) * 3
        target[offset:offset + 3] = pixels[source:source + 3]
    return len(ink), (width, height, b"".join(bytes(row) for row in rows))


def check(directory):
    pixels = load(directory / "glyph-board.ppm")
    background = pixel(pixels, 0, 0)
    for corner in ((0, 0), (WIDTH - 1, 0), (0, HEIGHT - 1), (WIDTH - 1, HEIGHT - 1)):
        assert pixel(pixels, *corner) == background, (
            f"glyph board background differs at {corner}: {pixel(pixels, *corner)}"
        )

    shapes = {}
    for index, name in enumerate(CELLS):
        count, shape = cell_shape(pixels, background, index)
        shapes[name] = shape
        assert count >= 50, f"{name} glyph cell has no visible ink ({count} pixels)"

    missing_shape = shapes["missing"]
    for name in ("user", "shield", "disc", "controller"):
        assert shapes[name] != missing_shape, (
            f"{name} renders the missing-glyph box instead of its bundled font glyph"
        )

    for left_index, left in enumerate(("user", "shield", "disc", "controller")):
        for right in ("user", "shield", "disc", "controller")[left_index + 1:]:
            assert shapes[left] != shapes[right], (
                f"{left} and {right} render identical glyph shapes"
            )

    summary = ", ".join(
        f"{name}={shapes[name][0]}x{shapes[name][1]}"
        for name in CELLS
    )
    print(f"PASS glyph-vocabulary: every glyph differs from the missing-glyph box ({summary})")


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))

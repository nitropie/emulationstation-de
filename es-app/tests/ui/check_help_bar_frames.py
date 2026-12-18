#!/usr/bin/env python3
"""Check the menu help bar strip pixels and the unchanged theme help bar."""

import pathlib
import sys

WIDTH = 1280
HEIGHT = 720
STRIP = (20, 676, 110, 16)
ABOVE = (20, 620, 200, 20)
THEME_BACKGROUND = (50, 50, 50)
BLACK = (0, 0, 0)


def load(path):
    data = path.read_bytes()
    magic, dimensions, maximum, pixels = data.split(b"\n", 3)
    assert (magic, dimensions, maximum) == (b"P6", b"1280 720", b"255")
    assert len(pixels) == WIDTH * HEIGHT * 3
    return pixels


def region_bytes(pixels, box):
    x0, y0, width, height = box
    return b"".join(
        pixels[(y * WIDTH + x0) * 3:(y * WIDTH + x0 + width) * 3]
        for y in range(y0, y0 + height)
    )


def region_pixel(pixels, box, x, y):
    px, py, _, _ = box
    offset = ((py + y) * WIDTH + (px + x)) * 3
    return tuple(pixels[offset:offset + 3])


def check(directory):
    view = load(directory / "view-no-menu.ppm")
    main_menu = load(directory / "main-menu-open.ppm")
    presets = load(directory / "preset-list-open.ppm")

    view_strip = region_bytes(view, STRIP)
    expected_theme = bytes(THEME_BACKGROUND) * (STRIP[2] * STRIP[3])
    assert view_strip == expected_theme, (
        "no-menu help bar changed from the theme background: "
        f"first pixel {region_pixel(view, STRIP, 0, 0)}"
    )

    main_strip = region_bytes(main_menu, STRIP)
    preset_strip = region_bytes(presets, STRIP)
    black = bytes(BLACK) * (STRIP[2] * STRIP[3])
    assert main_strip == black, (
        "main menu help bar strip is not pure black: "
        f"first pixel {region_pixel(main_menu, STRIP, 0, 0)}"
    )
    assert preset_strip == black, (
        "launch preset list help bar strip is not pure black: "
        f"first pixel {region_pixel(presets, STRIP, 0, 0)}"
    )
    assert main_strip == preset_strip

    for name, pixels in (("main-menu-open", main_menu), ("preset-list-open", presets)):
        above = region_bytes(pixels, ABOVE)
        assert all(above[i:i + 3] != b"\x00\x00\x00"
                   for i in range(0, len(above), 3)), (
            f"{name}: the backdrop above the help bar contains pure black"
        )

    print("PASS helpbar-menu: help bar strip is black and identical in both menus; "
          "the backdrop above differs from black; no-menu help bar matches the theme")


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))

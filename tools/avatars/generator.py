#!/usr/bin/env python3
#  SPDX-License-Identifier: CC0-1.0
#
#  Deterministic generator for the baked-in avatar set.
#
#  Run from anywhere: `python3 tools/avatars/generator.py [output-dir]`. The
#  default output is resources/avatars, so a regeneration updates the shipped
#  manifest and images in place.
#
#  Every image is a 512x512 RGB icon: a full-bleed two-tone background with a soft highlight, and
#  one light focal shape with a gentle drop shadow. The 16 motifs are a dog, a witch on a broom in
#  front of the moon, a campfire, a Venus flytrap, a stick of dynamite, a detective's trenchcoat, a
#  wave, a set of chattering teeth, a star medal, a shield with crossed swords, a sandcastle, a
#  robot, a diving helmet, roller skates, a banana split and a hockey stick, each with its own
#  palette. Everything is drawn from shapes at 4x and downsampled with LANCZOS. There is no
#  randomness and no external input, so the same Pillow version produces the same bytes.

import json
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

SIZE = 512
SCALE = 4
S = SIZE * SCALE
GRID = 128

WHITE = "#FFFFFF"

# id, label, background top-left, background bottom-right
AVATARS = [
    ("dog", "Dog", "#F0C257", "#C98A1F"),
    ("dynamite", "Dynamite", "#62C175", "#1B6A47"),
    ("chattering-teeth", "Chattering teeth", "#F9953C", "#DB4F2B"),
    ("witch-moon", "Witch and moon", "#6B82B8", "#2A3566"),
    ("roller-skates", "Roller skates", "#D7DC4B", "#7FA526"),
    ("trenchcoat", "Trenchcoat", "#B79BEE", "#7B57CF"),
    ("campfire", "Campfire", "#582340", "#1F0C1C"),
    ("sandcastle", "Sandcastle", "#52B8EA", "#2A6FCB"),
    ("hockey-stick", "Hockey stick", "#DB4B3E", "#90202E"),
    ("flytrap", "Venus flytrap", "#23585A", "#0A2A30"),
    ("wave", "Wave", "#4F8DE6", "#1F4A9E"),
    ("banana-split", "Banana split", "#5AD6C0", "#23957F"),
    ("robot", "Robot", "#767383", "#27252F"),
    ("star-medal", "Star medal", "#6E6BE6", "#2D2A92"),
    ("shield-swords", "Shield and swords", "#BD915F", "#5E3B22"),
    ("diving-helmet", "Diving helmet", "#2E8C9A", "#0E4752"),
]
DEFAULT = "dog"


def hex_rgb(value):
    return tuple(int(value[i : i + 2], 16) for i in (1, 3, 5))


def mix(first, second, amount):
    return tuple(round(a + (b - a) * amount) for a, b in zip(first, second))


def clamp(value, low=0.0, high=1.0):
    return max(low, min(high, value))


def gradient(first, second, start, end):
    """A linear RGB gradient in 512-unit coordinates, `first` at `start` and `second` at `end`."""
    first, second = hex_rgb(first), hex_rgb(second)
    dx, dy = end[0] - start[0], end[1] - start[1]
    length = dx * dx + dy * dy
    grid = Image.new("RGB", (GRID, GRID))
    pixels = []
    for j in range(GRID):
        y = (j + 0.5) * SIZE / GRID
        for i in range(GRID):
            x = (i + 0.5) * SIZE / GRID
            t = clamp(((x - start[0]) * dx + (y - start[1]) * dy) / length)
            pixels.append(mix(first, second, t))
    grid.putdata(pixels)
    return grid.resize((S, S), Image.BILINEAR)


def vertical(first, second, top, bottom):
    return gradient(first, second, (0, place_y(top)), (0, place_y(bottom)))


def radial_mask(cx, cy, radius):
    grid = Image.new("L", (GRID, GRID))
    pixels = []
    for j in range(GRID):
        y = (j + 0.5) * SIZE / GRID
        for i in range(GRID):
            x = (i + 0.5) * SIZE / GRID
            t = clamp(math.hypot(x - cx, y - cy) / radius)
            pixels.append(round(255 * (1 - t) ** 2))
    grid.putdata(pixels)
    return grid.resize((S, S), Image.BILINEAR)


# Each icon is drawn in a 512-unit design space and then zoomed about the canvas centre.
VIEW = {"k": 1.0, "dx": 0.0, "dy": 0.0}


def place_x(x):
    return 256 + (x - 256) * VIEW["k"] + VIEW["dx"]


def place_y(y):
    return 256 + (y - 256) * VIEW["k"] + VIEW["dy"]


def u(value):
    return value * SCALE


def polar(cx, cy, radius, degrees):
    """A point `radius` away from the centre; 0 degrees is up and angles grow clockwise."""
    angle = math.radians(degrees)
    return (cx + radius * math.sin(angle), cy - radius * math.cos(angle))


def painted(fn):
    mask = Image.new("L", (S, S), 0)
    fn(ImageDraw.Draw(mask))
    return mask


def scaled(points):
    return [(u(place_x(x)), u(place_y(y))) for x, y in points]


def disc(cx, cy, radius):
    return painted(lambda d: d.ellipse(scaled([(cx - radius, cy - radius),
                                               (cx + radius, cy + radius)]), fill=255))


def polygon(points):
    return painted(lambda d: d.polygon(scaled(points), fill=255))


def rect(left, top, right, bottom):
    return polygon([(left, top), (right, top), (right, bottom), (left, bottom)])


def capsule(start, end, width):
    def draw(d):
        d.line(scaled([start, end]), fill=255, width=round(u(width * VIEW["k"])))
        for x, y in (start, end):
            d.ellipse(scaled([(x - width / 2, y - width / 2), (x + width / 2, y + width / 2)]),
                      fill=255)

    return painted(draw)


def rounded_rect(left, top, right, bottom, radius):
    return painted(lambda d: d.rounded_rectangle(scaled([(left, top), (right, bottom)]),
                                                 radius=u(radius * VIEW["k"]), fill=255))


def ellipse(cx, cy, rx, ry, degrees):
    """An ellipse whose long axis `rx` points `degrees` clockwise from the right."""
    angle = math.radians(degrees)
    points = []
    for step in range(96):
        t = 2 * math.pi * step / 96
        px, py = rx * math.cos(t), ry * math.sin(t)
        points.append((cx + px * math.cos(angle) - py * math.sin(angle),
                       cy + px * math.sin(angle) + py * math.cos(angle)))
    return polygon(points)


def bezier(p0, p1, p2, p3, steps=48):
    points = []
    for step in range(steps + 1):
        t = step / steps
        a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3
        points.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0],
                       a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return points


def ribbon(points, widths):
    """A polygon of varying width along a polyline."""
    left, right = [], []
    for index, (x, y) in enumerate(points):
        x0, y0 = points[max(index - 1, 0)]
        x1, y1 = points[min(index + 1, len(points) - 1)]
        length = math.hypot(x1 - x0, y1 - y0)
        nx, ny = -(y1 - y0) / length, (x1 - x0) / length
        half = widths[index] / 2
        left.append((x + nx * half, y + ny * half))
        right.append((x - nx * half, y - ny * half))
    return polygon(left + right[::-1])


def drop(tip, center, radius):
    """The convex hull of a circle and a point: a teardrop."""
    dx, dy = tip[0] - center[0], tip[1] - center[1]
    distance = math.hypot(dx, dy)
    base = math.atan2(dy, dx)
    spread = math.acos(radius / distance)
    side_a = (center[0] + radius * math.cos(base + spread),
              center[1] + radius * math.sin(base + spread))
    side_b = (center[0] + radius * math.cos(base - spread),
              center[1] + radius * math.sin(base - spread))
    return union(polygon([tip, side_a, side_b]), disc(center[0], center[1], radius))


def sparkle(cx, cy, radius):
    points = []
    for step in range(8):
        r = radius if step % 2 == 0 else radius * 0.26
        points.append(polar(cx, cy, r, step * 45))
    return polygon(points)


def union(*masks):
    result = masks[0]
    for mask in masks[1:]:
        result = ImageChops.lighter(result, mask)
    return result


def intersect(first, second):
    return ImageChops.multiply(first, second)


def rounded(mask, radius):
    """Round the corners of a mask by blurring it and sharpening the edge again."""
    blurred = mask.filter(ImageFilter.GaussianBlur(u(radius * VIEW["k"]) * 0.6))
    return blurred.point(lambda v: round(clamp((v - 127.5) * 8 + 127.5, 0, 255)))


class Canvas:
    def __init__(self, top, bottom):
        self.shade = mix(hex_rgb(bottom), (0, 0, 0), 0.55)
        self.image = gradient(top, bottom, (0, 0), (SIZE, SIZE))
        # A soft highlight up and to the left of centre lifts the flat background.
        glow = radial_mask(190, 170, 360).point(lambda v: round(v * 0.20))
        self.image.paste(Image.new("RGB", (S, S), hex_rgb("#FFFFFF")), (0, 0), glow)

    def add(self, mask, fill, opacity=1.0, shadow=True):
        if shadow:
            self._shadow(mask, opacity)
        if isinstance(fill, str):
            fill = Image.new("RGB", (S, S), hex_rgb(fill))
        if opacity < 1:
            mask = mask.point(lambda v: round(v * opacity))
        self.image.paste(fill, (0, 0), mask)

    def _shadow(self, mask, opacity):
        small = mask.resize((SIZE, SIZE), Image.BOX)
        blurred = small.filter(ImageFilter.GaussianBlur(11))
        offset = ImageChops.offset(blurred, 0, 9)
        alpha = offset.point(lambda v: round(v * 0.30 * opacity)).resize((S, S), Image.BILINEAR)
        self.image.paste(Image.new("RGB", (S, S), self.shade), (0, 0), alpha)

    def result(self):
        return self.image.resize((SIZE, SIZE), Image.LANCZOS)


def witch_moon(c):
    ink = "#1A1432"
    disc_mask = disc(250, 254, 150)
    c.add(disc_mask, vertical("#FFF6D6", "#F0CF84", 104, 404))
    for x, y, r in ((196, 186, 24), (306, 312, 18), (190, 306, 13), (326, 190, 10)):
        c.add(intersect(disc(x, y, r), disc_mask), "#E9C777", opacity=0.55, shadow=False)

    c.add(sparkle(410, 132, 24), "#FFF6D6", shadow=False)
    c.add(sparkle(112, 150, 15), "#FFF6D6", shadow=False)
    c.add(sparkle(424, 366, 12), "#FFF6D6", shadow=False)

    bristles = rounded(polygon([(156, 308), (90, 284), (64, 306), (70, 326), (66, 344),
                                (92, 352), (156, 332)]), 6)
    c.add(union(capsule((118, 320), (404, 262), 14), bristles), ink)
    c.add(capsule((162, 304), (162, 336), 10), "#4A3D78", shadow=False)
    witch = union(
        ribbon([(258, 292), (272, 250), (286, 206)], [58, 52, 44]),
        polygon([(248, 260), (292, 268), (314, 332), (268, 350), (222, 338), (206, 312)]),
        capsule((284, 216), (334, 276), 17),
        disc(296, 184, 23),
        ribbon(bezier((300, 168), (282, 132), (252, 110), (222, 100)),
               [64 * (1 - i / 48) + 2 for i in range(49)]),
        ellipse(298, 168, 48, 12, -8),
        ribbon(bezier((282, 196), (262, 214), (250, 226), (236, 250)),
               [22 * (1 - i / 48) + 5 for i in range(49)]),
    )
    c.add(rounded(witch, 4), ink)


def star_medal(c):
    centre = (256, 334)
    for sign in (1, -1):
        line = [(256 + sign * 56 + (256 - (256 + sign * 56)) * i / 20, 66 + 170 * i / 20)
                for i in range(21)]
        band = ribbon(line, [64] * 21)
        cut = rect(0, 70, 512, 300)
        c.add(intersect(band, cut), "#D8404E")
        c.add(intersect(ribbon(line, [42] * 21), cut), "#FFF6E3", shadow=False)
        c.add(intersect(ribbon(line, [20] * 21), cut), "#2E4C9C", shadow=False)

    c.add(disc(*centre, 104), vertical("#FFE594", "#DFA73A", 230, 438))
    c.add(disc(*centre, 86), vertical("#D89B34", "#B97A22", 248, 420), shadow=False)
    c.add(disc(*centre, 76), vertical("#5F7B3C", "#3F5A28", 258, 410), shadow=False)

    outer, inner = 60, 27
    points = [polar(*centre, outer if i % 2 == 0 else inner, i * 36) for i in range(10)]
    facets = Image.new("RGB", (S, S), hex_rgb("#F7C04A"))
    draw = ImageDraw.Draw(facets)
    for i in range(5):
        tip = polar(*centre, outer * 1.4, i * 72)
        left = polar(*centre, inner, i * 72 - 36)
        right = polar(*centre, inner, i * 72 + 36)
        draw.polygon(scaled([centre, tip, left]), fill=hex_rgb("#FFE59B"))
        draw.polygon(scaled([centre, tip, right]), fill=hex_rgb("#F4B33D"))
    c.add(rounded(polygon(points), 3), facets, shadow=False)


def wave(c):
    badge = disc(256, 256, 156)
    c.add(badge, vertical("#FFFFFF", "#DCEBFF", 100, 412))
    bands = (
        (244, 22, 0.0, "#86B6F4"),
        (290, 20, 1.7, "#4F82DE"),
        (336, 18, 3.4, "#2A5AB4"),
    )
    for level, amplitude, phase, colour in bands:
        points = [(x, level + amplitude * math.sin(2 * math.pi * x / 250 + phase))
                  for x in range(80, 441, 4)]
        points += [(440, 440), (80, 440)]
        c.add(intersect(polygon(points), badge), colour, shadow=False)


def campfire(c):
    outer = union(drop((276, 84), (256, 292), 86), drop((176, 178), (204, 318), 52),
                  ellipse(230, 340, 56, 36, 0))
    c.add(rounded(outer, 6), vertical("#FFB347", "#F04A3C", 84, 376))
    c.add(rounded(drop((262, 208), (256, 312), 46), 4), vertical("#FFF1BF", "#FFC84F", 208, 358))

    wood = vertical("#B4733F", "#6E3F22", 330, 426)
    for start, end in (((118, 404), (394, 350)), ((118, 350), (394, 404))):
        c.add(capsule(start, end, 46), wood)
        for x, y in (start, end):
            c.add(disc(x, y, 23), "#E9B87A", shadow=False)
            c.add(disc(x, y, 12), "#C28A52", shadow=False)


def dynamite(c):
    angle = math.radians(28)

    def r(x, y):
        dx, dy = x - 256, y - 256
        return (256 + dx * math.cos(angle) - dy * math.sin(angle),
                256 + dx * math.sin(angle) + dy * math.cos(angle))

    def box(left, top, right, bottom):
        return polygon([r(left, top), r(right, top), r(right, bottom), r(left, bottom)])

    left, right, top, bottom = 196, 316, 176, 428
    body = rounded(box(left, top, right, bottom), 12)
    c.add(body, vertical("#F4604F", "#C42C3C", 150, 440))
    # Shade the right side of the stick.
    c.add(intersect(body, box(268, 150, 340, 440)), "#B02636", opacity=0.45, shadow=False)
    # Paper label with two stripes.
    label = intersect(body, box(150, 262, 360, 346))
    c.add(label, "#FFF1D6", shadow=False)
    c.add(intersect(body, box(268, 262, 340, 346)), "#E9D3AE", opacity=0.6, shadow=False)
    for y in (262, 336):
        c.add(intersect(body, box(150, y, 360, y + 10)), "#7A1F2E", shadow=False)

    # The cut end and the fuse.
    c.add(ellipse(*r(256, top), 60, 17, 28), "#8E2233", shadow=False)
    c.add(ellipse(*r(256, top - 3), 52, 13, 28), "#F4D9B0", shadow=False)
    fuse = bezier(r(256, top - 3), r(256, 118), r(318, 118), r(338, 66))
    c.add(ribbon(fuse, [12] * len(fuse)), "#F1DFB4")
    tip = fuse[-1]
    spark = polygon([(tip[0] + (30 if i % 2 == 0 else 12) * math.sin(math.radians(i * 22.5)),
                      tip[1] - (30 if i % 2 == 0 else 12) * math.cos(math.radians(i * 22.5)))
                     for i in range(16)])
    c.add(spark, vertical("#FFF3A0", "#FFB52E", 36, 96), shadow=False)
    c.add(disc(*tip, 9), WHITE, shadow=False)


def trenchcoat(c):
    tan = vertical("#E8C890", "#BC8D56", 112, 430)
    body = rounded(polygon([(176, 136), (336, 136), (350, 250), (374, 430), (138, 430),
                            (162, 250)]), 10)
    c.add(body, tan)

    c.add(polygon([(214, 128), (298, 128), (256, 266)]), "#4A382B", shadow=False)
    c.add(polygon([(228, 128), (284, 128), (256, 196)]), "#FFF3DC", shadow=False)
    c.add(polygon([(244, 150), (268, 150), (256, 232), (256, 232)]), "#B8403F", shadow=False)

    for sign in (1, -1):
        def sx(x):
            return 256 + sign * (x - 256)

        lapel = polygon([(sx(212), 124), (sx(172), 168), (sx(186), 206), (sx(176), 222),
                         (sx(230), 288), (sx(258), 270)])
        c.add(rounded(lapel, 3), vertical("#F4DDAE", "#DDB77C", 124, 288))
        flap = polygon([(sx(214), 128), (sx(176), 148), (sx(196), 106), (sx(240), 112)])
        c.add(rounded(flap, 3), "#F4DDAE")

    c.add(capsule((256, 268), (256, 430), 7), "#A87A45", opacity=0.8, shadow=False)
    c.add(rounded_rect(152, 302, 360, 332, 8), vertical("#A8773F", "#8A5F2F", 302, 332))
    c.add(rounded_rect(232, 298, 280, 336, 6), "#EBC86A", shadow=False)
    c.add(rounded_rect(244, 310, 268, 324, 3), "#8A5F2F", shadow=False)
    for y in (362, 398):
        for x in (222, 290):
            c.add(disc(x, y, 10), "#6E4A27", shadow=False)

    for sign in (1, -1):
        def sx(x):
            return 256 + sign * (x - 256)

        path = [(sx(x), y) for x, y in bezier((176, 156), (148, 214), (132, 292), (120, 372))]
        widths = [66 - 8 * i / (len(path) - 1) for i in range(len(path))]
        sleeve = ribbon(path, widths)
        c.add(sleeve, vertical("#E3C187", "#B88950", 150, 380))
        cuff = ribbon(path[-10:], widths[-10:])
        c.add(cuff, "#9A6E3E", shadow=False)
def chattering_teeth(c):
    for x, y in ((204, 78), (312, 86)):
        c.add(capsule((x, y + 40), (x, 150), 22), vertical("#F4708A", "#D43A5E", 118, 196))
        c.add(disc(x, y, 56), vertical("#FFFFFF", "#E1E7F1", y - 56, y + 56))
        c.add(disc(x - 10, y + 8, 25), "#1B1522", shadow=False)
        c.add(disc(x - 18, y - 1, 7), WHITE, shadow=False)
    c.add(rounded_rect(96, 168, 416, 348, 44), vertical("#5A1A2E", "#33101E", 168, 348),
          shadow=False)
    for upper in (True, False):
        def y(value):
            return value if upper else 516 - value

        for i in range(6):
            x = 108 + 50 * i
            end = 254 - 18 * ((i - 2.5) / 2.5) ** 2
            top, bottom = sorted((y(170), y(end)))
            fill = vertical("#FFFFFF", "#E1E7F1", 170, 254) if upper \
                else vertical("#E1E7F1", "#FFFFFF", 262, 346)
            c.add(rounded_rect(x, top, x + 46, bottom, 16), fill, shadow=False)
        top, bottom = sorted((y(118), y(196)))
        c.add(rounded_rect(84, top, 428, bottom, 40), vertical("#F4708A", "#D43A5E", 118, 196)
              if upper else vertical("#D43A5E", "#F4708A", 320, 398))
def diving_helmet(c):
    brass = vertical("#FFDF93", "#D58E37", 96, 392)
    c.add(rounded_rect(142, 322, 370, 394, 24), vertical("#EBB058", "#B87430", 322, 394))
    for x in range(176, 340, 40):
        c.add(disc(x, 372, 8), "#FFE7B0", shadow=False)
    c.add(disc(256, 92, 18), vertical("#F4C16A", "#C98334", 74, 110))
    sphere = disc(256, 226, 124)
    c.add(sphere, brass)
    c.add(intersect(ellipse(204, 158, 50, 22, -40), sphere), WHITE, opacity=0.32, shadow=False)
    for x in (160, 352):
        c.add(disc(x, 234, 24), vertical("#C98334", "#9A5C24", 210, 258), shadow=False)
        c.add(disc(x, 234, 16), vertical("#1B4560", "#2F7392", 218, 250), shadow=False)
    c.add(disc(256, 228, 66), vertical("#C98334", "#8D5420", 162, 294), shadow=False)
    for i in range(8):
        c.add(disc(*polar(256, 228, 57, i * 45 + 22), 5), "#FFE7B0", shadow=False)
    c.add(disc(256, 228, 45), vertical("#173A52", "#2F7392", 183, 273), shadow=False)
    glass = disc(256, 228, 45)
    c.add(intersect(ellipse(238, 208, 20, 9, -40), glass), WHITE, opacity=0.5, shadow=False)


def roller_skates(c):
    def t(points):
        return [(x - 28, y - 14) for x, y in points]

    ink = "#2B2F4A"
    boot = rounded(polygon(t([(138, 118), (270, 118), (280, 222), (398, 260), (440, 300),
                              (440, 338), (138, 338)])), 16)
    c.add(boot, vertical("#FFFFFF", "#E7EAF0", 104, 324))
    cuff = polygon(t([(100, 112), (320, 112), (320, 164), (100, 164)]))
    c.add(intersect(cuff, boot), "#E8407F", shadow=False)
    for y in (186, 214):
        a, b = t([(244, y), (284, y)])
        c.add(capsule(a, b, 12), "#E8407F", shadow=False)
    a, b = t([(100, 343), (452, 343)])
    c.add(capsule(a, b, 28), ink)
    for x in (186, 388):
        c.add(rounded_rect(*t([(x - 15, 352)])[0], *t([(x + 15, 376)])[0], 6), ink,
              shadow=False)
    for x in (186, 388):
        centre = t([(x, 388)])[0]
        c.add(disc(*centre, 42), vertical("#F25A9F", "#C42576", 346, 430))
        c.add(disc(*centre, 16), "#FFF6E3", shadow=False)


def banana_split(c):
    def banana(points):
        widths = [12 + 36 * math.sin(math.pi * i / (len(points) - 1)) ** 0.8
                  for i in range(len(points))]
        c.add(ribbon(points, widths), vertical("#FFE873", "#F2B63A", 160, 320))
        c.add(disc(*points[0], 8), "#7A5A2A", shadow=False)

    arc = bezier((92, 318), (68, 236), (116, 172), (216, 166))
    banana(arc)
    banana([(512 - x, y) for x, y in arc])

    c.add(disc(172, 262, 60), vertical("#FFA3BD", "#E0587E", 202, 322))
    c.add(disc(340, 262, 60), vertical("#A66D49", "#6B4028", 202, 322))
    c.add(disc(256, 218, 66), vertical("#FFFAEA", "#F4E2B8", 152, 284))
    c.add(capsule((258, 152), (282, 108), 9), "#3F7D3A", shadow=False)
    c.add(disc(256, 156, 21), vertical("#FF5870", "#D01E3C", 135, 177))
    c.add(intersect(ellipse(249, 149, 7, 4, -40), disc(256, 156, 21)), WHITE, opacity=0.6,
          shadow=False)

    c.add(rounded_rect(196, 384, 316, 406, 8), "#BFD6EB")
    bowl = union(intersect(ellipse(256, 312, 176, 78, 0), polygon([(60, 306), (452, 306),
                                                                   (452, 430), (60, 430)])),
                 rounded_rect(80, 296, 432, 320, 11))
    c.add(bowl, vertical("#FFFFFF", "#CBE1F3", 296, 394))


def hockey_stick(c):
    def p(x, y):
        return (x - 55, y + 12)

    ink = "#2B2F4A"
    shaft = capsule(p(150, 80), p(274, 338), 34)
    blade = capsule(p(274, 358), p(392, 346), 50)
    c.add(union(shaft, blade), vertical("#FFF3D8", "#F0D9AE", 80, 380))
    straps = union(*[polygon([p(300 + 22 * i, 380), p(314 + 22 * i, 380), p(336 + 22 * i, 326),
                             p(322 + 22 * i, 326)]) for i in range(4)])
    c.add(intersect(straps, blade), ink, shadow=False)
    c.add(intersect(capsule(p(150, 80), p(166, 114), 38), shaft), ink, shadow=False)

    puck = union(ellipse(*p(436, 408), 50, 20, 0), ellipse(*p(436, 386), 50, 20, 0),
                 polygon([p(386, 386), p(486, 386), p(486, 408), p(386, 408)]))
    c.add(puck, "#1F2538")
    c.add(ellipse(*p(436, 386), 50, 20, 0), "#3B4660", shadow=False)
    c.add(ellipse(*p(420, 382), 18, 5, 0), WHITE, opacity=0.28, shadow=False)


def dog(c):
    for sign in (-1, 1):
        c.add(ellipse(256 + sign * 106, 232, 88, 40, 90 - sign * 25),
              vertical("#8A5532", "#5A331C", 150, 312))
    head = ellipse(256, 250, 108, 120, 0)
    c.add(head, vertical("#EBBA80", "#C98E55", 130, 372))
    blaze = polygon([(244, 128), (268, 128), (302, 310), (210, 310)])
    c.add(intersect(blaze, head), "#FFF3E0", shadow=False)
    c.add(ellipse(256, 322, 70, 52, 0), vertical("#FFF8EC", "#F4E4CC", 270, 374))
    for x in (212, 300):
        c.add(disc(x, 240, 14), "#2B2230", shadow=False)
    nose = union(ellipse(256, 300, 36, 22, 0), polygon([(224, 302), (288, 302), (256, 332)]))
    c.add(nose, "#2B2230", shadow=False)
    c.add(ellipse(256, 368, 18, 22, 0), "#F46F8B", shadow=False)
    for x0, x1, x2 in ((256, 240, 222), (256, 272, 290)):
        c.add(capsule((256, 328), (256, 348), 9), "#2B2230", shadow=False)
        c.add(capsule((x0, 348), (x1, 360), 9), "#2B2230", shadow=False)
        c.add(capsule((x1, 360), (x2, 350), 9), "#2B2230", shadow=False)


def flytrap(c):
    light, deep = "#C9F089", "#5CB946"
    base = (256, 292)
    stem = ribbon(bezier((256, 442), (246, 390), (266, 350), (256, 306)), [26] * 49)
    c.add(union(stem, ellipse(176, 410, 62, 20, 28), ellipse(336, 410, 62, 20, -28)),
          vertical("#9FDB63", "#46A33F", 300, 450))

    def lobe(angle):
        inner_sign = -1 if angle > 0 else 1
        length, bulge = 200, 0.30
        ax, ay = math.sin(math.radians(angle)), -math.cos(math.radians(angle))
        nx, ny = -ay, ax

        def point(along, across):
            return (base[0] + (ax * along + nx * across) * length,
                    base[1] + (ay * along + ny * across) * length)

        def lens(a0, a1, spread):
            start, end = point(a0, 0), point(a1, 0)
            top = bezier(start, point(a0 + 0.2, spread), point(a1 - 0.2, spread), end)
            bottom = bezier(end, point(a1 - 0.2, -spread), point(a0 + 0.2, -spread), start)
            return polygon(top + bottom)

        body = rounded(lens(0, 1, bulge), 6)
        edge = bezier(point(0, 0), point(0.2, inner_sign * bulge), point(0.8, inner_sign * bulge),
                      point(1, 0))
        teeth = []
        for i in range(8):
            index = round(len(edge) * (0.34 + 0.085 * i))
            index = min(index, len(edge) - 2)
            (x0, y0), (x1, y1) = edge[index - 1], edge[index + 1]
            tl = math.hypot(x1 - x0, y1 - y0)
            tx, ty = (x1 - x0) / tl, (y1 - y0) / tl
            px, py = edge[index]
            out_x, out_y = nx * inner_sign, ny * inner_sign
            teeth.append(polygon([(px - tx * 11 - out_x * 6, py - ty * 11 - out_y * 6),
                                  (px + tx * 11 - out_x * 6, py + ty * 11 - out_y * 6),
                                  (px + out_x * 27 + tx * 8, py + out_y * 27 + ty * 8)]))
        c.add(union(body, *teeth), vertical(light, deep, 130, 330))
        c.add(lens(0.1, 0.9, 0.17), vertical("#FF7B9B", "#C93258", 150, 310), shadow=False)

    lobe(44)
    lobe(-44)

def robot(c):
    c.add(capsule((256, 168), (256, 112), 16), "#C7D1DE")
    c.add(disc(256, 96, 22), vertical("#FFB45A", "#F2792E", 74, 118))
    for x in (124, 388):
        c.add(rounded_rect(x - 16, 240, x + 16, 312, 12), vertical("#B9C5D4", "#8696AB", 240, 312))
    c.add(rounded_rect(132, 160, 380, 392, 56), vertical("#FFFFFF", "#C8D2DF", 160, 392))
    c.add(rounded_rect(164, 192, 348, 304, 38), vertical("#2A3A52", "#172233", 192, 304),
          shadow=False)
    for x in (214, 298):
        c.add(disc(x, 248, 28), vertical("#92F4FF", "#35C6E6", 220, 276), shadow=False)
        c.add(disc(x - 8, 240, 8), WHITE, opacity=0.8, shadow=False)
    c.add(rounded_rect(188, 324, 324, 366, 16), vertical("#2A3A52", "#172233", 324, 366),
          shadow=False)
    for i in range(5):
        x = 210 + 23 * i
        c.add(capsule((x, 336), (x, 354), 11), "#DCE5F0", shadow=False)


def shield_swords(c):
    centre = (256, 262)

    def sword(angle):
        direction = (math.sin(math.radians(angle)), math.cos(math.radians(angle)))

        def at(s):
            return (centre[0] + direction[0] * s, centre[1] + direction[1] * s)

        count = 24
        points = [at(-215 + 345 * i / count) for i in range(count + 1)]
        widths = [34 * min(1.0, (i / count) / 0.1) + 1 for i in range(count + 1)]
        c.add(ribbon(points, widths), vertical("#FFFFFF", "#C3CEDC", 90, 360))
        px, py = -direction[1], direction[0]
        guard = at(130)
        c.add(capsule((guard[0] - px * 54, guard[1] - py * 54),
                      (guard[0] + px * 54, guard[1] + py * 54), 18), "#F3C45A")
        c.add(capsule(at(136), at(194), 19), "#8E2F3C", shadow=False)
        c.add(disc(*at(208), 17), "#F3C45A")

    sword(38)
    sword(-38)

    def shield(scale):
        def sx(x):
            return 256 + (x - 256) * scale

        def sy(y):
            return 262 + (y - 262) * scale

        right = [(sx(x), sy(y)) for x, y in bezier((352, 262), (352, 336), (312, 382), (256, 414))]
        left = [(512 - x, y) for x, y in right][::-1]
        return rounded(polygon([(sx(160), sy(146)), (sx(352), sy(146))] + right + left), 6)

    outer = shield(0.9)
    c.add(outer, vertical("#FFF1C9", "#E6BE70", 156, 392))
    field = shield(0.75)
    c.add(field, vertical("#E4505C", "#A52A3E", 168, 378), shadow=False)
    chevron = polygon([(256, 220), (330, 284), (330, 316), (256, 252), (182, 316), (182, 284)])
    c.add(intersect(chevron, field), "#FFE08A", shadow=False)


def sandcastle(c):
    sand = vertical("#FFEDC2", "#EDC47A", 150, 400)
    shade = "#E7BA70"

    def tower(left, top, right, bottom, count):
        width = right - left
        merlon = width / (2 * count - 1)
        parts = [rect(left, top, right, bottom)]
        for i in range(count):
            x = left + 2 * i * merlon
            parts.append(rect(x, top - 26, x + merlon, top + 2))
        return union(*parts)

    c.add(ellipse(256, 398, 200, 38, 0), vertical("#F4CF86", "#D9A957", 360, 436))
    towers = [tower(118, 250, 196, 400, 2), tower(316, 250, 394, 400, 2),
              tower(204, 178, 308, 400, 3), rect(190, 300, 322, 400)]
    castle = union(*towers)
    c.add(castle, sand)
    c.add(intersect(castle, union(rect(157, 150, 200, 420), rect(256, 150, 314, 420),
                                  rect(355, 150, 400, 420))), shade, shadow=False)
    ink = "#B7803F"
    c.add(union(disc(256, 340, 24), rect(232, 340, 280, 400)), ink, shadow=False)
    for x, y in ((157, 290), (355, 290), (230, 214), (282, 214)):
        c.add(rounded_rect(x - 8, y - 16, x + 8, y + 16, 8), ink, shadow=False)
    c.add(capsule((256, 152), (256, 86), 9), "#8A5A2B", shadow=False)
    c.add(polygon([(260, 88), (260, 128), (318, 108)]), "#EE5A4E", shadow=False)


DRAWERS = {
    "witch-moon": witch_moon,
    "star-medal": star_medal,
    "wave": wave,
    "campfire": campfire,
    "dynamite": dynamite,
    "trenchcoat": trenchcoat,
    "chattering-teeth": chattering_teeth,
    "diving-helmet": diving_helmet,
    "roller-skates": roller_skates,
    "banana-split": banana_split,
    "hockey-stick": hockey_stick,
    "dog": dog,
    "flytrap": flytrap,
    "robot": robot,
    "shield-swords": shield_swords,
    "sandcastle": sandcastle,
}


# Zoom and offset per icon so every focal shape fills a similar share of the canvas.
VIEWS = {
    "dog": (1.12, 0, 0),
    "hockey-stick": (1.06, 0, 0),
    "flytrap": (1.08, 0, 0),
    "diving-helmet": (1.06, 0, 0),
    "trenchcoat": (1.0, 0, -12),
    "dynamite": (1.12, -20, 4),
    
    "campfire": (1.06, 0, 0),
    "chattering-teeth": (1.0, 0, 42),
    "star-medal": (1.02, 0, -2),
    "robot": (1.0, 0, 18),
    "shield-swords": (1.0, 0, 6),
    "sandcastle": (1.04, 0, -4),
}


def draw_avatar(avatar_id, top, bottom):
    canvas = Canvas(top, bottom)
    k, dx, dy = VIEWS.get(avatar_id, (1.0, 0, 0))
    VIEW.update(k=k, dx=dx, dy=dy)
    try:
        DRAWERS[avatar_id](canvas)
    finally:
        VIEW.update(k=1.0, dx=0.0, dy=0.0)
    return canvas.result()


def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    output = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "resources", "avatars")
    os.makedirs(output, exist_ok=True)

    manifest = {"version": 1, "default": DEFAULT, "avatars": []}
    for avatar_id, label, top, bottom in AVATARS:
        image = draw_avatar(avatar_id, top, bottom)
        file_name = avatar_id + ".png"
        image.save(os.path.join(output, file_name), format="PNG", optimize=False,
                   compress_level=9)
        manifest["avatars"].append({"id": avatar_id, "file": file_name, "label": label})

    with open(os.path.join(output, "avatars.json"), "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
        handle.write("\n")


if __name__ == "__main__":
    main()

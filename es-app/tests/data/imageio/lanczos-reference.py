#!/usr/bin/env python3
"""Independent Lanczos-3 reference for the flat interior scraper test probes."""

import math


def sinc(x):
    return 1.0 if x == 0 else math.sin(math.pi * x) / (math.pi * x)


def weights(src, dst, output):
    scale = min(1.0, dst / src)
    center = (output + 0.5) * src / dst - 0.5
    radius = 3.0 / scale
    samples = []
    for i in range(math.ceil(center - radius), math.floor(center + radius) + 1):
        x = (center - i) * scale
        if abs(x) < 3:
            samples.append((min(max(i, 0), src - 1), sinc(x) * sinc(x / 3)))
    total = sum(weight for _, weight in samples)
    return [(i, weight / total) for i, weight in samples]


def reference(w, h, out_w, out_h, alpha, px, py):
    x_weights = weights(w, out_w, px)
    y_weights = weights(h, out_h, py)
    pixel = [0.0] * 4
    for x, wx in x_weights:
        for y, wy in y_weights:
            a = alpha if x < w // 2 else 255
            bgra = (40 if x < w // 2 else 200,
                    30 if y < (h + 1) // 2 else 170,
                    220 if x < w // 2 else 20, a)
            weight = wx * wy
            for c in range(3):
                pixel[c] += bgra[c] * a / 255.0 * weight
            pixel[3] += a * weight
    for c in range(3):
        pixel[c] *= 255.0 / pixel[3]
    return tuple(round(v) for v in pixel)


for shape in [(3000, 100, 2560, 85, 128), (100, 1800, 80, 1440, 255),
              (3000, 1, 2560, 1, 128)]:
    w, h, out_w, out_h, alpha = shape
    for y in [out_h // 4, out_h * 3 // 4]:
        for x in [out_w // 4, out_w * 3 // 4]:
            left, top = x < out_w // 2, h == 1 or y < out_h // 2
            expected = (40 if left else 200, 30 if top else 170,
                        220 if left else 20, alpha if left else 255)
            result = reference(*shape, x, y)
            assert result == expected, (shape, x, y, result, expected)
            print(f"{shape} ({x},{y}): BGRA {result}")

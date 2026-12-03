#!/usr/bin/env python3
"""Check every fixed-clock GIF frame against independent IDs and per-frame cadence."""

import pathlib
import gzip
import sys

BG = (50, 50, 50)
GREEN = (8, 200, 80)
BLUE = (12, 24, 220)
YELLOW = (210, 180, 6)
PURPLE = (35, 90, 150)
PINK = (230, 40, 190)
FRAMES = [
    (BG, GREEN, BLUE, YELLOW, PURPLE, PINK),
    (BG, GREEN, GREEN, YELLOW, PURPLE, PINK),
    (BG, GREEN, GREEN, YELLOW, BLUE, PINK),
    (BG, GREEN, GREEN, PURPLE, BLUE, PINK),
    (BG, GREEN, GREEN, YELLOW, BG, PURPLE),
]
POINTS = [(40, 20), (160, 20), (280, 20), (40, 160), (160, 160), (280, 160)]


def check_replacement(directory):
    files = sorted(directory.glob("gif-*.ppm"))
    assert len(files) == 180
    transitions = []
    last = None
    for i, path in enumerate(files):
        magic, dimensions, maximum, pixels = path.read_bytes().split(b"\n", 3)
        assert (magic, dimensions, maximum) == (b"P6", b"384 216", b"255")
        assert len(pixels) == 384 * 216 * 3
        if i < 20:
            continue
        values = tuple(tuple(pixels[(y * 384 + x) * 3:(y * 384 + x) * 3 + 3]) for x, y in POINTS)
        if i < 44:
            assert values in FRAMES, (i, values)
            continue
        replacement = ((1, 3, 254), (2, 6, 253))
        assert len(set(values)) == 1 and values[0] in replacement, (i, values)
        assert pixels == bytes(values[0]) * (384 * 216), f"old pixels remain at capture {i}"
        frame = replacement.index(values[0])
        if frame != last:
            transitions.append((i * 20, frame))
            last = frame
    assert transitions[0][1] == 0 and abs(transitions[0][0] - 880) <= 20, transitions
    for i in range(1, len(transitions)):
        assert transitions[i][1] == 1 - transitions[i - 1][1], transitions
        assert abs(transitions[i][0] - transitions[i - 1][0] - 100) <= 20, transitions
    assert len(transitions) >= 20, transitions
    print(f"PASS {directory.name}: replacement pixels and transitions {transitions}")


def check(directory):
    name = directory.name
    if "-replacement-" in name:
        check_replacement(directory)
        return
    if "-corrupt-control-" in name:
        files = sorted(directory.glob("gif-*.ppm"))
        assert len(files) == 180
        for path in files[20:]:
            pixels = path.read_bytes().split(b"\n", 3)[3]
            x, y = POINTS[0]
            assert tuple(pixels[(y * 384 + x) * 3:(y * 384 + x) * 3 + 3]) == BG
        print(f"PASS {name}: no-animation control captured")
        return
    if "-corrupt-frame-" in name:
        files = sorted(directory.glob("gif-*.ppm"))
        assert len(files) == 180
        control = directory.parent / name.replace("-corrupt-frame-", "-corrupt-control-")
        for i, path in enumerate(files):
            if i < 20:
                continue
            pixels = path.read_bytes().split(b"\n", 3)[3]
            values = tuple(tuple(pixels[(y * 384 + x) * 3:(y * 384 + x) * 3 + 3])
                           for x, y in POINTS)
            if i < 24:
                assert values[0] == (255, 0, 0), (i, values)
            else:
                reference_path = control / path.name
                if reference_path.exists():
                    reference_data = reference_path.read_bytes()
                else:
                    reference_data = gzip.decompress(reference_path.with_suffix(".ppm.gz").read_bytes())
                reference = reference_data.split(b"\n", 3)[3]
                expected = tuple(tuple(reference[(y * 384 + x) * 3:(y * 384 + x) * 3 + 3])
                                 for x, y in POINTS)
                assert values == expected, (i, values, expected)
        print(f"PASS {name}: corrupt second frame removed the animation without stale pixels")
        return
    alternate = "-alternate-" in name
    starts_reverse = "-reverse-" in name
    delays = [200] * 5 if "-uniform-" in name else [200, 400, 600, 800, 1000]
    files = sorted(directory.glob("gif-*.ppm"))
    expected_count = 300 if "-finite-alternate-" in name else 180
    assert len(files) == expected_count, f"{name}: expected {expected_count} captures, got {len(files)}"
    transitions = []
    started = False
    last = None
    for i, path in enumerate(files):
        data = path.read_bytes()
        magic, dimensions, maximum, pixels = data.split(b"\n", 3)
        assert (magic, dimensions, maximum) == (b"P6", b"384 216", b"255")
        assert len(pixels) == 384 * 216 * 3
        if i < 20:
            continue  # The matched warmup holds playback while the theme fades in.
        values = tuple(tuple(pixels[(y * 384 + x) * 3:(y * 384 + x) * 3 + 3]) for x, y in POINTS)
        if values not in FRAMES:
            assert not started, f"{name}: unrecognized or blank frame at {i * 20} ms: {values}"
            continue
        frame = FRAMES.index(values)
        if "-single-" in name:
            assert frame == 0, (name, i, frame)
        if "-late-finite-" in name:
            expected = 0 if i < 29 else 4
            assert frame == expected, (name, i, frame, expected)
        if not started:
            assert frame == (4 if starts_reverse else 0), (name, i, frame)
            started = True
        if frame != last:
            transitions.append((i * 20, frame))
            last = frame
    if "-single-" in name:
        assert transitions == [(400, 0)], (name, transitions)
        print(f"PASS {name}: single frame held across all captures")
        return
    if "-late-finite-" in name:
        assert transitions == [(400, 0), (580, 4)], (name, transitions)
        print(f"PASS {name}: late tick materialized terminal frame; {transitions}")
        return
    minimum = 9 if alternate and "-finite-" in name else (10 if "-uniform-" in name else 5)
    assert len(transitions) >= minimum, (name, transitions)
    if "-pause-" in name:
        assert abs(transitions[1][0] - 800) <= 20, (name, transitions)
    reverse = starts_reverse
    for i in range(1, len(transitions)):
        previous = transitions[i - 1][1]
        if alternate:
            if previous == 4:
                reverse = True
            elif previous == 0:
                reverse = False
        expected = (previous - 1 if reverse else previous + 1) % 5
        assert transitions[i][1] == expected, (name, transitions, expected)
        if i >= 2:
            observed = transitions[i][0] - transitions[i - 1][0]
            assert abs(observed - delays[previous]) <= 20, (name, transitions, previous, observed)
    if "-finite-" in name:
        expected_end = (4 if starts_reverse else 0) if alternate else (0 if starts_reverse else 4)
        assert transitions[-1][1] == expected_end, (name, transitions)
        if alternate:
            assert len(transitions) == (17 if "-count2-" in name else 9), (name, transitions)
            assert (len(files) - 1) * 20 - transitions[-1][0] >= 200, (name, transitions)
    print(f"PASS {name}: transitions {transitions}; tick 20 ms")


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))

#!/usr/bin/env python3
"""Generate a deterministic full-frame GIF for playback measurement."""

import struct
import sys
from pathlib import Path

width, height, count = (map(int, sys.argv[2:5]) if len(sys.argv) == 5 else (640, 480, 12))
palette = bytes(channel for i in range(256) for channel in (i, (i * 3) % 256, (255 - i)))
output = bytearray(b"GIF89a" + struct.pack("<HHBBB", width, height, 0xF7, 0, 0) + palette)
for frame in range(count):
    output += b"\x21\xf9\x04\x04\x0a\x00\x00\x00"
    output += b"\x2c" + struct.pack("<HHHHB", 0, 0, width, height, 0)
    output.append(8)
    codes = []
    remaining = width * height
    while remaining:
        length = min(200, remaining)
        remaining -= length
        codes.append(256)
        if len(sys.argv) != 5:
            codes.extend([frame + 1] * length)
        else:
            codes.append(frame + 1)
            length -= 1
            run = 2
            while length >= run:
                codes.append(256 + run)
                length -= run
                run += 1
            if length:
                codes.append(frame + 1 if length == 1 else 256 + length)
    codes.append(257)
    packed = bytearray()
    bits = 0
    available = 0
    for code in codes:
        bits |= code << available
        available += 9
        while available >= 8:
            packed.append(bits & 255)
            bits >>= 8
            available -= 8
    if available:
        packed.append(bits & 255)
    for i in range(0, len(packed), 255):
        block = packed[i:i + 255]
        output.append(len(block))
        output.extend(block)
    output.append(0)
output.append(0x3B)
Path(sys.argv[1]).write_bytes(output)

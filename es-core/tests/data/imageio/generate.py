#!/usr/bin/env python3
"""Generate independent ImageIO test fixtures with Pillow."""

from pathlib import Path
import io
import struct
import subprocess
import zlib
from PIL import Image

HERE = Path(__file__).parent
COLORS = [
    (240, 16, 32, 255), (8, 200, 80, 128), (12, 24, 220, 255),
    (210, 180, 6, 64), (35, 90, 150, 200), (230, 40, 190, 0),
]

image = Image.new("RGBA", (3, 2))
image.putdata(COLORS)
image.convert("RGB").save(HERE / "asymmetric-rgb.png")
image.save(HERE / "asymmetric-rgba.png")
image.save(HERE / "webp-lossless-alpha.webp", lossless=True, exact=True)

gray = Image.new("L", (3, 2))
gray.putdata([0, 40, 80, 120, 160, 200])
gray.save(HERE / "gray-trns.png", transparency=80)

palette = Image.new("P", (3, 2))
palette.putpalette([240, 16, 32, 8, 200, 80, 12, 24, 220, 210, 180, 6,
                    35, 90, 150, 230, 40, 190] + [0] * (256 * 3 - 18))
palette.putdata(range(6))
palette.save(HERE / "palette-trns.png", transparency=bytes([255, 128, 255, 64, 200, 0]))

gif_frames = []
for pixels in ([0, 1, 2, 3, 4, 5], [0, 1, 1, 3, 4, 5],
               [0, 1, 1, 3, 2, 5], [0, 1, 1, 4, 2, 5], [0, 1, 1, 3, 2, 4]):
    frame = Image.new("P", (3, 2))
    frame.putpalette([0, 0, 0] + palette.getpalette()[3:])
    frame.putdata(pixels)
    gif_frames.append(frame)
gif_frames[0].save(HERE / "gif-disposals.gif", save_all=True,
                   append_images=gif_frames[1:], duration=[30, 70, 120, 200, 90],
                   disposal=[0, 1, 2, 3, 1], loop=0, transparency=0, optimize=True)
single = io.BytesIO()
gif_frames[0].save(single, format="GIF", transparency=0, optimize=False)
for name, width, height, x, y in [("gif-large-canvas.gif", 640, 480, 7, 9),
                                   ("gif-wide-canvas.gif", 2049, 2, 7, 0)]:
    canvas = bytearray(single.getvalue())
    struct.pack_into("<HH", canvas, 6, width, height)
    start = 13 + (3 << ((canvas[10] & 7) + 1) if canvas[10] & 0x80 else 0)
    descriptor = canvas.index(b"\x2c", start)
    struct.pack_into("<HH", canvas, descriptor + 1, x, y)
    (HERE / name).write_bytes(canvas)
gif_interlaced = Image.new("P", (32, 32))
gif_interlaced.putpalette([0, 0, 0] + palette.getpalette()[3:])
gif_interlaced.putdata([1 + (y // 16) * 2 + x // 16 for y in range(32) for x in range(32)])
gif_interlaced.save(HERE / "gif-interlaced.gif", interlace=True, transparency=0, optimize=False)

# Write 16-bit RGBA directly so the sample values and bit depth are unambiguous.
def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))

raw = b"".join(b"\0" + b"".join(struct.pack(">HHHH", *(v * 257 for v in px))
                                  for px in COLORS[y * 3:y * 3 + 3]) for y in range(2))
(HERE / "rgba16.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 16, 6, 0, 0, 0))
    + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
for name, width, height in [("too-many-pixels.png", 4097, 4096),
                            ("too-wide.png", 8193, 1)]:
    (HERE / name).write_bytes(
        b"\x89PNG\r\n\x1a\n" +
        chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
        chunk(b"IDAT", zlib.compress(b"")) + chunk(b"IEND", b""))

passes = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
          (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
adam7 = b"".join(b"\0" + b"".join(bytes(COLORS[y * 3 + x])
                                  for x in range(x0, 3, dx))
                 for x0, y0, dx, dy in passes for y in range(y0, 2, dy)
                 if x0 < 3)
(HERE / "adam7.png").write_bytes(
    b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 8, 6, 0, 0, 1))
    + chunk(b"IDAT", zlib.compress(adam7)) + chunk(b"IEND", b""))

patches = Image.new("RGB", (32, 32))
patch_colors = [(240, 16, 32), (8, 200, 80), (12, 24, 220), (210, 180, 6)]
for y in range(32):
    for x in range(32):
        patches.putpixel((x, y), patch_colors[(y // 16) * 2 + x // 16])
patches.save(HERE / "jpeg-baseline.jpg", quality=100, subsampling=0)
baseline_jpeg = (HERE / "jpeg-baseline.jpg").read_bytes()
assert baseline_jpeg.endswith(b"\xff\xd9")
(HERE / "jpeg-recoverable-marker-padding.jpg").write_bytes(
    baseline_jpeg[:-2] + b"ABCDE" + baseline_jpeg[-2:])
(HERE / "jpeg-recoverable-eof.jpg").write_bytes(baseline_jpeg[:-2])
patches.save(HERE / "jpeg-progressive.jpg", quality=100, subsampling=0, progressive=True)
patches.save(HERE / "webp-lossy-patches.webp", quality=100, method=6)
patches.convert("L").save(HERE / "jpeg-gray.jpg", quality=100)
patches.convert("CMYK").save(HERE / "jpeg-cmyk-adobe.jpg", quality=100)
subprocess.run(["magick", str(HERE / "jpeg-baseline.jpg"), "-colorspace", "CMYK",
                "-quality", "100", str(HERE / "jpeg-ycck.jpg")], check=True)
inverted = patches.convert("CMYK").point(lambda v: 255 - v)
inverted.save(HERE / "jpeg-cmyk-inverted.jpg", quality=100)
data = (HERE / "jpeg-cmyk-inverted.jpg").read_bytes()
assert data[2:4] == b"\xff\xee" and data[6:11] == b"Adobe"
length = int.from_bytes(data[4:6], "big")
(HERE / "jpeg-cmyk-plain.jpg").write_bytes(data[:2] + data[4 + length:])
(HERE / "jpeg-cmyk-inverted.jpg").unlink()

image.save(HERE / "webp-animated-first.webp", save_all=True,
           append_images=[Image.new("RGBA", image.size, (255, 255, 255, 255))],
           duration=[80, 120], lossless=True, exact=True, loop=0)

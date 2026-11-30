"""Draws the Distalink icon and writes it as a Windows .ico holding every usual size.

The mark: an indigo tile, a white controller (a capsule with a cross and two
buttons) and two arcs above it for the remote link.

    python tools/make_icon.py app/res/Distalink.ico [preview.png]

Pure standard library: the shapes are distance fields sampled several times per
pixel, so the edges are smooth at every size. The geometry is the one of the
logo drawn in the interface (ui/js/components/logo.js), on a 256 unit grid.
"""
import math
import struct
import sys
import zlib

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
TILE_START = (0x5C, 0x50, 0xF2)   # top left
TILE_END = (0x3F, 0x33, 0xD6)     # bottom right
INDIGO = (0x4B, 0x3F, 0xE4)
WHITE = (255, 255, 255)


def rounded_box(x, y, cx, cy, half_w, half_h, radius):
    """Signed distance to a rounded rectangle (negative inside)."""
    qx = abs(x - cx) - (half_w - radius)
    qy = abs(y - cy) - (half_h - radius)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius


def arc(x, y, cx, cy, radius, half_width):
    """Signed distance to an arc with round ends covering the 90 degrees above its centre."""
    dx, dy = x - cx, y - cy
    if dy < 0 and abs(dx) <= -dy:
        return abs(math.hypot(dx, dy) - radius) - half_width
    reach = radius * math.sqrt(0.5)
    end = math.hypot(abs(dx) - reach, dy + reach)
    return end - half_width


def blend(base, colour, alpha):
    return tuple(base[i] + (colour[i] - base[i]) * alpha for i in range(3))


def render(size):
    """RGBA rows (top first) for one size."""
    samples = 4 if size <= 64 else 3
    small = size <= 24
    medium = 24 < size <= 48
    # Small sizes: the tile fills the canvas and the details get heavier, so
    # the picture still reads at 16 pixels.
    tile_half = 127.0 if small else 120.0
    tile_radius = 62.0
    stroke = 11.0 if small else (9.0 if medium else 7.0)        # half width of the arcs
    pad_len = 22.0 if small else 18.0                            # half length of the cross bars
    pad_thick = 9.0 if small else (7.5 if medium else 6.0)       # half thickness
    dot = 13.0 if small else (11.0 if medium else 9.0)

    rows = []
    step = 256.0 / size
    for py in range(size):
        row = bytearray()
        for px in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(samples):
                for sx in range(samples):
                    x = (px + (sx + 0.5) / samples) * step
                    y = (py + (sy + 0.5) / samples) * step
                    if rounded_box(x, y, 128, 128, tile_half, tile_half, tile_radius) > 0:
                        continue
                    t = min(1.0, max(0.0, ((x - 8) + (y - 8)) / 480.0))
                    colour = blend(TILE_START, TILE_END, t)
                    if arc(x, y, 128, 120, 62, stroke) < 0:
                        colour = blend(colour, WHITE, 0.55)
                    if arc(x, y, 128, 120, 34, stroke) < 0:
                        colour = WHITE
                    if rounded_box(x, y, 128, 162, 76, 38, 38) < 0:
                        colour = WHITE
                        if (rounded_box(x, y, 96, 162, pad_len, pad_thick, pad_thick) < 0
                                or rounded_box(x, y, 96, 162, pad_thick, pad_len, pad_thick) < 0
                                or math.hypot(x - 158, y - 172) < dot
                                or math.hypot(x - 178, y - 152) < dot):
                            colour = INDIGO
                    acc[0] += colour[0]
                    acc[1] += colour[1]
                    acc[2] += colour[2]
                    acc[3] += 1.0
            total = samples * samples
            if acc[3] == 0:
                row += b"\x00\x00\x00\x00"
            else:
                row += bytes((int(round(acc[0] / acc[3])), int(round(acc[1] / acc[3])), int(round(acc[2] / acc[3])),
                              int(round(acc[3] / total * 255))))
        rows.append(bytes(row))
    return rows


def png_bytes(size, rows):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def bmp_bytes(size, rows):
    """32-bit icon bitmap: header, colour rows bottom-up (BGRA), then an empty mask."""
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = bytearray()
    for row in reversed(rows):
        for i in range(0, len(row), 4):
            r, g, b, a = row[i:i + 4]
            pixels += bytes((b, g, r, a))
    mask_row = b"\x00" * (((size + 31) // 32) * 4)
    return header + bytes(pixels) + mask_row * size


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    images = []
    for size in SIZES:
        rows = render(size)
        images.append((size, png_bytes(size, rows) if size >= 256 else bmp_bytes(size, rows)))
        if len(sys.argv) > 2:
            # Optional previews: <name>-<size>.png next to the given file name.
            stem = sys.argv[2][:-4] if sys.argv[2].lower().endswith(".png") else sys.argv[2]
            with open("%s-%d.png" % (stem, size), "wb") as preview:
                preview.write(png_bytes(size, rows))

    out = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    offset = 6 + 16 * len(images)
    for size, data in images:
        out += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, data in images:
        out += data
    with open(sys.argv[1], "wb") as handle:
        handle.write(out)
    print("wrote %s (%d sizes, %d bytes)" % (sys.argv[1], len(images), len(out)))


if __name__ == "__main__":
    main()

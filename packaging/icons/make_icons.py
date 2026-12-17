#!/usr/bin/env python3
"""Generate the VoiceController icon PNGs used by Linux packaging and macOS icns generation.

Pure standard library (no Pillow). Run from anywhere:
    python3 packaging/icons/make_icons.py

Writes packaging/icons/voicecontroller-<size>.png for the sizes below and
packaging/icons/voicecontroller.svg (a vector approximation of the same glyph).
"""
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SIZES = [16, 32, 48, 64, 128, 256, 512, 1024]
MASTER = 1024


def clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def mix(a, b, t):
    return a + (b - a) * t


def rounded_rect_sdf(x, y, cx, cy, hw, hh, r):
    dx = abs(x - cx) - (hw - r)
    dy = abs(y - cy) - (hh - r)
    ax, ay = max(dx, 0.0), max(dy, 0.0)
    return math.hypot(ax, ay) + min(max(dx, dy), 0.0) - r


def capsule_sdf(x, y, cx, y0, y1, r):
    # Vertical capsule: segment from (cx, y0 + r) to (cx, y1 - r).
    yy = min(max(y, y0 + r), y1 - r)
    return math.hypot(x - cx, y - yy) - r


def ring_lower_sdf(x, y, cx, cy, radius, thickness):
    # Lower half of a ring (y >= cy), thickness is full width.
    d = math.hypot(x - cx, y - cy)
    band = abs(d - radius) - thickness / 2.0
    if y < cy:
        # Clip the upper half: distance to the flat cut at y = cy.
        return max(band, cy - y)
    return band


def coverage(sdf):
    # Pixel center coordinates, SDF in pixels: 1px linear edge.
    return clamp(0.5 - sdf)


def render(size):
    scale = size / MASTER
    out = bytearray(size * size * 4)
    top = (79, 70, 229)     # indigo
    bottom = (124, 58, 237) # violet
    white = (255, 255, 255)
    for py in range(size):
        y = (py + 0.5) / scale
        t = clamp((y - 100) / (MASTER - 200))
        bg = tuple(mix(top[i], bottom[i], t) for i in range(3))
        row = py * size * 4
        for px in range(size):
            x = (px + 0.5) / scale
            # Background rounded square (full bleed with corner radius).
            bg_sdf = rounded_rect_sdf(x, y, 512, 512, 472, 472, 210)
            a_bg = coverage(bg_sdf * scale)
            # Microphone glyph in white.
            body = capsule_sdf(x, y, 512, 270, 630, 118)
            arc = ring_lower_sdf(x, y, 512, 470, 244, 56)
            stem = rounded_rect_sdf(x, y, 512, 770, 30, 72, 12)
            base = rounded_rect_sdf(x, y, 512, 842, 150, 30, 28)
            glyph_sdf = min(body, arc, stem, base)
            a_glyph = coverage(glyph_sdf * scale)
            r = mix(bg[0], white[0], a_glyph)
            g = mix(bg[1], white[1], a_glyph)
            b = mix(bg[2], white[2], a_glyph)
            i = row + px * 4
            out[i] = int(round(r))
            out[i + 1] = int(round(g))
            out[i + 2] = int(round(b))
            out[i + 3] = int(round(255 * a_bg))
    return bytes(out)


def downsample(master, msize, size):
    factor = msize // size
    out = bytearray(size * size * 4)
    for py in range(size):
        for px in range(size):
            r = g = b = a = 0
            for dy in range(factor):
                row = ((py * factor + dy) * msize + px * factor) * 4
                for dx in range(factor):
                    i = row + dx * 4
                    r += master[i]
                    g += master[i + 1]
                    b += master[i + 2]
                    a += master[i + 3]
            n = factor * factor
            i = (py * size + px) * 4
            out[i] = round(r / n)
            out[i + 1] = round(g / n)
            out[i + 2] = round(b / n)
            out[i + 3] = round(a / n)
    return bytes(out)


def write_png(path, size, rgba):
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = bytearray()
    stride = size * 4
    for y in range(size):
        raw.append(0)  # filter type 0 (None)
        raw.extend(rgba[y * stride:(y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", ihdr)
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


SVG = """<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#4f46e5"/>
      <stop offset="1" stop-color="#7c3aed"/>
    </linearGradient>
  </defs>
  <rect x="40" y="40" width="944" height="944" rx="210" fill="url(#bg)"/>
  <rect x="394" y="270" width="236" height="360" rx="118" fill="#ffffff"/>
  <path d="M 268 470 A 244 244 0 0 0 756 470" fill="none" stroke="#ffffff" stroke-width="56" stroke-linecap="round"/>
  <rect x="482" y="700" width="60" height="140" rx="12" fill="#ffffff"/>
  <rect x="362" y="812" width="300" height="60" rx="28" fill="#ffffff"/>
</svg>
"""


def main():
    master = render(MASTER)
    for size in SIZES:
        rgba = master if size == MASTER else downsample(master, MASTER, size)
        path = os.path.join(HERE, f"voicecontroller-{size}.png")
        write_png(path, size, rgba)
        print("wrote", path)
    with open(os.path.join(HERE, "voicecontroller.svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(SVG)
    print("wrote voicecontroller.svg")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Make the macOS app icon (packaging/icons/seventhslide.icns) from the logo.

The logo (packaging/icons/seventhslide-icon.png) has no tile behind it, which
suits Windows and Linux. A macOS app icon is a rounded square: since macOS 26
Finder, Launchpad and the Dock put an icon that is any other shape on a grey
tile of their own. So the macOS icon is the logo on a light tile drawn to
Apple's app icon grid: on a 1024 canvas, an 824 square at 100, 100 with
continuous ("squircle") corners of radius 185.4, and a soft shadow below it in
the margin.

Usage: tools/make_macos_icon.py
Needs Pillow.
"""

import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ICONS = Path(__file__).resolve().parent.parent / "packaging" / "icons"
LOGO = ICONS / "seventhslide-icon.png"
OUT = ICONS / "seventhslide.icns"

CANVAS = 1024
TILE = 824
TILE_AT = (CANVAS - TILE) // 2
RADIUS = 185.4
# Drawn this many times larger, then scaled down, for smooth edges.
SUPERSAMPLE = 4

TILE_TOP = (255, 255, 255)
TILE_BOTTOM = (226, 230, 235)
LOGO_WIDTH = 0.76 * TILE
SHADOW_OPACITY = 0.30
SHADOW_OFFSET = 10
SHADOW_BLUR = 12

# Each image in the .icns: its OSType and its size in pixels. The @2x types
# hold the same pixels as the next size up.
ICNS_IMAGES = [
    (b"icp4", 16),
    (b"ic11", 32),  # 16@2x
    (b"icp5", 32),
    (b"ic12", 64),  # 32@2x
    (b"ic07", 128),
    (b"ic13", 256),  # 128@2x
    (b"ic08", 256),
    (b"ic14", 512),  # 256@2x
    (b"ic09", 512),
    (b"ic10", 1024),  # 512@2x
]


def cubic(p0, p1, p2, p3, steps=24):
    """Points along a cubic Bezier from p0 (left out) to p3."""
    points = []
    for i in range(1, steps + 1):
        t = i / steps
        u = 1 - t
        points.append(tuple(u**3 * a + 3 * u * u * t * b + 3 * u * t * t * c + t**3 * d
                            for a, b, c, d in zip(p0, p1, p2, p3)))
    return points


# One corner of Apple's continuous rounded rectangle, in units of the radius,
# measured in from the corner: (along the edge it leaves, along the next).
# Each entry is a straight line to a point, or a cubic (two controls, end).
CORNER = [
    ("line", (1.52866471, 0.0)),
    ("cubic", (1.08849323, 0.0), (0.86840689, 0.0), (0.66993427, 0.06549600)),
    ("line", (0.63149399, 0.07491100)),
    ("cubic", (0.37282392, 0.16905899), (0.16905899, 0.37282392), (0.07491100, 0.63149399)),
    ("line", (0.06549600, 0.66993427)),
    ("cubic", (0.0, 0.86840689), (0.0, 1.08849323), (0.0, 1.52866471)),
]


def squircle(x0, y0, size, radius):
    """The outline of a continuous rounded square, clockwise from the top left."""
    x1, y1 = x0 + size, y0 + size
    # Map a corner point (in, down) to the canvas for each corner in turn:
    # top right, bottom right, bottom left, top left.
    corners = [
        lambda a, b: (x1 - a * radius, y0 + b * radius),
        lambda a, b: (x1 - b * radius, y1 - a * radius),
        lambda a, b: (x0 + a * radius, y1 - b * radius),
        lambda a, b: (x0 + b * radius, y0 + a * radius),
    ]
    points = []
    for to_canvas in corners:
        for step in CORNER:
            if step[0] == "line":
                points.append(to_canvas(*step[1]))
            else:
                start = points[-1]
                points.extend(cubic(start, *(to_canvas(*p) for p in step[1:])))
    return points


def tile_mask(scale):
    size = CANVAS * scale
    mask = Image.new("L", (size, size), 0)
    outline = squircle(TILE_AT * scale, TILE_AT * scale, TILE * scale, RADIUS * scale)
    ImageDraw.Draw(mask).polygon(outline, fill=255)
    return mask.resize((CANVAS, CANVAS), Image.LANCZOS)


def gradient():
    column = Image.new("RGB", (1, CANVAS))
    for y in range(CANVAS):
        t = min(max((y - TILE_AT) / TILE, 0.0), 1.0)
        column.putpixel((0, y), tuple(round(a + (b - a) * t)
                                      for a, b in zip(TILE_TOP, TILE_BOTTOM)))
    return column.resize((CANVAS, CANVAS))


def master():
    mask = tile_mask(SUPERSAMPLE)

    shadow_alpha = Image.new("L", (CANVAS, CANVAS), 0)
    shadow_alpha.paste(mask.point(lambda v: round(v * SHADOW_OPACITY)), (0, SHADOW_OFFSET))
    shadow_alpha = shadow_alpha.filter(ImageFilter.GaussianBlur(SHADOW_BLUR))
    icon = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    icon.putalpha(shadow_alpha)

    tile = gradient().convert("RGBA")
    tile.putalpha(mask)
    icon = Image.alpha_composite(icon, tile)

    logo = Image.open(LOGO).convert("RGBA")
    logo = logo.crop(logo.getbbox())
    width = round(LOGO_WIDTH)
    height = round(logo.height * width / logo.width)
    logo = logo.resize((width, height), Image.LANCZOS)
    placed = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    placed.paste(logo, ((CANVAS - width) // 2, (CANVAS - height) // 2))
    return Image.alpha_composite(icon, placed)


def png(image):
    out = io.BytesIO()
    image.save(out, format="PNG", optimize=True)
    return out.getvalue()


def main():
    big = master()
    sized = {}
    entries = []
    for ostype, size in ICNS_IMAGES:
        if size not in sized:
            sized[size] = png(big if size == CANVAS else big.resize((size, size), Image.LANCZOS))
        entries.append(struct.pack(">4sI", ostype, 8 + len(sized[size])) + sized[size])
    body = b"".join(entries)
    OUT.write_bytes(struct.pack(">4sI", b"icns", 8 + len(body)) + body)
    print(f"wrote {OUT.relative_to(ICONS.parent.parent)}")


if __name__ == "__main__":
    main()

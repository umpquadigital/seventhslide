#!/usr/bin/env python3
"""Draw packaging/default_outputs/lower_third.png, the default lower third.

A soft fade to near-black at the bottom of a 1920x1080 frame, with a hint of
the logo's blue at the right. The rest is transparent, so the output can be
keyed over live video.

The fade is dithered so it doesn't band, with seeded noise, so the same
picture comes out each time.

Needs NumPy and Pillow:

    python3 tools/make_lower_third.py
"""

from pathlib import Path

import numpy as np
from PIL import Image

W, H = 1920, 1080
OUT = Path(__file__).resolve().parent.parent / "packaging" / "default_outputs" / "lower_third.png"

# Clear above the first row, at full strength from the second: dark enough
# behind two lines of size 50 text for white to read over any picture.
FADE_FROM, FADE_TO = 660, 960
OPACITY = 0.92

TOP = (18, 20, 23)
BOTTOM = (10, 11, 13)
BLUE = (0, 112, 208)
BLUE_STRENGTH = 0.13


def draw():
    y, x = np.mgrid[0:H, 0:W].astype(np.float64)

    down = np.clip((y - FADE_FROM) / (H - FADE_FROM), 0, 1)[..., None]
    image = np.array(TOP) * (1 - down) + np.array(BOTTOM) * down
    glow = BLUE_STRENGTH * np.clip(1 - np.hypot((x - 1500) / 1000, (y - H) / 420), 0, 1)
    image += (np.array(BLUE) - image) * glow[..., None]

    # Smootherstep: no visible line where the fade begins or ends.
    t = np.clip((y - FADE_FROM) / (FADE_TO - FADE_FROM), 0, 1)
    alpha = 255 * OPACITY * t**3 * (t * (6 * t - 15) + 10)

    rng = np.random.default_rng(7)
    dither = rng.random((2, H, W)) - rng.random((2, H, W))
    alpha = np.where((t > 0) & (t < 1), alpha + dither[0], alpha)
    alpha = np.clip(np.round(alpha), 0, 255)
    image = np.clip(np.round(image + dither[1][..., None]), 0, 255)
    image[alpha == 0] = 0
    return Image.fromarray(np.dstack([image, alpha]).astype(np.uint8))


if __name__ == "__main__":
    draw().save(OUT, optimize=True)
    print(OUT)

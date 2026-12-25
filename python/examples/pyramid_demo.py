"""Shows a test image that makes the resolution pyramid visible, then zooms
out step by step.

Run it with FVoyager open, then turn on View > Diagnostics > Show
Pyramid Tiles to see which level (L0 = full resolution) each tile comes from:

    python pyramid_demo.py            # show the image and tour the zoom levels
    python pyramid_demo.py --no-tour  # only show it; zoom with the wheel

The 2048 x 2048 image has four levels (2048, 1024, 512, 256 pixels across).
What to look for when zoomed out, where every pyramid pixel is the mean of a
block of image pixels:

- left half, a zone plate (rings getting finer outwards): where the rings
  are finer than the pyramid pixels, false ring patterns appear (aliasing).
  The 2 x 2 mean damps them but does not remove them; the planned
  `wavelet` method, with a longer filter, would do better.
- top right, a one-pixel checkerboard: turns an even mid grey, not black,
  white or stripes.
- bottom right, single hot pixels on a flat background: they fade as you
  zoom out, since each is averaged with its dark neighbours. (The planned
  `max` method would keep them visible, and `median` would remove them.)
"""

import argparse
import time

import numpy as np

import fvoyager as fv

N = 2048


def test_image() -> np.ndarray:
    y, x = np.mgrid[0:N, 0:N].astype(np.float32)
    image = np.zeros((N, N), np.float32)

    # Zone plate on the left: phase grows with r^2, so rings get finer outwards.
    half = N // 2
    r2 = (x[:, :half] - half / 2) ** 2 + (y[:, :half] - N / 2) ** 2
    image[:, :half] = 0.5 + 0.5 * np.cos(np.pi * r2 / (1.6 * half))

    # One-pixel checkerboard, top right.
    top = (slice(half, N), slice(half, N))
    image[top] = (x[top] + y[top]) % 2

    # Hot pixels on a dark background, bottom right.
    bottom = image[:half, half:]
    bottom[:] = 0.1
    rng = np.random.default_rng(0)
    rows = rng.integers(0, half, 300)
    cols = rng.integers(0, N - half, 300)
    bottom[rows, cols] = 1.0
    return image


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--no-tour", action="store_true", help="show the image without zooming through levels")
    args = parser.parse_args()

    viewer = fv.connect()
    target = viewer.show(test_image(), name="pyramid demo", reset_view=True)
    target.set_levels(0.0, 1.0)
    if args.no_tour:
        return

    # Screen pixels per image pixel, and the level each one draws from.
    for zoom in (2.0, 1.0, 0.75, 0.5, 0.3, 0.2, 0.12):
        level = 0 if zoom >= 1 else int(np.floor(np.log2(1 / zoom) + 1e-9))
        print(f"zoom {zoom:5.2f}: level {min(level, 3)}")
        target.set_view(center=(N / 2, N / 2), zoom=zoom)
        time.sleep(2.0)
    target.set_view(fit=True)


if __name__ == "__main__":
    main()

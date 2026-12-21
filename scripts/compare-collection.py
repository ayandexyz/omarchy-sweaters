#!/usr/bin/env python3
"""Compare `make catalogue` output with the macOS docs/collection images.

    python3 scripts/compare-collection.py <window-sweaters>/docs/collection outputs/collection

This is the phase 2 gate check. It compares only the knitting on each
per-app plate (app-NN.png): labels are drawn with a different font on Linux,
so text regions are left out. Prints the mean absolute difference per channel
(0-255) for each region and exits 1 if any exceeds the threshold.

Needs Pillow.
"""
import sys
from PIL import Image, ImageChops, ImageStat

# Knit-only regions of an individual plate, in points (the plates are 2x).
# Geometry from individual_review() in tests/render.c.
REGIONS = {
    "top band": (38, 102, 678, 112),
    "left band": (38, 112, 48, 252),
    "4x strip": (38, 301, 678, 341),
    "corners": (58, 390, 640, 470),
}
# Stitch-level antialiasing differs between cairo and CoreGraphics; a phase
# or period error (the failures this catches) shows up as 20-50.
THRESHOLD = 15.0


def main(reference, port):
    worst = 0.0
    for n in range(1, 38):
        name = f"app-{n:02d}.png"
        a = Image.open(f"{reference}/{name}").convert("RGB")
        b = Image.open(f"{port}/{name}").convert("RGB")
        if a.size != b.size:
            print(f"{name}: size {b.size} != reference {a.size}")
            return 1
        row = []
        for x0, y0, x1, y1 in REGIONS.values():
            box = (x0 * 2, y0 * 2, x1 * 2, y1 * 2)
            diff = ImageChops.difference(a.crop(box), b.crop(box))
            row.append(sum(ImageStat.Stat(diff).mean) / 3)
        worst = max(worst, *row)
        flag = "  FAIL" if max(row) > THRESHOLD else ""
        print(f"{name}  " + "  ".join(f"{k} {v:5.2f}" for k, v in zip(REGIONS, row)) + flag)
    print(f"worst {worst:.2f} (threshold {THRESHOLD})")
    return 1 if worst > THRESHOLD else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2]))

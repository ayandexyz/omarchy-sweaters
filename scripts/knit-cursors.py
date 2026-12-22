#!/usr/bin/env python3
"""Knit a mouse pointer theme.

    knit-cursors.py SOURCE/cursors OUT/cursors THEME/colors.toml

Reads an Xcursor theme (Omarchy's default, Adwaita: black shapes with a white
edge) and writes the same cursors knitted: black becomes stitches in
the Omarchy theme's accent, white becomes its background or foreground,
whichever stands out more from the accent, and anything coloured (the copy, no-drop and busy badges)
stays as it is. Sizes, hotspots, animation and aliases are kept, so every
pointer still points where it did. No dependencies: Xcursor is a simple format.

    knit-cursors.py --self-test
"""
import os
import struct
import sys
import tomllib

IMAGE = 0xFFFD0002
MAX_SIZE = 64          # nominal; larger ones only cost disk
STITCH = 5 / 24        # stitch width as a share of the nominal size


def read(data):
    """[(nominal size, width, height, xhot, yhot, delay, pixels)], or None if not Xcursor."""
    if data[:4] != b"Xcur":
        return None
    header, _version, count = struct.unpack_from("<3I", data, 4)
    images = []
    for i in range(count):
        kind, _size, at = struct.unpack_from("<3I", data, header + 12 * i)
        if kind != IMAGE:
            continue
        head, _, nominal, _, w, h, xhot, yhot, delay = struct.unpack_from("<9I", data, at)
        images.append((nominal, w, h, xhot, yhot, delay, struct.unpack_from(f"<{w * h}I", data, at + head)))
    return images


def write(images):
    toc, body, at = b"", b"", 16 + 12 * len(images)
    for nominal, w, h, xhot, yhot, delay, pixels in images:
        toc += struct.pack("<3I", IMAGE, nominal, at + len(body))
        body += struct.pack("<9I", 36, IMAGE, nominal, 1, w, h, xhot, yhot, delay)
        body += struct.pack(f"<{w * h}I", *pixels)
    return b"Xcur" + struct.pack("<3I", 16, 0x10000, len(images)) + toc + body


def stitch_shades(nominal):
    """One stockinette stitch, a V of two legs, as brightness by [y][x]."""
    n = max(4, round(nominal * STITCH))
    rows = []
    for y in range(n):
        row = []
        for x in range(n):
            across = abs((x + 0.5) / n - 0.5) * 2           # 0 at the V's middle, 1 at its sides
            leg = ((y + 0.5) / n + across * 0.75) % 1       # position across the slanted leg
            row.append(0.62 + 0.5 * (1 - abs(leg - 0.5) * 2))
        rows.append(row)
    return rows


def knit(image, yarn, edge):
    nominal, w, h, xhot, yhot, delay, pixels = image
    shades = stitch_shades(nominal)
    n = len(shades)
    out = []
    for i, p in enumerate(pixels):
        a = p >> 24
        r, g, b = (p >> 16) & 255, (p >> 8) & 255, p & 255   # premultiplied
        if a == 0 or max(r, g, b) - min(r, g, b) > a * 0.15:
            out.append(p)
            continue
        # Outlines blend out through white; faint black is the soft shadow.
        wool = yarn if a > 200 else (0, 0, 0)
        white = min(1.0, (r + g + b) / (3 * a))
        shade = shades[i // w % n][i % w % n]
        v = a << 24
        for k, s in enumerate((16, 8, 0)):
            c = min(255, wool[k] * shade) * (1 - white) + edge[k] * white
            v |= min(a, round(c * a / 255)) << s
        out.append(v)
    return (nominal, w, h, xhot, yhot, delay, out)


def luminance(colour):
    r, g, b = ((c / 255) ** 2.2 for c in colour)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def theme_yarns(path):
    """(yarn, edge) from a theme's colors.toml."""
    with open(path, "rb") as f:
        colours = tomllib.load(f)

    def rgb(key):
        return tuple(bytes.fromhex(colours[key].removeprefix("#")[:6]))

    yarn = rgb("accent")

    def contrast(c):
        dark, light = sorted((luminance(c), luminance(yarn)))
        return (light + 0.05) / (dark + 0.05)

    return yarn, max(rgb("background"), rgb("foreground"), key=contrast)


def self_test():
    # Black, white, clear, half-clear black and a red badge, one per pixel.
    px = [0xFF000000, 0xFFFFFFFF, 0, 0x80000000, 0xFFFF0000]
    data = write([(24, 5, 1, 2, 0, 50, px)])
    assert write(read(data)) == data and read(b"\x89PNG") is None
    (_, w, h, xhot, yhot, delay, out), = [knit(i, (200, 100, 50), (1, 2, 3)) for i in read(data)]
    assert (w, h, xhot, yhot, delay) == (5, 1, 2, 0, 50)
    assert out[0] >> 24 == 255 and (out[0] >> 16 & 255) > (out[0] >> 8 & 255) > (out[0] & 255)
    assert out[1] == 0xFF010203 and out[2] == 0 and out[4] == px[4]
    assert out[3] == 0x80000000                             # a shadow stays a shadow
    print("PASS: knit-cursors: shapes, hotspots, clear pixels and badges kept, black knitted")


def main():
    if sys.argv[1:] == ["--self-test"]:
        return self_test()
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    source, target = sys.argv[1:3]
    yarn, edge = theme_yarns(sys.argv[3])
    os.makedirs(target, exist_ok=True)
    for name in sorted(os.listdir(source)):
        path, out = os.path.join(source, name), os.path.join(target, name)
        if os.path.islink(path):
            link = os.readlink(path)
            if "/" not in link:
                os.symlink(link, out)
            continue
        with open(path, "rb") as f:
            images = read(f.read())
        if images:
            small = [i for i in images if i[0] <= MAX_SIZE] or images
            with open(out, "wb") as f:
                f.write(write([knit(i, yarn, edge) for i in small]))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Knit Omarchy's app icons: turn each icon template into a knitted one.

    scripts/knit-icons.py OUT_DIR TEMPLATE.svg.tpl...

Omarchy draws its app icons from templates whose colours are theme roles,
{{ icon_main }} and the like, filled in on every theme switch. Each role here
gets a probe colour, the icon is drawn, and every cell of a GAUGE x GAUGE grid
becomes one stitch in the role that covers most of the cell. What comes out is
a template again, so the knitted icons follow the theme as the flat ones do.

Each yarn is one flat shape, and one pattern tile of a stitch (the gap around
the knit V in shadow, a shade low on each leg, a light high on each) lies over
all of them: a handful of shapes per icon, so Qt draws the set about as fast
as the flat one.

Needs rsvg-convert and ImageMagick's magick, both on every Omarchy install.
"""
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path

GAUGE = 28      # stitches across: the icons read at 36 px and up
SS = 8          # samples per stitch, each way
ROLE = re.compile(r"\{\{\s*([a-z_0-9]+)\s*\}\}")
HEX = re.compile(r"#[0-9a-fA-F]{6}\b")


def probe_colours(roles):
    """Far-apart colours from a coarse RGB cube, one per role (64 at most)."""
    steps = (0x10, 0x50, 0x90, 0xD0)
    cube = sorted(((r, g, b) for r in steps for g in steps for b in steps),
                  key=lambda c: (c[0] * 7 + c[1] * 13 + c[2] * 29) % 64)
    return dict(zip(roles, cube))


def rgba(svg, px):
    png = subprocess.run(["rsvg-convert", "-w", str(px), "-h", str(px)],
                         input=svg.encode(), capture_output=True, check=True).stdout
    raw = subprocess.run(["magick", "png:-", "-depth", "8", "rgba:-"],
                         input=png, capture_output=True, check=True).stdout
    if len(raw) != px * px * 4:
        raise ValueError(f"expected {px}x{px} RGBA, got {len(raw)} bytes")
    return raw


def chart(text, gauge=GAUGE):
    """The icon as a grid of fills: a "{{ role }}", a literal #rrggbb, or None."""
    roles = sorted(set(ROLE.findall(text)))
    probes = probe_colours(roles)
    probe_svg = ROLE.sub(lambda m: "#%02x%02x%02x" % probes[m.group(1)], text)
    palette = [(rgb, "{{ %s }}" % role) for role, rgb in probes.items()]
    # Colours the template writes out are knitted as themselves.
    palette += [(tuple(int(h[i:i + 2], 16) for i in (1, 3, 5)), h)
                for h in {h.lower() for h in HEX.findall(text)}]
    px = gauge * SS
    raw = rgba(probe_svg, px)

    def nearest(c):
        return min(palette, key=lambda p: sum((a - b) ** 2 for a, b in zip(p[0], c)))[1]

    grid = []
    for gy in range(gauge):
        row = []
        for gx in range(gauge):
            votes = Counter()
            for y in range(gy * SS, gy * SS + SS):
                i = (y * px + gx * SS) * 4
                for x in range(SS):
                    r, g, b, a = raw[i + x * 4:i + x * 4 + 4]
                    # Bucketed, so anti-aliased edges and gradients vote together.
                    votes[None if a < 128 else (r >> 3, g >> 3, b >> 3)] += 1
            top = votes.most_common(1)[0][0]
            row.append(None if top is None else nearest(tuple(v << 3 | 4 for v in top)))
        grid.append(row)
    return grid


def knit(grid, title):
    gauge = len(grid)
    cell = 512 / gauge
    f = lambda v: f"{v * cell:.3f}".rstrip("0").rstrip(".")
    runs, all_runs = {}, []
    for y, row in enumerate(grid):
        x = 0
        while x < gauge:
            fill = row[x]
            if fill is None:
                x += 1
                continue
            start = x
            while x < gauge and row[x] == fill:
                x += 1
            rect = f"M{f(start)} {f(y)}h{f(x - start)}v{f(1)}h{f(start - x)}z"
            runs.setdefault(fill, []).append(rect)
            all_runs.append(rect)
    legs = ("M0.5 1C0.14 0.84-0.02 0.38 0.04 0.02C0.32 0.08 0.5 0.44 0.5 1Z"
            "M0.5 1C0.86 0.84 1.02 0.38 0.96 0.02C0.68 0.08 0.5 0.44 0.5 1Z")
    out = ['<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">',
           f"  <title>{title}</title>",
           "  <desc>Knitted by omarchy-sweaters: one stitch per cell, in the theme's yarns.</desc>",
           "  <defs>",
           f'    <pattern id="knit" patternUnits="userSpaceOnUse" width="{f(1)}" height="{f(1)}">',
           f'      <g transform="scale({cell:.4f})">',
           f'        <path fill="#000" fill-opacity=".38" fill-rule="evenodd" d="M0 0H1V1H0Z{legs}"/>',
           '        <path fill="#000" fill-opacity=".18" d="M0.5 1C0.3 0.88 0.15 0.68 0.09 0.42'
           'C0.2 0.64 0.35 0.8 0.5 1C0.65 0.8 0.8 0.64 0.91 0.42C0.85 0.68 0.7 0.88 0.5 1Z"/>',
           '        <path fill="#fff" fill-opacity=".2" d="M0.12 0.06C0.26 0.16 0.36 0.34 0.42 0.6'
           'C0.3 0.42 0.2 0.26 0.12 0.06ZM0.88 0.06C0.74 0.16 0.64 0.34 0.58 0.6C0.7 0.42 0.8 0.26 0.88 0.06Z"/>',
           "      </g>",
           "    </pattern>",
           "  </defs>"]
    out += [f'  <path fill="{fill}" d="{"".join(d)}"/>' for fill, d in runs.items()]
    if all_runs:
        out.append(f'  <path fill="url(#knit)" d="{"".join(all_runs)}"/>')
    out.append("</svg>\n")
    return "\n".join(out)


def self_test():
    # Left half one role, right half a literal colour, bottom row empty.
    tpl = ('<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512">'
           '<rect width="256" height="448" fill="{{ icon_main }}"/>'
           '<rect x="256" width="256" height="448" fill="#ff0000"/></svg>')
    g = chart(tpl, gauge=8)
    assert g[0][:4] == ["{{ icon_main }}"] * 4, g[0]
    assert g[0][4:] == ["#ff0000"] * 4, g[0]
    assert g[7] == [None] * 8, g[7]
    svg = knit(g, "t")
    assert "{{ icon_main }}" in svg and 'fill="url(#knit)"' in svg
    assert svg.count("<path") == 3 + 3   # 3 in the stitch tile, 2 yarns, 1 texture
    print("PASS: knit-icons: roles and literal colours charted, empty cells left out")


def main(argv):
    if argv[1:] == ["--self-test"]:
        return self_test()
    if len(argv) < 3:
        sys.exit(__doc__.split("\n\n")[1])
    out = Path(argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for tpl in map(Path, argv[2:]):
        title = tpl.name.removesuffix(".svg.tpl")
        (out / tpl.name).write_text(knit(chart(tpl.read_text()), title))


if __name__ == "__main__":
    main(sys.argv)

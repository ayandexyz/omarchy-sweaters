# Porting notes: CoreGraphics → cairo

The renderer in `src/knit/` is a near-verbatim copy of the macOS original. It
still talks to CoreGraphics — `CGContextRef`, `CGPathRef`, `CGImageRef`, the
`CGContext*` setters. `src/gfx/sw_cg.{c,h}` implements that surface on cairo, so
the renderer ports over unchanged instead of being rewritten against a
different drawing model.

This file records the mapping and, more importantly, the places where the two
libraries genuinely differ. Those are the spots where a visual divergence from
the macOS catalogue would come from.

## Why a shim rather than a rewrite

`knit.c` is 792 lines and makes ~158 `CG*` calls. Rewriting it against cairo
directly would mean touching every one of those lines, and any mistake in the
rewritten renderer looks like "the knit looks slightly off" — hard to see in a
diff, obvious in a screenshot. A shim keeps `knit.c` byte-comparable to
upstream, so `diff` against the macOS source stays meaningful and future
upstream fixes can be re-applied.

The cost is that `sw_cg.c` has to reproduce CoreGraphics *semantics*, not just
its API. That is where the care goes.

## Type mapping

| CoreGraphics | Here | Notes |
| --- | --- | --- |
| `CGContextRef` | `struct sw_context *` | cairo context + surface + stride bookkeeping |
| `CGPathRef` / `CGMutablePathRef` | `struct sw_path *` | recorded element list, replayed on `CGContextAddPath` |
| `CGImageRef` | `struct sw_image *` | refcounted cairo surface |
| `CGColorSpaceRef` | `struct sw_colorspace *` | nominal; cairo composites in the surface's space |
| `CGRect`, `CGPoint`, `CGSize`, `CGAffineTransform` | same structs | typedef'd without `struct` so `knit.c` compiles verbatim |
| `CFRelease` | frees a path | the renderer only ever passes paths to it |

Paths are first-class objects rather than being pushed straight into cairo.
`knit_ridge` builds one path and strokes it five times at different widths, and
`knit_draw_faded` adds the same cuff ring to the context from four different
CTMs. A cairo path is consumed by the first stroke, so replaying is required.

## The places the libraries genuinely differ

### 1. y-up bitmaps

CoreGraphics bitmap contexts put the origin at the bottom left while memory
row 0 is the **top** row. cairo is y-down everywhere.

`CGBitmapContextCreate` installs a base CTM of `translate(0, h) * scale(1, -1)`.
That leaves the memory layout alone and makes user space y-up, which is exactly
what CoreGraphics does.

This matters because `knit_make_tile` reads its height field back through
`CGBitmapContextGetData` and lights it with a fixed light vector
(`lx = -0.45, ly = -0.55, lz = 0.70`, "from the upper left"). The lighting
assumes memory index grows **downward**. If the y-flip were wrong the stitches
would still render — they would just read as sunken instead of raised, which is
easy to miss on a first look and very visible next to the macOS catalogue.

### 2. Grey contexts are A8

`knit_make_tile` builds a height field in an 8-bit grey bitmap and reads it back
as `hbuf[i] / 255.f`. Cairo has no grey format, so this is backed by
`CAIRO_FORMAT_A8`, which stores **alpha**.

The grey setters therefore translate the grey level into alpha
(`cairo_set_source_rgba(cr, 0, 0, 0, gray)`) so that the stored byte equals the
grey value the renderer expects. This is what makes `knit_ridge`'s five-layer
stroke — 0.22, 0.48, 0.70, 0.88, 1.00 — produce a ridge profile rather than
five identical strokes.

Alpha also *composites* differently from grey. Under cairo's default OVER,
0.22 painted over 1.0 stays 1.0, so a later strand could never darken an
earlier one; CoreGraphics paints opaque grey on top and stores 0.22. Grey
contexts therefore use `CAIRO_OPERATOR_SOURCE`, which gives
`g * coverage + dst * (1 - coverage)` — exact for opaque grey, the only kind
the renderer draws. (Only the plain rib/garter tiles take this path; chart and
stockinette tiles are drawn in colour by `knit_make_stitched`.)

### 3. Stride alignment

Cairo pads A8 rows to 4 bytes; the renderer asks for `bytes_per_row = width`.
For a width that is not a multiple of 4 the two disagree. `sw_cg.c` detects this
and draws into an aligned scratch buffer, copying rows back on
`CGBitmapContextGetData` and `CGContextRelease`. `CGBitmapContextGetBytesPerRow`
reports the caller's stride, not cairo's, so `knit_grey_tile`'s linear indexing
stays correct.

When the strides agree — the common case, and always for the ARGB32 tiles —
cairo draws directly into the caller's buffer and nothing is copied.

### 4. `CGContextDrawTiledImage`

CoreGraphics fills the clip's **bounding box** with repeats of the image,
anchored at `rect.origin` with `rect.size` as the repeat period. Cairo has no
direct equivalent.

`sw_cg.c` builds a `CAIRO_EXTEND_REPEAT` pattern and calls `cairo_paint`, which
fills the current clip. For a rectangular clip that is identical. For a
ring-shaped clip cairo does *less* work, which is why `knit_draw_faded` is
careful to clip per side: it comments that a single ring clip would make
`DrawTiledImage` repaint the whole window area and throw the middle away. The
port inherits that per-side clipping, so the two agree in practice.

One subtle point: cairo's pattern matrix has to flip y (the context is y-up, the
image surface is y-down), so the mapping is

```
u = (x - ox) / sx
v = (oy + th - y) / sy
```

Without the flip the tile is drawn mirrored within its repeat, which for a
symmetric stitch is invisible and for a chart motif is not.

CoreGraphics also snaps the repeat to whole **device pixels**. `knit.c` fits a
whole number of repeats between solid corners by stretching the tile to
`available / repeats`, which is fractional; on macOS the Grok stripes repeat
every 53 px exactly, while an unsnapped cairo pattern alternated 53 and 54 and
drifted visibly along a long edge. The shim measures the tile in device space
and rounds its size before building the pattern.

## Bugs the phase 2 gate caught

Each was found by diffing `make catalogue` against the macOS
`docs/collection/*.png` with `scripts/compare-collection.py`; none showed up in
the upstream pixel tests, which check coverage and colour rather than shape.

- **Ellipses were pointed lenses.** `rp_ellipse` built each quarter arc with
  its second Bézier control point equal to the end point, so every
  `CGPathAddEllipseInRect` came out pinched. Every stitch leg is an ellipse:
  the legs were too thin and too much dark ground showed between rows.
- **Tiled repeats were fractional** (above). Worst knit-region error 51 → 11.
- **Grey compositing** (above). Correct now, though the catalogue does not
  exercise it.

After the fixes, the mean knit-region difference across all 37 plates is 3.7
(0–255 per channel), worst 11.4. What remains is antialiasing at stitch edges,
which is visible only in high-contrast yarns at 8× and moves no pixel.

## Added for the overlay

Not used by the copied renderer, but needed by the overlay and the preview:
`CGContextClearRect`, `CGContextSetBlendMode` (Normal and Clear only),
`CGContextEOFillPath`, `CGContextFillEllipseInRect`,
`CGBitmapContextGetWidth/Height`, and `sw_cg_cairo()` — the one non-CG call,
which hands the preview CLI its cairo context for text.

## Things deliberately not preserved

- **Colour management.** `CGColorSpaceCreateWithName(kCGColorSpaceSRGB)` returns
  a nominal object and `CGColorSpaceRelease` is a no-op. Cairo composites in the
  surface's space, which is sRGB for our purposes, so there is nothing to
  convert. A colour-managed display path would need real work here.
- **`CGContextSetAlpha`.** Cairo has no separate context alpha; the renderer
  only ever calls it with `1.f` to assert that the band is opaque, which is
  cairo's default. It is a no-op.
- **Interpolation quality.** Stored on the context and applied when an image
  becomes a pattern source, mapping `kCGInterpolation*` onto `cairo_filter_t`.
  `kCGInterpolationHigh` → `CAIRO_FILTER_GOOD`, not `CAIRO_FILTER_BEST`:
  tiles are only drawn at 1:1 scale in quarter-turn rotations, where BEST adds
  nothing visible but made every cached redraw ~65 ms instead of ~2.4 ms (2x,
  780×480 window). This is still the setting most likely to differ visibly
  from CoreGraphics, since the two libraries choose different sampling
  kernels; the phase 2 preview gate is where that shows up.
- **Antialiasing.** `CGContextSetShouldAntialias` maps to
  `CAIRO_ANTIALIAS_DEFAULT` / `CAIRO_ANTIALIAS_NONE`. `knit_draw_faded` turns
  antialiasing off while clipping the mitre trapezoid so the seams between
  sides stay hard, then turns it back on — same as upstream.

## ImageIO → libpng

`chart.c` decoded PNG charts through `CGImageSource`, which accepted every
colour type and premultiplied alpha for us. `png_read` normalises everything to
8-bit RGBA (palette expansion, tRNS, low bit depths, 16-bit stripping, grey →
RGB) and premultiplies by hand.

The output contract is unchanged: premultiplied `0xAARRGGBB`, row 0 at the top
of the image. A pixel with alpha 0 means "use the window's yarn", so
non-premultiplied input must stay distinguishable from an opaque black cell —
hence premultiplying rather than passing values through.

`load_one` also drops the explicit row flip the macOS version needed, because
libpng already hands back rows top-down.

## What is not in the dependency graph

Excluding symbols defined inside the archive itself, `nm -u
build/libsweater-core.a` shows only cairo, libpng, pthreads and libc/libm. No `SLS*`, no `OBJC_*`, no `NS*`, no ImageIO. The `CG*` symbols that appear
undefined in `knit.o` are all defined in `sw_cg.o` inside the same archive.

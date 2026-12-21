# Omarchy Sweaters

Knitted borders for your windows on Hyprland. 🧶

A Linux/Wayland port of [Window Sweaters](https://github.com/saragordic/window-sweaters)
for macOS. Same procedural knit renderer, same 37 hand-picked colourways, same
chart format — running on Omarchy instead of Apple Silicon.

**Status: phase 1 (portable renderer core) complete.** The renderer builds and
links on Linux with no macOS dependencies; the daemon still only connects to
Wayland and binds layer-shell. See [PLAN.md](PLAN.md) for the phase-by-phase
port plan, [docs/DESIGN.md](docs/DESIGN.md) for the design record, and
[docs/PORTING.md](docs/PORTING.md) for how the CoreGraphics surface was ported
to cairo.

## Why a port is needed

The macOS app is macOS-only from top to bottom:

- Window tracking uses private SkyLight/WindowServer symbols
  (`SLSWindowQueryWindows`, `SLSTransactionCreate`, `SLSGetWindowBounds`, …),
  linked with `-framework SkyLight`.
- `src/mach.c` uses Mach ports; `menubar.m`, `hidden.m` and `autoyarn.m` are
  Objective-C against AppKit.
- It follows focus through the macOS Accessibility API.

None of that exists on Linux, and there is no compatibility layer that can run
it. What *does* carry over is the visual core: the knit renderer, the colourway
rules and the chart format.

## What carries over from the macOS original

| File | Lines | Fate |
| --- | --- | --- |
| `src/knit/knit.c` | 792 | Copied nearly verbatim; CoreGraphics surface provided by cairo |
| `src/knit/chart.c` | 390 | Copied; ImageIO PNG loading replaced with libpng |
| `src/knit/apps.c` | 212 | Copied; config path moved to XDG |

The renderer still calls `CGContext*`, `CGPath*` and `CGImage*` — those are
implemented on cairo by `src/gfx/sw_cg.{c,h}` rather than rewritten away, so
`knit.c` stays byte-comparable to upstream. [docs/PORTING.md](docs/PORTING.md)
explains why, and documents the four places the two libraries genuinely differ.

## What is rebuilt

| macOS | Linux replacement |
| --- | --- |
| `windows.c`, `border.c`, `events.c`, `reconcile.c` | Hyprland IPC + wlr-layer-shell overlays |
| `mach.c` | not needed |
| `menubar.m` (`NSStatusItem`) | CLI first; bar widget later |
| `hidden.m` (per-app on/off by bundle id) | per-app on/off by Wayland `class` |
| `autoyarn.m` (icon colour sampling) | `.desktop` entries + icon theme |
| Accessibility focus tracking | Hyprland IPC `activewindow` |

## Build

Requirements: `clang` or `gcc`, `make`, `pkg-config`, `wayland-scanner`, and
development packages for cairo, libpng and wayland-client. The `wlr-layer-shell`
and `xdg-shell` protocol XML are vendored, so the build does not depend on the
system protocol packages.

```sh
make check-deps          # confirm the toolchain and libraries are present
make                    # build build/omarchy-sweaters
make core               # build only build/libsweater-core.a (the renderer)
make EXTRA_CFLAGS=-Werror   # strict build
make clean
```

Current binary:

```sh
./build/omarchy-sweaters --probe    # connect, report compositor globals, exit
```

`make preview`, `make test` and `make bench` arrive with phase 2.

## Licence

GPL-3.0, inherited from Window Sweaters and JankyBorders. See
[LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

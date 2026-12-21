# Omarchy Sweaters

Knitted borders for your windows on Hyprland. 🧶

A Linux/Wayland port of [Window Sweaters](https://github.com/saragordic/window-sweaters)
for macOS. Same procedural knit renderer, same 37 hand-picked colourways, same
chart format — running on Omarchy instead of Apple Silicon.

**Status: phase 0 (scaffold) complete.** The daemon connects to Wayland and
binds layer-shell; there is no renderer yet. See [PLAN.md](PLAN.md) for the
phase-by-phase port plan and [docs/DESIGN.md](docs/DESIGN.md) for the design
record.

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
| `src/knit.c` | 792 | Ported: CoreGraphics → cairo, tile cache kept |
| `src/chart.c` | 390 | Ported: ImageIO → libpng |
| `src/apps.c` | 212 | Ported as-is (already pure C) |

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
make EXTRA_CFLAGS=-Werror   # strict build
make clean
```

Current binary:

```sh
./build/omarchy-sweaters --probe    # connect, report compositor globals, exit
```

`make preview`, `make test` and `make bench` arrive with phases 1–2.

## Licence

GPL-3.0, inherited from Window Sweaters and JankyBorders. See
[LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

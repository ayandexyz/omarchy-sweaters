# Omarchy Sweaters

Knitted borders for your windows on Hyprland. 🧶

A Linux/Wayland port of [Window Sweaters](https://github.com/saragordic/window-sweaters)
for macOS. Same procedural knit renderer, same 37 hand-picked colourways, same
chart format — running on Omarchy instead of Apple Silicon.

**Status: phase 5 (config and control) complete.** Run `./build/omarchy-sweaters`
and every window on screen wears a sweater, following it as it moves; pause it,
turn apps off, change width or pattern, and every change applies at once.
There is no installer or autostart yet (phase 6). See [PLAN.md](PLAN.md) for the phase-by-phase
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
explains why, and documents where the two libraries genuinely differ.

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
development packages for cairo, libpng, json-c and wayland-client. The `wlr-layer-shell`
and `xdg-shell` protocol XML are vendored, so the build does not depend on the
system protocol packages.

```sh
make check-deps          # confirm the toolchain and libraries are present
make                    # build build/omarchy-sweaters and build/sweater-preview
make core               # build only build/libsweater-core.a (the renderer)
make EXTRA_CFLAGS=-Werror   # strict build
make test               # renderer, collection, tracker, scene and config tests
make preview            # outputs/collection-preview.png, ten sweaters
make catalogue          # outputs/collection/, named like the macOS docs/collection
make bench              # redraw timings at three window sizes
make clean
```

Current binaries:

```sh
./build/omarchy-sweaters            # dress every window; Ctrl-C to stop
./build/omarchy-sweaters -w 10      # a 10 px band for this run only
./build/omarchy-sweaters --probe    # connect, report compositor globals, exit
./build/omarchy-sweaters --track    # follow Hyprland's windows, print each change
./build/sweater-preview             # run the renderer checks
./build/sweater-preview out.png     # one preview sheet; other modes in tests/render.c main()
```

## Control

The daemon watches `~/.config/omarchy-sweaters/` and applies changes as soon
as a file is saved, whether you edit it or a command does:

```sh
omarchy-sweaters status             # settings, and whether the daemon runs
omarchy-sweaters pause | resume | toggle
omarchy-sweaters app off            # the focused window's app; or name a class:
omarchy-sweaters app off kitty      # classes as `omarchy-sweaters --track` shows
omarchy-sweaters apps on            # every app, clearing exceptions
omarchy-sweaters width 14           # band width (macOS presets: 6 8 12 14 18 28)
omarchy-sweaters pattern            # list patterns; `pattern zigzag` for all apps,
                                    # `pattern by-app` for each app's own
omarchy-sweaters inactive dim       # unfocused windows: colour, dim or grey
```

| File | What it holds |
| --- | --- |
| `settings.conf` | everything the commands above set; commented, safe to edit |
| `apps.conf` | your own colourways: `<app> = #RRGGBB [chart]`, beating the built-ins |
| `charts/*.png` | your own patterns: transparent = the app's yarn, opaque = contrast yarn |

To check the renderer against the macOS original (needs Pillow and a checkout
of Window Sweaters):

```sh
make catalogue
python3 scripts/compare-collection.py ../window-sweaters/docs/collection outputs/collection
```

## Licence

GPL-3.0, inherited from Window Sweaters and JankyBorders. See
[LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

# Omarchy Sweaters

Knitted borders for your windows on Hyprland. 🧶

![Four overlapping windows edged with knitted sweaters: Spotify checks, Paper blue, Figma colour blocks and Slack confetti in front](docs/hero.png)

A Linux/Wayland port of [Window Sweaters](https://github.com/saragordic/window-sweaters)
for macOS. Same procedural knit renderer, same 37 hand-picked colourways, same
chart format — running on Omarchy instead of Apple Silicon.

**Status: phase 6 (packaging) complete.** `make install` puts a sweater on
every window from now on, starts with each session, and adds a bar widget to
pause it or change width, pattern and the unfocused look; `make uninstall`
takes it all away again. Phase 7 is polish. See [PLAN.md](PLAN.md) for the phase-by-phase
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

## Install

The build tools and libraries, once (Omarchy is Arch-based):

```sh
sudo pacman -S --needed base-devel pkgconf wayland cairo libpng json-c
```

Then, for the current user, no sudo:

```sh
git clone https://github.com/ayandexyz/omarchy-sweaters
cd omarchy-sweaters
make check-deps       # says if any tool or library is missing
make install          # or scripts/install.sh [--no-autostart] [--no-widget]
omarchy-sweaters status   # "daemon: running" means it is knitting
```

That builds the program and puts, and only puts:

| Where | What |
| --- | --- |
| `~/.local/bin/omarchy-sweaters` | the program |
| `~/.config/systemd/user/omarchy-sweaters.service` | starts it with every session, now too |
| `~/.config/omarchy/plugins/io.github.ayandexyz.omarchy-sweaters/` | the bar widget: left click for options, right click to pause |

Your settings live in `~/.config/omarchy-sweaters/`, made on first run.
Running `make install` again upgrades in place. If the daemon has stopped,
`systemctl --user restart omarchy-sweaters` starts it again. Logs:
`journalctl --user -u omarchy-sweaters`. If the bar card, menu or app grid
still shows an older version after an upgrade, `omarchy restart shell`: the
shell keeps the plugins it loaded in memory until it restarts.

### The bar widget from its own repository

The widget is also published on its own, as
[omarchy-sweaters-widget](https://github.com/ayandexyz/omarchy-sweaters-widget),
for the Omarchy plugin marketplace. To use that copy, install the program
without the widget, at the commit the widget was checked against, then add the
widget with Omarchy:

```sh
git clone https://github.com/ayandexyz/omarchy-sweaters && cd omarchy-sweaters && git checkout --detach 334719e7b68df9e567ba18c74fd48e2359623866 && make check-deps && scripts/install.sh --no-widget
omarchy plugin add https://github.com/ayandexyz/omarchy-sweaters-widget --enable
```

`omarchy plugin update` keeps that widget current, and `make install` here
leaves it alone.

### Extras

Knitted app icons too, if you like (opt-in):

```sh
make icons            # knits Omarchy's Papercraft icons and switches to them
```

They keep the theme's colour roles, so every theme switch recolours them. The
knit reads in the dock and app grid; the menu's 18 px icons are too small for
stitches to show. Rerun after an Omarchy update to knit new icons;
`omarchy icons set papercraft` puts the flat ones back.

And a knitted menu (Super + Space), also opt-in:

```sh
make menu             # after make install
```

The menu's card becomes knitted fabric in the theme's menu colour with a
sweater in its accent, following your pattern and width, and falls back to
the stock card while the sweaters are paused. It is a copy of Omarchy's own
menu with two small edits, so rerun `make menu` after an Omarchy update to
keep the menu current; if Omarchy's menu has changed too much, it says so and
changes nothing. Uninstalling gives Omarchy's menu back.

The app grid (Super + Alt + Space) can be knitted the same way:

```sh
make apps             # after make install
```

The grid belongs to Omarchy's dock, so this runs a copy of the dock; its
settings, pins and `omarchy dock` commands work as before. Rerun it after an
Omarchy update too.

And the mouse pointer:

```sh
make cursor
```

This re-knits the Adwaita pointers Omarchy uses in the theme's accent, and
again on every theme switch, through Omarchy's `theme-set` hook. Every shape,
hotspot and animation is kept. If you pick another pointer theme later, it is
left alone. Apps that are already open may keep the old pointer until they
restart.

### Remove

From the `omarchy-sweaters` folder:

```sh
make uninstall        # or scripts/uninstall.sh --purge to drop your settings too
```

Uninstalling stops the daemon, takes the widget off the bar and deletes every
file above, the extras included, putting back the bar's own background,
Omarchy's menu, app grid, pointer and Papercraft icons. Your settings are kept
unless you pass `--purge`. A widget added with `omarchy plugin add` is
Omarchy's to remove:

```sh
omarchy plugin remove io.github.ayandexyz.omarchy-sweaters
```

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
make test               # renderer, collection, tracker, scene, config, install tests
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
omarchy-sweaters width 14           # band width (12 by default; macOS presets: 6 8 12 14 18 28)
omarchy-sweaters pattern            # list patterns; `pattern zigzag` for all apps,
                                    # `pattern by-app` for each app's own (the
                                    # default is atelier-slack on every app)
omarchy-sweaters colours app        # each app's original colours; `colours theme`
                                    # (the default) knits in the Omarchy theme's
omarchy-sweaters inactive dim       # unfocused windows: colour, dim or grey
omarchy-sweaters bar on             # knit the Omarchy bar too; `bar off` to stop
omarchy-sweaters bar on zigzag      # ...in its own pattern; `bar pattern none` for plain,
                                    # `bar pattern same` (the default) to follow `pattern`
omarchy-sweaters titlebar off       # floating windows' titlebars plain; `on` (the
                                    # default) knits them, buttons redrawn on the wool
```

**Theme colours.** Every window is knitted in the current theme's accent, like
Omarchy's own window border, and the pattern's colours are swapped for their
closest relatives in the theme's `colors.toml`. Switching theme re-knits
everything at once. Colours you set in `apps.conf` and your own
chart PNGs are kept exactly as written.

**The knitted bar.** `bar on` makes the bar's own background transparent
(`omarchy bar background none`) and knits fabric underneath it; `bar off`, and
uninstalling, put the old background back. The yarn is chosen so the bar's
text stays readable: a clear Omarchy bar picks light or dark text from the
wallpaper under it, so the knit is the theme's dark bar colour under light
text and its light text colour under dark text. Where the wallpaper changes
along the bar and the text colour cannot be predicted, the knit takes a
middle tone that either text colour stays readable on. A new theme or
wallpaper is followed at once; each choice is logged
(`journalctl --user -u omarchy-sweaters`).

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

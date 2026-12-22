# Port plan

Source: [Window Sweaters](https://github.com/saragordic/window-sweaters) for
macOS, at commit `1afd03ff`.

Goal: knitted window borders on Hyprland/Omarchy, visually matching the macOS
original, with no macOS-only dependencies remaining.

## How to work through this

One phase at a time. Each phase has a **gate**: a check that must pass before
the next phase starts. Phases 0–2 are identical whichever window backend is
eventually chosen, so they can start immediately. The backend decision is only
needed at phase 3.

## Environment (verified on the dev machine, 2026-12-21)

| Item | Status |
| --- | --- |
| OS | Linux 7.3.6-17-omarchy (Arch), Wayland session |
| Compositor | Hyprland 0.57.2 |
| Compilers | `clang`, `gcc` present |
| Build tools | `make`, `ninja`, `pkg-config` present; **`meson` missing** |
| cairo | 1.18.6 |
| wayland-client | 1.26.0 |
| libpng | 1.6.59 |
| json-c | 0.19 — part of every Arch install (systemd → cryptsetup → json-c) |
| `wlr-layer-shell` XML | **not installed** — must be vendored |
| Hyprland plugin headers | present at `/usr/include/hyprland/src/plugins/PluginAPI.hpp` |

## Decision: window backend

**Option A, taken at phase 3** (2026-12-22), as recommended below. Phase 3's
tracker reads Hyprland IPC, which only a standalone client needs. Phase 4 is
where layer-shell behaviour under gaps and rounding is tested; if it falls
short, this is the decision to revisit.

### Option A — standalone Wayland client (recommended)

A daemon that asks Hyprland for window state over IPC and draws one
`wlr-layer-shell` overlay surface per window.

- Survives Hyprland updates; no rebuild when the compositor moves.
- Easy to package for the AUR and to autostart from Omarchy.
- Mirrors the macOS architecture (separate border windows), so the port is
  conceptually direct.
- Costs: overlay z-order and occlusion handling when windows overlap; borders
  can lag a frame while dragging.

### Option B — Hyprland plugin

A C++ plugin hooking window rendering inside the compositor.

- Perfect z-order, exact corner radius, no drag lag.
- Costs: links against Hyprland's plugin API; needs a rebuild after Hyprland
  updates, and Omarchy updates the compositor often. A plugin that dies on
  every update is a real maintenance burden.

### Recommendation

Option A. The renderer core will be platform-neutral after phase 1, so a
plugin backend can be added later if overlay fidelity proves insufficient.

**Unverified:** the current Hyprland plugin API surface — the plan was written
against the installed headers only, because web searches returned nothing.
Phase 4 will also reveal whether layer-shell behaves acceptably under Hyprland's
gaps and rounded corners.

## Phases

### Phase 0 — Scaffold

Repo layout, `Makefile`, vendored protocol XML, licence and attribution.
**Done.**

- [x] `src/`, `tests/`, `vendor/`, `docs/` layout
- [x] `Makefile` with `make`, `make clean`, `make check-deps` (`preview`,
      `test` and `bench` arrive with phases 1–2)
- [x] Vendor `wlr-layer-shell-unstable-v1.xml` (MIT, from wlroots) into `vendor/`
- [x] Vendor `xdg-shell.xml` — the generated layer-shell code references
      `xdg_popup_interface`, which only exists in generated xdg-shell code
- [x] `wayland-scanner` codegen rules for both vendored protocols
- [x] LICENSE (GPL-3.0) and NOTICE.md attribution
- [x] `.gitignore`
- [x] Hello-world daemon: connects, enumerates the registry, binds
      `wl_compositor`, `wl_shm` and `zwlr_layer_shell_v1`

**Gate passed.** `make EXTRA_CFLAGS=-Werror` builds clean from scratch on
Linux, and `--probe` against live Hyprland 0.57.2 binds layer-shell v5 and
exits 0.

Two fixes found while verifying the gate:

- The probe read `w.layer_shell` after `sw_wayland_disconnect()`, which zeroes
  the struct, so it always exited 1. The result is now read first.
- Passing `CFLAGS` on the make command line overrode the `+=` additions and
  dropped `-Isrc -Ibuild`. Required flags now live in `ALL_CFLAGS`; use
  `EXTRA_CFLAGS` for additions.

### Phase 1 — Portable renderer core

Make the visual core build on Linux with no macOS headers.

- [x] Copy `knit.c`, `chart.c`, `apps.c` and their headers from the macOS repo
      into `src/knit/`
- [x] Replace the CoreGraphics surface in `knit.c` (158 `CG*` calls) with cairo:
      paths, EO clipping, transforms, bitmap tile cache
- [x] **Keep the tile-cache design.** The macOS renderer tiles a seamless stitch
      tile into the band because stroking stitches directly costs ~1.5 s for a
      full-screen window. A cairo port that strokes directly will be too slow.
- [x] Replace ImageIO PNG loading in `chart.c` with libpng
- [x] Isolate the platform surface behind a small internal header so a future
      plugin backend can share the renderer
- [x] Keep `apps.c` unchanged where possible — it is already pure C
- [x] Preserve the config model: `apps.conf` rules, charts directory, chart PNG
      format (transparent = window yarn, opaque = contrast yarn)

**Gate passed.** `make EXTRA_CFLAGS=-Werror` builds clean from scratch, and the
renderer links on Linux with no macOS frameworks in the dependency graph:
once symbols defined inside the archive itself (the `CG*` shim, `g_chart*`) are
excluded, `nm -u build/libsweater-core.a` shows only cairo, libpng, pthreads
and libc/libm. The daemon does not call the renderer yet, so the linker pulls
no core objects into it; a standalone smoke program linking the archive
rendered a knitted band cleanly under ASan/UBSan.

Follow-up fix: `kCGInterpolationHigh` was mapped to `CAIRO_FILTER_BEST`, which
made every cached redraw ~65 ms at 2x; it now maps to `CAIRO_FILTER_GOOD`
(~2.4 ms). See `docs/PORTING.md`.

#### How the port was done

`src/knit/*.c` are near-verbatim copies of the macOS sources. Rather than
rewriting 158 `CG*` call sites against cairo — where any mistake shows up as
"the knit looks slightly off" rather than as a compile error — the CoreGraphics
surface is implemented on cairo behind `src/gfx/sw_cg.{c,h}`. `knit.c` therefore
stays byte-comparable to upstream, so `diff` against the macOS source remains
meaningful and future upstream fixes can be re-applied.

`docs/PORTING.md` records the mapping and the places the two libraries
genuinely differ (y-up bitmaps and the height-field lighting that depends on
them, grey contexts backed by A8 alpha, cairo's 4-byte stride padding, and
`DrawTiledImage` filling the clip's bounding box).

Changes made to the copied sources beyond includes:

- `knit.c`: added `<stdlib.h>`; split two one-line `if` pairs that tripped
  `-Wmisleading-indentation`; marked the already-dead `knit_stroke_color` as
  unused. No logic changes.
- `chart.c`: `load_one` rewritten on libpng (see `png_read`); the explicit row
  flip is gone because libpng hands back rows top-down.
- `apps.c`: config path moved from
  `~/Library/Application Support/Knit Borders` to
  `$XDG_CONFIG_HOME/omarchy-sweaters` (falling back to
  `~/.config/omarchy-sweaters`). In phase 5 the comment seeded into a new
  `apps.conf` was rewritten for Linux: names are Wayland classes, changes
  apply on save, and `omarchy-sweaters pattern` replaces the macOS
  `docs/COLLECTION.md` link.

`knit_current_width` is declared in `knit.h` and defined by the host program, as
it is on macOS; the phase 2 preview CLI will supply it.

### Phase 2 — Offline preview harness

A CLI that renders sweater frames to PNG with no compositor running.

- [x] `sweater-preview` renders a full window frame and enlarged corner close-ups
- [x] Support every built-in colourway and chart
- [x] Support `--bench`, matching `make bench` in the macOS repo
- [x] Render 1x and 2x, matching the macOS renderer checks

**Gate:** output visually matches `docs/collection/*.png` from the macOS repo
for the same colourways. This is the real proof of the port. If it does not
match, iterate here — it is cheap, and no compositor work has been wasted.

**Gate passed.** `make catalogue` renders all 44 macOS catalogue images under
the same names, and `scripts/compare-collection.py` diffs the knitting on all
37 per-app plates against the macOS originals: mean difference 3.7 per channel
(0–255), worst 11.4, no pixel offset. Side by side at 8× the stitches,
repeats and corners match; the residue is antialiasing at stitch edges.

#### How it was done

`tests/render.c` and `tests/collection_test.c` are upstream's, ported the same
way as the renderer: every render and every assertion is unchanged, only the
macOS services around them differ (CoreText labels → cairo text, ImageIO →
cairo's PNG writer, `mach_absolute_time` → `clock_gettime`, config path →
XDG). `make test` runs upstream's full renderer verification (corners at four
radii for all 37 profiles, patch extents, cuffs, transparency, resize phase,
LRU cache, greyed inactive sweaters, all at 1x and 2x) and the collection test
under ASan/UBSan. All pass.

The gate found three shim bugs that the upstream pixel tests could not see,
all fixed in `src/gfx/sw_cg.c` and written up in `docs/PORTING.md`: ellipses
drawn as pointed lenses (every stitch leg), tiled repeats not snapped to whole
device pixels (stripes drifting along long edges), and grey contexts
compositing as alpha.

`make bench` (2x, cold / cached): 600×400 4.9 / 2.0 ms, 1400×900 10.1 /
5.8 ms, 2560×1440 20.3 / 13.9 ms. The macOS repo publishes no reference
numbers to compare against; at these costs a full redraw fits a 60 Hz frame
even for a full-screen window.

### Phase 3 — Window tracking

Hyprland IPC: which windows exist, where they are, which is focused, and what
their `class` is.

- [x] IPC client for `$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE`
- [x] Event subscription: `openwindow`, `closewindow`, `activewindowv2`,
      `movewindowv2`, `workspacev2`, `monitoraddedv2`/`monitorremovedv2`, and
      the fullscreen, floating, pin, group and special-workspace events
- [x] Window list reconciliation, mirroring `reconcile.c`'s job
- [x] Map Wayland `class` to `apps.conf` rules (macOS matched process-name
      prefixes; the longest match still wins)
- [x] Hide while live-resizing, as the macOS app does

**Gate:** scripted IPC fixtures drive the tracker; state follows window
open/close/move/focus correctly with no compositor connection needed.

**Gate passed.** `build/tracker-test` (part of `make test`, under ASan/UBSan)
drives the tracker from real Hyprland 0.57 replies (`tests/fixtures/`, titles
and ids replaced) and from scripted scenarios: open, close, focus, missed
events, dragging, live resize, workspace switches, special workspaces,
pinned, fullscreen and maximized, hidden tabs, two outputs including a rotated
one, and unplugging. It also runs the IPC client and the live loop end to end
against a fake Hyprland serving both sockets from a temp directory, with event
lines split across reads. 30 of 30 repeated runs pass.

`omarchy-sweaters --track` follows the real compositor and prints every change.
At 20 Hz polling it uses about 1.3% of one core.

#### How it was done

- `src/hypr/ipc.c` — socket paths, one-shot requests, and an event-line
  splitter that copes with any read boundary.
- `src/track/tracker.c` — a pure state machine: JSON snapshots and event lines
  in, `added` / `removed` / `changed` callbacks out. No sockets, so tests need
  no compositor. JSON via json-c.
- `src/track/live.c` — the loop phase 4 will draw from.
- `src/track/appid.c` — Wayland class → rule name.

Findings that change the plan:

- **Hyprland has no `resizewindow` event**, and no event at all when a window
  moves or resizes within its workspace (checked against the 0.57 binary).
  Geometry only arrives in `j/clients` snapshots, so the daemon polls every
  50 ms — the same interval as the macOS reconcile loop — and events only make
  it react sooner. Phase 4 must judge whether 20 Hz is smooth enough while
  dragging, or poll faster while something is moving.
- **Omarchy web apps** are Chromium `--app` windows with classes like
  `chrome-web.whatsapp.com__-Default`. A plain prefix match dresses every one
  of them as Chrome; the host is mapped to its own sweater instead (WhatsApp,
  ChatGPT, Discord, Spotify, Notion, Zoom…), and unknown hosts get none.
- Reverse-DNS classes (`com.microsoft.VSCode`, `com.mitchellh.ghostty`) are
  mapped to the macOS rule names. Only the same app on both platforms is
  mapped: Linux terminals do not inherit Apple Terminal's sweater.

Visibility rules the tracker applies (phase 4 draws exactly what is `shown`):
on an active workspace or pinned; not hidden (inactive tabs); not resizing;
not truly fullscreen; not covered by a fullscreen or maximized window on the
same workspace; and, when a special workspace is open on a monitor, only its
windows.

### Phase 4 — Overlay drawing

- [x] ~~One `wlr-layer-shell` surface per tracked window~~ — one per
      **output** instead; see below
- [x] Position and size surfaces from window geometry, including Hyprland gaps
- [x] Draw the band from the phase 1 renderer with tile caching
- [x] Handle occlusion and stacking; decide how overlapping windows interact
- [x] Handle fractional scaling and multiple monitors (multi-monitor is built
      and unit-tested, but only one monitor was available to try it on)

**Gate:** sweaters appear on real windows and stay attached while dragging,
resizing, and switching workspaces.

**Gate passed, with one caveat.** A scripted probe (run with permission,
on an empty workspace, with throwaway kitty windows driven by `hyprctl
dispatch`) screenshotted eleven states: a tiled window, floating, mid-drag,
after the drag, mid-resize (hidden, as on macOS), after the resize (back), a
floating window over a tiled one, two tiled windows sharing a gap, an empty
workspace, and switching back. Every state was right after it settled.
The caveat: dispatcher moves are *animated*, and Hyprland reports the target
position at once, so mid-move the sweater sits where the window is going,
ahead of it. A real mouse drag is not animated; it still needs a check by hand.

`build/scene-test` (in `make test`) checks the stacking rules offline at 1x,
1.25x and 2x. The overlay idles at about 1.2% of one core and 14 MB.

#### Design

- **One layer surface per output, not per window.** Stacking can only be
  reproduced on a single canvas. `src/overlay/scene.c` draws bottom-up and,
  after each stacking level, erases that level's window content: a band never
  covers a window at or above its level, and a floating window's band still
  lies over the tiled windows below it — what macOS gets from per-window
  border windows. Tiled windows share a level, so in Omarchy's 10 px gaps
  neighbours meet in the gap and never knit over each other's content.
  Floating windows stack by focus history.
- **Top layer, input ignored, exclusive zone -1:** above windows, below
  notifications and launchers, hidden by fullscreen windows, never takes a
  click.
- **Native resolution at fractional scale** through `wp_fractional_scale_v1`
  and `wp_viewporter` (vendored); the buffer is drawn at 1.25x on the laptop.
- **Frame-paced:** an output redraws at most once per frame callback.
  Polling drops to 16 ms for half a second after any geometry change, so a
  drag is tracked at display rate and idle costs stay at 20 Hz.
- **Titlebars.** Omarchy loads its own hyprbars, which draws a 30 px bar on
  floating windows tagged `omarchy-titlebar`, *above* the area `j/clients`
  reports. The tracker reads `plugin:hyprbars:{enabled,bar_height,
  workspace_tag}` (and `decoration:rounding`) at start and on
  `configreloaded`, and the sweater wraps titlebar and client together.
  Found by the live probe: the first version knitted between the bar and the
  content.

Also found live: `wl_output`'s name event arrives during the bind round trip,
before any later listener exists, so the overlay never learned which monitor
it was on and drew nothing. `wayland.c` now owns the output listener.

Known rough edges, for phase 7: the sweater jumps to its target during
Hyprland's own animations (window open, dispatcher moves, workspace slides)
instead of moving with the window; tiled neighbours share their gap with the
later-drawn band on top, so the shared edge shows one band, not two.

### Phase 5 — Config and control

- [x] `apps.conf` under the XDG config dir, seeded with defaults on first run
- [x] Charts directory for user PNG charts
- [x] Per-app on/off, keyed by Wayland `class`
- [x] Pause / resume
- [x] CLI control surface first; ~~a control socket if the bar widget needs
      one~~ — no socket needed, see below

**Gate:** config reloads without a restart; per-app toggles take effect
immediately.

**Gate passed.** A live probe (with permission; throwaway kitty on workspace
9; the daemon and every command on a *temporary* config dir, so the user's
was never read or written) ran `app off`, `app on`, `pause`, `resume`,
`width 24`, an `apps.conf` edit and `pattern zigzag` against a running
daemon, screenshotting 150 ms after each. Every change was on screen by then,
measured as well as seen: the band's mean colour dropped to the wallpaper's
when off or paused, came back on, turned red with the new `apps.conf` rule.
`build/config-test` (in `make test`) covers parsing, atomic saves, the
watcher on real inotify, every command and the instance lock.

#### Design

- **`settings.conf` is the control surface.** Commands rewrite it atomically
  (temp file + rename) and the daemon watches the config folder with inotify,
  applying `settings.conf`, `apps.conf` and `charts/*.png` the moment they are
  saved. A hand edit and `omarchy-sweaters pause` therefore behave the same,
  commands work whether or not the daemon runs, and there is no socket
  protocol to keep in step. A bar widget can run the same commands.
- **Settings** are the macOS menu's: on/paused, width, pattern (by-app, none
  or one chart for all), inactive look (colour, dim, grey), and which apps
  wear sweaters — a default plus exceptions, as upstream. Stitch size and
  anchor are not exposed yet.
- **Per-app toggles name the raw Wayland class**, case-insensitively, so
  `chromium` and the WhatsApp web app (`chrome-web.whatsapp.com__-Default`)
  are toggled separately. With no class, `app off` acts on the focused
  window, which suits a keybinding.
- **One daemon per user**, enforced by an flock in `$XDG_RUNTIME_DIR`; two
  would each draw a full set of sweaters. `status` uses the same lock to say
  whether the daemon is running.
- Settings that fail to parse are skipped line by line, never fatal: a typo
  must not hide every sweater.

### Phase 6 — Packaging and Omarchy integration

- [x] Install and uninstall scripts that leave nothing behind
- [x] Autostart hook for Omarchy
- [x] Bar widget or menu for style, pattern, width, ~~stitch size~~, per-app
      toggles (stitch size is not a setting yet)
- [ ] Optional: submit as an Omarchy shell plugin if it fits that model —
      not yet; the widget is a valid plugin (`omarchy plugin validate`), but
      the daemon it controls is a native program a plugin cannot ship

**Gate:** clean install, clean removal, verified on a fresh user config.

**Gate passed.** `tests/install_test.sh` (in `make test`) installs into a
temporary `$HOME` — a fresh account — with `systemctl`, `omarchy`,
`omarchy-shell` and `pkill` stubbed, and checks the exact file set, the
unit's `ExecStart`, every call made, an upgrade over an existing install,
that uninstall leaves only the settings and `--purge` leaves no file, and
that a folder under our plugin id that is not ours is never replaced or
deleted. Then, with permission, on the real session: install (daemon active
and enabled, widget on the bar), uninstall, and a diff against a snapshot
taken before — `shell.json` byte-identical, no unit, no plugin, no `.bak`
folder, no lock; the only difference an empty `charts/` inside the kept
settings folder — then install again.

#### Design

- **User install, no sudo.** `~/.local/bin/omarchy-sweaters`, which Omarchy
  puts on `PATH` for both terminals and the session.
- **Autostart is a systemd user unit** tied to `graphical-session.target`.
  Omarchy runs Hyprland under uwsm, so that target comes up with Hyprland and
  the user manager already has `WAYLAND_DISPLAY` and
  `HYPRLAND_INSTANCE_SIGNATURE`. A unit is one self-contained file — no edit
  to the user's `autostart.lua` — restarts the daemon if it fails, stops it
  with the session, and logs to `journalctl --user -u omarchy-sweaters`.
- **The bar widget is an Omarchy shell plugin** (`plugin/`, id
  `io.github.ayandexyz.omarchy-sweaters`): left click opens a card with the
  pause switch, the focused app's switch, and width, pattern and
  unfocused-window choices; right click pauses or resumes. It reads
  `settings.conf` with a watched `FileView`, so it follows changes made
  anywhere and polls nothing, and runs `omarchy-sweaters status` only when the
  card opens. Every action runs the CLI with a value from a fixed list.
- **The widget is copied, not linked.** A link was tried first, because
  `omarchy plugin remove` keeps a `.bak` copy of a plain folder but only
  unlinks a link; Quickshell then warned that the module resolved outside its
  config folder. So the folder is copied, and `uninstall.sh` does what
  `omarchy plugin remove` does minus the backup: disable, delete, rescan.
- **Found while verifying:** a new plugin cannot be enabled until the shell
  rescans; and `pkill -x omarchy-sweaters` can never match, because the
  kernel truncates process names to 15 characters, one short. The uninstaller
  matches the daemon's whole command line instead, and never a running
  `omarchy-sweaters status`.

### Extra — The knitted bar

Asked for after phase 6: the Omarchy bar itself wearing a sweater.

- [x] `omarchy-sweaters bar on [PATTERN] | off | pattern NAME`, and a switch
      in the bar widget
- [x] The fabric is a second layer surface per output on the **bottom** layer
      (below windows, above the wallpaper), carved to the bar's rectangle with
      margins, so it follows a bar on any edge. The bar's rectangle comes from
      `j/layers` (namespace `omarchy-bar`), refreshed on `openlayer` /
      `closelayer` for the bar and on monitor changes.
- [x] It is knitted as the edge band of an imaginary window just inside the
      bar, its other sides far off the canvas: one direction of stitches, no
      seams, the same renderer as the window sweaters.
- [x] `bar on` sets `omarchy bar background none` (or the wool would be
      hidden) and remembers the old background once; `bar off` and
      `uninstall.sh` restore it.

**Found live:** the first version knitted in the theme's dark bar colour, and
the bar's icons vanished. A clear Omarchy bar does not look at what is behind
it: `omarchy-bar-text-color` samples the *wallpaper* and answers with the
theme's bar text colour, its contrast colour, or "mist". On the light
wallpaper it chose dark text, on dark wool. The daemon now asks the same
sampler (same arguments, a 2 s timeout, only while the bar is knitted) and
knits in whichever colour the text is not; it asks again on a theme switch,
a new wallpaper, or a moved bar. Without the sampler it keeps the dark yarn.

That still left one case unreadable of 119 theme/wallpaper pairs
(solitude, `3-climb.jpg`): the bar samples only behind its widgets, the
daemon cannot know where they are, and on a wallpaper that changes along the
bar the two answers differed. **Hybrid rule:** the daemon also samples each
third of the bar. If the whole strip and all thirds agree, the wallpaper is
even and the bar's answer must match, so the knit takes the contrasting theme
colour. If they differ, or say "mist", the knit takes a middle tone mixed from
the two possible text colours, equally readable under either. Checked over
all 119 pairs with four widget layouts each (476 cases): none below 2.5:1,
and 98 of the 119 keep the theme yarn. An always-middle-tone yarn was
previewed and rejected: everforest and catppuccin-latte only reach 2.7:1 and
look washed out. Each yarn choice is logged to the journal.

**Found live (2026-12-22):** sweaters stood still for seconds after a theme
or wallpaper change, staying behind on a workspace switch. The sampler ran
inside the main loop, four times, each decoding the whole wallpaper (0.8 s for
a 5120x3414 one). It now runs once, with all thirds in one call (same answer on
all 102 installed wallpapers), in a low-priority child that a newer change
replaces; the bar takes the new yarn when the answer arrives.

### Phase 7 — Polish

- [ ] Dimmed and greyed look for unfocused windows
- [ ] Icon colour sampling for apps without a curated colourway, from `.desktop`
      entries and the icon theme
- [ ] Multi-monitor and monitor-transfer behaviour
- [ ] README with install, usage, config and uninstall instructions
- [ ] Manual test matrix: move, resize from every edge, close, workspace switch,
      monitor transfer

**Gate:** the manual matrix passes and the README matches behaviour.

## Risks

| Risk | Mitigation |
| --- | --- |
| Cairo port diverges visually from CoreGraphics | Phase 2 preview gate; diff against the macOS catalogue before any compositor work |
| Tile cache does not carry over, renderer too slow | Phase 1 keeps the tiling design; `make bench` compares against the macOS numbers |
| Layer-shell z-order fights and drag lag | Backend decision at phase 3; plugin fallback available once the core is neutral |
| Hyprland plugin API churn | Avoided entirely by choosing the standalone client |
| Layer-shell behaviour under gaps/rounding unknown | Discovered in phase 4; may force the backend decision to be revisited |
| GPL-3.0 obligations on distribution | LICENSE and NOTICE.md kept from the start; source published with any binary |

## Licence

GPL-3.0, inherited from Window Sweaters and JankyBorders. Any port must stay
GPL-3.0 and keep the attribution in `NOTICE.md`.

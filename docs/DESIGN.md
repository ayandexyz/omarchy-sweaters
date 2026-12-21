# Design record

Status: planning. Decisions marked **open** are not yet made.

## Identity

- **Name:** Omarchy Sweaters
- **Repository:** `omarchy-sweaters`
- **Plugin ID (if it becomes an Omarchy shell plugin):** `io.github.ayandexyz.omarchy-sweaters`
  — the reserved `omarchy.*` namespace must not be used for third-party code.
- **Licence:** GPL-3.0, inherited. See LICENSE and NOTICE.md.

## User problem

The macOS Window Sweaters app gives windows knitted borders. It cannot run on
Linux: its window layer is private macOS API. This project delivers the same
look on Hyprland/Omarchy.

## Shape

This is **not** an Omarchy shell plugin in the way the sibling projects
(`close-guard`, `floating-notch`) are. Those are hosted QML under
`omarchy-shell`. The sweater renderer is a native C daemon with a Wayland
client and a Hyprland IPC connection — a standalone app that runs unsandboxed
outside the shell.

The split:

| Piece | Nature | Owner |
| --- | --- | --- |
| Renderer + daemon | Native C binary | This repo |
| Control surface | CLI first; bar widget later | Optional thin QML layer, separate entry point |

A bar widget may come later as a thin front-end over a control socket. It must
never become a second Quickshell process or an independent `ShellRoot`; if it
is ever packaged as a plugin, it is a hosted QML `Item` with its own
`manifest.json`.

## State ownership

- **Renderer state:** process-wide singletons (`g_knit`, chart table, tile
  cache), as in the macOS original. One object, not one per translation unit.
- **Window tracking state:** the daemon, reconciled against Hyprland IPC.
- **Durable user config:** `apps.conf` and the charts directory, owned by the
  daemon under the XDG config dir. Not stored inline in `shell.json`.
- **Per-monitor:** overlay surfaces are per output; the config is global.

## Dependencies

| Dependency | Why |
| --- | --- |
| Hyprland IPC socket | Window list, geometry, focus, `class` |
| wayland-client + `wlr-layer-shell` | Overlay surfaces (protocol XML vendored, MIT) |
| cairo | 2D rendering, replacing CoreGraphics |
| libpng | Chart PNG loading, replacing ImageIO |
| json-c | Parsing Hyprland IPC replies |
| pkg-config, make | Build |

No credentials, no network endpoints, no privileged operations, no `sudo`.

## IPC

- **Outbound:** Hyprland IPC for state and events.
- **Inbound:** none. The daemon watches `~/.config/omarchy-sweaters/` with
  inotify; the CLI (and any later bar widget) edits `settings.conf`, and hand
  edits work the same way. Decided in phase 5 instead of the control socket
  first planned: the file already had to be watched for hand edits, so a
  socket would only have added a second way in.

## Failure states

Keep these distinct rather than collapsing them into one fallback:

- Hyprland socket unavailable → daemon exits with a clear message; no partial
  state.
- Wayland compositor lacks `wlr-layer-shell` → refuse to start, report it.
- A tracked window disappears mid-draw → drop its overlay; never capture an
  overlay pointer across an async job (the macOS app has the same rule for
  border pointers).
- An app has no curated colourway and no usable icon colour → stable
  name-based fallback colour, as on macOS.
- Charts directory missing or unreadable → built-in charts still load; report
  the count loaded.

## Verification

| Level | Check |
| --- | --- |
| Unit | Rules, chart lookup, colour fallback, IPC parsing against fixtures |
| Render | Preview PNGs diffed against the macOS catalogue; 1x and 2x |
| Benchmark | `make bench` compared against the macOS renderer numbers |
| Live | Manual matrix: drag, resize from every edge, close, workspace switch, monitor transfer |

Live-window probes must not run unattended: they create visible windows.

## Deferred scope

- Hyprland plugin backend (only if overlay fidelity is insufficient).
- Icon colour sampling from `.desktop` entries and icon themes (phase 7).
- Marketplace submission — not a prerequisite for the port.
- Intel/older-macOS concerns from the original are irrelevant here.

## Decisions

- **Window backend** (phase 3): the standalone layer-shell client, tracking
  windows over Hyprland IPC. Revisit only if phase 4 shows overlays cannot
  follow windows well enough; see PLAN.md.
- **Config location** (phase 5): `~/.config/omarchy-sweaters/`
  (`$XDG_CONFIG_HOME` honoured), holding `settings.conf`, `apps.conf` and
  `charts/`. This matches how Omarchy keeps per-app config under `~/.config`.
- **Control** (phase 5): files plus inotify, no socket; see IPC above.
- **Install and autostart** (phase 6): per-user, no sudo; a systemd user unit
  on `graphical-session.target` (Omarchy's uwsm session provides it) rather
  than a line in the user's `autostart.lua`.
- **Knitted bar** (after phase 6): fabric on the bottom layer under a
  transparent Omarchy bar, rather than a replacement bar plugin; the yarn
  follows the text colour the bar picks for the wallpaper. The daemon never
  edits shell config; `bar on` / `bar off` do, through `omarchy bar
  background`, and remember what to restore.
- **Bar widget** (phase 6): yes, as a hosted shell plugin under
  `~/.config/omarchy/plugins/io.github.ayandexyz.omarchy-sweaters/`, a thin
  front end over the CLI. It never draws sweaters or talks to the daemon.

## Open decisions

- **Publishing**: whether to package for the AUR and list the widget in the
  Omarchy plugin catalogue. Both need the project published first.

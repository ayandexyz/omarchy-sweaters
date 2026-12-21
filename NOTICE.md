# Attribution

Omarchy Sweaters is a Linux/Wayland port of Window Sweaters by Sara Gordic:
https://github.com/saragordic/window-sweaters

Window Sweaters is itself derived from JankyBorders by Felix Kratz:
https://github.com/FelixKratz/JankyBorders

The GNU General Public License, version 3, is preserved in LICENSE. This port
keeps the procedural knit renderer, the curated app colourways, the chart
format and the `apps.conf` rule model, and replaces the macOS window layer
(SkyLight, Mach, AppKit) with Hyprland IPC and Wayland layer-shell overlays.

Application names in the collection belong to their respective owners and are
used to describe colourway inspiration. No affiliation or endorsement is implied.

Ported from the macOS source at commit 1afd03ff. Platform-specific parts of the
original (the menu bar, status item and accessibility integration) have no
Linux equivalent and are not carried over.

// The on-screen overlay: one transparent wlr-layer-shell surface per output,
// above every window, ignoring input, with each output's sweaters drawn into
// it by scene.c.
//
// One surface per output rather than one per window: a single canvas is the
// only place stacking can be reproduced (see scene.h), and a window spanning
// two outputs is simply drawn on both.
//
// It listens to the tracker and redraws an output when anything on it
// changed, at most once per frame callback, so a drag polled at 60 Hz never
// queues more frames than the compositor shows.

#pragma once

#include <stdbool.h>

#include "overlay/scene.h"
#include "track/live.h"
#include "track/tracker.h"
#include "wayland.h"

struct sw_overlay;

// Creates surfaces on every output `w` knows and follows hotplug. `style` is
// copied; band and radius are in logical pixels.
struct sw_overlay *sw_overlay_create(struct sw_wayland *w, const struct sw_tracker *t,
                                     struct sw_scene_style style);
void sw_overlay_destroy(struct sw_overlay *o);

// The tracker listener that keeps the overlay current. Pass it to
// sw_tracker_init; it carries `o` as its context.
struct sw_tracker_listener sw_overlay_listener(struct sw_overlay *o);

// Which shown windows actually get a sweater: the per-app toggles and pause.
// NULL (the default) means all of them. Takes effect on the next frame.
typedef bool (*sw_overlay_filter)(void *ctx, const struct sw_window *w);
void sw_overlay_set_filter(struct sw_overlay *o, sw_overlay_filter filter, void *ctx);

// Width and inactive look; radius still follows Hyprland's rounding.
void sw_overlay_set_style(struct sw_overlay *o, struct sw_scene_style style);

// Knit hyprbars titlebars over the plugin's own, in its colours and layout as
// Hyprland reports them (see sw_scene_titlebar).
void sw_overlay_set_titlebars(struct sw_overlay *o, bool on);

// Redraw every output on the next frame, e.g. after apps.conf or the charts
// changed, which no window event would report.
void sw_overlay_redraw(struct sw_overlay *o);

// Knit the Omarchy bar: a second surface per output, on the bottom layer
// (below windows, above the wallpaper), exactly where the tracker says the
// bar is. It shows only through a bar whose own background is transparent;
// `omarchy-sweaters bar on` arranges that. `chart` is -1 for plain knit.
void sw_overlay_set_bar(struct sw_overlay *o, bool on, uint32_t color, int chart);

// Hooks for sw_live_run: the Wayland fd, and drawing before each wait.
struct sw_live_hooks sw_overlay_hooks(struct sw_overlay *o);

// One output's worth of sweaters, drawn into one canvas.
//
// The overlay is a single transparent surface above every window, so it has
// to reproduce stacking itself. On macOS each border is its own window placed
// just above its target, so a border covers the windows below its own and is
// covered by the ones above. Here the bands are drawn bottom-up and, after
// each stacking level, the content of that level's windows is erased:
//
//   - a band never covers a window at its own level or above it;
//   - a floating window's band still lies over the tiled windows below it.
//
// Tiled windows share one level, so neighbours in a tight gap never knit over
// each other's content; they meet in the gap. Floating windows each get their
// own level, oldest focus lowest, which is how Hyprland raises them.
//
// Pure drawing: no Wayland, no IPC, so it is tested offline like the renderer.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gfx/sw_cg.h"

struct sw_scene_window {
  struct CGRect rect;   // window content, canvas coordinates (y down)
  uint32_t color;       // yarn, 0xAARRGGBB
  int chart;            // knit_chart_index, -1 = plain
  bool focused;
  bool floating;
  int focus_history;    // 0 = most recent; only orders floating windows
  bool titlebar;        // the top of `rect` is a hyprbars titlebar: knit it
};

// A hyprbars titlebar, as Omarchy's build draws it (omacom/
// omarchy-hyprland-titlebars, barDeco.cpp): a bar of `height` in `color`, an
// app icon at the left, and Omarchy's four buttons, 20 px each, drawn as
// shapes in `text`. The knitted one is laid over it on the overlay, so the
// buttons are drawn again here, at the plugin's positions and in its shapes;
// clicks pass through the overlay to the real ones. The icon is left a hole,
// so the plugin's own shows.
struct sw_scene_titlebar {
  float height;         // 0 = titlebars stay as the plugin draws them
  uint32_t color, text; // 0xAARRGGBB
  float padding, button_padding;
  bool buttons_right, app_icon;
};

struct sw_scene_style {
  float band;           // band width, logical px
  float radius;         // the windows' corner radius (Hyprland's rounding)
  float dim, grey;      // unfocused look, as knit_draw_faded takes them
  float scale;          // output scale: the buttons are laid out in its pixels
  struct sw_scene_titlebar titlebar;
};

// The upstream "above the window" tuck: the knit runs 1 px under the window
// edge so no seam of desktop shows between wool and window.
#define SW_SCENE_TUCK 1.f

// How strongly a chart shows on the bar, 0..1: tone on tone, so the bar's
// text and icons stay readable over the light stitches. 0.25 keeps the theme
// text at 3.7:1 or better over the brightest stitch of a cream zigzag.
#ifndef SW_BAR_CHART_STRENGTH
#define SW_BAR_CHART_STRENGTH 0.25f
#endif

// Draws `n` windows into `c`, whose user space must be y-down canvas
// coordinates. Does not clear the canvas first. Reorders nothing in `w`.
void sw_scene_draw(CGContextRef c, const struct sw_scene_window *w, int n,
                   struct sw_scene_style style);

// One knitted titlebar on a canvas with the window's frame at `frame` (its
// top `t->height` the bar): fabric, the icon's hole and the buttons. Drawn by
// sw_scene_draw for each window with `titlebar`; exposed for the tests.
void sw_scene_draw_titlebar(CGContextRef c, CGRect frame, float radius, int chart,
                            const struct sw_scene_titlebar *t, float scale);

// Where a bar sits on its output: which way the fabric faces.
enum sw_bar_edge { SW_BAR_TOP, SW_BAR_BOTTOM, SW_BAR_LEFT, SW_BAR_RIGHT };

// Fills a `w` x `h` canvas (y down) with knitted fabric for the Omarchy bar.
// The fabric is the edge band of an imaginary window lying just inside the
// bar, its other three sides far off the canvas, so the stitches run along
// the bar in one direction, with no seams or corners: the same knit as the
// window sweaters, cut to the bar.
void sw_scene_draw_bar(CGContextRef c, float w, float h, enum sw_bar_edge edge,
                       uint32_t color, int chart);

// A knitted card for the Omarchy menu, on a (w + 2 band) x (h + 2 band)
// canvas with the card at (band, band): fabric in `fabric` yarn filling the
// rounded card, its chart tone on tone as on the bar, and a sweater band in
// `yarn` around it, as a focused window wears one.
void sw_scene_draw_card(CGContextRef c, float w, float h, float band, float radius,
                        uint32_t yarn, uint32_t fabric, int chart);

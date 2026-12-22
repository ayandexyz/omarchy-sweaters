#include "overlay/scene.h"

#include <math.h>
#include <stdlib.h>

#include "knit/knit.h"

// Stacking level: every tiled window shares level 0; floating windows sit
// above, least recently focused lowest.
static int level_of(const struct sw_scene_window *w) {
  return w->floating ? 1 + (1 << 20) - w->focus_history : 0;
}

static int by_level(const void *a, const void *b) {
  int la = level_of(*(const struct sw_scene_window *const *)a);
  int lb = level_of(*(const struct sw_scene_window *const *)b);
  return (la > lb) - (la < lb);
}

// Erase what lies under a window's content, keeping the tuck: its own band
// runs SW_SCENE_TUCK px under the edge and must survive.
static void clear_content(CGContextRef c, const struct sw_scene_window *w, float radius) {
  CGRect inner = CGRectInset(w->rect, SW_SCENE_TUCK, SW_SCENE_TUCK);
  if (inner.size.width <= 0 || inner.size.height <= 0) return;
  float r = radius > SW_SCENE_TUCK ? radius - SW_SCENE_TUCK : 0.f;
  CGContextSaveGState(c);
  CGContextSetBlendMode(c, kCGBlendModeClear);
  if (r > 0.f) {
    CGPathRef p = CGPathCreateWithRoundedRect(inner, r, r, NULL);
    CGContextAddPath(c, p);
    CGContextFillPath(c);
    CFRelease(p);
  } else {
    CGContextClearRect(c, inner);
  }
  CGContextRestoreGState(c);
}

void sw_scene_draw(CGContextRef c, const struct sw_scene_window *w, int n,
                   struct sw_scene_style style) {
  if (n <= 0) return;
  const struct sw_scene_window **order = malloc((size_t)n * sizeof *order);
  if (!order) return;
  for (int i = 0; i < n; i++) order[i] = &w[i];
  // qsort is not stable, but windows that share a level are drawn as a group,
  // so their relative order never shows.
  qsort(order, (size_t)n, sizeof *order, by_level);

  for (int start = 0; start < n;) {
    int end = start, level = level_of(order[start]);
    while (end < n && level_of(order[end]) == level) end++;
    for (int i = start; i < end; i++) {
      const struct sw_scene_window *s = order[i];
      knit_draw_faded(c, s->rect, style.radius, style.band, s->color, s->chart,
                      s->focused ? 0.f : style.dim, s->focused ? 0.f : style.grey,
                      SW_SCENE_TUCK);
    }
    for (int i = start; i < end; i++) clear_content(c, order[i], style.radius);
    // Over the window's own content, under the levels above: a raised window
    // erases this bar where it covers it, as it erases everything else.
    if (style.titlebar.height > 0)
      for (int i = start; i < end; i++)
        if (order[i]->titlebar)
          sw_scene_draw_titlebar(c, order[i]->rect, style.radius, order[i]->chart,
                                 &style.titlebar, style.scale);
    start = end;
  }
  free(order);
}

// ---- titlebars ----------------------------------------------------------------

// Omarchy's buttons in the order workspace-modes.lua adds them; the first sits
// at the far end of the bar (right, with buttons on the right).
enum sw_button_shape { SW_BTN_CLOSE, SW_BTN_TILE, SW_BTN_MAXIMIZE, SW_BTN_MINIMIZE };
static const enum sw_button_shape k_buttons[] = {
  SW_BTN_CLOSE, SW_BTN_TILE, SW_BTN_MAXIMIZE, SW_BTN_MINIMIZE,
};
#define SW_BUTTON_SIZE 20.f

static void set_fill(CGContextRef c, uint32_t argb) {
  CGContextSetRGBFillColor(c, ((argb >> 16) & 255) / 255.f, ((argb >> 8) & 255) / 255.f,
                           (argb & 255) / 255.f, (argb >> 24) / 255.f);
}

// barDeco.cpp's drawButtonShape, in the same whole device pixels: a stroke a
// twentieth of the button, the shape in a frame half its size. `x`, `y` are
// the button's top left in device pixels; the context draws in logical ones.
static void draw_button(CGContextRef c, enum sw_button_shape shape, uint32_t color,
                        float x, float y, float scale) {
  const int size = (int)fmaxf(1.f, roundf(SW_BUTTON_SIZE * scale));
  const int stroke = (int)fmaxf(1.f, roundf(SW_BUTTON_SIZE * scale / 20.f));
  int frame = (int)fmaxf(stroke * 3.f, roundf(SW_BUTTON_SIZE * scale / 2.f));
  if ((frame - stroke) % 2 != 0) frame++;
  const float origin = floorf((size - frame) / 2.f), middle = origin + frame / 2.f;
  const float s = (float)stroke;
  CGContextSaveGState(c);
  CGContextScaleCTM(c, 1.f / scale, 1.f / scale);
  CGContextTranslateCTM(c, x, y);
  set_fill(c, color);
  CGContextSetRGBStrokeColor(c, ((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f,
                             (color & 255) / 255.f, (color >> 24) / 255.f);
  CGContextSetLineWidth(c, s);
  switch (shape) {
    case SW_BTN_MINIMIZE:
      CGContextFillRect(c, CGRectMake(origin, middle - s / 2.f, frame, s));
      break;
    case SW_BTN_CLOSE: {
      // A stroke short of the frame all round, as the plugin draws it.
      const float from = origin + s, to = origin + frame - s;
      CGMutablePathRef p = CGPathCreateMutable();
      CGPathMoveToPoint(p, NULL, from, from);
      CGPathAddLineToPoint(p, NULL, to, to);
      CGPathMoveToPoint(p, NULL, to, from);
      CGPathAddLineToPoint(p, NULL, from, to);
      CGContextSetLineCap(c, kCGLineCapSquare);
      CGContextAddPath(c, p);
      CGContextStrokePath(c);
      CFRelease(p);
      break;
    }
    default: {
      CGPathRef p = CGPathCreateWithRect(
          CGRectMake(origin + s / 2.f, origin + s / 2.f, frame - s, frame - s), NULL);
      CGContextAddPath(c, p);
      CGContextStrokePath(c);
      CFRelease(p);
      if (shape == SW_BTN_TILE) {
        // A master pane on the left and two stacked on the right.
        CGContextFillRect(c, CGRectMake(middle - s / 2.f, origin, s, frame));
        CGContextFillRect(c, CGRectMake(middle, middle - s / 2.f, frame / 2.f, s));
      }
      break;
    }
  }
  CGContextRestoreGState(c);
}

void sw_scene_draw_titlebar(CGContextRef c, CGRect frame, float radius, int chart,
                            const struct sw_scene_titlebar *t, float scale) {
  const float w = frame.size.width, h = t->height;
  if (h <= 0 || w <= 0 || frame.size.height < h) return;
  if (!(scale > 0)) scale = 1.f;
  CGContextSaveGState(c);
  // The bar is the top of the frame, rounded with it.
  CGContextClipToRect(c, CGRectMake(frame.origin.x, frame.origin.y, w, h));
  if (radius > 0) {
    CGPathRef p = CGPathCreateWithRoundedRect(frame, radius, radius, NULL);
    CGContextAddPath(c, p);
    CGContextClip(c);
    CFRelease(p);
  }
  CGContextTranslateCTM(c, frame.origin.x, frame.origin.y);
  // The bar's own colour, its chart tone on tone as on the Omarchy bar, so
  // the buttons stay as readable as on the plain bar.
  sw_scene_draw_bar(c, w, h, SW_BAR_TOP, t->color, chart);

  // Button and icon positions, as barDeco.cpp lays them out in device pixels.
  const float W = roundf(w * scale), H = roundf(h * scale);
  const float size = roundf(SW_BUTTON_SIZE * scale);
  float offset = t->padding * scale, buttons = t->button_padding;
  for (size_t i = 0; i < sizeof k_buttons / sizeof k_buttons[0]; i++) {
    buttons += SW_BUTTON_SIZE + t->button_padding;
    // The plugin drops buttons that no longer fit the bar.
    if (offset + size > W - t->padding * scale) break;
    float x = t->buttons_right ? W - offset - size : offset;
    draw_button(c, k_buttons[i], t->text, floorf(x), floorf((H - size) / 2.f), scale);
    offset += (t->button_padding + SW_BUTTON_SIZE) * scale;
  }
  if (t->app_icon) {
    // Left of the bar after the padding (and after the buttons, when they
    // are on the left). A hole a little larger than the icon shows the
    // plugin's own icon on its own bar.
    const float icon = fminf(fmaxf(h - 12.f, 12.f), 20.f), margin = 3.f;
    float x = t->padding + (t->buttons_right ? 0.f : buttons);
    CGRect hole = CGRectMake(x - margin, roundf((h - icon) / 2.f) - margin,
                             icon + 2 * margin, icon + 2 * margin);
    CGContextSetBlendMode(c, kCGBlendModeClear);
    CGPathRef p = CGPathCreateWithRoundedRect(hole, margin, margin, NULL);
    CGContextAddPath(c, p);
    CGContextFillPath(c);
    CFRelease(p);
  }
  CGContextRestoreGState(c);
}

void sw_scene_draw_bar(CGContextRef c, float w, float h, enum sw_bar_edge edge,
                       uint32_t color, int chart) {
  if (w <= 0 || h <= 0) return;
  // Far enough that the imaginary window's corners and other sides never
  // reach the canvas, at any band width.
  const float far = 4096.f, overhang = 64.f;
  bool across = edge == SW_BAR_TOP || edge == SW_BAR_BOTTOM;
  float band = across ? h : w;
  CGRect win;
  switch (edge) {
    case SW_BAR_TOP:    win = CGRectMake(-overhang, h, w + 2 * overhang, far); break;
    case SW_BAR_BOTTOM: win = CGRectMake(-overhang, -far, w + 2 * overhang, far); break;
    case SW_BAR_LEFT:   win = CGRectMake(w, -overhang, far, h + 2 * overhang); break;
    default:            win = CGRectMake(-far, -overhang, far, h + 2 * overhang); break;
  }
  CGContextSaveGState(c);
  CGContextClipToRect(c, CGRectMake(0, 0, w, h));
  // The chart is knitted tone on tone: plain fabric, then the colourwork over
  // it at SW_BAR_CHART_STRENGTH, so its light stitches never sit bright
  // behind the bar's text and icons.
  knit_draw(c, win, 0.f, band, color, -1, 0.f, SW_SCENE_TUCK);
  if (chart >= 0) {
    CGContextSetAlpha(c, SW_BAR_CHART_STRENGTH);
    CGContextBeginTransparencyLayer(c, NULL);
    knit_draw(c, win, 0.f, band, color, chart, 0.f, SW_SCENE_TUCK);
    CGContextEndTransparencyLayer(c);
    CGContextSetAlpha(c, 1.f);
  }
  CGContextRestoreGState(c);
}

void sw_scene_draw_card(CGContextRef c, float w, float h, float band, float radius,
                        uint32_t yarn, uint32_t fabric, int chart) {
  if (w <= 0 || h <= 0) return;
  CGRect card = CGRectMake(band, band, w, h);
  // Fabric in bar-high rows, so its stitches are the bar's size however tall
  // the card is; one band as tall as the card would knit giant stitches.
  const float row = 24.f;
  CGContextSaveGState(c);
  CGPathRef shape = CGPathCreateWithRoundedRect(card, radius, radius, NULL);
  CGContextAddPath(c, shape);
  CGContextClip(c);
  CFRelease(shape);
  for (float y = 0; y < h; y += row) {
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, band, band + y);
    sw_scene_draw_bar(c, w, row, SW_BAR_TOP, fabric, chart);
    CGContextRestoreGState(c);
  }
  CGContextRestoreGState(c);
  // Not sw_scene_draw: that erases the window's content, here the fabric.
  if (band > 0) knit_draw(c, card, radius, band, yarn, chart, 0.f, SW_SCENE_TUCK);
}

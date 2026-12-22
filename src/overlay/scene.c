#include "overlay/scene.h"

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
    start = end;
  }
  free(order);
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

// The overlay's stacking rules, checked offline on a canvas exactly like the
// one overlay.c draws into: logical, y-down, at 1x and at the 1.25x of the
// development laptop.

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "knit/chart.h"
#include "knit/knit.h"
#include "overlay/scene.h"

#define W 400
#define H 300

static float g_scale;

static CGContextRef canvas(void) {
  int pw = (int)lroundf(W * g_scale), ph = (int)lroundf(H * g_scale);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(NULL, pw, ph, 8, 0, cs,
      kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host);
  CGColorSpaceRelease(cs);
  assert(c);
  // overlay.c's transform, verbatim.
  CGContextScaleCTM(c, (float)pw / W, (float)ph / H);
  CGContextTranslateCTM(c, 0, H);
  CGContextScaleCTM(c, 1, -1);
  return c;
}

// Alpha at a logical point.
static unsigned alpha(CGContextRef c, float x, float y) {
  int px = (int)(x * g_scale), py = (int)(y * g_scale);
  const uint8_t *row = (const uint8_t *)CGBitmapContextGetData(c)
                       + (size_t)py * CGBitmapContextGetBytesPerRow(c);
  return ((const uint32_t *)row)[px] >> 24;
}

static uint32_t pixel(CGContextRef c, float x, float y) {
  int px = (int)(x * g_scale), py = (int)(y * g_scale);
  const uint8_t *row = (const uint8_t *)CGBitmapContextGetData(c)
                       + (size_t)py * CGBitmapContextGetBytesPerRow(c);
  return ((const uint32_t *)row)[px];
}

static const struct sw_scene_style k_style = { .band = 12.f, .radius = 0.f };

static struct sw_scene_window window(float x, float y, float w, float h, bool floating,
                                     int history, uint32_t color) {
  return (struct sw_scene_window){ .rect = CGRectMake(x, y, w, h), .color = color,
                                   .chart = -1, .focused = history == 0,
                                   .floating = floating, .focus_history = history };
}

static void test_single(void) {
  CGContextRef c = canvas();
  struct sw_scene_window w = window(100, 80, 200, 140, false, 0, 0xff6ea77b);
  sw_scene_draw(c, &w, 1, k_style);
  assert(alpha(c, 200, 150) == 0);          // content left alone
  assert(alpha(c, 102.5f, 150) == 0);       // just inside the tuck
  assert(alpha(c, 100.5f, 150) == 255);     // the 1 px tuck is wool
  assert(alpha(c, 94, 150) == 255);         // band, left
  assert(alpha(c, 200, 74) == 255);         // band, top
  assert(alpha(c, 200, 225) == 255);        // band, bottom
  // Upstream rounds the outside of the band (radius + band) even around a
  // square window: inside that arc is wool, the very corner is not.
  assert(alpha(c, 93, 73) == 255);
  assert(alpha(c, 89, 69) == 0);
  assert(alpha(c, 86, 150) == 0);           // beyond the band
  CGContextRelease(c);
}

// Tiled neighbours in a 10 px gap (Omarchy's 2 x gaps_in) with 12 px bands:
// neither knits over the other's content; the gap is all wool.
static void test_tiled_neighbours(void) {
  CGContextRef c = canvas();
  struct sw_scene_window w[] = {
    window(20, 40, 170, 200, false, 0, 0xffd0503a),
    window(200, 40, 170, 200, false, 1, 0xff3a50d0),
  };
  sw_scene_draw(c, w, 2, k_style);
  // Sample a pixel clear of each tuck: at 1.25x a pixel straddles its edge.
  for (float x = 22.5f; x < 188.f; x += 1.f) assert(alpha(c, x, 140) == 0);
  for (float x = 202.5f; x < 368.f; x += 1.f) assert(alpha(c, x, 140) == 0);
  for (float x = 190.f; x < 200.f; x += 1.f) assert(alpha(c, x + .5f, 140) == 255);
  CGContextRelease(c);
}

// A floating window over a tiled one: its band lies over the tiled content,
// and the tiled band never shows inside the floating window.
static void test_floating_over_tiled(void) {
  CGContextRef c = canvas();
  struct sw_scene_window w[] = {
    window(150, 100, 200, 150, true, 0, 0xff3a50d0),   // floating, given first
    window(20, 20, 250, 200, false, 1, 0xffd0503a),    // tiled, below it
  };
  sw_scene_draw(c, w, 2, k_style);
  // Floating band over the tiled window's content: blue wool.
  uint32_t p = pixel(c, 144, 150);
  assert((p >> 24) == 255 && (p & 0xff) > ((p >> 16) & 0xff));
  // The tiled band's right edge would run through x 270..282 inside the
  // floating content; it must be gone there.
  for (float x = 270.5f; x < 282.f; x += 1.f) assert(alpha(c, x, 180) == 0);
  // Outside the floating window the tiled band is still there: red wool.
  p = pixel(c, 275, 60);
  assert((p >> 24) == 255 && ((p >> 16) & 0xff) > (p & 0xff));
  CGContextRelease(c);
}

// Two floating windows: the most recently focused one is on top.
static void test_floating_order(void) {
  struct sw_scene_window w[] = {
    window(60, 60, 200, 150, true, 0, 0xff3a50d0),     // focused, on top
    window(150, 110, 200, 150, true, 3, 0xffd0503a),   // older, below
  };
  for (int pass = 0; pass < 2; pass++) {
    CGContextRef c = canvas();
    if (pass) {   // array order must not matter
      struct sw_scene_window s = w[0]; w[0] = w[1]; w[1] = s;
    }
    sw_scene_draw(c, w, 2, k_style);
    // Top window's band crosses the older window's content: blue wool.
    uint32_t p = pixel(c, 266, 180);
    assert((p >> 24) == 255 && (p & 0xff) > ((p >> 16) & 0xff));
    // The older window's band (x 138..150) inside the top window: cleared.
    for (float x = 138.5f; x < 150.f; x += 1.f) assert(alpha(c, x, 160) == 0);
    CGContextRelease(c);
  }
}

static void test_rounded_and_empty(void) {
  CGContextRef c = canvas();
  sw_scene_draw(c, NULL, 0, k_style);
  for (float y = 0; y < H; y += 7) for (float x = 0; x < W; x += 7) assert(alpha(c, x, y) == 0);
  struct sw_scene_style rounded = k_style;
  rounded.radius = 16.f;
  struct sw_scene_window w = window(100, 80, 200, 140, false, 0, 0xff6ea77b);
  sw_scene_draw(c, &w, 1, rounded);
  assert(alpha(c, 101.5f, 81.5f) == 255);   // outside the rounded content: wool
  assert(alpha(c, 200, 150) == 0);
  assert(alpha(c, 89, 69) == 0);            // outer corner is rounded too
  CGContextRelease(c);
}

// The bar fabric fills its canvas exactly, on whichever edge the bar sits,
// and is knitted in the yarn it was given.
static void test_bar_fabric(void) {
  const struct { enum sw_bar_edge edge; float w, h; } bars[] = {
    { SW_BAR_TOP, W, 24 }, { SW_BAR_BOTTOM, W, 30 },
    { SW_BAR_LEFT, 28, H }, { SW_BAR_RIGHT, 40, H },
  };
  for (int i = 0; i < 4; i++) {
    CGContextRef c = canvas();
    sw_scene_draw_bar(c, bars[i].w, bars[i].h, bars[i].edge, 0xff1f1f28u, -1);
    double r = 0, g = 0, b = 0;
    int n = 0;
    for (float y = 0.5f; y < bars[i].h - 1; y += 1.f)
      for (float x = 0.5f; x < bars[i].w - 1; x += 3.f) {
        uint32_t p = pixel(c, x, y);
        assert((p >> 24) == 255);                   // no gaps, no seams
        r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; n++;
      }
    // Plain knit in the theme's dark bar yarn stays that dark, bluish colour.
    r /= n; g /= n; b /= n;
    assert(r < 70 && g < 70 && b < 80 && b >= r);
    // And nothing outside the bar.
    if (bars[i].w < W) assert(alpha(c, bars[i].w + 2, H / 2) == 0);
    if (bars[i].h < H) assert(alpha(c, W / 2, bars[i].h + 2) == 0);
    CGContextRelease(c);
  }
  // A chart on the bar is tone on tone: zigzag's cream stitches would be
  // near 240 at full strength, and must stay dark enough behind the text.
  CGContextRef c = canvas();
  sw_scene_draw_bar(c, W, 24, SW_BAR_TOP, 0xff1f1f28u, knit_chart_index("zigzag"));
  int brightest = 0;
  for (float y = 0.5f; y < 23; y += 1.f)
    for (float x = 0.5f; x < W - 1; x += 1.f) {
      uint32_t p = pixel(c, x, y);
      assert((p >> 24) == 255);
      int g = (p >> 8) & 255;
      if (g > brightest) brightest = g;
    }
  assert(brightest > 60 && brightest < 110);   // the pattern shows, softly
  CGContextRelease(c);
}

// The menu card: fabric fills the rounded card, a band rings it, and the
// corners outside the band's rounding stay clear.
// A knitted hyprbars titlebar: fabric over the bar, a hole where the plugin's
// icon is, the buttons drawn again in the bar's text colour, and a window
// above erasing it where it covers it, as it erases everything below.
static const struct sw_scene_titlebar k_bar = {
  .height = 30.f, .color = 0xff2c2c2cu, .text = 0xffc2c2b0u,
  .padding = 10.f, .button_padding = 8.f, .buttons_right = true, .app_icon = true,
};

// Does a w x h logical box at (x, y) hold a pixel bright enough to be the
// bar's text colour? The fabric is #2c2c2c.
static bool has_bright(CGContextRef c, float x, float y, float w, float h) {
  for (float py = y; py < y + h; py += 1.f / g_scale)
    for (float px = x; px < x + w; px += 1.f / g_scale)
      if (((pixel(c, px, py) >> 16) & 255) > 0x90) return true;
  return false;
}

static void test_titlebar(void) {
  struct sw_scene_style style = k_style;
  style.scale = g_scale;
  style.titlebar = k_bar;

  CGContextRef c = canvas();
  struct sw_scene_window w = window(20, 40, 260, 160, true, 0, 0xff6ea77b);
  w.titlebar = true;
  sw_scene_draw(c, &w, 1, style);
  assert(alpha(c, 120, 55) == 255);                 // fabric over the bar
  assert(alpha(c, 120, 120) == 0);                  // the content stays clear
  assert(alpha(c, 20 + 10 + 9, 55) == 0);           // the icon's hole
  // Close, then tile, maximize and minimize, from the right; each 20 px with
  // 8 between, after 10 of padding. Bright strokes in every button, none in
  // the plain fabric between them or left of them.
  for (int i = 0; i < 4; i++) {
    float x = 20 + 260 - 10 - 20 - i * 28.f;
    assert(has_bright(c, x + 2, 42, 16, 26));
  }
  assert(!has_bright(c, 60, 42, 100, 26));
  CGContextRelease(c);

  // A window above covers the bar's right half: erased there, kept elsewhere.
  c = canvas();
  struct sw_scene_window two[2] = { w, window(150, 50, 200, 200, true, 0, 0xff8b6fb0) };
  two[0].focus_history = 1;
  sw_scene_draw(c, two, 2, style);
  assert(alpha(c, 200, 60) == 0 && alpha(c, 100, 55) == 255);
  CGContextRelease(c);

  // A window with no titlebar, or titlebars off: the bar is left alone.
  c = canvas();
  w.titlebar = false;
  sw_scene_draw(c, &w, 1, style);
  assert(alpha(c, 120, 55) == 0);
  w.titlebar = true;
  style.titlebar.height = 0;
  CGContextClearRect(c, CGRectMake(0, 0, W, H));
  sw_scene_draw(c, &w, 1, style);
  assert(alpha(c, 120, 55) == 0);
  CGContextRelease(c);
}

static void test_card(void) {
  const float w = 200, h = 150, band = 12, radius = 8;
  CGContextRef c = canvas();
  sw_scene_draw_card(c, w, h, band, radius, 0xff81a1c1u, 0xff2e3440u, knit_chart_index("zigzag"));
  for (float y = band + radius; y < band + h - radius; y += 7)
    for (float x = band + radius; x < band + w - radius; x += 7) {
      uint32_t p = pixel(c, x, y);
      assert((p >> 24) == 255);
      assert(((p >> 8) & 255) < 120);         // dark fabric, chart tone on tone
    }
  double blue = 0; int n = 0;
  for (float x = band + 20; x < band + w - 20; x += 3) {   // the top band
    uint32_t p = pixel(c, x, band / 2);
    assert((p >> 24) == 255);
    blue += p & 255; n++;
  }
  assert(blue / n > 120);                      // knitted in the light yarn
  assert(alpha(c, 0.5f, 0.5f) == 0);           // outside the rounded band
  assert(alpha(c, band + w / 2, band + h + band + 4) == 0);   // below it
  CGContextRelease(c);
}

int main(void) {
  knit_charts_load(NULL);
  const float scales[] = { 1.f, 1.25f, 2.f };
  for (int i = 0; i < 3; i++) {
    g_scale = scales[i];
    test_single();
    test_tiled_neighbours();
    test_floating_over_tiled();
    test_floating_order();
    test_rounded_and_empty();
    test_bar_fabric();
    test_card();
    test_titlebar();
  }
  knit_flush_cache();
  puts("PASS: overlay scene stacking at 1x, 1.25x and 2x: tuck, tiled gaps, "
       "floating over tiled, floating order, rounding, bar fabric on all four edges, menu card, "
       "knitted titlebars");
  return 0;
}

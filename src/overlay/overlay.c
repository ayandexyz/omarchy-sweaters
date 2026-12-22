#include "overlay/overlay.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "config/theme.h"
#include "fractional-scale-v1-client-protocol.h"
#include "knit/apps.h"
#include "knit/knit.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define SW_NAMESPACE "omarchy-sweaters"
#define SW_BAR_SURFACE_NAMESPACE "omarchy-sweaters-bar"

struct sw_buffer {
  struct wl_buffer *buffer;
  void *data;
  size_t size;
  int width, height;      // pixels
  bool busy;              // held by the compositor until release
};

struct sw_surface {
  struct sw_overlay *overlay;
  struct wl_output *output;
  uint32_t global;        // the output's registry name; see output_name()

  struct wl_surface *surface;
  struct zwlr_layer_surface_v1 *layer;
  struct wp_viewport *viewport;
  struct wp_fractional_scale_v1 *fractional;

  int width, height;      // logical, from configure
  uint32_t scale120;      // preferred scale x 120; 120 = 1.0
  bool configured, dirty;

  // A bar surface knits the Omarchy bar instead of drawing window sweaters.
  bool bar;
  struct sw_rect bar_rect;   // output-local, logical; set through margins
  enum sw_bar_edge edge;
  struct wl_callback *frame;
  struct sw_buffer buffers[2];
};

struct sw_overlay {
  struct sw_wayland *wl;
  const struct sw_tracker *tracker;
  struct sw_scene_style style;
  sw_overlay_filter filter;
  void *filter_ctx;
  bool titlebars;
  struct sw_surface *surfaces[SW_MAX_OUTPUTS];
  int count;
  // The knitted bar, one surface per output that has a bar.
  struct sw_surface *bars[SW_MAX_OUTPUTS];
  int bar_count;
  bool bar_on;
  uint32_t bar_color;
  int bar_chart;
  // The monitors last drawn against: a change in layout or active workspace
  // needs a redraw even when no window reported a change.
  struct sw_monitor monitors[SW_MONITORS_MAX];
  int monitor_count;
};

// ---- buffers ------------------------------------------------------------------

static void buffer_release(void *data, struct wl_buffer *wl_buffer) {
  (void)wl_buffer;
  ((struct sw_buffer *)data)->busy = false;
}

static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void buffer_free(struct sw_buffer *b) {
  if (b->buffer) wl_buffer_destroy(b->buffer);
  if (b->data) munmap(b->data, b->size);
  memset(b, 0, sizeof *b);
}

static bool buffer_alloc(struct sw_overlay *o, struct sw_buffer *b, int width, int height) {
  buffer_free(b);
  int stride = width * 4;
  size_t size = (size_t)stride * (size_t)height;
  int fd = memfd_create("omarchy-sweaters", MFD_CLOEXEC);
  if (fd < 0) return false;
  if (ftruncate(fd, (off_t)size) < 0) {
    close(fd);
    return false;
  }
  void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return false;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(o->wl->shm, fd, (int32_t)size);
  // ARGB8888 is premultiplied and native-endian, exactly cairo's ARGB32.
  b->buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
                                        WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(pool);
  close(fd);
  b->data = data;
  b->size = size;
  b->width = width;
  b->height = height;
  wl_buffer_add_listener(b->buffer, &buffer_listener, b);
  return true;
}

// A free buffer of the right size, reallocating one if the size changed.
static struct sw_buffer *buffer_get(struct sw_surface *s, int width, int height) {
  for (int i = 0; i < 2; i++) {
    struct sw_buffer *b = &s->buffers[i];
    if (b->busy) continue;
    if (b->buffer && b->width == width && b->height == height) return b;
    return buffer_alloc(s->overlay, b, width, height) ? b : NULL;
  }
  return NULL;   // both with the compositor; the next release retries
}

// ---- drawing --------------------------------------------------------------------

static const struct sw_monitor *monitor_for(const struct sw_overlay *o, const char *name) {
  for (int i = 0; i < o->tracker->monitor_count; i++)
    if (strcmp(o->tracker->monitors[i].name, name) == 0) return &o->tracker->monitors[i];
  return NULL;
}

static bool overlaps(struct sw_rect a, const struct sw_monitor *m, float band) {
  float x0 = a.x - band, y0 = a.y - band, x1 = a.x + a.w + band, y1 = a.y + a.h + band;
  return x1 > m->area.x && x0 < m->area.x + m->area.w
      && y1 > m->area.y && y0 < m->area.y + m->area.h;
}

// The windows on this output, in output-local coordinates.
static int collect(const struct sw_overlay *o, const struct sw_monitor *m,
                   struct sw_scene_window *out, int cap) {
  int n = 0;
  const struct sw_tracker *t = o->tracker;
  for (int i = 0; i < t->count && n < cap; i++) {
    const struct sw_window *w = &t->windows[i];
    if (!w->shown || !overlaps(w->frame, m, o->style.band)) continue;
    if (o->filter && !o->filter(o->filter_ctx, w)) continue;
    const struct app_rule *rule = knit_app_rule(w->app);
    uint32_t color = rule ? rule->color : knit_color_for_app(w->app);
    // A colour from apps.conf is the user's own choice: never re-themed.
    if (!knit_app_rule_personal(rule)) color = sw_theme_yarn(color);
    out[n++] = (struct sw_scene_window){
      // The frame, titlebar included: the sweater goes around the whole window.
      .rect = CGRectMake(w->frame.x - m->area.x, w->frame.y - m->area.y,
                         w->frame.w, w->frame.h),
      .color = color,
      .chart = knit_pattern_for_app(w->app),
      .focused = w->focused,
      .floating = w->floating,
      .focus_history = w->focus_history,
      .titlebar = o->titlebars && w->titlebar,
    };
  }
  return n;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time);
static const struct wl_callback_listener frame_listener = { .done = frame_done };

static void draw(struct sw_surface *s) {
  struct sw_overlay *o = s->overlay;
  double scale = s->scale120 / 120.0;
  int pw = (int)lround(s->width * scale), ph = (int)lround(s->height * scale);
  if (pw <= 0 || ph <= 0) return;
  struct sw_buffer *b = buffer_get(s, pw, ph);
  if (!b) return;   // stays dirty; drawn when a buffer comes back

  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef c = CGBitmapContextCreate(b->data, pw, ph, 8, (size_t)pw * 4, cs,
      kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host);
  CGColorSpaceRelease(cs);
  if (!c) return;
  CGContextClearRect(c, CGRectMake(0, 0, pw, ph));
  // Logical, y-down canvas over a y-up bitmap, as the preview CLI sets up.
  CGContextScaleCTM(c, (float)pw / s->width, (float)ph / s->height);
  CGContextTranslateCTM(c, 0, s->height);
  CGContextScaleCTM(c, 1, -1);

  // The wl_output name is matched to Hyprland's monitor name every frame: it
  // can arrive after the surface exists, and monitors can be renamed.
  const struct sw_monitor *m = monitor_for(o, sw_wayland_output_name(o->wl, s->global));
  if (s->bar) {
    sw_scene_draw_bar(c, s->width, s->height, s->edge, o->bar_color, o->bar_chart);
  } else if (m) {
    struct sw_scene_window windows[256];
    int n = collect(o, m, windows, 256);
    struct sw_scene_style style = o->style;
    const struct sw_hypr_options *h = &o->tracker->options;
    style.radius = h->rounding;
    style.scale = (float)scale;
    if (o->titlebars && h->bar_enabled && h->bar_height > 0)
      style.titlebar = (struct sw_scene_titlebar){
        .height = (float)h->bar_height,
        .color = h->bar_color,
        .text = h->bar_text,
        .padding = (float)h->bar_padding,
        .button_padding = (float)h->bar_button_padding,
        .buttons_right = h->bar_buttons_right,
        .app_icon = h->bar_app_icon,
      };
    sw_scene_draw(c, windows, n, style);
  }
  CGContextRelease(c);

  wl_surface_attach(s->surface, b->buffer, 0, 0);
  wl_surface_damage_buffer(s->surface, 0, 0, pw, ph);
  if (s->viewport) wp_viewport_set_destination(s->viewport, s->width, s->height);
  s->frame = wl_surface_frame(s->surface);
  wl_callback_add_listener(s->frame, &frame_listener, s);
  wl_surface_commit(s->surface);
  b->busy = true;
  s->dirty = false;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time) {
  (void)time;
  struct sw_surface *s = data;
  wl_callback_destroy(cb);
  s->frame = NULL;
}

// ---- surfaces ---------------------------------------------------------------------

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer,
                            uint32_t serial, uint32_t width, uint32_t height) {
  struct sw_surface *s = data;
  zwlr_layer_surface_v1_ack_configure(layer, serial);
  s->width = (int)width;
  s->height = (int)height;
  s->configured = true;
  s->dirty = true;
}

static void surface_destroy(struct sw_surface *s);

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer) {
  (void)layer;
  // The compositor dropped the surface (its output went away). The output's
  // global_remove follows and frees it; until then just stop drawing.
  struct sw_surface *s = data;
  s->configured = false;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
  .configure = layer_configure,
  .closed = layer_closed,
};

static void preferred_scale(void *data, struct wp_fractional_scale_v1 *f, uint32_t scale) {
  (void)f;
  struct sw_surface *s = data;
  if (scale && scale != s->scale120) {
    s->scale120 = scale;
    s->dirty = true;
  }
}

static const struct wp_fractional_scale_v1_listener fractional_listener = {
  .preferred_scale = preferred_scale,
};

// A layer surface on `output`, not yet committed. The window overlay sits on
// the top layer, above windows; the bar fabric on the bottom layer, below
// windows and above the wallpaper, where the bar's transparent background
// lets it show.
static struct sw_surface *surface_new(struct sw_overlay *o, struct wl_output *output,
                                      uint32_t global, bool bar) {
  struct sw_surface *s = calloc(1, sizeof *s);
  if (!s) return NULL;
  s->overlay = o;
  s->output = output;
  s->global = global;
  s->scale120 = 120;
  s->bar = bar;

  struct sw_wayland *w = o->wl;
  s->surface = wl_compositor_create_surface(w->compositor);
  // Clicks go straight through to the windows underneath.
  struct wl_region *empty = wl_compositor_create_region(w->compositor);
  wl_surface_set_input_region(s->surface, empty);
  wl_region_destroy(empty);
  if (w->viewporter) s->viewport = wp_viewporter_get_viewport(w->viewporter, s->surface);
  if (w->fractional_scale && s->viewport) {
    s->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(w->fractional_scale,
                                                                        s->surface);
    wp_fractional_scale_v1_add_listener(s->fractional, &fractional_listener, s);
  }

  // The top layer sits above windows and below the overlay layer, where
  // notifications and launchers live. A fullscreen window hides it.
  s->layer = zwlr_layer_shell_v1_get_layer_surface(
      w->layer_shell, s->surface, output,
      bar ? ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM : ZWLR_LAYER_SHELL_V1_LAYER_TOP,
      bar ? SW_BAR_SURFACE_NAMESPACE : SW_NAMESPACE);
  zwlr_layer_surface_v1_set_anchor(s->layer,
      ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
      ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_size(s->layer, 0, 0);
  // -1: cover the whole output, bar included, and reserve nothing; window
  // coordinates are output-relative, not relative to the usable area.
  zwlr_layer_surface_v1_set_exclusive_zone(s->layer, -1);
  zwlr_layer_surface_v1_set_keyboard_interactivity(s->layer,
      ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
  zwlr_layer_surface_v1_add_listener(s->layer, &layer_listener, s);
  return s;
}

static void surface_add(struct sw_overlay *o, struct wl_output *output, uint32_t global) {
  if (o->count >= SW_MAX_OUTPUTS) return;
  struct sw_surface *s = surface_new(o, output, global, false);
  if (!s) return;
  wl_surface_commit(s->surface);   // no buffer yet: asks for a configure
  o->surfaces[o->count++] = s;
}

static void surface_destroy(struct sw_surface *s) {
  if (s->frame) wl_callback_destroy(s->frame);
  for (int i = 0; i < 2; i++) buffer_free(&s->buffers[i]);
  if (s->fractional) wp_fractional_scale_v1_destroy(s->fractional);
  if (s->viewport) wp_viewport_destroy(s->viewport);
  if (s->layer) zwlr_layer_surface_v1_destroy(s->layer);
  if (s->surface) wl_surface_destroy(s->surface);
  free(s);
}

static void on_output_added(void *ctx, struct wl_output *output, uint32_t global) {
  surface_add(ctx, output, global);
}

static void on_output_removed(void *ctx, uint32_t global) {
  struct sw_overlay *o = ctx;
  for (int i = 0; i < o->bar_count; i++) {
    if (o->bars[i]->global != global) continue;
    surface_destroy(o->bars[i]);
    o->bars[i] = o->bars[--o->bar_count];
    break;
  }
  for (int i = 0; i < o->count; i++) {
    if (o->surfaces[i]->global != global) continue;
    surface_destroy(o->surfaces[i]);
    o->surfaces[i] = o->surfaces[--o->count];
    return;
  }
}

// ---- public -------------------------------------------------------------------------

struct sw_overlay *sw_overlay_create(struct sw_wayland *w, const struct sw_tracker *t,
                                     struct sw_scene_style style) {
  if (!w->shm) return NULL;
  struct sw_overlay *o = calloc(1, sizeof *o);
  if (!o) return NULL;
  o->wl = w;
  o->tracker = t;
  o->style = style;
  for (int i = 0; i < w->output_count; i++)
    surface_add(o, w->outputs[i].output, w->outputs[i].global);
  w->hooks = (struct sw_wayland_hooks){ o, on_output_added, on_output_removed };
  // Names and configures arrive on this round trip.
  wl_display_roundtrip(w->display);
  return o;
}

void sw_overlay_destroy(struct sw_overlay *o) {
  if (!o) return;
  o->wl->hooks = (struct sw_wayland_hooks){0};
  for (int i = 0; i < o->count; i++) surface_destroy(o->surfaces[i]);
  for (int i = 0; i < o->bar_count; i++) surface_destroy(o->bars[i]);
  wl_display_flush(o->wl->display);
  free(o);
}

static void mark_all(struct sw_overlay *o) {
  for (int i = 0; i < o->count; i++) o->surfaces[i]->dirty = true;
}

void sw_overlay_set_filter(struct sw_overlay *o, sw_overlay_filter filter, void *ctx) {
  o->filter = filter;
  o->filter_ctx = ctx;
  mark_all(o);
}

void sw_overlay_set_style(struct sw_overlay *o, struct sw_scene_style style) {
  o->style = style;
  mark_all(o);
}

void sw_overlay_set_titlebars(struct sw_overlay *o, bool on) {
  if (o->titlebars == on) return;
  o->titlebars = on;
  mark_all(o);
}

void sw_overlay_redraw(struct sw_overlay *o) {
  mark_all(o);
  for (int i = 0; i < o->bar_count; i++) o->bars[i]->dirty = true;
}

void sw_overlay_set_bar(struct sw_overlay *o, bool on, uint32_t color, int chart) {
  o->bar_on = on;
  o->bar_color = color;
  o->bar_chart = chart;
  for (int i = 0; i < o->bar_count; i++) o->bars[i]->dirty = true;
}

// ---- the knitted bar -------------------------------------------------------------

static void bar_destroy_at(struct sw_overlay *o, int i) {
  surface_destroy(o->bars[i]);
  o->bars[i] = o->bars[--o->bar_count];
}

// Which edge a bar hugs: the side of the output it is nearest.
static enum sw_bar_edge bar_edge(struct sw_rect r, const struct sw_monitor *m) {
  if (r.w >= r.h) return r.y + r.h / 2 < m->area.h / 2 ? SW_BAR_TOP : SW_BAR_BOTTOM;
  return r.x + r.w / 2 < m->area.w / 2 ? SW_BAR_LEFT : SW_BAR_RIGHT;
}

// Place `s` over `r` (output-local) by anchoring to every edge and carving
// the rest away with margins, which works the same for a bar on any side.
static void bar_place(struct sw_surface *s, struct sw_rect r, const struct sw_monitor *m) {
  int right = m->area.w - (r.x + r.w), bottom = m->area.h - (r.y + r.h);
  zwlr_layer_surface_v1_set_margin(s->layer, r.y, right > 0 ? right : 0,
                                   bottom > 0 ? bottom : 0, r.x);
  s->bar_rect = r;
  s->edge = bar_edge(r, m);
  wl_surface_commit(s->surface);   // the configure that follows resizes it
}

// One bar surface per output that has a bar while the bar is on; none
// otherwise. Run before drawing, so a moved, hidden or restarted bar is
// followed on the next frame.
static void bars_reconcile(struct sw_overlay *o) {
  const struct sw_tracker *t = o->tracker;
  for (int i = 0; i < o->count; i++) {
    struct sw_surface *out = o->surfaces[i];
    const char *name = sw_wayland_output_name(o->wl, out->global);
    const struct sw_monitor *m = monitor_for(o, name);
    const struct sw_bar *b = m ? sw_tracker_bar(t, name) : NULL;
    int at = -1;
    for (int k = 0; k < o->bar_count; k++)
      if (o->bars[k]->global == out->global) at = k;
    if (!o->bar_on || !b) {
      if (at >= 0) bar_destroy_at(o, at);
      continue;
    }
    struct sw_rect r = { b->rect.x - m->area.x, b->rect.y - m->area.y, b->rect.w, b->rect.h };
    if (at < 0) {
      if (o->bar_count >= SW_MAX_OUTPUTS) continue;
      struct sw_surface *s = surface_new(o, out->output, out->global, true);
      if (!s) continue;
      o->bars[o->bar_count++] = s;
      bar_place(s, r, m);
    } else if (memcmp(&o->bars[at]->bar_rect, &r, sizeof r) != 0) {
      bar_place(o->bars[at], r, m);
    }
  }
}

static void on_added(void *ctx, const struct sw_window *w) {
  (void)w;
  mark_all(ctx);
}

static void on_removed(void *ctx, uint64_t address) {
  (void)address;
  mark_all(ctx);
}

static void on_changed(void *ctx, const struct sw_window *w, unsigned what) {
  (void)w;
  (void)what;
  mark_all(ctx);
}

struct sw_tracker_listener sw_overlay_listener(struct sw_overlay *o) {
  return (struct sw_tracker_listener){ o, on_added, on_removed, on_changed };
}

static bool hook_readable(void *ctx) {
  struct sw_overlay *o = ctx;
  if (wl_display_dispatch(o->wl->display) < 0) {
    fprintf(stderr, "omarchy-sweaters: lost the Wayland connection: %s\n", strerror(errno));
    return false;
  }
  return true;
}

static bool hook_before_wait(void *ctx) {
  struct sw_overlay *o = ctx;
  const struct sw_tracker *t = o->tracker;
  if (t->monitor_count != o->monitor_count
      || memcmp(t->monitors, o->monitors, sizeof o->monitors) != 0) {
    memcpy(o->monitors, t->monitors, sizeof o->monitors);
    o->monitor_count = t->monitor_count;
    mark_all(o);
  }
  bars_reconcile(o);
  if (wl_display_dispatch_pending(o->wl->display) < 0) return false;
  for (int i = 0; i < o->count; i++) {
    struct sw_surface *s = o->surfaces[i];
    if (s->configured && s->dirty && !s->frame) draw(s);
  }
  for (int i = 0; i < o->bar_count; i++) {
    struct sw_surface *s = o->bars[i];
    if (s->configured && s->dirty && !s->frame) draw(s);
  }
  if (wl_display_flush(o->wl->display) < 0 && errno != EAGAIN) {
    fprintf(stderr, "omarchy-sweaters: Wayland flush failed: %s\n", strerror(errno));
    return false;
  }
  return true;
}

struct sw_live_hooks sw_overlay_hooks(struct sw_overlay *o) {
  return (struct sw_live_hooks){
    .sources = { { wl_display_get_fd(o->wl->display), o, hook_readable } },
    .source_count = 1,
    .ctx = o,
    .before_wait = hook_before_wait,
  };
}

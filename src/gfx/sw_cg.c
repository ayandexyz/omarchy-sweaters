// cairo implementation of the CoreGraphics subset declared in sw_cg.h.
//
// Two things here are subtler than they look:
//
// 1. y-up bitmaps. CoreGraphics bitmap contexts have their origin at the
//    bottom left while their memory row 0 is the TOP row. cairo surfaces are
//    y-down throughout. We therefore install a base CTM of
//    translate(0, h) * scale(1, -1), which leaves the memory layout alone and
//    makes user space y-up. knit.c indexes pixel buffers linearly and lights
//    the height field assuming memory index grows upward; with this base CTM
//    both assumptions hold exactly as they did on macOS.
//
// 2. Grey contexts. The renderer builds a height field in an 8-bit grey
//    bitmap, which we back with CAIRO_FORMAT_A8. A8 stores *alpha*, so grey
//    fill and stroke colours are translated into alpha to make the stored
//    byte equal the grey value. Cairo's A8 stride is 4-byte aligned, so when
//    the caller's stride is tighter we draw into an aligned scratch buffer
//    and copy back on release.

#include "sw_cg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <cairo.h>

// ---- colour spaces ---------------------------------------------------------

struct sw_colorspace { const char *name; };

static const struct sw_colorspace kSRGB = { "sRGB" };
static const struct sw_colorspace kDeviceGray = { "DeviceGray" };

const struct sw_colorspace *kCGColorSpaceSRGB = &kSRGB;
const struct sw_colorspace *kCGColorSpaceDeviceGray = &kDeviceGray;

CGColorSpaceRef CGColorSpaceCreateWithName(const struct sw_colorspace *name) {
  // Nominal: cairo composites in the surface's own space. Returning the
  // static object keeps CGColorSpaceRelease a no-op and avoids a leak.
  return (CGColorSpaceRef)(name ? name : &kSRGB);
}

CGColorSpaceRef CGColorSpaceCreateDeviceGray(void) {
  return (CGColorSpaceRef)&kDeviceGray;
}

void CGColorSpaceRelease(CGColorSpaceRef cs) { (void)cs; }

// ---- images ----------------------------------------------------------------

struct sw_image {
  cairo_surface_t *surface;
  int w, h;
  int refs;
};

static struct sw_image *image_new(cairo_surface_t *s, int w, int h) {
  struct sw_image *img = calloc(1, sizeof *img);
  if (!img) { cairo_surface_destroy(s); return NULL; }
  img->surface = s;
  img->w = w;
  img->h = h;
  img->refs = 1;
  return img;
}

CGImageRef CGImageRetain(CGImageRef img) {
  if (img) img->refs++;
  return img;
}

void CGImageRelease(CGImageRef img) {
  if (!img) return;
  if (--img->refs > 0) return;
  cairo_surface_destroy(img->surface);
  free(img);
}

size_t CGImageGetWidth(CGImageRef img) { return img ? (size_t)img->w : 0; }
size_t CGImageGetHeight(CGImageRef img) { return img ? (size_t)img->h : 0; }

// ---- contexts --------------------------------------------------------------

struct sw_context {
  cairo_t *cr;
  cairo_surface_t *surface;

  int w, h;
  bool gray;

  // Set when the caller's stride is tighter than cairo's, so we must draw
  // into scratch and copy back.
  void *user_buf;
  size_t user_stride;
  void *scratch;
  void *owned;       // buffer we allocated ourselves, freed on release
  size_t stride;      // cairo stride, always

  CGInterpolationQuality quality;
  // CGContextSetAlpha's value, and the one a transparency layer took when it
  // began (CoreGraphics composites the layer at that alpha). ponytail: alpha
  // applies only to transparency layers, not to every draw as in CoreGraphics,
  // and layers do not nest; nothing else needs more.
  float alpha, layer_alpha;
};

// Copy cairo's rows back into the caller's buffer.
//
// Only needed when we had to draw into scratch (the caller's rows are packed
// tighter than cairo allows). When the strides agree, cairo draws straight
// into the caller's memory and there is nothing to copy — including grey
// contexts, where A8 stores exactly the grey level the caller will read back.
static void context_sync_out(struct sw_context *c) {
  if (!c->scratch || !c->user_buf) return;
  cairo_surface_flush(c->surface);
  const unsigned char *src = cairo_image_surface_get_data(c->surface);
  unsigned char *dst = c->user_buf;
  size_t row = c->gray ? (size_t)c->w : (size_t)c->w * 4;
  for (int y = 0; y < c->h; y++) {
    memcpy(dst + (size_t)y * c->user_stride, src + (size_t)y * c->stride, row);
  }
}

CGContextRef CGBitmapContextCreate(void *buf, int w, int h, int bits_per_component,
                                   size_t bytes_per_row, CGColorSpaceRef cs,
                                   uint32_t bitmap_info) {
  (void)bits_per_component;
  (void)bitmap_info;

  if (w <= 0 || h <= 0) return NULL;

  struct sw_context *c = calloc(1, sizeof *c);
  if (!c) return NULL;

  c->w = w;
  c->h = h;
  c->gray = (cs == (CGColorSpaceRef)&kDeviceGray);
  c->quality = kCGInterpolationDefault;
  c->alpha = 1.f;

  cairo_format_t fmt = c->gray ? CAIRO_FORMAT_A8 : CAIRO_FORMAT_ARGB32;
  c->stride = cairo_format_stride_for_width(fmt, (unsigned)w);

  size_t want = bytes_per_row ? bytes_per_row : c->stride;
  c->user_buf = buf;
  c->user_stride = want;

  void *data = buf;
  if (!buf) {
    c->owned = calloc(1, c->stride * (size_t)h);
    if (!c->owned) { free(c); return NULL; }
    data = c->owned;
  } else if (want != c->stride) {
    // Caller's rows are packed tighter than cairo allows.
    c->scratch = calloc(1, c->stride * (size_t)h);
    if (!c->scratch) { free(c); return NULL; }
    data = c->scratch;
  }

  c->surface = cairo_image_surface_create_for_data((unsigned char *)data, fmt,
                                                   w, h, (int)c->stride);
  if (cairo_surface_status(c->surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(c->surface);
    free(c->scratch);
    free(c->owned);
    free(c);
    return NULL;
  }

  c->cr = cairo_create(c->surface);
  if (cairo_status(c->cr) != CAIRO_STATUS_SUCCESS) {
    cairo_destroy(c->cr);
    cairo_surface_destroy(c->surface);
    free(c->scratch);
    free(c->owned);
    free(c);
    return NULL;
  }

  // The y-up base CTM. See the note at the top of this file.
  cairo_translate(c->cr, 0, (double)h);
  cairo_scale(c->cr, 1, -1);

  // A grey context stores its level as A8 alpha, and OVER would composite
  // alpha (0.22 over 1.0 gives 1.0), so a later strand could never darken an
  // earlier one. CoreGraphics paints opaque grey on top (0.22 over 1.0 gives
  // 0.22). SOURCE does exactly that: dst = g*coverage + dst*(1 - coverage).
  // It is exact for opaque grey, which is all the renderer draws here.
  if (c->gray) cairo_set_operator(c->cr, CAIRO_OPERATOR_SOURCE);

  return c;
}

uint32_t *CGBitmapContextGetData(CGContextRef c) {
  if (!c) return NULL;
  if (c->scratch) {
    // The caller's rows are packed tighter than cairo allows, so hand back the
    // caller's buffer — not the scratch — to keep GetBytesPerRow honest.
    context_sync_out(c);
    return (uint32_t *)c->user_buf;
  }
  cairo_surface_flush(c->surface);
  return (uint32_t *)cairo_image_surface_get_data(c->surface);
}

void *CGBitmapContextGetDataRaw(CGContextRef c) {
  return CGBitmapContextGetData(c);
}

size_t CGBitmapContextGetBytesPerRow(CGContextRef c) {
  return c ? (c->scratch ? c->user_stride : c->stride) : 0;
}

size_t CGBitmapContextGetWidth(CGContextRef c) {
  return c ? (size_t)c->w : 0;
}

size_t CGBitmapContextGetHeight(CGContextRef c) {
  return c ? (size_t)c->h : 0;
}

CGImageRef CGBitmapContextCreateImage(CGContextRef c) {
  if (!c) return NULL;

  cairo_surface_t *copy = cairo_image_surface_create(
      c->gray ? CAIRO_FORMAT_A8 : CAIRO_FORMAT_ARGB32, c->w, c->h);
  if (cairo_surface_status(copy) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(copy);
    return NULL;
  }

  cairo_surface_flush(c->surface);
  const unsigned char *src = cairo_image_surface_get_data(c->surface);
  unsigned char *dst = cairo_image_surface_get_data(copy);
  size_t stride = cairo_image_surface_get_stride(copy);
  size_t row = c->gray ? (size_t)c->w : (size_t)c->w * 4;
  for (int y = 0; y < c->h; y++) {
    memcpy(dst + (size_t)y * stride, src + (size_t)y * c->stride, row);
  }
  cairo_surface_mark_dirty(copy);

  return image_new(copy, c->w, c->h);
}

void CGContextRelease(CGContextRef c) {
  if (!c) return;
  context_sync_out(c);
  cairo_destroy(c->cr);
  cairo_surface_destroy(c->surface);
  free(c->scratch);
  if (c->owned) free(c->owned);
  free(c);
}

// ---- paths -----------------------------------------------------------------

enum sw_op {
  SW_MOVE, SW_LINE, SW_QUAD, SW_CLOSE,
  SW_RECT, SW_ROUNDRECT, SW_ELLIPSE
};

struct sw_elem {
  enum sw_op op;
  float v[6];
  struct CGAffineTransform t;
  bool has_t;
};

struct sw_path {
  struct sw_elem *elems;
  size_t n, cap;
};

CGMutablePathRef CGPathCreateMutable(void) {
  struct sw_path *p = calloc(1, sizeof *p);
  return p;
}

static struct sw_elem *path_push(CGMutablePathRef p, enum sw_op op) {
  if (p->n == p->cap) {
    size_t cap = p->cap ? p->cap * 2 : 16;
    struct sw_elem *e = realloc(p->elems, cap * sizeof *e);
    if (!e) return NULL;
    p->elems = e;
    p->cap = cap;
  }
  struct sw_elem *e = &p->elems[p->n++];
  memset(e, 0, sizeof *e);
  e->op = op;
  return e;
}

static void set_transform(struct sw_elem *e, const struct CGAffineTransform *t) {
  if (t) { e->t = *t; e->has_t = true; }
}

void CGPathMoveToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                       float x, float y) {
  struct sw_elem *e = path_push(p, SW_MOVE);
  if (!e) return;
  e->v[0] = x; e->v[1] = y;
  set_transform(e, t);
}

void CGPathAddLineToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                          float x, float y) {
  struct sw_elem *e = path_push(p, SW_LINE);
  if (!e) return;
  e->v[0] = x; e->v[1] = y;
  set_transform(e, t);
}

void CGPathAddQuadCurveToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                               float cx, float cy, float x, float y) {
  struct sw_elem *e = path_push(p, SW_QUAD);
  if (!e) return;
  e->v[0] = cx; e->v[1] = cy; e->v[2] = x; e->v[3] = y;
  set_transform(e, t);
}

void CGPathCloseSubpath(CGMutablePathRef p) { path_push(p, SW_CLOSE); }

void CGPathAddRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                   struct CGRect rect) {
  struct sw_elem *e = path_push(p, SW_RECT);
  if (!e) return;
  e->v[0] = rect.origin.x; e->v[1] = rect.origin.y;
  e->v[2] = rect.size.width; e->v[3] = rect.size.height;
  set_transform(e, t);
}

void CGPathAddRoundedRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                          struct CGRect rect, float rx, float ry) {
  struct sw_elem *e = path_push(p, SW_ROUNDRECT);
  if (!e) return;
  e->v[0] = rect.origin.x; e->v[1] = rect.origin.y;
  e->v[2] = rect.size.width; e->v[3] = rect.size.height;
  e->v[4] = rx; e->v[5] = ry;
  set_transform(e, t);
}

void CGPathAddEllipseInRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                            struct CGRect rect) {
  struct sw_elem *e = path_push(p, SW_ELLIPSE);
  if (!e) return;
  e->v[0] = rect.origin.x; e->v[1] = rect.origin.y;
  e->v[2] = rect.size.width; e->v[3] = rect.size.height;
  set_transform(e, t);
}

CGPathRef CGPathCreateWithRect(struct CGRect rect, const struct CGAffineTransform *t) {
  CGMutablePathRef p = CGPathCreateMutable();
  CGPathAddRect(p, t, rect);
  return p;
}

CGPathRef CGPathCreateWithRoundedRect(struct CGRect rect, float rx, float ry,
                                      const struct CGAffineTransform *t) {
  CGMutablePathRef p = CGPathCreateMutable();
  CGPathAddRoundedRect(p, t, rect, rx, ry);
  return p;
}

void CFRelease(void *obj) {
  // Only paths reach this in the renderer; images and contexts have their own
  // release functions and are never passed to CFRelease.
  struct sw_path *p = obj;
  if (!p) return;
  free(p->elems);
  free(p);
}

// ---- path replay -----------------------------------------------------------

#define SW_KAPPA 0.5522847498f

struct sw_replay {
  cairo_t *cr;
  double cx, cy;   // current point, already transformed
  bool open;
};

static void rp_point(const struct sw_elem *e, float x, float y, double *ox, double *oy) {
  if (e->has_t) {
    struct CGPoint p = CGPointApplyAffineTransform(CGPointMake(x, y), e->t);
    *ox = p.x; *oy = p.y;
  } else {
    *ox = x; *oy = y;
  }
}

static void rp_move(struct sw_replay *r, double x, double y) {
  cairo_new_sub_path(r->cr);
  cairo_move_to(r->cr, x, y);
  r->cx = x; r->cy = y; r->open = true;
}

static void rp_line(struct sw_replay *r, double x, double y) {
  cairo_line_to(r->cr, x, y);
  r->cx = x; r->cy = y;
}

static void rp_cubic(struct sw_replay *r, double c1x, double c1y,
                    double c2x, double c2y, double x, double y) {
  cairo_curve_to(r->cr, c1x, c1y, c2x, c2y, x, y);
  r->cx = x; r->cy = y;
}

// A quad Bezier expressed as a cubic, so no element transform is lost.
static void rp_quad(struct sw_replay *r, double qx, double qy, double x, double y) {
  double c1x = r->cx + (2.0 / 3.0) * (qx - r->cx);
  double c1y = r->cy + (2.0 / 3.0) * (qy - r->cy);
  double c2x = x + (2.0 / 3.0) * (qx - x);
  double c2y = y + (2.0 / 3.0) * (qy - y);
  rp_cubic(r, c1x, c1y, c2x, c2y, x, y);
}

static void rp_ellipse(struct sw_replay *r, const struct sw_elem *e,
                       float x, float y, float w, float h) {
  // Four quarter arcs, each a cubic whose control points sit KAPPA of the
  // radius along the tangents at both ends. Points go through the element's
  // transform one by one, so a rotated ellipse stays an ellipse.
  double rx = w / 2.0, ry = h / 2.0;
  double mx = x + rx, my = y + ry;
  double ox = rx * SW_KAPPA, oy = ry * SW_KAPPA;
  // (end x, end y, control 1 x, control 1 y, control 2 x, control 2 y)
  const double arcs[4][6] = {
    { mx,      my + ry, mx + rx, my + oy, mx + ox, my + ry },
    { mx - rx, my,      mx - ox, my + ry, mx - rx, my + oy },
    { mx,      my - ry, mx - rx, my - oy, mx - ox, my - ry },
    { mx + rx, my,      mx + ox, my - ry, mx + rx, my - oy },
  };
  double px, py, ax, ay, bx, by;
  rp_point(e, (float)(mx + rx), (float)my, &px, &py);
  rp_move(r, px, py);
  for (int i = 0; i < 4; i++) {
    rp_point(e, (float)arcs[i][2], (float)arcs[i][3], &ax, &ay);
    rp_point(e, (float)arcs[i][4], (float)arcs[i][5], &bx, &by);
    rp_point(e, (float)arcs[i][0], (float)arcs[i][1], &px, &py);
    rp_cubic(r, ax, ay, bx, by, px, py);
  }
  cairo_close_path(r->cr);
  r->open = false;
}

static void rp_roundrect(struct sw_replay *r, const struct sw_elem *e,
                         float x, float y, float w, float h, float rx, float ry) {
  // CoreGraphics clamps the radii to half the rect; a negative radius is
  // meaningless, so it collapses to a sharp corner.
  if (rx < 0.f) rx = 0.f;
  if (ry < 0.f) ry = 0.f;
  if (rx > w * 0.5f) rx = w * 0.5f;
  if (ry > h * 0.5f) ry = h * 0.5f;

  if (rx <= 0.f || ry <= 0.f) {
    double px, py;
    rp_point(e, x, y, &px, &py); rp_move(r, px, py);
    rp_point(e, x + w, y, &px, &py); rp_line(r, px, py);
    rp_point(e, x + w, y + h, &px, &py); rp_line(r, px, py);
    rp_point(e, x, y + h, &px, &py); rp_line(r, px, py);
    cairo_close_path(r->cr);
    r->open = false;
    return;
  }

  double kx = rx * SW_KAPPA, ky = ry * SW_KAPPA;
  double px, py, a1x, a1y, a2x, a2y;

  rp_point(e, x + rx, y, &px, &py);
  rp_move(r, px, py);

  rp_point(e, x + w - rx, y, &px, &py);
  rp_line(r, px, py);
  rp_point(e, x + w - rx + kx, y, &a1x, &a1y);
  rp_point(e, x + w, y + ry - ky, &a2x, &a2y);
  rp_point(e, x + w, y + ry, &px, &py);
  rp_cubic(r, a1x, a1y, a2x, a2y, px, py);

  rp_point(e, x + w, y + h - ry, &px, &py);
  rp_line(r, px, py);
  rp_point(e, x + w, y + h - ry + ky, &a1x, &a1y);
  rp_point(e, x + w - rx + kx, y + h, &a2x, &a2y);
  rp_point(e, x + w - rx, y + h, &px, &py);
  rp_cubic(r, a1x, a1y, a2x, a2y, px, py);

  rp_point(e, x + rx, y + h, &px, &py);
  rp_line(r, px, py);
  rp_point(e, x + rx - kx, y + h, &a1x, &a1y);
  rp_point(e, x, y + h - ry + ky, &a2x, &a2y);
  rp_point(e, x, y + h - ry, &px, &py);
  rp_cubic(r, a1x, a1y, a2x, a2y, px, py);

  rp_point(e, x, y + ry, &px, &py);
  rp_line(r, px, py);
  rp_point(e, x, y + ry - ky, &a1x, &a1y);
  rp_point(e, x + rx - kx, y, &a2x, &a2y);
  rp_point(e, x + rx, y, &px, &py);
  rp_cubic(r, a1x, a1y, a2x, a2y, px, py);

  cairo_close_path(r->cr);
  r->open = false;
}

static void path_replay(CGContextRef c, CGPathRef p) {
  struct sw_replay r = { c->cr, 0.0, 0.0, false };
  for (size_t i = 0; i < p->n; i++) {
    const struct sw_elem *e = &p->elems[i];
    double px, py, qx, qy;
    switch (e->op) {
      case SW_MOVE:
        rp_point(e, e->v[0], e->v[1], &px, &py);
        rp_move(&r, px, py);
        break;
      case SW_LINE:
        rp_point(e, e->v[0], e->v[1], &px, &py);
        rp_line(&r, px, py);
        break;
      case SW_QUAD:
        rp_point(e, e->v[0], e->v[1], &qx, &qy);
        rp_point(e, e->v[2], e->v[3], &px, &py);
        rp_quad(&r, qx, qy, px, py);
        break;
      case SW_CLOSE:
        cairo_close_path(r.cr);
        r.open = false;
        break;
      case SW_RECT:
        rp_point(e, e->v[0], e->v[1], &px, &py);
        rp_move(&r, px, py);
        rp_point(e, e->v[0] + e->v[2], e->v[1], &px, &py);
        rp_line(&r, px, py);
        rp_point(e, e->v[0] + e->v[2], e->v[1] + e->v[3], &px, &py);
        rp_line(&r, px, py);
        rp_point(e, e->v[0], e->v[1] + e->v[3], &px, &py);
        rp_line(&r, px, py);
        cairo_close_path(r.cr);
        r.open = false;
        break;
      case SW_ROUNDRECT:
        rp_roundrect(&r, e, e->v[0], e->v[1], e->v[2], e->v[3], e->v[4], e->v[5]);
        break;
      case SW_ELLIPSE:
        rp_ellipse(&r, e, e->v[0], e->v[1], e->v[2], e->v[3]);
        break;
    }
  }
}

// ---- context state ---------------------------------------------------------

void CGContextSaveGState(CGContextRef c) { cairo_save(c->cr); }
void CGContextRestoreGState(CGContextRef c) { cairo_restore(c->cr); }
void CGContextTranslateCTM(CGContextRef c, float tx, float ty) {
  cairo_translate(c->cr, tx, ty);
}
void CGContextScaleCTM(CGContextRef c, float sx, float sy) {
  cairo_scale(c->cr, sx, sy);
}
void CGContextRotateCTM(CGContextRef c, float angle) {
  cairo_rotate(c->cr, angle);
}

// On a grey (A8) surface only alpha is stored, so the grey value has to go
// into alpha for the stored byte to equal the grey level.
static void set_source_rgba(CGContextRef c, float r, float g, float b, float a) {
  if (c->gray) cairo_set_source_rgba(c->cr, 0, 0, 0, a);
  else cairo_set_source_rgba(c->cr, r, g, b, a);
}

void CGContextSetRGBFillColor(CGContextRef c, float r, float g, float b, float a) {
  set_source_rgba(c, r, g, b, a);
}

void CGContextSetRGBStrokeColor(CGContextRef c, float r, float g, float b, float a) {
  set_source_rgba(c, r, g, b, a);
}

void CGContextSetGrayFillColor(CGContextRef c, float gray, float a) {
  if (c->gray) cairo_set_source_rgba(c->cr, 0, 0, 0, gray * a);
  else cairo_set_source_rgba(c->cr, gray, gray, gray, a);
}

void CGContextSetGrayStrokeColor(CGContextRef c, float gray, float a) {
  if (c->gray) cairo_set_source_rgba(c->cr, 0, 0, 0, gray * a);
  else cairo_set_source_rgba(c->cr, gray, gray, gray, a);
}

void CGContextSetAlpha(CGContextRef c, float a) {
  c->alpha = a;
}

// Draws until the end go to a group, composited as one at the context's alpha.
void CGContextBeginTransparencyLayer(CGContextRef c, void *aux) {
  (void)aux;
  c->layer_alpha = c->alpha;
  cairo_push_group(c->cr);
}

void CGContextEndTransparencyLayer(CGContextRef c) {
  cairo_pop_group_to_source(c->cr);
  cairo_paint_with_alpha(c->cr, c->layer_alpha);
}

void CGContextSetLineWidth(CGContextRef c, float width) {
  cairo_set_line_width(c->cr, width);
}

void CGContextSetLineCap(CGContextRef c, int cap) {
  cairo_line_cap_t cc = CAIRO_LINE_CAP_BUTT;
  if (cap == kCGLineCapRound) cc = CAIRO_LINE_CAP_ROUND;
  else if (cap == kCGLineCapSquare) cc = CAIRO_LINE_CAP_SQUARE;
  cairo_set_line_cap(c->cr, cc);
}

void CGContextSetLineJoin(CGContextRef c, int join) {
  cairo_line_join_t cj = CAIRO_LINE_JOIN_MITER;
  if (join == kCGLineJoinRound) cj = CAIRO_LINE_JOIN_ROUND;
  else if (join == kCGLineJoinBevel) cj = CAIRO_LINE_JOIN_BEVEL;
  cairo_set_line_join(c->cr, cj);
}

void CGContextSetShouldAntialias(CGContextRef c, bool antialias) {
  cairo_set_antialias(c->cr, antialias ? CAIRO_ANTIALIAS_DEFAULT : CAIRO_ANTIALIAS_NONE);
}

void CGContextSetInterpolationQuality(CGContextRef c, CGInterpolationQuality q) {
  // Stored rather than applied: it only matters when an image becomes a
  // source, and cairo wants it on the pattern.
  c->quality = q;
}

// High maps to GOOD, not BEST. The renderer only draws its tiles at 1:1 scale
// in quarter-turn rotations, where BEST looks no different but costs ~30x:
// a cached 2x redraw measured ~65 ms with BEST and ~2.4 ms with GOOD.
static cairo_filter_t filter_for(CGInterpolationQuality q) {
  switch (q) {
    case kCGInterpolationNone:   return CAIRO_FILTER_NEAREST;
    case kCGInterpolationLow:    return CAIRO_FILTER_BILINEAR;
    case kCGInterpolationMedium: return CAIRO_FILTER_GOOD;
    case kCGInterpolationHigh:   return CAIRO_FILTER_GOOD;
    default:                     return CAIRO_FILTER_GOOD;
  }
}

// ---- drawing ---------------------------------------------------------------

void CGContextAddPath(CGContextRef c, CGPathRef p) {
  if (!c || !p) return;
  path_replay(c, p);
}

void CGContextFillPath(CGContextRef c) { cairo_fill(c->cr); }

void CGContextClearRect(CGContextRef c, struct CGRect rect) {
  cairo_save(c->cr);
  cairo_set_operator(c->cr, CAIRO_OPERATOR_CLEAR);
  cairo_rectangle(c->cr, rect.origin.x, rect.origin.y,
                  rect.size.width, rect.size.height);
  cairo_fill(c->cr);
  cairo_restore(c->cr);
}

void CGContextSetBlendMode(CGContextRef c, CGBlendMode mode) {
  // Grey contexts keep SOURCE as their Normal; see CGBitmapContextCreate.
  cairo_operator_t normal = c->gray ? CAIRO_OPERATOR_SOURCE : CAIRO_OPERATOR_OVER;
  cairo_set_operator(c->cr, mode == kCGBlendModeClear ? CAIRO_OPERATOR_CLEAR : normal);
}

void CGContextEOFillPath(CGContextRef c) {
  cairo_set_fill_rule(c->cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_fill(c->cr);
  cairo_set_fill_rule(c->cr, CAIRO_FILL_RULE_WINDING);
}

void CGContextFillEllipseInRect(CGContextRef c, struct CGRect rect) {
  CGMutablePathRef p = CGPathCreateMutable();
  CGPathAddEllipseInRect(p, NULL, rect);
  CGContextAddPath(c, p);
  CFRelease(p);
  cairo_fill(c->cr);
}
void CGContextStrokePath(CGContextRef c) { cairo_stroke(c->cr); }

void CGContextFillRect(CGContextRef c, struct CGRect rect) {
  cairo_rectangle(c->cr, rect.origin.x, rect.origin.y,
                  rect.size.width, rect.size.height);
  cairo_fill(c->cr);
}

void CGContextClipToRect(CGContextRef c, struct CGRect rect) {
  cairo_rectangle(c->cr, rect.origin.x, rect.origin.y,
                  rect.size.width, rect.size.height);
  cairo_clip(c->cr);
}

void CGContextClip(CGContextRef c) {
  cairo_set_fill_rule(c->cr, CAIRO_FILL_RULE_WINDING);
  cairo_clip(c->cr);
}

void CGContextEOClip(CGContextRef c) {
  cairo_set_fill_rule(c->cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_clip(c->cr);
  cairo_set_fill_rule(c->cr, CAIRO_FILL_RULE_WINDING);
}

// Both image entry points share one mapping. The context is y-up and the
// image is a plain cairo surface (row 0 at the top), so the pattern matrix
// has to flip y for the image to appear upright in user space:
//   u = (x - ox) / sx
//   v = (oy + th - y) / sy
static cairo_pattern_t *image_pattern(CGContextRef c, CGImageRef img,
                                      struct CGRect rect, cairo_extend_t extend) {
  cairo_pattern_t *pat = cairo_pattern_create_for_surface(img->surface);
  if (cairo_pattern_status(pat) != CAIRO_STATUS_SUCCESS) {
    cairo_pattern_destroy(pat);
    return NULL;
  }
  double sx = rect.size.width / (double)img->w;
  double sy = rect.size.height / (double)img->h;
  if (sx == 0.0) sx = 1.0;
  if (sy == 0.0) sy = 1.0;

  cairo_matrix_t m;
  cairo_matrix_init(&m,
                    1.0 / sx, 0.0,
                    0.0, -1.0 / sy,
                    -rect.origin.x / sx,
                    (rect.origin.y + rect.size.height) / sy);
  cairo_pattern_set_matrix(pat, &m);
  cairo_pattern_set_extend(pat, extend);
  cairo_pattern_set_filter(pat, filter_for(c->quality));
  return pat;
}

void CGContextDrawImage(CGContextRef c, struct CGRect rect, CGImageRef img) {
  if (!c || !img) return;
  cairo_pattern_t *pat = image_pattern(c, img, rect, CAIRO_EXTEND_PAD);
  if (!pat) return;
  cairo_save(c->cr);
  cairo_set_source(c->cr, pat);
  cairo_rectangle(c->cr, rect.origin.x, rect.origin.y,
                  rect.size.width, rect.size.height);
  cairo_fill(c->cr);
  cairo_restore(c->cr);
  cairo_pattern_destroy(pat);
}

void CGContextDrawTiledImage(CGContextRef c, struct CGRect rect, CGImageRef img) {
  if (!c || !img) return;
  // CoreGraphics fills the clip's bounding box with repeats anchored at
  // rect.origin; cairo_paint over a REPEAT pattern fills the clip itself,
  // which is the same picture and cheaper for a ring-shaped clip.
  //
  // CoreGraphics also snaps the repeat to whole device pixels, so a tile
  // stretched to a fractional width (knit.c fits whole repeats between solid
  // corners) repeats every 53 px rather than alternating 53 and 54. Measured
  // against the macOS catalogue; without this, stripes drift along long edges.
  double ax = rect.size.width, ay = 0.0, bx = 0.0, by = rect.size.height;
  cairo_user_to_device_distance(c->cr, &ax, &ay);
  cairo_user_to_device_distance(c->cr, &bx, &by);
  double wd = hypot(ax, ay), hd = hypot(bx, by);
  if (wd > 0.0) rect.size.width *= (float)(fmax(1.0, round(wd)) / wd);
  if (hd > 0.0) rect.size.height *= (float)(fmax(1.0, round(hd)) / hd);
  cairo_pattern_t *pat = image_pattern(c, img, rect, CAIRO_EXTEND_REPEAT);
  if (!pat) return;
  cairo_save(c->cr);
  cairo_set_source(c->cr, pat);
  cairo_paint(c->cr);
  cairo_restore(c->cr);
  cairo_pattern_destroy(pat);
}

struct _cairo *sw_cg_cairo(CGContextRef c) { return c ? c->cr : NULL; }

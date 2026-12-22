// CoreGraphics-shaped drawing surface, implemented on cairo.
//
// The macOS renderer (knit.c) is written against CoreGraphics. Rather than
// rewriting it against cairo and risking visual drift, this header provides
// the exact subset it uses, with CoreGraphics semantics, so the renderer
// itself ports over unchanged. See docs/PORTING.md for the mapping and for
// the places where the two libraries genuinely differ.
//
// Semantics preserved from CoreGraphics:
//
//   * Bitmaps are y-up. A context created here has its origin at the BOTTOM
//     left and memory row 0 is the TOP row, exactly as CGBitmapContext
//     behaves. knit.c depends on both: it indexes pixel buffers linearly, and
//     knit_make_tile lights the height field with a light vector that assumes
//     memory index grows DOWNWARD. Getting this wrong flips the lighting
//     direction, which is subtle and ugly.
//   * Colours are premultiplied ARGB in native byte order, so a pixel read
//     back as uint32_t is 0xAARRGGBB.
//   * Paths are first-class objects that can be replayed into a context many
//     times, which knit_ridge relies on.
//   * A path element may carry an affine transform (ellipse legs).

#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- geometry --------------------------------------------------------------

struct CGPoint { float x, y; };
struct CGSize { float width, height; };
struct CGRect { struct CGPoint origin; struct CGSize size; };

// macOS spells these without `struct`; knit.c is copied over verbatim, so the
// typedefs keep it compiling unchanged.
typedef struct CGPoint CGPoint;
typedef struct CGSize CGSize;
typedef struct CGRect CGRect;

struct CGAffineTransform {
  float a, b, c, d, tx, ty;
};
typedef struct CGAffineTransform CGAffineTransform;

static const struct CGSize CGSizeZero = { 0.f, 0.f };

static inline struct CGPoint CGPointMake(float x, float y) {
  return (struct CGPoint){ x, y };
}

static inline struct CGRect CGRectMake(float x, float y, float w, float h) {
  return (struct CGRect){ { x, y }, { w, h } };
}

static inline float CGRectGetMinX(struct CGRect r) { return r.origin.x; }
static inline float CGRectGetMinY(struct CGRect r) { return r.origin.y; }
static inline float CGRectGetMaxX(struct CGRect r) { return r.origin.x + r.size.width; }
static inline float CGRectGetMaxY(struct CGRect r) { return r.origin.y + r.size.height; }

static inline struct CGRect CGRectInset(struct CGRect r, float dx, float dy) {
  return (struct CGRect){ { r.origin.x + dx, r.origin.y + dy },
                          { r.size.width - 2.f * dx, r.size.height - 2.f * dy } };
}

static inline struct CGAffineTransform CGAffineTransformMakeTranslation(float tx, float ty) {
  return (struct CGAffineTransform){ 1.f, 0.f, 0.f, 1.f, tx, ty };
}

// CoreGraphics composes as p' = p * M, so CGAffineTransformRotate(t, angle)
// rotates a point BEFORE t is applied: the shape tilts in place, then t moves
// it. Expressed for column vectors, that is M = t * R(angle).
static inline struct CGAffineTransform
CGAffineTransformRotate(struct CGAffineTransform t, float angle) {
  float cs = cosf(angle), sn = sinf(angle);
  return (struct CGAffineTransform){
    t.a * cs + t.c * sn,  t.b * cs + t.d * sn,
    -t.a * sn + t.c * cs, -t.b * sn + t.d * cs,
    t.tx, t.ty
  };
}

static inline struct CGPoint CGPointApplyAffineTransform(struct CGPoint p,
                                                         struct CGAffineTransform t) {
  return (struct CGPoint){ t.a * p.x + t.c * p.y + t.tx,
                           t.b * p.x + t.d * p.y + t.ty };
}

// The one colour helper the renderer needs from the macOS drawing.h. Colours
// travel as 0xAARRGGBB throughout; the renderer passes them to the CG setters
// above, which take un-premultiplied components.
static inline void colors_from_hex(uint32_t hex, float *a, float *r, float *g, float *b) {
  *a = ((hex >> 24) & 0xff) / 255.f;
  *r = ((hex >> 16) & 0xff) / 255.f;
  *g = ((hex >> 8) & 0xff) / 255.f;
  *b = ((hex >> 0) & 0xff) / 255.f;
}

// ---- opaque types ----------------------------------------------------------

typedef struct sw_context *CGContextRef;
typedef struct sw_path *CGMutablePathRef;
typedef struct sw_path *CGPathRef;
typedef struct sw_image *CGImageRef;
typedef struct sw_colorspace *CGColorSpaceRef;
typedef void *CGColorRef;

// Colour spaces are nominal here: cairo always composites in the device space
// the surface was created in, which is sRGB for our purposes.
extern const struct sw_colorspace *kCGColorSpaceSRGB;
extern const struct sw_colorspace *kCGColorSpaceDeviceGray;

CGColorSpaceRef CGColorSpaceCreateWithName(const struct sw_colorspace *name);
CGColorSpaceRef CGColorSpaceCreateDeviceGray(void);
void CGColorSpaceRelease(CGColorSpaceRef cs);

// ---- bitmap contexts -------------------------------------------------------

// Format selectors, accepted and ignored beyond choosing the pixel layout.
enum { kCGImageAlphaPremultipliedFirst = 0, kCGImageAlphaNone = 1 };
enum { kCGBitmapByteOrder32Host = 0 };

// `buf` may be NULL, in which case the context allocates and owns its pixels.
// `is_gray` selects an 8-bit single-channel surface (stride == width), used
// for the renderer's height field.
CGContextRef CGBitmapContextCreate(void *buf, int w, int h, int bits_per_component,
                                   size_t bytes_per_row, CGColorSpaceRef cs,
                                   uint32_t bitmap_info);

uint32_t *CGBitmapContextGetData(CGContextRef c);
void *CGBitmapContextGetDataRaw(CGContextRef c);
size_t CGBitmapContextGetBytesPerRow(CGContextRef c);
size_t CGBitmapContextGetWidth(CGContextRef c);
size_t CGBitmapContextGetHeight(CGContextRef c);

// Snapshots the context's pixels into a new image, as CoreGraphics does. The
// image owns its copy, so the caller may free the context's buffer afterwards.
CGImageRef CGBitmapContextCreateImage(CGContextRef c);

void CGContextRelease(CGContextRef c);

// ---- images ----------------------------------------------------------------

CGImageRef CGImageRetain(CGImageRef img);
void CGImageRelease(CGImageRef img);
size_t CGImageGetWidth(CGImageRef img);
size_t CGImageGetHeight(CGImageRef img);

// ---- paths -----------------------------------------------------------------

CGMutablePathRef CGPathCreateMutable(void);
void CGPathMoveToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                       float x, float y);
void CGPathAddLineToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                          float x, float y);
void CGPathAddQuadCurveToPoint(CGMutablePathRef p, const struct CGAffineTransform *t,
                               float cx, float cy, float x, float y);
void CGPathAddRoundedRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                          struct CGRect rect, float rx, float ry);
void CGPathAddEllipseInRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                            struct CGRect rect);
void CGPathAddRect(CGMutablePathRef p, const struct CGAffineTransform *t,
                   struct CGRect rect);
void CGPathCloseSubpath(CGMutablePathRef p);

CGPathRef CGPathCreateWithRect(struct CGRect rect, const struct CGAffineTransform *t);
CGPathRef CGPathCreateWithRoundedRect(struct CGRect rect, float rx, float ry,
                                      const struct CGAffineTransform *t);

// Paths are plain heap objects with no retain count; CoreFoundation release
// is all the renderer ever calls on them.
void CFRelease(void *obj);

// ---- context state ---------------------------------------------------------

void CGContextSaveGState(CGContextRef c);
void CGContextRestoreGState(CGContextRef c);
void CGContextTranslateCTM(CGContextRef c, float tx, float ty);
void CGContextScaleCTM(CGContextRef c, float sx, float sy);
void CGContextRotateCTM(CGContextRef c, float angle);

void CGContextSetRGBFillColor(CGContextRef c, float r, float g, float b, float a);
void CGContextSetRGBStrokeColor(CGContextRef c, float r, float g, float b, float a);
void CGContextSetGrayFillColor(CGContextRef c, float gray, float a);
void CGContextSetGrayStrokeColor(CGContextRef c, float gray, float a);
void CGContextSetAlpha(CGContextRef c, float a);
void CGContextBeginTransparencyLayer(CGContextRef c, void *aux);
void CGContextEndTransparencyLayer(CGContextRef c);

void CGContextSetLineWidth(CGContextRef c, float width);
void CGContextSetLineCap(CGContextRef c, int cap);
void CGContextSetLineJoin(CGContextRef c, int join);
void CGContextSetShouldAntialias(CGContextRef c, bool antialias);

enum { kCGLineCapButt = 0, kCGLineCapRound = 1, kCGLineCapSquare = 2 };
enum { kCGLineJoinMiter = 0, kCGLineJoinRound = 1, kCGLineJoinBevel = 2 };

enum { kCGInterpolationDefault = 0, kCGInterpolationNone = 1, kCGInterpolationLow = 2,
       kCGInterpolationMedium = 4, kCGInterpolationHigh = 3 };
typedef int CGInterpolationQuality;
void CGContextSetInterpolationQuality(CGContextRef c, CGInterpolationQuality q);

// Only the two modes the overlay uses: Normal (source over) and Clear, which
// erases whatever the next fill covers.
enum { kCGBlendModeNormal = 0, kCGBlendModeClear = 16 };
typedef int CGBlendMode;
void CGContextSetBlendMode(CGContextRef c, CGBlendMode mode);

// ---- drawing ---------------------------------------------------------------

void CGContextAddPath(CGContextRef c, CGPathRef p);
void CGContextFillPath(CGContextRef c);
void CGContextEOFillPath(CGContextRef c);
void CGContextFillEllipseInRect(CGContextRef c, struct CGRect rect);
void CGContextStrokePath(CGContextRef c);
void CGContextFillRect(CGContextRef c, struct CGRect rect);
void CGContextClearRect(CGContextRef c, struct CGRect rect);
void CGContextClipToRect(CGContextRef c, struct CGRect rect);
void CGContextClip(CGContextRef c);
void CGContextEOClip(CGContextRef c);

// Fills the current clip with `img`, scaled into `rect`.
void CGContextDrawImage(CGContextRef c, struct CGRect rect, CGImageRef img);

// Fills the current clip's bounding box with `img` repeated, anchored at
// rect.origin with rect.size as the repeat. cairo has no direct equivalent;
// see sw_cg.c for the pattern-based emulation.
void CGContextDrawTiledImage(CGContextRef c, struct CGRect rect, CGImageRef img);

// ---- not CoreGraphics -------------------------------------------------------

// The cairo context behind a CGContextRef, for callers that need something
// CoreGraphics would do through another framework (the preview CLI's text,
// which upstream draws with CoreText). Its CTM is the context's current one.
struct _cairo *sw_cg_cairo(CGContextRef c);

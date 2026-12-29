#ifndef PD_INTERNAL_H
#define PD_INTERNAL_H

#include "pied.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PD_MAX_PIXELS (1ull << 30)
#define PD_MAX_DIM (1u << 24)
#define PD_MAX_ANIM_PIXELS (1ull << 28)

#if defined(__GNUC__) || defined(__clang__)
#define PD_LIKELY(x) __builtin_expect(!!(x), 1)
#define PD_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define PD_INLINE static inline __attribute__((always_inline))
#else
#define PD_LIKELY(x) (x)
#define PD_UNLIKELY(x) (x)
#define PD_INLINE static inline
#endif

/* exact v / 255, rounded, for v up to 65535 */
PD_INLINE uint32_t pd_div255(uint32_t v) {
  return (v + 128 + ((v + 128) >> 8)) >> 8;
}

typedef struct pd_buf {
  uint8_t *p;
  size_t n, cap;
} pd_buf;

int pd_buf_grow(pd_buf *b, size_t extra);
void pd_buf_free(pd_buf *b);

PD_INLINE int pd_buf_put(pd_buf *b, const void *src, size_t n) {
  if (b->n + n > b->cap && pd_buf_grow(b, n)) return PD_ERR_NOMEM;
  if (n) memcpy(b->p + b->n, src, n);
  b->n += n;
  return PD_OK;
}
PD_INLINE int pd_buf_u8(pd_buf *b, uint8_t v) {
  if (b->n + 1 > b->cap && pd_buf_grow(b, 1)) return PD_ERR_NOMEM;
  b->p[b->n++] = v;
  return PD_OK;
}
PD_INLINE int pd_buf_be16(pd_buf *b, uint32_t v) {
  uint8_t t[2] = {(uint8_t)(v >> 8), (uint8_t)v};
  return pd_buf_put(b, t, 2);
}
PD_INLINE int pd_buf_be32(pd_buf *b, uint32_t v) {
  uint8_t t[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8),
                  (uint8_t)v};
  return pd_buf_put(b, t, 4);
}
PD_INLINE int pd_buf_le16(pd_buf *b, uint32_t v) {
  uint8_t t[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  return pd_buf_put(b, t, 2);
}
PD_INLINE int pd_buf_le32(pd_buf *b, uint32_t v) {
  uint8_t t[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                  (uint8_t)(v >> 24)};
  return pd_buf_put(b, t, 4);
}

PD_INLINE uint32_t pd_rd_be16(const uint8_t *p) {
  return (uint32_t)p[0] << 8 | p[1];
}
PD_INLINE uint32_t pd_rd_be32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
         p[3];
}
PD_INLINE uint32_t pd_rd_le16(const uint8_t *p) {
  return (uint32_t)p[1] << 8 | p[0];
}
PD_INLINE uint32_t pd_rd_le32(const uint8_t *p) {
  return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 |
         p[0];
}

int pd_image_alloc(pd_image *img, uint32_t w, uint32_t h, uint32_t channels,
                   uint32_t depth);
size_t pd_image_stride(const pd_image *img);
int pd_image_convert(const pd_image *src, uint32_t channels, uint32_t depth,
                     pd_image *dst);
int pd_image_set_icc(pd_image *img, const uint8_t *icc, size_t len);

typedef struct pd_image_info {
  int is_gray;      /* every pixel has r == g == b */
  int has_alpha;    /* some alpha sample below max */
  int binary_alpha; /* alpha only takes 0 and max */
  int depth8_exact; /* 16-bit image survives reduction to 8 bits */
  int ncolors;      /* distinct rgba colors, or 257 meaning "more" */
  uint32_t palette[256]; /* 0xAARRGGBB, valid when ncolors <= 256 */
} pd_image_info;

void pd_image_analyze(const pd_image *img, pd_image_info *info);

/* Appends a copy of an rgba canvas of the anim's size as a new frame. */
int pd_anim_push(pd_anim *a, const uint8_t *rgba, uint32_t duration);
/* One-frame anim that takes over img's pixels and icc. */
int pd_anim_from_image(pd_anim *a, pd_image *img);
/* *px gets frame i as 8-bit rgba; free dst after (it may hold a copy). */
int pd_anim_rgba(const pd_anim *a, uint32_t i, pd_image *dst,
                 const uint8_t **px);

/* pool.c: run fn(ctx, i) for i in [0, count) on up to `threads` threads */
typedef void (*pd_task_fn)(void *ctx, int index);
void pd_parallel_for(int count, int threads, pd_task_fn fn, void *ctx);

/* libm differs across platforms; these use plain arithmetic only */
double pd_log2(double x);
double pd_exp2(double x);
double pd_pow(double x, double y);
double pd_sin(double x);
double pd_cos(double x);
double pd_atan2(double y, double x);
double pd_sqrt(double x);
uint32_t pd_crc32(uint32_t crc, const uint8_t *p, size_t n);
uint32_t pd_adler32(uint32_t adler, const uint8_t *p, size_t n);
/* zlib != 0 expects/writes the 2-byte header and adler32 trailer. */
int pd_inflate(const uint8_t *src, size_t n, pd_buf *out, int zlib);
/* effort 0..9; 0 = stored blocks */
int pd_deflate(const uint8_t *src, size_t n, int effort, int zlib,
               pd_buf *out);
int pd_deflate_mt(const uint8_t *src, size_t n, int effort, int zlib,
                  int threads, pd_buf *out);

int pd_png_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_png_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_png_optimize(const uint8_t *d, size_t n, const pd_options *o,
                    pd_buf *out);
int pd_png_decode_anim(const uint8_t *d, size_t n, pd_anim *out);
int pd_png_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out);

int pd_jpeg_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_jpeg_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_jpeg_optimize(const uint8_t *d, size_t n, const pd_options *o,
                     pd_buf *out);

typedef struct pd_jpeg_params {
  int scale;     /* 1, 2, 4 or 8: decode at 1/scale size */
  int raw_cmyk;  /* 4 channels, 255 = no ink, instead of rgb */
  int truncated; /* out: data was missing or damaged */
  int cmyk;      /* out: pixels are cmyk */
} pd_jpeg_params;
int pd_jpeg_decode_ex(const uint8_t *d, size_t n, pd_jpeg_params *p,
                      pd_image *out);

/* resize.c */
typedef struct pd_window {
  double x, y, w, h; /* source area mapped onto the whole output */
  uint32_t fw, fh;   /* full output size */
  uint32_t x0, y0, cw, ch; /* part of the output to produce */
} pd_window;
int pd_resample(const pd_image *src, const pd_window *win, int kernel,
                int threads, pd_image *out);
int pd_image_crop(const pd_image *src, uint32_t x, uint32_t y, uint32_t w,
                  uint32_t h, pd_image *out);
int pd_image_orient(const pd_image *src, int orientation, pd_image *out);
int pd_image_opaque(const pd_image *img);

/* icc.c: converts to sRGB in place and drops the profile */
int pd_to_srgb(pd_image *img, int cmyk, int threads);

/* heif.c: size after rotation and crop */
int pd_heif_probe(const uint8_t *d, size_t n, pd_info *info);

/* raster.c: antialiased path filling */
typedef struct pd_edge {
  double x0, y0, x1, y1;
} pd_edge;
typedef struct pd_path {
  pd_edge *e;
  size_t n, cap;
  double x, y, sx, sy; /* pen and start of the subpath */
  int err;
} pd_path;
void pd_path_move(pd_path *p, double x, double y);
void pd_path_line(pd_path *p, double x, double y);
void pd_path_quad(pd_path *p, double x1, double y1, double x, double y);
void pd_path_cubic(pd_path *p, double x1, double y1, double x2, double y2,
                   double x, double y);
void pd_path_close(pd_path *p);
void pd_path_free(pd_path *p);
/* span(ctx, y, x, len, cov): cov holds 0..255 for len pixels from x */
typedef void (*pd_span_fn)(void *ctx, int y, int x, int len,
                           const uint8_t *cov);
int pd_path_fill(const pd_path *p, int w, int h, int evenodd, pd_span_fn fn,
                 void *ctx);

/* font.c */
typedef struct pd_font pd_font;
int pd_font_open(const uint8_t *d, size_t n, pd_font **out);
/* family may be NULL; the result is cached and never freed */
const pd_font *pd_font_system(const char *family, int bold, const char *text);
void pd_font_close(pd_font *f);
/* outlines text from (x, y) through matrix m; returns the advance */
double pd_font_text(const pd_font *f, const char *text, double size, double x,
                    double y, const double m[6], pd_path *out);

/* svg.c */
int pd_svg_probe(const uint8_t *d, size_t n, pd_info *info);
int pd_svg_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_svg_render(const uint8_t *d, size_t n, uint32_t w, uint32_t h,
                  pd_image *out);

/* quant.c: rgba copy using at most `colors` colors */
int pd_quantize(const pd_image *src, int colors, int quality, pd_image *out);
int pd_quantize_opaque(pd_image *im, int colors, int quality);

/* compose.c */
void pd_gravity_offset(int g, int64_t bw, int64_t bh, int64_t w, int64_t h,
                       int64_t *x, int64_t *y);
int pd_draw_overlay(pd_image *base, const pd_overlay *o, const pd_ops *ops);

int pd_gif_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_gif_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_gif_optimize(const uint8_t *d, size_t n, const pd_options *o,
                    pd_buf *out);
int pd_gif_decode_anim(const uint8_t *d, size_t n, pd_anim *out);
int pd_gif_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out);

int pd_webp_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_webp_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_webp_decode_anim(const uint8_t *d, size_t n, pd_anim *out);
int pd_webp_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out);
int pd_webp_optimize(const uint8_t *d, size_t n, const pd_options *o,
                     pd_buf *out);

int pd_bmp_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_bmp_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_tga_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_tga_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_pnm_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_pnm_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_qoi_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_qoi_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_tiff_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_tiff_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_ico_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_ico_encode(const pd_image *img, const pd_options *o, pd_buf *out);

int pd_heif_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_avif_encode(const pd_image *img, const pd_options *o, pd_buf *out);
int pd_icns_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_icns_encode(const pd_image *img, const pd_options *o, pd_buf *out);

int pd_jxl_decode(const uint8_t *d, size_t n, pd_image *out);

int pd_pied_decode(const uint8_t *d, size_t n, pd_image *out);
int pd_pied_encode(const pd_image *img, const pd_options *o, pd_buf *out);

#endif

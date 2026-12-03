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

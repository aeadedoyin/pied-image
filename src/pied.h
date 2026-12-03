#ifndef PD_H
#define PD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PD_VERSION "0.1.0"

typedef enum {
  PD_FMT_UNKNOWN = 0,
  PD_FMT_PNG,
  PD_FMT_JPEG,
  PD_FMT_GIF,
  PD_FMT_BMP,
  PD_FMT_TGA,
  PD_FMT_PNM,
  PD_FMT_QOI,
  PD_FMT_WEBP,
  PD_FMT_TIFF,
  PD_FMT_PIED,
  PD_FMT_ICO,
  PD_FMT_HEIF,
  PD_FMT_AVIF,
  PD_FMT_ICNS,
  PD_FMT_JXL,
  PD_FMT_COUNT
} pd_format;

enum {
  PD_OK = 0,
  PD_ERR_NOMEM = -1,
  PD_ERR_CORRUPT = -2,
  PD_ERR_UNSUPPORTED = -3,
  PD_ERR_ARG = -4,
  PD_ERR_IO = -5,
  PD_ERR_LIMIT = -6
};

/**
 * Decoded raster. Samples are interleaved, rows tightly packed.
 * depth 16 stores native-endian uint16 samples.
 */
typedef struct pd_image {
  uint32_t width, height;
  uint32_t channels; /* 1 gray, 2 gray+alpha, 3 rgb, 4 rgba */
  uint32_t depth;    /* 8 or 16 */
  uint8_t *pixels;
  uint8_t *icc;
  size_t icc_len;
} pd_image;

typedef struct pd_options {
  int quality;     /* 1..100 for lossy encoders, default 90 */
  int effort;      /* 0..9 compression effort, default 6 */
  int threads;     /* 0 = all cores */
  int lossless;    /* webp: 1 forces VP8L */
  int strip;       /* drop metadata (ICC, EXIF, text) */
  int progressive; /* jpeg: 0 auto (progressive), 1 on, -1 baseline */
  int subsample;   /* jpeg chroma: 0 auto, 444, 422, 420 */
} pd_options;

void pd_options_default(pd_options *opt);

pd_format pd_detect(const uint8_t *data, size_t len);
pd_format pd_format_from_name(const char *name);
const char *pd_format_name(pd_format fmt);
const char *pd_strerror(int err);

int pd_decode(const uint8_t *data, size_t len, pd_image *out);
int pd_encode(const pd_image *img, pd_format fmt, const pd_options *opt,
              uint8_t **out, size_t *out_len);

/**
 * Lossless recompression in the same format (PNG, JPEG, GIF, WEBP...).
 * Output is never larger than input: input is copied back when no gain.
 */
int pd_optimize(const uint8_t *data, size_t len, const pd_options *opt,
                uint8_t **out, size_t *out_len);

/** Decode any input, then encode as fmt. */
int pd_convert(const uint8_t *data, size_t len, pd_format fmt,
               const pd_options *opt, uint8_t **out, size_t *out_len);

/** One animation frame: a full canvas-sized image, shown for duration ms. */
typedef struct pd_frame {
  pd_image image;
  uint32_t duration;
} pd_frame;

/**
 * Animation as composited frames, each width x height.
 * loop is the total number of plays, 0 meaning forever.
 */
typedef struct pd_anim {
  uint32_t width, height;
  uint32_t loop;
  uint32_t count;
  pd_frame *frames;
  uint8_t *icc;
  size_t icc_len;
} pd_anim;

/** Decodes every frame; animated GIF, WEBP and PNG frames are 8-bit RGBA. */
int pd_decode_anim(const uint8_t *data, size_t len, pd_anim *out);

/** GIF, WEBP and PNG keep every frame; other formats get the first. */
int pd_encode_anim(const pd_anim *anim, pd_format fmt, const pd_options *opt,
                   uint8_t **out, size_t *out_len);

void pd_anim_free(pd_anim *anim);
void pd_image_free(pd_image *img);
void pd_free(void *p);
int pd_cpu_count(void);

#ifdef __cplusplus
}
#endif
#endif

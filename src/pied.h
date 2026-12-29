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
  PD_FMT_SVG,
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
  int subsample;   /* jpeg, avif chroma: 0 auto, 444, 422, 420 */
  int palette;     /* png: reduce to at most this many colors, 0 is lossless */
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

/** What the header says, read without decoding pixels. */
typedef struct pd_info {
  pd_format format;
  uint32_t width, height; /* as stored, before orientation */
  uint32_t channels, depth;
  uint32_t pages;  /* animation frames or tiff pages, at least 1 */
  int has_alpha;   /* the file can carry transparency */
  int has_icc;
  int orientation; /* exif 1..8; 1 when absent or already applied */
} pd_info;

int pd_probe(const uint8_t *data, size_t len, pd_info *out);

typedef enum {
  PD_FIT_COVER = 0, /* fill the box, crop the overflow */
  PD_FIT_CONTAIN,   /* fit in the box, pad with background */
  PD_FIT_FILL,      /* stretch to the box */
  PD_FIT_INSIDE,    /* largest size within the box */
  PD_FIT_OUTSIDE    /* smallest size covering the box */
} pd_fit;

typedef enum {
  PD_GRAVITY_CENTER = 0,
  PD_GRAVITY_NORTH,
  PD_GRAVITY_NORTHEAST,
  PD_GRAVITY_EAST,
  PD_GRAVITY_SOUTHEAST,
  PD_GRAVITY_SOUTH,
  PD_GRAVITY_SOUTHWEST,
  PD_GRAVITY_WEST,
  PD_GRAVITY_NORTHWEST
} pd_gravity;

typedef enum {
  PD_KERNEL_LANCZOS3 = 0,
  PD_KERNEL_LANCZOS2,
  PD_KERNEL_MITCHELL,
  PD_KERNEL_CUBIC,
  PD_KERNEL_LINEAR,
  PD_KERNEL_NEAREST
} pd_kernel;

typedef enum {
  PD_ALPHA_KEEP = 0,
  PD_ALPHA_ADD,
  PD_ALPHA_DROP
} pd_alpha;

typedef struct pd_rect {
  uint32_t x, y, width, height;
} pd_rect;

/**
 * Encoded bytes or a decoded image drawn over the frame. With centers set,
 * it is scaled, rotated clockwise and stamped at each (x, y) frame pixel.
 */
typedef struct pd_overlay {
  const uint8_t *data;
  size_t len;
  const pd_image *image; /* used when data is NULL */
  double opacity;        /* 0..1 */
  int gravity;
  int placed; /* use left and top instead of gravity */
  int32_t left, top;
  const double *centers; /* x0, y0, x1, y1, ... */
  uint32_t ncenters;
  double width, height, rotate;
} pd_overlay;

/** Applied in field order. Zeroed means "decode, convert to sRGB". */
typedef struct pd_ops {
  int auto_orient;
  pd_rect crop; /* before resize; zero width means none */
  uint32_t width, height; /* 0 follows the other side */
  int fit, gravity, kernel;
  int no_enlarge, no_reduce;
  uint8_t background[4];
  pd_rect extract; /* after resize */
  const pd_overlay *overlays;
  uint32_t noverlays;
  int alpha;
  int rgb8;     /* always return 8-bit rgb or rgba */
  int keep_icc; /* skip the conversion to sRGB */
  int strict;   /* reject truncated jpeg instead of filling with gray */
  int threads;
  uint64_t max_pixels; /* reject larger inputs; 0 for the built-in limit */
} pd_ops;

int pd_render(const uint8_t *data, size_t len, const pd_ops *ops,
              pd_image *out);
int pd_render_image(const pd_image *img, const pd_ops *ops, pd_image *out);

typedef struct pd_text {
  const char *text; /* utf-8, one line */
  const uint8_t *font; /* truetype bytes; NULL finds a system font */
  size_t font_len;
  const char *family; /* system font hint: sans, serif or mono */
  int bold;
  double size; /* pixels per em */
  uint8_t color[4];
} pd_text;

/** RGBA image cropped to the drawn ink. */
int pd_draw_text(const pd_text *text, pd_image *out);

/** Caps threads for every later call in the process; 0 means all cores. */
void pd_set_concurrency(int threads);

/** Lets language bindings check their struct layouts in tests. */
size_t pd_struct_size(int which);

void pd_anim_free(pd_anim *anim);
void pd_image_free(pd_image *img);
void pd_free(void *p);
int pd_cpu_count(void);

#ifdef __cplusplus
}
#endif
#endif

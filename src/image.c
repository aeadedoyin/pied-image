#include "internal.h"

int pd_buf_grow(pd_buf *b, size_t extra) {
  size_t need = b->n + extra;
  if (need < b->n) return PD_ERR_NOMEM;
  size_t cap = b->cap ? b->cap : 256;
  while (cap < need) {
    if (cap > SIZE_MAX / 2) return PD_ERR_NOMEM;
    cap *= 2;
  }
  uint8_t *p = (uint8_t *)realloc(b->p, cap);
  if (!p) return PD_ERR_NOMEM;
  b->p = p;
  b->cap = cap;
  return PD_OK;
}

void pd_buf_free(pd_buf *b) {
  free(b->p);
  b->p = NULL;
  b->n = b->cap = 0;
}

void pd_free(void *p) { free(p); }

void pd_image_free(pd_image *img) {
  if (!img) return;
  free(img->pixels);
  free(img->icc);
  memset(img, 0, sizeof(*img));
}

void pd_anim_free(pd_anim *a) {
  if (!a) return;
  for (uint32_t i = 0; i < a->count; i++) pd_image_free(&a->frames[i].image);
  free(a->frames);
  free(a->icc);
  memset(a, 0, sizeof(*a));
}

int pd_anim_push(pd_anim *a, const uint8_t *rgba, uint32_t duration) {
  size_t npix = (size_t)a->width * a->height;
  if ((uint64_t)npix * (a->count + 1) > PD_MAX_ANIM_PIXELS)
    return PD_ERR_LIMIT;
  uint32_t c = a->count;
  if (!c || (c >= 4 && !(c & (c - 1)))) {
    size_t cap = c ? (size_t)c * 2 : 4;
    pd_frame *f = (pd_frame *)realloc(a->frames, cap * sizeof(pd_frame));
    if (!f) return PD_ERR_NOMEM;
    a->frames = f;
  }
  pd_frame *f = &a->frames[a->count];
  memset(f, 0, sizeof(*f));
  int err = pd_image_alloc(&f->image, a->width, a->height, 4, 8);
  if (err) return err;
  memcpy(f->image.pixels, rgba, npix * 4);
  f->duration = duration;
  a->count++;
  return PD_OK;
}

int pd_anim_from_image(pd_anim *a, pd_image *img) {
  memset(a, 0, sizeof(*a));
  a->frames = (pd_frame *)calloc(1, sizeof(pd_frame));
  if (!a->frames) {
    pd_image_free(img);
    return PD_ERR_NOMEM;
  }
  a->count = 1;
  a->width = img->width;
  a->height = img->height;
  a->icc = img->icc;
  a->icc_len = img->icc_len;
  img->icc = NULL;
  img->icc_len = 0;
  a->frames[0].image = *img;
  memset(img, 0, sizeof(*img));
  return PD_OK;
}

int pd_anim_rgba(const pd_anim *a, uint32_t i, pd_image *dst,
                 const uint8_t **px) {
  const pd_image *img = &a->frames[i].image;
  memset(dst, 0, sizeof(*dst));
  if (!img->pixels || img->width != a->width || img->height != a->height)
    return PD_ERR_ARG;
  if (img->channels == 4 && img->depth == 8) {
    *px = img->pixels;
    return PD_OK;
  }
  int err = pd_image_convert(img, 4, 8, dst);
  *px = dst->pixels;
  return err;
}

size_t pd_image_stride(const pd_image *img) {
  return (size_t)img->width * img->channels * (img->depth / 8);
}

int pd_image_alloc(pd_image *img, uint32_t w, uint32_t h, uint32_t channels,
                   uint32_t depth) {
  memset(img, 0, sizeof(*img));
  if (!w || !h || channels < 1 || channels > 4 || (depth != 8 && depth != 16))
    return PD_ERR_ARG;
  if (w > PD_MAX_DIM || h > PD_MAX_DIM ||
      (uint64_t)w * h > PD_MAX_PIXELS)
    return PD_ERR_LIMIT;
  size_t sz = (size_t)w * h * channels * (depth / 8);
  img->pixels = (uint8_t *)malloc(sz);
  if (!img->pixels) return PD_ERR_NOMEM;
  img->width = w;
  img->height = h;
  img->channels = channels;
  img->depth = depth;
  return PD_OK;
}

int pd_image_set_icc(pd_image *img, const uint8_t *icc, size_t len) {
  free(img->icc);
  img->icc = NULL;
  img->icc_len = 0;
  if (!len) return PD_OK;
  img->icc = (uint8_t *)malloc(len);
  if (!img->icc) return PD_ERR_NOMEM;
  memcpy(img->icc, icc, len);
  img->icc_len = len;
  return PD_OK;
}

static inline uint32_t to8(uint32_t v) { return (v * 255u + 32895u) >> 16; }

int pd_image_convert(const pd_image *src, uint32_t channels, uint32_t depth,
                     pd_image *dst) {
  int err = pd_image_alloc(dst, src->width, src->height, channels, depth);
  if (err) return err;
  if (src->icc_len && (err = pd_image_set_icc(dst, src->icc, src->icc_len))) {
    pd_image_free(dst);
    return err;
  }
  size_t npix = (size_t)src->width * src->height;
  uint32_t sc = src->channels, dc = channels;
  uint32_t smax = src->depth == 16 ? 65535u : 255u;
  uint32_t dmax = depth == 16 ? 65535u : 255u;
  const uint8_t *s8 = src->pixels;
  const uint16_t *s16 = (const uint16_t *)src->pixels;
  uint8_t *d8 = dst->pixels;
  uint16_t *d16 = (uint16_t *)dst->pixels;

  if (sc == dc && src->depth == depth) {
    memcpy(dst->pixels, src->pixels, npix * sc * (depth / 8));
    return PD_OK;
  }
  for (size_t i = 0; i < npix; i++) {
    uint32_t r, g, b, a;
    const size_t o = i * sc;
    uint32_t v[4] = {0, 0, 0, 0};
    for (uint32_t c = 0; c < sc; c++)
      v[c] = src->depth == 16 ? s16[o + c] : s8[o + c];
    if (sc <= 2) {
      r = g = b = v[0];
      a = sc == 2 ? v[1] : smax;
    } else {
      r = v[0];
      g = v[1];
      b = v[2];
      a = sc == 4 ? v[3] : smax;
    }
    if (smax != dmax) {
      if (dmax == 255) {
        r = to8(r); g = to8(g); b = to8(b); a = to8(a);
      } else {
        r *= 257; g *= 257; b *= 257; a *= 257;
      }
    }
    uint32_t out[4];
    if (dc <= 2) {
      uint32_t y = (r == g && g == b)
                       ? r
                       : (uint32_t)((r * 19595u + g * 38470u + b * 7471u +
                                     32768u) >> 16);
      if (dmax == 65535)
        y = (uint32_t)(((uint64_t)r * 19595u + (uint64_t)g * 38470u +
                        (uint64_t)b * 7471u + 32768u) >> 16);
      out[0] = y;
      out[1] = a;
    } else {
      out[0] = r;
      out[1] = g;
      out[2] = b;
      out[3] = a;
    }
    const size_t q = i * dc;
    for (uint32_t c = 0; c < dc; c++) {
      if (depth == 16)
        d16[q + c] = (uint16_t)out[c];
      else
        d8[q + c] = (uint8_t)out[c];
    }
  }
  return PD_OK;
}

typedef struct {
  uint32_t keys[1024];
  uint8_t used[1024];
  int n;
} color_set;

static int cs_add(color_set *s, uint32_t c) {
  uint32_t h = (c * 2654435761u) >> 22;
  while (s->used[h]) {
    if (s->keys[h] == c) return 0;
    h = (h + 1) & 1023;
  }
  if (s->n >= 256) return -1;
  s->used[h] = 1;
  s->keys[h] = c;
  s->n++;
  return 1;
}

void pd_image_analyze(const pd_image *img, pd_image_info *info) {
  memset(info, 0, sizeof(*info));
  const size_t npix = (size_t)img->width * img->height;
  const uint32_t ch = img->channels;
  const uint32_t max = img->depth == 16 ? 65535u : 255u;
  int gray = 1, alpha = 0, binary = 1, exact8 = 1, overflow = 0;
  color_set *cs = (color_set *)calloc(1, sizeof(color_set));
  if (!cs) overflow = 1;

  for (size_t i = 0; i < npix; i++) {
    uint32_t v[4] = {0, 0, 0, max};
    for (uint32_t c = 0; c < ch; c++) {
      v[c] = img->depth == 16 ? ((const uint16_t *)img->pixels)[i * ch + c]
                              : img->pixels[i * ch + c];
      if (img->depth == 16 && (v[c] >> 8) != (v[c] & 255)) exact8 = 0;
    }
    uint32_t r, g, b, a;
    if (ch <= 2) {
      r = g = b = v[0];
      a = ch == 2 ? v[1] : max;
    } else {
      r = v[0]; g = v[1]; b = v[2];
      a = ch == 4 ? v[3] : max;
      if (r != g || g != b) gray = 0;
    }
    if (a != max) {
      alpha = 1;
      if (a != 0) binary = 0;
    }
    if (!overflow) {
      uint32_t key;
      if (img->depth == 16) {
        if (!exact8) {
          overflow = 1;
          continue;
        }
        key = (a >> 8) << 24 | (r >> 8) << 16 | (g >> 8) << 8 | (b >> 8);
      } else {
        key = a << 24 | r << 16 | g << 8 | b;
      }
      if (cs_add(cs, key) < 0) overflow = 1;
    }
  }
  info->is_gray = gray;
  info->has_alpha = alpha;
  info->binary_alpha = alpha && binary;
  info->depth8_exact = img->depth == 8 ? 1 : exact8;
  if (overflow || !cs) {
    info->ncolors = 257;
  } else {
    int k = 0;
    for (int i = 0; i < 1024; i++)
      if (cs->used[i]) info->palette[k++] = cs->keys[i];
    info->ncolors = k;
  }
  free(cs);
}

double pd_log2(double x) {
  if (!(x > 0)) return x == 0 ? -1e308 : 0;
  uint64_t b;
  memcpy(&b, &x, 8);
  int e = (int)((b >> 52) & 0x7ff);
  if (!e) {
    x *= 4503599627370496.0;
    memcpy(&b, &x, 8);
    e = (int)((b >> 52) & 0x7ff) - 52;
  }
  e -= 1023;
  b = (b & 0x000fffffffffffffull) | 0x3ff0000000000000ull;
  double m;
  memcpy(&m, &b, 8);
  if (m > 1.4142135623730951) {
    m *= 0.5;
    e++;
  }
  double t = (m - 1) / (m + 1), t2 = t * t, p = 1.0 / 21;
  for (int k = 19; k >= 1; k -= 2) p = p * t2 + 1.0 / k;
  return e + 2 * t * p * 1.4426950408889634;
}

double pd_exp2(double x) {
  if (x > 1023) x = 1023;
  if (x < -1022) return 0;
  double i = (double)(int64_t)(x < 0 ? x - 0.5 : x + 0.5);
  double f = (x - i) * 0.6931471805599453, p = 1;
  for (int k = 16; k >= 1; k--) p = 1 + p * f / k;
  uint64_t b = (uint64_t)((int64_t)i + 1023) << 52;
  double s;
  memcpy(&s, &b, 8);
  return p * s;
}

double pd_pow(double x, double y) {
  if (x <= 0) return x == 0 ? 0 : 1;
  return pd_exp2(y * pd_log2(x));
}

double pd_sqrt(double x) { return x > 0 ? __builtin_sqrt(x) : 0; }

double pd_sin(double x) {
  const double tau = 6.283185307179586;
  double k = x / tau;
  if (!(k > -1e9 && k < 1e9)) return 0;
  x -= tau * (double)(int64_t)(k < 0 ? k - 0.5 : k + 0.5);
  if (x > tau / 4) x = tau / 2 - x;
  if (x < -tau / 4) x = -tau / 2 - x;
  double t = 1;
  for (int i = 21; i >= 3; i -= 2) t = 1 - x * x * t / (i * (i - 1));
  return x * t;
}

double pd_cos(double x) { return pd_sin(x + 1.5707963267948966); }

double pd_atan2(double y, double x) {
  if (x == 0 && y == 0) return 0;
  double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
  int swap = ay > ax;
  double t = swap ? ax / ay : ay / ax;
  /* two half-angle steps bring t below 0.2 so the series converges */
  t = t / (1 + pd_sqrt(1 + t * t));
  t = t / (1 + pd_sqrt(1 + t * t));
  double s = 0;
  for (int i = 23; i >= 1; i -= 2) s = 1.0 / i - t * t * s;
  double a = 4 * t * s;
  if (swap) a = 1.5707963267948966 - a;
  if (x < 0) a = 3.141592653589793 - a;
  return y < 0 ? -a : a;
}

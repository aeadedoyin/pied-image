#include "internal.h"
#include <stdatomic.h>

/* gcc 12 -O2 leaves the tap loops scalar */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O3")
#endif

#define CBITS 14
#define MIDBITS 6

typedef struct {
  int n; /* taps per output sample */
  int *start;
  int16_t *c;
} taps_t;

static double sinc(double x) {
  if (x == 0) return 1;
  x *= 3.141592653589793;
  return pd_sin(x) / x;
}

static double bicubic(double x, double b, double c) {
  double x2 = x * x, x3 = x2 * x;
  if (x < 1)
    return ((12 - 9 * b - 6 * c) * x3 + (-18 + 12 * b + 6 * c) * x2 + 6 -
            2 * b) / 6;
  if (x < 2)
    return ((-b - 6 * c) * x3 + (6 * b + 30 * c) * x2 +
            (-12 * b - 48 * c) * x + 8 * b + 24 * c) / 6;
  return 0;
}

static double kernel_at(int k, double x) {
  if (x < 0) x = -x;
  switch (k) {
  case PD_KERNEL_LANCZOS2: return x < 2 ? sinc(x) * sinc(x / 2) : 0;
  case PD_KERNEL_MITCHELL: return bicubic(x, 1.0 / 3, 1.0 / 3);
  case PD_KERNEL_CUBIC: return bicubic(x, 0, 0.5);
  case PD_KERNEL_LINEAR: return x < 1 ? 1 - x : 0;
  default: return x < 3 ? sinc(x) * sinc(x / 3) : 0;
  }
}

static void taps_free(taps_t *t) {
  free(t->start);
  free(t->c);
  memset(t, 0, sizeof(*t));
}

static int floor_int(double v) {
  int i = (int)v;
  return i > v ? i - 1 : i;
}

/* output samples [o0, o0 + on) of `full` spread over [pos, pos + len) */
static int taps_make(taps_t *t, int kernel, double pos, double len,
                     uint32_t full, uint32_t o0, uint32_t on, int limit) {
  static const double radius[] = {3, 2, 2, 2, 1, 0.5};
  double ratio = len / full, scale = ratio > 1 ? ratio : 1;
  double sup = radius[kernel] * scale;
  int nearest = kernel == PD_KERNEL_NEAREST;
  int n = nearest ? 1 : (int)(2 * sup) + 2;
  if (n > limit) n = limit;
  n = (n + 7) & ~7;
  memset(t, 0, sizeof(*t));
  t->n = n;
  t->start = (int *)malloc(on * sizeof(int));
  t->c = (int16_t *)calloc((size_t)on * (size_t)n, sizeof(int16_t));
  double *w = (double *)malloc((size_t)n * sizeof(double));
  if (!t->start || !t->c || !w) {
    free(w);
    taps_free(t);
    return PD_ERR_NOMEM;
  }
  for (uint32_t i = 0; i < on; i++) {
    double mid = pos + (o0 + i + 0.5) * ratio;
    int16_t *c = t->c + (size_t)i * (size_t)n;
    int lo = nearest ? floor_int(mid) : floor_int(mid - sup + 0.5);
    int hi = nearest ? lo : floor_int(mid + sup - 0.5) + 1;
    int s = lo < 0 ? 0 : lo;
    if (s > limit - n) s = limit - n;
    if (s < 0) s = 0;
    t->start[i] = s;
    double sum = 0;
    for (int k = 0; k < n; k++) w[k] = 0;
    for (int j = lo; j <= hi; j++) {
      double v = nearest ? 1 : kernel_at(kernel, (j + 0.5 - mid) / scale);
      int at = j < 0 ? 0 : j >= limit ? limit - 1 : j;
      if (at - s < 0 || at - s >= n) continue;
      w[at - s] += v;
      sum += v;
    }
    int left = 1 << CBITS, big = 0;
    for (int k = 0; k < n; k++) {
      double v = w[k] / sum * (1 << CBITS);
      int q = (int)(v < 0 ? v - 0.5 : v + 0.5);
      c[k] = (int16_t)q;
      left -= q;
      if (w[k] > w[big]) big = k;
    }
    c[big] = (int16_t)(c[big] + left);
  }
  free(w);
  return PD_OK;
}

typedef struct {
  const pd_image *src;
  pd_image *dst;
  taps_t h, v;
  int band, wide, alpha;
  uint32_t pad_w; /* source row samples kept past the edge for the taps */
  atomic_int err;
} rs_ctx;

/* interleaved source row to int16 planes */
static void load8(const uint8_t *s, uint32_t w, uint32_t ch, int16_t *p,
                  size_t stride) {
  if (ch == 3) {
    int16_t *a = p, *b = p + stride, *c = p + 2 * stride;
    for (uint32_t x = 0; x < w; x++) {
      a[x] = s[3 * x];
      b[x] = s[3 * x + 1];
      c[x] = s[3 * x + 2];
    }
    return;
  }
  for (uint32_t k = 0; k < ch; k++)
    for (uint32_t x = 0; x < w; x++) p[k * stride + x] = s[x * ch + k];
}

/* 16-bit planes, colour premultiplied by alpha */
static void load_wide(const rs_ctx *r, const uint8_t *row, int32_t *p,
                      size_t stride) {
  const pd_image *im = r->src;
  uint32_t ch = im->channels, w = im->width, nc = r->alpha ? ch - 1 : ch;
  const uint16_t *s16 = (const uint16_t *)(const void *)row;
  int deep = im->depth == 16;
  for (uint32_t x = 0; x < w; x++) {
    const size_t o = (size_t)x * ch;
    uint32_t a = 65535;
    if (r->alpha) {
      a = deep ? s16[o + nc] : row[o + nc] * 257u;
      p[nc * stride + x] = (int32_t)a;
    }
    for (uint32_t k = 0; k < nc; k++) {
      uint32_t v = deep ? s16[o + k] : row[o + k] * 257u;
      if (a != 65535)
        v = (uint32_t)(((uint64_t)v * a + 32767) / 65535);
      p[k * stride + x] = (int32_t)v;
    }
  }
}

PD_INLINE int32_t dot8(const int16_t *s, const int16_t *c, int n) {
  int32_t a = 0;
  for (int k = 0; k < n; k += 8)
    for (int j = 0; j < 8; j++) a += s[k + j] * c[k + j];
  return a;
}

static void hpass8(const taps_t *t, const int16_t *s, int16_t *d, uint32_t w) {
  const int sh = CBITS - MIDBITS, n = t->n;
  for (uint32_t x = 0; x < w; x++) {
    int32_t a = dot8(s + t->start[x], t->c + (size_t)x * (size_t)n, n);
    a = (a + (1 << (sh - 1))) >> sh;
    d[x] = (int16_t)(a > 32767 ? 32767 : a);
  }
}

static void hpass_wide(const taps_t *t, const int32_t *s, int32_t *d,
                       uint32_t w) {
  const int sh = CBITS - MIDBITS, n = t->n;
  for (uint32_t x = 0; x < w; x++) {
    const int32_t *q = s + t->start[x];
    const int16_t *c = t->c + (size_t)x * (size_t)n;
    int64_t a = 0;
    for (int k = 0; k < n; k++) a += (int64_t)q[k] * c[k];
    d[x] = (int32_t)((a + (1 << (sh - 1))) >> sh);
  }
}

static void vpass8(const int16_t *rows, size_t stride, const int16_t *c, int n,
                   int32_t *acc, size_t w) {
  memset(acc, 0, w * sizeof(int32_t));
  for (int k = 0; k < n; k += 4) {
    const int16_t *a = rows + (size_t)k * stride, *b = a + stride;
    const int16_t *e = b + stride, *f = e + stride;
    int c0 = c[k], c1 = c[k + 1], c2 = c[k + 2], c3 = c[k + 3];
    if (!(c0 | c1 | c2 | c3)) continue;
    for (size_t x = 0; x < w; x++)
      acc[x] += a[x] * c0 + b[x] * c1 + e[x] * c2 + f[x] * c3;
  }
}

static void vpass_wide(const int32_t *rows, size_t stride, const int16_t *c,
                       int n, int64_t *acc, size_t w) {
  memset(acc, 0, w * sizeof(int64_t));
  for (int k = 0; k < n; k++) {
    if (!c[k]) continue;
    const int32_t *a = rows + (size_t)k * stride;
    for (size_t x = 0; x < w; x++) acc[x] += (int64_t)a[x] * c[k];
  }
}

static void store8(const int32_t *acc, uint32_t w, uint32_t ch, uint8_t *d) {
  const int sh = CBITS + MIDBITS;
  for (uint32_t k = 0; k < ch; k++) {
    const int32_t *a = acc + (size_t)k * w;
    for (uint32_t x = 0; x < w; x++) {
      int32_t v = (a[x] + (1 << (sh - 1))) >> sh;
      d[x * ch + k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
  }
}

static void store_wide(const rs_ctx *r, const int64_t *acc, uint8_t *row) {
  const int sh = CBITS + MIDBITS;
  uint32_t ch = r->dst->channels, w = r->dst->width;
  uint32_t nc = r->alpha ? ch - 1 : ch;
  uint16_t *d16 = (uint16_t *)(void *)row;
  int deep = r->dst->depth == 16;
  for (uint32_t x = 0; x < w; x++) {
    int64_t a = 65535;
    if (r->alpha) {
      a = (acc[(size_t)nc * w + x] + (1 << (sh - 1))) >> sh;
      a = a < 0 ? 0 : a > 65535 ? 65535 : a;
    }
    for (uint32_t k = 0; k < ch; k++) {
      int64_t v = (acc[(size_t)k * w + x] + (1 << (sh - 1))) >> sh;
      if (k == nc) v = a;
      else if (a == 0) v = 0;
      else if (a != 65535) v = (v < 0 ? 0 : v * 65535 + a / 2) / a;
      v = v < 0 ? 0 : v > 65535 ? 65535 : v;
      if (deep) d16[x * ch + k] = (uint16_t)v;
      else row[x * ch + k] = (uint8_t)((v * 255 + 32895) >> 16);
    }
  }
}

static void band_task(void *ctx, int i) {
  rs_ctx *r = (rs_ctx *)ctx;
  const pd_image *s = r->src;
  pd_image *d = r->dst;
  uint32_t y0 = (uint32_t)i * (uint32_t)r->band, y1 = y0 + (uint32_t)r->band;
  if (y1 > d->height) y1 = d->height;
  uint32_t ch = s->channels, dw = d->width;
  int lo = r->v.start[y0], hi = r->v.start[y1 - 1] + r->v.n;
  size_t el = r->wide ? 4 : 2, sw = (size_t)s->width + r->pad_w;
  size_t span = (size_t)dw * ch, nrows = (size_t)(hi - lo);
  uint8_t *line = (uint8_t *)calloc(sw * ch, el);
  uint8_t *mid = (uint8_t *)calloc(span * nrows, el);
  void *acc = malloc(span * (r->wide ? 8 : 4));
  if (!line || !mid || !acc) {
    atomic_store(&r->err, PD_ERR_NOMEM);
    goto done;
  }
  size_t ss = pd_image_stride(s), ds = pd_image_stride(d);
  for (int y = lo; y < hi && y < (int)s->height; y++) {
    const uint8_t *row = s->pixels + (size_t)y * ss;
    uint8_t *out = mid + (size_t)(y - lo) * span * el;
    if (r->wide) load_wide(r, row, (int32_t *)(void *)line, sw);
    else load8(row, s->width, ch, (int16_t *)(void *)line, sw);
    for (uint32_t k = 0; k < ch; k++) {
      uint8_t *in = line + (size_t)k * sw * el, *o = out + (size_t)k * dw * el;
      if (r->wide)
        hpass_wide(&r->h, (int32_t *)(void *)in, (int32_t *)(void *)o, dw);
      else
        hpass8(&r->h, (int16_t *)(void *)in, (int16_t *)(void *)o, dw);
    }
  }
  for (uint32_t y = y0; y < y1; y++) {
    const int16_t *c = r->v.c + (size_t)y * (size_t)r->v.n;
    const uint8_t *rows = mid + (size_t)(r->v.start[y] - lo) * span * el;
    uint8_t *o = d->pixels + (size_t)y * ds;
    if (r->wide) {
      vpass_wide((const int32_t *)(const void *)rows, span, c, r->v.n,
                 (int64_t *)acc, span);
      store_wide(r, (int64_t *)acc, o);
    } else {
      vpass8((const int16_t *)(const void *)rows, span, c, r->v.n,
             (int32_t *)acc, span);
      store8((int32_t *)acc, dw, ch, o);
    }
  }
done:
  free(line);
  free(mid);
  free(acc);
}

int pd_image_opaque(const pd_image *img) {
  if (img->channels != 2 && img->channels != 4) return 1;
  size_t n = (size_t)img->width * img->height, ch = img->channels;
  if (img->depth == 16) {
    const uint16_t *p = (const uint16_t *)(const void *)img->pixels;
    for (size_t i = 0; i < n; i++)
      if (p[i * ch + ch - 1] != 65535) return 0;
  } else {
    for (size_t i = 0; i < n; i++)
      if (img->pixels[i * ch + ch - 1] != 255) return 0;
  }
  return 1;
}

int pd_image_crop(const pd_image *src, uint32_t x, uint32_t y, uint32_t w,
                  uint32_t h, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (!w || !h || x > src->width || w > src->width - x || y > src->height ||
      h > src->height - y)
    return PD_ERR_ARG;
  int err = pd_image_alloc(out, w, h, src->channels, src->depth);
  if (!err && src->icc_len) err = pd_image_set_icc(out, src->icc, src->icc_len);
  if (err) {
    pd_image_free(out);
    return err;
  }
  size_t px = src->channels * (src->depth / 8), ss = pd_image_stride(src);
  for (uint32_t r = 0; r < h; r++)
    memcpy(out->pixels + (size_t)r * w * px,
           src->pixels + (size_t)(y + r) * ss + x * px, w * px);
  return PD_OK;
}

int pd_resample(const pd_image *src, const pd_window *win, int kernel,
                int threads, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (kernel < 0 || kernel > PD_KERNEL_NEAREST || !win->cw || !win->ch ||
      !(win->w > 0) || !(win->h > 0) || win->cw > win->fw ||
      win->x0 > win->fw - win->cw || win->ch > win->fh ||
      win->y0 > win->fh - win->ch)
    return PD_ERR_ARG;
  if (win->x == 0 && win->y == 0 && win->w == win->fw && win->h == win->fh &&
      win->fw == src->width && win->fh == src->height)
    return pd_image_crop(src, win->x0, win->y0, win->cw, win->ch, out);
  rs_ctx r;
  memset(&r, 0, sizeof(r));
  r.src = src;
  r.dst = out;
  r.alpha = (src->channels == 2 || src->channels == 4) && !pd_image_opaque(src);
  r.wide = r.alpha || src->depth == 16;
  int err = pd_image_alloc(out, win->cw, win->ch, src->channels, src->depth);
  if (!err && src->icc_len) err = pd_image_set_icc(out, src->icc, src->icc_len);
  if (!err)
    err = taps_make(&r.h, kernel, win->x, win->w, win->fw, win->x0, win->cw,
                    (int)src->width);
  if (!err)
    err = taps_make(&r.v, kernel, win->y, win->h, win->fh, win->y0, win->ch,
                    (int)src->height);
  if (!err) {
    r.pad_w = (uint32_t)r.h.n;
    double ratio = win->h / win->fh;
    r.band = 64 + (int)(ratio < 1 ? 0 : 16);
    atomic_init(&r.err, 0);
    pd_parallel_for((int)((win->ch + (uint32_t)r.band - 1) / (uint32_t)r.band),
                    threads, band_task, &r);
    err = atomic_load(&r.err);
  }
  taps_free(&r.h);
  taps_free(&r.v);
  if (err) pd_image_free(out);
  return err;
}

int pd_image_orient(const pd_image *src, int o, pd_image *out) {
  int swap = o >= 5, fx = o == 2 || o == 3 || o == 7 || o == 8;
  int fy = o == 3 || o == 4 || o == 6 || o == 7;
  uint32_t w = swap ? src->height : src->width;
  uint32_t h = swap ? src->width : src->height;
  int err = pd_image_alloc(out, w, h, src->channels, src->depth);
  if (!err && src->icc_len) err = pd_image_set_icc(out, src->icc, src->icc_len);
  if (err) {
    pd_image_free(out);
    return err;
  }
  size_t px = src->channels * (src->depth / 8), ss = pd_image_stride(src);
  enum { B = 32 };
  for (uint32_t by = 0; by < h; by += B)
    for (uint32_t bx = 0; bx < w; bx += B)
      for (uint32_t y = by; y < h && y < by + B; y++)
        for (uint32_t x = bx; x < w && x < bx + B; x++) {
          uint32_t sx = swap ? y : x, sy = swap ? x : y;
          if (fx) sx = src->width - 1 - sx;
          if (fy) sy = src->height - 1 - sy;
          const uint8_t *s = src->pixels + (size_t)sy * ss + sx * px;
          uint8_t *d = out->pixels + ((size_t)y * w + x) * px;
          for (size_t k = 0; k < px; k++) d[k] = s[k];
        }
  return PD_OK;
}

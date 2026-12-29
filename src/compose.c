#include "internal.h"

/* straight source with alpha a (0..255) over one base pixel */
PD_INLINE void over(uint8_t *d, uint32_t ch, const uint8_t *s, uint32_t a) {
  if (!a) return;
  if (ch == 3 || d[3] == 255) {
    for (int k = 0; k < 3; k++)
      d[k] = (uint8_t)pd_div255(s[k] * a + d[k] * (255 - a));
    return;
  }
  uint32_t da = d[3], oa = a * 255 + da * (255 - a);
  for (int k = 0; k < 3; k++)
    d[k] = (uint8_t)((s[k] * a * 255 + d[k] * da * (255 - a) + oa / 2) / oa);
  d[3] = (uint8_t)pd_div255(oa);
}

typedef struct {
  pd_image *base;
  const pd_image *mark; /* rgba, premultiplied when rotated */
  const double *at;
  uint32_t n;
  int64_t left, top;
  uint32_t op; /* 0..256 */
  double cs, sn;
} draw_t;

#define BAND 64

static void plain_band(const draw_t *t, uint32_t y0, uint32_t y1, int64_t left,
                       int64_t top) {
  const pd_image *m = t->mark;
  pd_image *b = t->base;
  int64_t x0 = left < 0 ? 0 : left, x1 = left + m->width;
  if (x1 > b->width) x1 = b->width;
  for (int64_t y = y0; y < y1; y++) {
    if (y < top || y >= top + m->height || x1 <= x0) continue;
    const uint8_t *s = m->pixels + ((size_t)(y - top) * m->width +
                                    (size_t)(x0 - left)) * 4;
    uint8_t *d = b->pixels + ((size_t)y * b->width + (size_t)x0) * b->channels;
    for (int64_t x = x0; x < x1; x++, s += 4, d += b->channels)
      over(d, b->channels, s, (s[3] * t->op + 128) >> 8);
  }
}

static double dabs(double v) { return v < 0 ? -v : v; }

static void rotated_band(const draw_t *t, uint32_t y0, uint32_t y1, double cx,
                         double cy) {
  const pd_image *m = t->mark;
  pd_image *b = t->base;
  int mw = (int)m->width, mh = (int)m->height;
  double hw = mw / 2.0, hh = mh / 2.0;
  double ex = dabs(t->cs) * hw + dabs(t->sn) * hh + 1;
  double ey = dabs(t->sn) * hw + dabs(t->cs) * hh + 1;
  if (cx + ex < 0 || cx - ex > b->width || cy + ey < y0 || cy - ey > y1) return;
  int bx0 = cx - ex < 0 ? 0 : (int)(cx - ex);
  int bx1 = cx + ex > b->width ? (int)b->width : (int)(cx + ex);
  if (cy - ey > y0) y0 = (uint32_t)(cy - ey);
  if (cy + ey < y1) y1 = (uint32_t)(cy + ey);
  int64_t du = (int64_t)(t->cs * 65536), dv = (int64_t)(-t->sn * 65536);
  for (uint32_t y = y0; y < y1; y++) {
    double px = bx0 + 0.5 - cx, py = y + 0.5 - cy;
    int64_t u = (int64_t)((t->cs * px + t->sn * py + hw + 0.5) * 65536);
    int64_t v = (int64_t)((-t->sn * px + t->cs * py + hh + 0.5) * 65536);
    uint8_t *d = b->pixels + ((size_t)y * b->width + (size_t)bx0) * b->channels;
    for (int x = bx0; x < bx1; x++, u += du, v += dv, d += b->channels) {
      if (u < 0 || v < 0) continue;
      /* one transparent pixel surrounds the mark */
      int iu = (int)(u >> 16) - 1, iv = (int)(v >> 16) - 1;
      if (iu >= mw || iv >= mh) continue;
      uint32_t fu = (uint32_t)(u >> 8) & 255, fv = (uint32_t)(v >> 8) & 255;
      uint32_t c[4] = {0, 0, 0, 0};
      for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
          int sx = iu + i, sy = iv + j;
          if (sx < 0 || sy < 0 || sx >= mw || sy >= mh) continue;
          uint32_t w = (i ? fu : 256 - fu) * (j ? fv : 256 - fv);
          const uint8_t *s =
              m->pixels + ((size_t)sy * m->width + (size_t)sx) * 4;
          for (int k = 0; k < 4; k++) c[k] += w * s[k];
        }
      uint32_t a = (c[3] + 32768) >> 16;
      if (!a) continue;
      uint8_t s[3];
      for (int k = 0; k < 3; k++) {
        uint32_t q = (uint32_t)(((uint64_t)c[k] * 255 + c[3] / 2) / c[3]);
        s[k] = (uint8_t)(q > 255 ? 255 : q);
      }
      over(d, b->channels, s, (a * t->op + 128) >> 8);
    }
  }
}

static void draw_task(void *ctx, int i) {
  const draw_t *t = (const draw_t *)ctx;
  uint32_t y0 = (uint32_t)i * BAND, y1 = y0 + BAND;
  if (y1 > t->base->height) y1 = t->base->height;
  if (!t->n) plain_band(t, y0, y1, t->left, t->top);
  for (uint32_t k = 0; k < t->n; k++) {
    double x = t->at[2 * k], y = t->at[2 * k + 1];
    if (t->sn == 0 && t->cs > 0) {
      double l = x - t->mark->width / 2.0, o = y - t->mark->height / 2.0;
      plain_band(t, y0, y1, (int64_t)(l < 0 ? l - 0.5 : l + 0.5),
                 (int64_t)(o < 0 ? o - 0.5 : o + 0.5));
    } else {
      rotated_band(t, y0, y1, x, y);
    }
  }
}

/* top-left corner of a w x h box aligned inside bw x bh */
void pd_gravity_offset(int g, int64_t bw, int64_t bh, int64_t w, int64_t h,
                       int64_t *x, int64_t *y) {
  int l = g >= PD_GRAVITY_SOUTHWEST;
  int r = g >= PD_GRAVITY_NORTHEAST && g <= PD_GRAVITY_SOUTHEAST;
  int t = g == PD_GRAVITY_NORTH || g == PD_GRAVITY_NORTHEAST ||
          g == PD_GRAVITY_NORTHWEST;
  int b = g >= PD_GRAVITY_SOUTHEAST && g <= PD_GRAVITY_SOUTHWEST;
  *x = l ? 0 : r ? bw - w : (bw - w + 1) / 2;
  *y = t ? 0 : b ? bh - h : (bh - h + 1) / 2;
}

static int load_mark(const pd_overlay *o, uint32_t w, uint32_t h, int threads,
                     uint64_t max, pd_image *out) {
  pd_image im;
  memset(&im, 0, sizeof(im));
  memset(out, 0, sizeof(*out));
  int err = PD_OK;
  const pd_image *src = o->image;
  if (o->data) {
    pd_info info;
    if ((err = pd_probe(o->data, o->len, &info))) return err;
    if ((uint64_t)info.width * info.height > (max ? max : 1u << 28))
      return PD_ERR_LIMIT;
    if (w && info.format == PD_FMT_SVG)
      return pd_svg_render(o->data, o->len, w, h, out);
    if ((err = pd_decode(o->data, o->len, &im))) return err;
    src = &im;
  }
  if (!src || !src->pixels) return PD_ERR_ARG;
  pd_image own;
  memset(&own, 0, sizeof(own));
  if (w && (w != src->width || h != src->height)) {
    pd_window win = {0, 0, src->width, src->height, w, h, 0, 0, w, h};
    err = pd_resample(src, &win, PD_KERNEL_LANCZOS3, threads, &own);
    src = &own;
  }
  if (!err) err = pd_image_convert(src, 4, 8, out);
  if (!err) err = pd_to_srgb(out, 0, threads);
  pd_image_free(&im);
  pd_image_free(&own);
  if (err) pd_image_free(out);
  return err;
}

int pd_draw_overlay(pd_image *base, const pd_overlay *o, const pd_ops *ops) {
  if (base->depth != 8 || base->channels < 3) return PD_ERR_ARG;
  if (!(o->opacity >= 0 && o->opacity <= 1)) return PD_ERR_ARG;
  draw_t t;
  memset(&t, 0, sizeof(t));
  uint32_t w = 0, h = 0;
  if (o->ncenters) {
    if (!o->centers || !(o->width > 0) || !(o->height > 0) ||
        o->width > 65535 || o->height > 65535 ||
        !(o->rotate > -1e6 && o->rotate < 1e6))
      return PD_ERR_ARG;
    for (uint32_t i = 0; i < 2 * o->ncenters; i++)
      if (!(o->centers[i] > -1e7 && o->centers[i] < 1e7)) return PD_ERR_ARG;
    w = (uint32_t)(o->width + 0.5);
    h = (uint32_t)(o->height + 0.5);
    if (!w) w = 1;
    if (!h) h = 1;
  }
  pd_image mark;
  int err = load_mark(o, w, h, ops->threads, ops->max_pixels, &mark);
  if (err) return err;
  t.base = base;
  t.mark = &mark;
  t.op = (uint32_t)(o->opacity * 256 + 0.5);
  t.n = o->ncenters;
  t.at = o->centers;
  if (t.n) {
    double r = o->rotate * 3.141592653589793 / 180;
    int none = o->rotate == 0;
    t.cs = none ? 1 : pd_cos(r);
    t.sn = none ? 0 : pd_sin(r);
    if (!none)
      for (size_t i = 0; i < (size_t)mark.width * mark.height; i++) {
        uint8_t *p = mark.pixels + i * 4;
        for (int k = 0; k < 3; k++)
          p[k] = (uint8_t)pd_div255(p[k] * (uint32_t)p[3]);
      }
  } else if (o->placed) {
    t.left = o->left;
    t.top = o->top;
  } else {
    pd_gravity_offset(o->gravity, base->width, base->height, mark.width,
                      mark.height, &t.left, &t.top);
  }
  pd_parallel_for((int)((base->height + BAND - 1) / BAND), ops->threads,
                  draw_task, &t);
  pd_image_free(&mark);
  return PD_OK;
}

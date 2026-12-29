#include "internal.h"

/* bins of premultiplied-weighted color for images with soft alpha */
#define BINS (1u << 19)

typedef struct {
  double s[4]; /* sums of r, g, b, a times count */
  double n;
} bin_t;

typedef struct {
  uint32_t lo, hi; /* range in the index array */
  double err;
  int axis;
} qbox;

static uint32_t bin_of(const uint8_t *p) {
  return (uint32_t)(p[3] >> 4) << 15 | (uint32_t)(p[0] >> 3) << 10 |
         (uint32_t)(p[1] >> 3) << 5 | (uint32_t)(p[2] >> 3);
}

/* channel value as seen: colour fades with alpha */
static double chan(const bin_t *b, int k) {
  double v = b->s[k] / b->n;
  return k == 3 ? v : v * (b->s[3] / b->n) / 255;
}

static void box_stats(const bin_t *b, const uint32_t *ix, qbox *q) {
  double best = -1;
  q->err = 0;
  for (int k = 0; k < 4; k++) {
    double s = 0, ss = 0, n = 0;
    for (uint32_t i = q->lo; i < q->hi; i++) {
      const bin_t *x = &b[ix[i]];
      double v = chan(x, k);
      s += v * x->n;
      ss += v * v * x->n;
      n += x->n;
    }
    double e = ss - s * s / n;
    q->err += e;
    if (e > best) {
      best = e;
      q->axis = k;
    }
  }
}

/* splits a box at the mean of its widest axis; returns the cut */
static uint32_t box_split(const bin_t *b, uint32_t *ix, const qbox *q) {
  double s = 0, n = 0;
  for (uint32_t i = q->lo; i < q->hi; i++) {
    s += chan(&b[ix[i]], q->axis) * b[ix[i]].n;
    n += b[ix[i]].n;
  }
  double mean = s / n;
  uint32_t i = q->lo, j = q->hi;
  while (i < j) {
    if (chan(&b[ix[i]], q->axis) <= mean) {
      i++;
    } else {
      uint32_t t = ix[i];
      ix[i] = ix[--j];
      ix[j] = t;
    }
  }
  return i > q->lo && i < q->hi ? i : q->lo;
}

static int nearest(const double (*pal)[4], int n, const double *v) {
  int at = 0;
  double best = 1e30;
  for (int i = 0; i < n; i++) {
    double e = 0;
    for (int k = 0; k < 4; k++) {
      double d = pal[i][k] - v[k];
      e += d * d;
    }
    if (e < best) {
      best = e;
      at = i;
    }
  }
  return at;
}

static int soft_palette(const uint8_t *px, size_t npix, int maxc,
                        double (*pal)[4]) {
  bin_t *b = (bin_t *)calloc(BINS, sizeof(bin_t));
  uint32_t *ix = (uint32_t *)malloc(BINS * sizeof(uint32_t));
  qbox box[256];
  int n = 0;
  if (!b || !ix) goto done;
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *p = px + i * 4;
    bin_t *x = &b[p[3] ? bin_of(p) : 0];
    for (int k = 0; k < 4; k++) x->s[k] += p[3] ? p[k] : 0;
    x->n++;
  }
  uint32_t used = 0;
  for (uint32_t i = 0; i < BINS; i++)
    if (b[i].n > 0) ix[used++] = i;
  box[0] = (qbox){0, used, 0, 0};
  box_stats(b, ix, &box[0]);
  for (n = 1; n < maxc;) {
    int w = 0;
    for (int i = 1; i < n; i++)
      if (box[i].err > box[w].err) w = i;
    if (!(box[w].err > 0)) break;
    uint32_t cut = box_split(b, ix, &box[w]);
    if (cut == box[w].lo) {
      box[w].err = 0;
      continue;
    }
    box[n] = (qbox){cut, box[w].hi, 0, 0};
    box[w].hi = cut;
    box_stats(b, ix, &box[w]);
    box_stats(b, ix, &box[n++]);
  }
  for (int pass = 0; pass < 4; pass++) {
    double sum[256][5];
    memset(sum, 0, sizeof(sum));
    for (int i = 0; i < n; i++)
      for (uint32_t j = pass ? 0 : box[i].lo; j < (pass ? 0 : box[i].hi); j++)
        for (int k = 0; k < 5; k++)
          sum[i][k] += k < 4 ? chan(&b[ix[j]], k) * b[ix[j]].n : b[ix[j]].n;
    if (pass)
      for (uint32_t j = 0; j < used; j++) {
        double v[4];
        for (int k = 0; k < 4; k++) v[k] = chan(&b[ix[j]], k);
        int i = nearest(pal, n, v);
        for (int k = 0; k < 4; k++) sum[i][k] += v[k] * b[ix[j]].n;
        sum[i][4] += b[ix[j]].n;
      }
    for (int i = 0; i < n; i++)
      for (int k = 0; k < 4; k++)
        if (sum[i][4] > 0) pal[i][k] = sum[i][k] / sum[i][4];
  }
done:
  free(b);
  free(ix);
  return n;
}

static int quantize_soft(pd_image *im, int maxc) {
  static const uint8_t bayer[16] = {0, 8,  2, 10, 12, 4, 14, 6,
                                    3, 11, 1, 9,  15, 7, 13, 5};
  double pal[256][4];
  uint8_t out[256][4];
  size_t npix = (size_t)im->width * im->height;
  int n = soft_palette(im->pixels, npix, maxc, pal);
  int16_t *memo = (int16_t *)malloc(BINS * sizeof(int16_t));
  if (!n || !memo) {
    free(memo);
    return PD_ERR_NOMEM;
  }
  memset(memo, 0xff, BINS * sizeof(int16_t));
  for (int i = 0; i < n; i++) {
    double a = pal[i][3];
    out[i][3] = (uint8_t)(a + 0.5);
    for (int k = 0; k < 3; k++) {
      double v = a > 0.5 ? pal[i][k] * 255 / a + 0.5 : 0;
      out[i][k] = (uint8_t)(v > 255 ? 255 : v);
    }
  }
  for (uint32_t y = 0; y < im->height; y++)
    for (uint32_t x = 0; x < im->width; x++) {
      uint8_t *p = im->pixels + ((size_t)y * im->width + x) * 4, q[4];
      int t = bayer[(y & 3) * 4 + (x & 3)] - 8;
      for (int k = 0; k < 4; k++) {
        int v = p[k] + (k < 3 ? t / 2 : 0);
        q[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
      }
      if (!q[3]) memset(q, 0, 4);
      uint32_t key = bin_of(q);
      if (memo[key] < 0) {
        double v[4] = {0, 0, 0, q[3]};
        for (int k = 0; k < 3; k++) v[k] = q[k] * (double)q[3] / 255;
        memo[key] = (int16_t)nearest(pal, n, v);
      }
      memcpy(p, out[memo[key]], 4);
    }
  free(memo);
  return PD_OK;
}

int pd_quantize(const pd_image *src, int colors, int quality, pd_image *out) {
  if (colors < 2) colors = 2;
  if (colors > 256) colors = 256;
  int err = pd_image_convert(src, 4, 8, out);
  if (err) return err;
  if (!pd_image_opaque(out)) {
    pd_image_info info;
    pd_image_analyze(out, &info);
    if (info.ncolors > colors) err = quantize_soft(out, colors);
  } else {
    err = pd_quantize_opaque(out, colors, quality);
  }
  if (err) pd_image_free(out);
  return err;
}

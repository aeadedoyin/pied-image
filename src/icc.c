#include "internal.h"
#include <pthread.h>
#include <stdatomic.h>

typedef struct {
  int kind; /* 0 parametric, 1 table */
  double g, a, b, c, d, e, f;
  const uint8_t *tab;
  uint32_t n;
  int bytes;
} curve_t;

typedef struct {
  const uint8_t *d;
  size_t n;
  int nin, lab, old_lab;
  /* matrix and curves */
  int matrix;
  curve_t trc[3];
  double m[9];
  /* lookup tables, applied a, clut, mid, m3, b */
  int has_mid;
  curve_t ca[4], cm[3], cb[3];
  double m3[12];
  int grid[4];
  const uint8_t *clut;
  int clut_bytes;
  double black; /* luminance of the darkest color, mapped to 0 */
} prof_t;

static double s15(const uint8_t *p) {
  return (int32_t)pd_rd_be32(p) / 65536.0;
}

static double curve_eval(const curve_t *c, double x) {
  if (c->kind) {
    if (x <= 0) x = 0;
    if (x >= 1) x = 1;
    double p = x * (c->n - 1);
    uint32_t i = (uint32_t)p;
    if (i > c->n - 2) i = c->n - 2;
    double f = p - i, a, b;
    if (c->bytes == 1) {
      a = c->tab[i] / 255.0;
      b = c->tab[i + 1] / 255.0;
    } else {
      a = pd_rd_be16(c->tab + 2 * i) / 65535.0;
      b = pd_rd_be16(c->tab + 2 * i + 2) / 65535.0;
    }
    return a + (b - a) * f;
  }
  if (x < c->d) return c->c * x + c->f;
  double v = c->a * x + c->b;
  if (c->g == 1) return v + c->e;
  return (v > 0 ? pd_pow(v, c->g) : 0) + c->e;
}

static void curve_identity(curve_t *c) {
  memset(c, 0, sizeof(*c));
  c->g = c->a = 1;
}

/* parses a curv or para element, *len gets its size */
static int curve_parse(const uint8_t *d, size_t n, size_t at, curve_t *c,
                       size_t *len) {
  static const uint8_t npar[5] = {1, 3, 4, 5, 7};
  curve_identity(c);
  if (at > n || n - at < 12) return 0;
  const uint8_t *p = d + at;
  if (!memcmp(p, "curv", 4)) {
    uint32_t k = pd_rd_be32(p + 8);
    if (k > (n - at - 12) / 2) return 0;
    if (k == 1) c->g = pd_rd_be16(p + 12) / 256.0;
    if (k > 1) {
      c->kind = 1;
      c->tab = p + 12;
      c->n = k;
      c->bytes = 2;
    }
    *len = 12 + 2 * (size_t)k;
    return 1;
  }
  if (memcmp(p, "para", 4)) return 0;
  uint32_t t = pd_rd_be16(p + 8);
  if (t > 4 || n - at < 12 + 4 * (size_t)npar[t]) return 0;
  double v[7] = {0};
  for (int i = 0; i < npar[t]; i++) v[i] = s15(p + 12 + 4 * i);
  *len = 12 + 4 * (size_t)npar[t];
  c->g = v[0];
  if (!t) return 1;
  c->a = v[1];
  c->b = v[2];
  if (t <= 2) {
    if (c->a == 0) return 0;
    c->d = -c->b / c->a;
    if (t == 2) c->e = c->f = v[3];
    return 1;
  }
  c->c = v[3];
  c->d = v[4];
  if (t == 4) {
    c->e = v[5];
    c->f = v[6];
  }
  return 1;
}

static const uint8_t *find_tag(const uint8_t *d, size_t n, const char *sig,
                               size_t *len) {
  uint32_t cnt = pd_rd_be32(d + 128);
  if (cnt > (n - 132) / 12) cnt = (uint32_t)((n - 132) / 12);
  for (uint32_t i = 0; i < cnt; i++) {
    const uint8_t *t = d + 132 + 12 * (size_t)i;
    if (memcmp(t, sig, 4)) continue;
    size_t off = pd_rd_be32(t + 4), sz = pd_rd_be32(t + 8);
    if (off > n || sz > n - off) return NULL;
    *len = sz;
    return d + off;
  }
  return NULL;
}

static int tag_curve(const uint8_t *d, size_t n, const char *sig, curve_t *c) {
  size_t len, used;
  const uint8_t *t = find_tag(d, n, sig, &len);
  return t && curve_parse(t, len, 0, c, &used);
}

static void curve_table(curve_t *c, const uint8_t *tab, uint32_t n, int bytes) {
  memset(c, 0, sizeof(*c));
  c->kind = 1;
  c->tab = tab;
  c->n = n;
  c->bytes = bytes;
}

static size_t clut_size(prof_t *p, int out) {
  size_t k = (size_t)out;
  for (int i = 0; i < p->nin; i++) {
    if (p->grid[i] < 2) return 0;
    k *= (size_t)p->grid[i];
    if (k > (1u << 28)) return 0;
  }
  return k;
}

static int parse_mft(prof_t *p, const uint8_t *t, size_t len, int bytes) {
  if (len < 52 || t[8] != p->nin || t[9] != 3) return 0;
  uint32_t in = 256, on = 256;
  size_t at = 48;
  if (bytes == 2) {
    in = pd_rd_be16(t + 48);
    on = pd_rd_be16(t + 50);
    at = 52;
  }
  if (in < 2 || on < 2 || in > 4096 || on > 4096) return 0;
  for (int i = 0; i < p->nin; i++) p->grid[i] = t[10];
  size_t k = clut_size(p, 3), b = (size_t)bytes;
  size_t ni = (size_t)p->nin * in * b;
  if (!k || len - at < ni + k * b + 3 * (size_t)on * b) return 0;
  for (int i = 0; i < p->nin; i++)
    curve_table(&p->ca[i], t + at + (size_t)i * in * b, in, bytes);
  p->clut = t + at + ni;
  p->clut_bytes = bytes;
  for (int i = 0; i < 3; i++)
    curve_table(&p->cb[i], p->clut + k * b + (size_t)i * on * b, on, bytes);
  p->old_lab = bytes == 2;
  return 1;
}

static int parse_curves(const uint8_t *t, size_t len, size_t at, int n,
                        curve_t *c) {
  for (int i = 0; i < n; i++) {
    size_t used;
    if (!curve_parse(t, len, at, &c[i], &used)) return 0;
    at += (used + 3) & ~(size_t)3;
  }
  return 1;
}

static int parse_mab(prof_t *p, const uint8_t *t, size_t len) {
  if (len < 32 || t[8] != p->nin || t[9] != 3) return 0;
  uint32_t ob = pd_rd_be32(t + 12), om = pd_rd_be32(t + 16);
  uint32_t oc = pd_rd_be32(t + 20), ol = pd_rd_be32(t + 24);
  uint32_t oa = pd_rd_be32(t + 28);
  for (int i = 0; i < 4; i++) curve_identity(&p->ca[i]);
  if (!ob || !parse_curves(t, len, ob, 3, p->cb)) return 0;
  if (oa && !parse_curves(t, len, oa, p->nin, p->ca)) return 0;
  if (ol) {
    if (ol > len || len - ol < 20) return 0;
    for (int i = 0; i < p->nin; i++) p->grid[i] = t[ol + (uint32_t)i];
    p->clut_bytes = t[ol + 16];
    size_t k = clut_size(p, 3);
    if (!k || p->clut_bytes < 1 || p->clut_bytes > 2 ||
        len - ol - 20 < k * (size_t)p->clut_bytes)
      return 0;
    p->clut = t + ol + 20;
  } else if (p->nin != 3) {
    return 0;
  }
  if (om && oc) {
    if (om > len || len - om < 48 || !parse_curves(t, len, oc, 3, p->cm))
      return 0;
    for (int i = 0; i < 12; i++) p->m3[i] = s15(t + om + 4 * i);
    p->has_mid = 1;
  }
  return 1;
}

static int prof_parse(prof_t *p, const uint8_t *d, size_t n) {
  memset(p, 0, sizeof(*p));
  if (n < 144 || memcmp(d + 36, "acsp", 4)) return 0;
  p->d = d;
  p->n = n;
  p->nin = !memcmp(d + 16, "RGB ", 4)    ? 3
           : !memcmp(d + 16, "GRAY", 4) ? 1
           : !memcmp(d + 16, "CMYK", 4) ? 4
                                        : 0;
  p->lab = !memcmp(d + 20, "Lab ", 4);
  if (!p->nin || (!p->lab && memcmp(d + 20, "XYZ ", 4))) return 0;
  if (p->nin == 1) return tag_curve(d, n, "kTRC", &p->trc[0]);
  size_t len;
  const uint8_t *t = find_tag(d, n, "A2B0", &len);
  if (t && len >= 32) {
    if (!memcmp(t, "mft1", 4) && parse_mft(p, t, len, 1)) return 1;
    if (!memcmp(t, "mft2", 4) && parse_mft(p, t, len, 2)) return 1;
    if (!memcmp(t, "mAB ", 4) && parse_mab(p, t, len)) return 1;
    p->has_mid = 0;
  }
  if (p->nin != 3 || p->lab) return 0;
  static const char *const xyz[3] = {"rXYZ", "gXYZ", "bXYZ"};
  static const char *const trc[3] = {"rTRC", "gTRC", "bTRC"};
  for (int i = 0; i < 3; i++) {
    t = find_tag(d, n, xyz[i], &len);
    if (!t || len < 20 || !tag_curve(d, n, trc[i], &p->trc[i])) return 0;
    for (int k = 0; k < 3; k++) p->m[k * 3 + i] = s15(t + 8 + 4 * k);
  }
  p->matrix = 1;
  return 1;
}

/* ---- sRGB output side ---- */

static const double xyz_srgb[9] = {
    3.1338561,  -1.6168667, -0.4906146, -0.9787684, 1.9161415,
    0.0334540,  0.0719453,  -0.2289914, 1.4052427};
static uint16_t enc16[65536];
static uint8_t enc8[65536];
static pthread_once_t enc_once = PTHREAD_ONCE_INIT;

static void enc_init(void) {
  for (int i = 0; i < 65536; i++) {
    double x = i / 65535.0;
    double v = x <= 0.0031308 ? 12.92 * x
                              : 1.055 * pd_pow(x, 1 / 2.4) - 0.055;
    enc16[i] = (uint16_t)(v * 65535 + 0.5);
    enc8[i] = (uint8_t)(v * 255 + 0.5);
  }
}

static uint16_t clip16(double v) {
  return (uint16_t)(v <= 0 ? 0 : v >= 1 ? 65535 : v * 65535 + 0.5);
}

static double clut_at(const prof_t *p, size_t i) {
  return p->clut_bytes == 1 ? p->clut[i] / 255.0
                            : pd_rd_be16(p->clut + 2 * i) / 65535.0;
}

/* device values 0..1 to D50 XYZ through the tables */
static void lut_xyz(const prof_t *p, const double *in, double *x) {
  double v[4], o[3] = {0, 0, 0};
  for (int i = 0; i < p->nin; i++) {
    v[i] = curve_eval(&p->ca[i], in[i]);
    v[i] = v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i];
  }
  if (p->clut) {
    size_t base = 0, step[4], s = 3;
    double f[4];
    for (int i = p->nin - 1; i >= 0; i--) {
      step[i] = s;
      s *= (size_t)p->grid[i];
    }
    for (int i = 0; i < p->nin; i++) {
      double x = v[i] * (p->grid[i] - 1);
      int k = (int)x;
      if (k > p->grid[i] - 2) k = p->grid[i] - 2;
      f[i] = x - k;
      base += (size_t)k * step[i];
    }
    for (int c = 0; c < 1 << p->nin; c++) {
      double w = 1;
      size_t at = base;
      for (int i = 0; i < p->nin; i++) {
        w *= c >> i & 1 ? f[i] : 1 - f[i];
        if (c >> i & 1) at += step[i];
      }
      if (w > 0)
        for (int k = 0; k < 3; k++) o[k] += w * clut_at(p, at + (size_t)k);
    }
  } else {
    memcpy(o, v, sizeof(o));
  }
  if (p->has_mid) {
    double t[3];
    for (int k = 0; k < 3; k++) t[k] = curve_eval(&p->cm[k], o[k]);
    for (int k = 0; k < 3; k++)
      o[k] = p->m3[k * 3] * t[0] + p->m3[k * 3 + 1] * t[1] +
             p->m3[k * 3 + 2] * t[2] + p->m3[9 + k];
  }
  for (int k = 0; k < 3; k++) o[k] = curve_eval(&p->cb[k], o[k]);
  if (p->lab) {
    /* mft2 tables keep the old 16-bit Lab scale */
    double ls = 100, as = 255;
    if (p->old_lab) {
      ls = 100 * 65535.0 / 65280;
      as = 65535.0 / 256;
    }
    double L = o[0] * ls, a = o[1] * as - 128, b = o[2] * as - 128;
    static const double wp[3] = {0.9642, 1, 0.8249};
    double fy = (L + 16) / 116, t[3] = {fy + a / 500, fy, fy - b / 200};
    for (int k = 0; k < 3; k++)
      x[k] = wp[k] * (t[k] > 6.0 / 29 ? t[k] * t[k] * t[k]
                                      : (t[k] - 4.0 / 29) * 108 / 841);
  } else {
    for (int k = 0; k < 3; k++) x[k] = o[k] * (1 + 32767.0 / 32768);
  }
}

static void lut_eval(const prof_t *p, const double *in, uint16_t *out) {
  static const double wp[3] = {0.9642, 1, 0.8249};
  double x[3];
  lut_xyz(p, in, x);
  for (int k = 0; k < 3; k++)
    x[k] = (x[k] - p->black * wp[k]) / (1 - p->black);
  for (int k = 0; k < 3; k++)
    out[k] = enc16[clip16(xyz_srgb[k * 3] * x[0] + xyz_srgb[k * 3 + 1] * x[1] +
                          xyz_srgb[k * 3 + 2] * x[2])];
}

/* ---- applying it to pixels ---- */

typedef struct {
  pd_image *img;
  int nin, grid;
  uint16_t *lin[3]; /* 256 or 65536 entries */
  int32_t m[9];     /* Q12 */
  uint16_t *cube;
} xf_t;

static void fill_lut(uint16_t *t, int depth, const curve_t *c) {
  if (depth == 8) {
    for (int i = 0; i < 256; i++) t[i] = clip16(curve_eval(c, i / 255.0));
    return;
  }
  double a = curve_eval(c, 0);
  for (int k = 0; k < 4096; k++) {
    double b = curve_eval(c, (k + 1) / 4096.0);
    for (int j = 0; j < 16; j++) t[k * 16 + j] = clip16(a + (b - a) * j / 16);
    a = b;
  }
}

static void mat_px(const xf_t *x, uint32_t r, uint32_t g, uint32_t b,
                   uint32_t *o) {
  int64_t l[3] = {x->lin[0][r], x->lin[1][g], x->lin[2][b]};
  for (int k = 0; k < 3; k++) {
    int64_t v = (x->m[k * 3] * l[0] + x->m[k * 3 + 1] * l[1] +
                 x->m[k * 3 + 2] * l[2] + 2048) >> 12;
    o[k] = (uint32_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
  }
}

/* tetrahedral lookup; q holds 16-bit inputs, c the cube for one K plane */
static void tetra(const uint16_t *c, int grid, const uint32_t *q, int64_t *o) {
  size_t st[3] = {(size_t)grid * (size_t)grid * 3, (size_t)grid * 3, 3};
  uint32_t f[3];
  size_t at = 0;
  int ord[3] = {0, 1, 2};
  for (int i = 0; i < 3; i++) {
    uint32_t p = q[i] * (uint32_t)(grid - 1), k = p / 65535;
    if (k > (uint32_t)grid - 2) k = (uint32_t)grid - 2;
    f[i] = p - k * 65535;
    at += k * st[i];
  }
  for (int i = 0; i < 2; i++)
    for (int j = 0; j < 2 - i; j++)
      if (f[ord[j]] < f[ord[j + 1]]) {
        int t = ord[j];
        ord[j] = ord[j + 1];
        ord[j + 1] = t;
      }
  uint32_t w = 65535 - f[ord[0]];
  for (int k = 0; k < 3; k++) o[k] = (int64_t)w * c[at + (size_t)k];
  for (int i = 0; i < 3; i++) {
    at += st[ord[i]];
    w = i < 2 ? f[ord[i]] - f[ord[i + 1]] : f[ord[2]];
    for (int k = 0; k < 3; k++) o[k] += (int64_t)w * c[at + (size_t)k];
  }
  for (int k = 0; k < 3; k++) o[k] = (o[k] + 32767) / 65535;
}

static void cube_px(const xf_t *x, const uint32_t *q, uint32_t *o) {
  int64_t a[3], b[3];
  int g = x->grid;
  if (x->nin == 3) {
    tetra(x->cube, g, q, a);
    for (int k = 0; k < 3; k++) o[k] = (uint32_t)a[k];
    return;
  }
  size_t plane = (size_t)g * (size_t)g * (size_t)g * 3;
  uint32_t p = q[3] * (uint32_t)(g - 1), k0 = p / 65535;
  if (k0 > (uint32_t)g - 2) k0 = (uint32_t)g - 2;
  int64_t f = p - k0 * 65535;
  tetra(x->cube + k0 * plane, g, q, a);
  tetra(x->cube + (k0 + 1) * plane, g, q, b);
  for (int k = 0; k < 3; k++)
    o[k] = (uint32_t)((a[k] * (65535 - f) + b[k] * f + 32767) / 65535);
}

static int cube_make(xf_t *x, const prof_t *p) {
  int g = p->nin == 3 ? 33 : 17, planes = p->nin == 3 ? 1 : g;
  x->grid = g;
  x->cube = (uint16_t *)malloc((size_t)planes * (size_t)(g * g * g) * 6);
  if (!x->cube) return PD_ERR_NOMEM;
  uint16_t *o = x->cube;
  double v[4], s = 1.0 / (g - 1);
  for (int k = 0; k < planes; k++)
    for (int a = 0; a < g; a++)
      for (int b = 0; b < g; b++)
        for (int c = 0; c < g; c++, o += 3) {
          v[0] = a * s;
          v[1] = b * s;
          v[2] = c * s;
          v[3] = k * s;
          lut_eval(p, v, o);
        }
  return PD_OK;
}

#define ROWS 32

static void apply_task(void *ctx, int t) {
  const xf_t *x = (const xf_t *)ctx;
  pd_image *im = x->img;
  uint32_t ch = im->channels, y1 = ((uint32_t)t + 1) * ROWS;
  if (y1 > im->height) y1 = im->height;
  size_t i = (size_t)t * ROWS * im->width, end = (size_t)y1 * im->width;
  if (im->depth == 8 && !x->cube) {
    uint8_t *p = im->pixels + i * ch;
    uint8_t last[3] = {0, 0, 0}, res[3];
    uint32_t o[3];
    mat_px(x, 0, 0, 0, o);
    for (int k = 0; k < 3; k++) res[k] = enc8[o[k]];
    for (; i < end; i++, p += ch) {
      if (p[0] != last[0] || p[1] != last[1] || p[2] != last[2]) {
        memcpy(last, p, 3);
        mat_px(x, p[0], p[1], p[2], o);
        for (int k = 0; k < 3; k++) res[k] = enc8[o[k]];
      }
      memcpy(p, res, 3);
    }
    return;
  }
  for (; i < end; i++) {
    uint16_t *p16 = (uint16_t *)(void *)im->pixels + i * ch;
    uint8_t *p8 = im->pixels + i * ch;
    uint32_t q[4] = {0}, o[3];
    int nq = x->nin == 4 ? 4 : 3;
    for (int k = 0; k < nq; k++) q[k] = im->depth == 16 ? p16[k] : p8[k];
    if (!x->cube) {
      mat_px(x, q[0], q[1], q[2], o);
      for (int k = 0; k < 3; k++) p16[k] = enc16[o[k]];
      continue;
    }
    if (im->depth == 8)
      for (int k = 0; k < nq; k++) q[k] *= 257;
    if (x->nin == 4)
      for (int k = 0; k < 4; k++) q[k] = 65535 - q[k];
    cube_px(x, q, o);
    for (int k = 0; k < 3; k++) {
      if (im->depth == 16) p16[k] = (uint16_t)o[k];
      else p8[k] = (uint8_t)((o[k] * 255 + 32895) >> 16);
    }
  }
}

/* sRGB in disguise: most photos carry such a profile */
static int is_identity(const xf_t *x) {
  uint32_t o[3], s = x->img->depth == 16 ? 257 : 1;
  for (uint32_t r = 0; r < 256; r += 17)
    for (uint32_t g = 0; g < 256; g += 17)
      for (uint32_t b = 0; b < 256; b += 17) {
        mat_px(x, r * s, g * s, b * s, o);
        int d[3] = {enc8[o[0]] - (int)r, enc8[o[1]] - (int)g,
                    enc8[o[2]] - (int)b};
        for (int k = 0; k < 3; k++)
          if (d[k] > 1 || d[k] < -1) return 0;
      }
  return 1;
}

/* no usable profile: treat ink as plain light absorption */
static void cmyk_plain(pd_image *im) {
  size_t n = (size_t)im->width * im->height;
  for (size_t i = 0; i < n; i++) {
    uint8_t *p = im->pixels + i * 4;
    for (int k = 0; k < 3; k++) p[k] = (uint8_t)((p[k] * p[3] + 127) / 255);
  }
}

static void cmyk_pack(pd_image *im) {
  size_t n = (size_t)im->width * im->height;
  for (size_t i = 1; i < n; i++)
    memmove(im->pixels + i * 3, im->pixels + i * 4, 3);
  im->channels = 3;
}

static int gray_apply(pd_image *im, const curve_t *c) {
  size_t n = (size_t)im->width * im->height, ch = im->channels;
  uint16_t *t = (uint16_t *)malloc(65536 * sizeof(uint16_t));
  if (!t) return PD_ERR_NOMEM;
  fill_lut(t, (int)im->depth, c);
  if (im->depth == 8) {
    for (size_t i = 0; i < n; i++)
      im->pixels[i * ch] = enc8[t[im->pixels[i * ch]]];
  } else {
    uint16_t *p = (uint16_t *)(void *)im->pixels;
    for (size_t i = 0; i < n; i++) p[i * ch] = enc16[t[p[i * ch]]];
  }
  free(t);
  return PD_OK;
}

int pd_to_srgb(pd_image *im, int cmyk, int threads) {
  int err = PD_OK, done = 0;
  prof_t p;
  xf_t x;
  memset(&x, 0, sizeof(x));
  if (im->icc_len && prof_parse(&p, im->icc, im->icc_len)) {
    pthread_once(&enc_once, enc_init);
    x.img = im;
    x.nin = p.nin;
    int color = im->channels >= 3;
    if (p.nin == 1 && !color) {
      err = gray_apply(im, &p.trc[0]);
    } else if (p.nin == 4 ? cmyk : (p.nin == 3 && color && !cmyk)) {
      if (p.matrix) {
        size_t n = im->depth == 16 ? 65536 : 256;
        x.lin[0] = (uint16_t *)malloc(n * 3 * sizeof(uint16_t));
        if (!x.lin[0]) return PD_ERR_NOMEM;
        for (int k = 0; k < 3; k++) {
          x.lin[k] = x.lin[0] + n * (size_t)k;
          fill_lut(x.lin[k], (int)im->depth, &p.trc[k]);
        }
        for (int i = 0; i < 3; i++)
          for (int j = 0; j < 3; j++) {
            double v = 0;
            for (int k = 0; k < 3; k++)
              v += xyz_srgb[i * 3 + k] * p.m[k * 3 + j];
            v *= 4096;
            v = v > 1e6 ? 1e6 : v < -1e6 ? -1e6 : v;
            x.m[i * 3 + j] = (int32_t)(v < 0 ? v - 0.5 : v + 0.5);
          }
        done = is_identity(&x);
      } else {
        static const double inks[4] = {1, 1, 1, 1}, none[4] = {0, 0, 0, 0};
        double b[3];
        lut_xyz(&p, p.nin == 4 ? inks : none, b);
        /* 0.1842 is L* 50: beyond that it is no black point */
        p.black = b[1] < 0 ? 0 : b[1] > 0.1842 ? 0.1842 : b[1];
        err = cube_make(&x, &p);
      }
      if (!err && !done)
        pd_parallel_for((int)((im->height + ROWS - 1) / ROWS), threads,
                        apply_task, &x);
      done = 1;
    }
  }
  if (cmyk && !err) {
    if (!done) cmyk_plain(im);
    cmyk_pack(im);
  }
  free(x.lin[0]);
  free(x.cube);
  if (!err) pd_image_set_icc(im, NULL, 0);
  return err;
}

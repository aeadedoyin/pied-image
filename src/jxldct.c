#include "jxl.h"

/* AC strategies: size in 8x8 blocks, coefficient order and quant table */
static const uint8_t acs_cx[27] = {1, 1, 1, 1, 2, 4, 1, 2, 1, 4, 2, 4, 1, 1,
                                   1, 1, 1, 1, 8, 4, 8, 16, 8, 16, 32, 16, 32};
static const uint8_t acs_cy[27] = {1, 1, 1, 1, 2, 4, 2, 1, 4, 1, 4, 2, 1, 1,
                                   1, 1, 1, 1, 8, 8, 4, 16, 16, 8, 32, 32, 16};
static const uint8_t acs_ord[27] = {0, 1, 1, 1, 2, 3, 4, 4, 5, 5,  6,  6,  1, 1,
                                    1, 1, 1, 1, 7, 8, 8, 9, 10, 10, 11, 12, 12};
static const uint8_t acs_qt[27] = {0, 1, 2, 3, 4,  5,  6,  6,  7,  7,
                                   8, 8, 9, 9, 10, 10, 10, 10, 11, 12,
                                   12, 13, 14, 14, 15, 16, 16};
/* quant table sizes in blocks: rows (smaller side), cols */
static const uint8_t qt_r[17] = {1, 1, 1, 1, 2, 4, 1, 1, 2,
                                 1, 1, 8, 4, 16, 8, 32, 16};
static const uint8_t qt_c[17] = {1, 1, 1, 1, 2, 4, 2, 4, 4,
                                 1, 1, 8, 8, 16, 16, 32, 32};
/* first ACS using each order, to size the order arrays */
static const uint8_t ord_acs[13] = {0, 1, 4, 5, 6, 8, 10, 18, 19, 21, 22, 24,
                                    25};

static const uint8_t default_ctx_map[39] = {
    0, 1, 2, 2, 3,  3,  4,  5,  6,  6,  6,  6,  6,
    7, 8, 9, 9, 10, 11, 12, 13, 14, 14, 14, 14, 14,
    7, 8, 9, 9, 10, 11, 12, 13, 14, 14, 14, 14, 14};

static const uint8_t freq_ctx[64] = {
    0,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14,
    15, 15, 16, 16, 17, 17, 18, 18, 19, 19, 20, 20, 21, 21, 22, 22,
    23, 23, 23, 23, 24, 24, 24, 24, 25, 25, 25, 25, 26, 26, 26, 26,
    27, 27, 27, 27, 28, 28, 28, 28, 29, 29, 29, 29, 30, 30, 30, 30};
static const uint16_t nz_ctx[64] = {
    0,   0,   31,  62,  62,  93,  93,  93,  93,  123, 123, 123, 123,
    152, 152, 152, 152, 152, 152, 152, 152, 180, 180, 180, 180, 180,
    180, 180, 180, 180, 180, 180, 180, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206};

/* default quant parameters: distance bands per channel */
typedef struct {
  int n;
  double b[3][17];
} jx_bands;

/* one table's parameters; mode numbers are the bitstream's */
typedef struct {
  int mode;
  double a[3][9];
  jx_bands b, b2;
} jx_qparam;

static const jx_bands qp_dct = {6,
                                {{3150.0, 0.0, -0.4, -0.4, -0.4, -2.0},
                                 {560.0, 0.0, -0.3, -0.3, -0.3, -0.3},
                                 {512.0, -2.0, -1.0, 0.0, -1.0, -2.0}}};
static const jx_bands qp_dct4 = {4,
                                 {{2200.0, 0.0, 0.0, 0.0},
                                  {392.0, 0.0, 0.0, 0.0},
                                  {112.0, -0.25, -0.25, -0.5}}};
static const jx_bands qp_dct16 = {
    7,
    {{8996.8725711814115328, -1.3000777393353804, -0.49424529824571225,
      -0.439093774457103443, -0.6350101832695744, -0.90177264050827612,
      -1.6162099239887414},
     {3191.48366296844234752, -0.67424582104194355, -0.80745813428471001,
      -0.44925837484843441, -0.35865440981033403, -0.31322389111877305,
      -0.37615025315725483},
     {1157.50408145487200256, -2.0531423165804414, -1.4,
      -0.50687130033378396, -0.42708730624733904, -1.4856834539296244,
      -4.9209142884401604}}};
static const jx_bands qp_dct32 = {
    8,
    {{15718.40830982518931456, -1.025, -0.98, -0.9012, -0.4,
      -0.48819395464, -0.421064, -0.27},
     {7305.7636810695983104, -0.8041958212306401, -0.7633036457487539,
      -0.55660379990111464, -0.49785304658857626, -0.43699592683512467,
      -0.40180866526242109, -0.27321683125358037},
     {3803.53173721215041536, -3.060733579805728, -2.0413270132490346,
      -2.0235650159727417, -0.5495389509954993, -0.4, -0.4, -0.3}}};
static const jx_bands qp_dct8x16 = {
    7,
    {{7240.7734393502, -0.7, -0.7, -0.2, -0.2, -0.2, -0.5},
     {1448.15468787004, -0.5, -0.5, -0.5, -0.2, -0.2, -0.2},
     {506.854140754517, -1.4, -0.2, -0.5, -0.5, -1.5, -3.6}}};
static const jx_bands qp_dct8x32 = {
    8,
    {{16283.2494710648897, -1.7812845336559429, -1.6309059012653515,
      -1.0382179034313539, -0.85, -0.7, -0.9, -1.2360638576849587},
     {5089.15750884921511936, -0.320049391452786891, -0.35362849922161446,
      -0.30340000000000003, -0.61, -0.5, -0.5, -0.6},
     {3397.77603275308720128, -0.321327362693153371, -0.34507619223117997,
      -0.70340000000000003, -0.9, -1.0, -1.0, -1.1754605576265209}}};
static const jx_bands qp_dct16x32 = {
    8,
    {{13844.97076442300573, -0.97113799999999995, -0.658, -0.42026,
      -0.22712, -0.2206, -0.226, -0.6},
     {4798.964084220744293, -0.61125308982767057, -0.83770786552491361,
      -0.79014862079498627, -0.2692727459704829, -0.38272769465388551,
      -0.22924222653091453, -0.20719098826199578},
     {1807.236946760964614, -1.2, -1.2, -0.7, -0.7, -0.7, -0.4, -0.5}}};
static const jx_bands qp_dct4x8 = {
    4,
    {{2198.050556016380522, -0.96269623020744692, -0.76194253026666783,
      -0.6551140670773547},
     {764.3655248643528689, -0.92630200888366945, -0.9675229603596517,
      -0.27845290869168118},
     {527.107573587542228, -1.4594385811273854, -1.450082094097871593,
      -1.5843722511996204}}};
/* tails shared by the 64x64 and larger tables; heads scaled per size */
static const double big_tail[3][7] = {
    {-1.025, -0.78, -0.65012, -0.19041574084286472, -0.20819395464,
     -0.421064, -0.32733845535848671},
    {-0.3041958212306401, -0.3633036457487539, -0.35660379990111464,
     -0.3443074455424403, -0.33699592683512467, -0.30180866526242109,
     -0.27321683125358037},
    {-1.2, -1.2, -0.8, -0.7, -0.7, -0.4, -0.5}};
static const double big_sq[3] = {26629.073922049845, 9311.3238710010046,
                                 4992.2486445538634};
static const double big_rect[3] = {23629.073922049845, 8611.3238710010046,
                                   4492.2486445538634};

static const double id_w[3][3] = {
    {280.0, 3160.0, 3160.0}, {60.0, 864.0, 864.0}, {18.0, 200.0, 200.0}};
static const double dct2_w[3][6] = {
    {3840.0, 2560.0, 1280.0, 640.0, 480.0, 300.0},
    {960.0, 640.0, 320.0, 180.0, 140.0, 120.0},
    {640.0, 320.0, 128.0, 64.0, 32.0, 16.0}};
static const double afv_w[3][9] = {
    {3072.0, 3072.0, 256.0, 256.0, 256.0, 414.0, 0.0, 0.0, 0.0},
    {1024.0, 1024.0, 50.0, 50.0, 50.0, 58.0, 0.0, 0.0, 0.0},
    {384.0, 384.0, 12.0, 12.0, 12.0, 22.0, -0.25, -0.25, -0.25}};
static const double afv_freqs[16] = {
    0, 0, 0.8517778890324296, 5.37778436506804, 0, 0, 4.734747904497923,
    5.449245381693219, 1.6598270267479331, 4, 7.275749096817861,
    10.423227632456525, 2.662932286148962, 7.630657783650829,
    8.962388608184032, 12.97166202570235};

/* ---- deterministic math: plain arithmetic only ---- */

static double sin_small(double x) {
  double x2 = x * x, t = x, s = x;
  for (int k = 1; k < 12; k++) {
    t *= -x2 / ((2 * k) * (2 * k + 1));
    s += t;
  }
  return s;
}

static double cos_small(double x) {
  double x2 = x * x, t = 1, s = 1;
  for (int k = 1; k < 12; k++) {
    t *= -x2 / ((2 * k - 1) * (2 * k));
    s += t;
  }
  return s;
}

/* cos(pi * m / d) for integers, reduced exactly before the series */
static double cos_pi_frac(int64_t m, int64_t d) {
  int64_t p = 2 * d;
  m %= p;
  if (m < 0) m += p;
  double sgn = 1;
  if (m > d) m = p - m;
  if (2 * m > d) {
    m = d - m;
    sgn = -1;
  }
  const double pi = 3.14159265358979323846;
  if (4 * m > d) return sgn * sin_small(pi * (double)(d - 2 * m) / (2.0 * d));
  return sgn * cos_small(pi * (double)m / (double)d);
}

static double cbrt_d(double v) {
  if (v == 0) return 0;
  double a = v < 0 ? -v : v, x = a > 1 ? a / 3 : 1;
  for (int i = 0; i < 200; i++) {
    double nx = (2 * x + a / (x * x)) / 3;
    if (nx == x) break;
    x = nx;
  }
  return v < 0 ? -x : x;
}

static double sqrt_d(double v) { return v > 0 ? __builtin_sqrt(v) : 0; }

/* a * (b / a) ^ t, the band interpolation of the spec */
static double interp_band(double a, double b, double t) {
  return a * pd_pow(b / a, t);
}

static double band_mult(double v) { return v > 0 ? 1 + v : 1 / (1 - v); }

static int quant_weights(uint32_t rows, uint32_t cols, const jx_bands *p,
                         double *out) {
  for (int c = 0; c < 3; c++) {
    double bands[17];
    bands[0] = p->b[c][0];
    if (bands[0] < 1e-8) return PD_ERR_CORRUPT;
    for (int i = 1; i < p->n; i++) {
      bands[i] = bands[i - 1] * band_mult(p->b[c][i]);
      if (bands[i] < 1e-8) return PD_ERR_CORRUPT;
    }
    double scale = (p->n - 1) / (1.4142135623730951 + 1e-6);
    double rc = cols > 1 ? scale / (cols - 1) : 0;
    double rr = rows > 1 ? scale / (rows - 1) : 0;
    for (uint32_t y = 0; y < rows; y++) {
      double dy = y * rr;
      for (uint32_t x = 0; x < cols; x++) {
        double dx = x * rc;
        double d = sqrt_d(dx * dx + dy * dy);
        double w;
        if (p->n == 1) {
          w = bands[0];
        } else {
          int i = (int)d;
          if (i > p->n - 2) i = p->n - 2;
          w = interp_band(bands[i], bands[i + 1], d - i);
        }
        out[(size_t)c * rows * cols + y * cols + x] = w;
      }
    }
  }
  return PD_OK;
}

static int afv_table(const jx_qparam *q, double *w) {
  double w48[3 * 32], w44[3 * 16];
  int err = quant_weights(4, 8, &q->b, w48);
  if (!err) err = quant_weights(4, 4, &q->b2, w44);
  if (err) return err;
  const double lo = 0.8517778890324296, hi = 12.97166202570235 - lo + 1e-6;
  for (int c = 0; c < 3; c++) {
    double bands[4];
    bands[0] = q->a[c][5];
    if (bands[0] < 1e-8) return PD_ERR_CORRUPT;
    for (int i = 1; i < 4; i++) {
      bands[i] = bands[i - 1] * band_mult(q->a[c][i + 5]);
      if (bands[i] < 1e-8) return PD_ERR_CORRUPT;
    }
    double *o = w + c * 64;
    o[0] = 1;
    o[8] = q->a[c][0];
    o[1] = q->a[c][1];
    o[16] = q->a[c][2];
    o[2] = q->a[c][3];
    o[18] = q->a[c][4];
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 4; x++) {
        if (x < 2 && y < 2) continue;
        double sp = (afv_freqs[y * 4 + x] - lo) * 3 / hi;
        int i = (int)sp;
        if (i > 2) i = 2;
        o[2 * y * 8 + 2 * x] = interp_band(bands[i], bands[i + 1], sp - i);
      }
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 8; x++) {
        if (x == 0 && y == 0) continue;
        o[(2 * y + 1) * 8 + x] = w48[c * 32 + y * 8 + x];
      }
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 4; x++) {
        if (x == 0 && y == 0) continue;
        o[2 * y * 8 + 2 * x + 1] = w44[c * 16 + y * 4 + x];
      }
  }
  return PD_OK;
}

/* fills w (3 * rows * cols weights) for default table t */
static int table_weights(int t, const jx_qparam *q, double *w) {
  if (q->mode == 6) return quant_weights(qt_r[t] * 8u, qt_c[t] * 8u, &q->b, w);
  if (q->mode == 1) {
    for (int c = 0; c < 3; c++) {
      for (int i = 0; i < 64; i++) w[c * 64 + i] = q->a[c][0];
      w[c * 64 + 1] = w[c * 64 + 8] = q->a[c][1];
      w[c * 64 + 9] = q->a[c][2];
    }
    return PD_OK;
  }
  if (q->mode == 2) {
    for (int c = 0; c < 3; c++) {
      double *o = w + c * 64;
      const double *d = q->a[c];
      o[0] = 1;
      o[1] = o[8] = d[0];
      o[9] = d[1];
      for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
          o[y * 8 + x + 2] = o[(y + 2) * 8 + x] = d[2];
          o[(y + 2) * 8 + x + 2] = d[3];
        }
      for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
          o[y * 8 + x + 4] = o[(y + 4) * 8 + x] = d[4];
          o[(y + 4) * 8 + x + 4] = d[5];
        }
    }
    return PD_OK;
  }
  if (q->mode == 3) {
    double w44[48];
    int err = quant_weights(4, 4, &q->b, w44);
    if (err) return err;
    for (int c = 0; c < 3; c++) {
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
          w[c * 64 + y * 8 + x] = w44[c * 16 + (y / 2) * 4 + x / 2];
      w[c * 64 + 1] /= q->a[c][0];
      w[c * 64 + 8] /= q->a[c][0];
      w[c * 64 + 9] /= q->a[c][1];
    }
    return PD_OK;
  }
  if (q->mode == 4) {
    double w48[96];
    int err = quant_weights(4, 8, &q->b, w48);
    if (err) return err;
    for (int c = 0; c < 3; c++) {
      for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
          w[c * 64 + y * 8 + x] = w48[c * 32 + (y / 2) * 8 + x];
      w[c * 64 + 8] /= q->a[c][0];
    }
    return PD_OK;
  }
  return afv_table(q, w);
}

static int default_weights(int t, double *w) {
  static const jx_bands *simple[9] = {&qp_dct, NULL, NULL, NULL, &qp_dct16,
                                      &qp_dct32, &qp_dct8x16, &qp_dct8x32,
                                      &qp_dct16x32};
  jx_qparam q;
  memset(&q, 0, sizeof(q));
  q.mode = t < 9 && simple[t] ? 6 : t < 4 ? t : t == 9 ? 4 : t == 10 ? 5 : 6;
  for (int c = 0; c < 3; c++)
    for (int i = 0; i < 9; i++)
      q.a[c][i] = t == 1 && i < 3   ? id_w[c][i]
                  : t == 2 && i < 6 ? dct2_w[c][i]
                  : t == 10         ? afv_w[c][i]
                                    : 1;
  q.b = t < 9 && simple[t] ? *simple[t] : t == 3 ? qp_dct4 : qp_dct4x8;
  q.b2 = qp_dct4;
  if (t >= 11) {
    static const double mul[6] = {0.9, 0.65, 1.8, 1.3, 3.6, 2.6};
    q.b.n = 8;
    for (int c = 0; c < 3; c++) {
      q.b.b[c][0] = mul[t - 11] * ((t - 11) & 1 ? big_rect[c] : big_sq[c]);
      for (int i = 0; i < 7; i++) q.b.b[c][i + 1] = big_tail[c][i];
    }
  }
  return table_weights(t, &q, w);
}

static void natural_order(int o, uint32_t *out) {
  int a = ord_acs[o];
  uint32_t cx = acs_cx[a], cy = acs_cy[a];
  if (cy > cx) {
    uint32_t t = cx;
    cx = cy;
    cy = t;
  }
  uint32_t xs = cx * 8, ratio = cx / cy, cur = 0;
  for (uint32_t y = 0; y < cy; y++)
    for (uint32_t x = 0; x < cx; x++) out[cur++] = y * xs + x;
  for (uint32_t i = 0; i < xs; i++) {
    for (uint32_t j = 0; j <= i; j++) {
      uint32_t x = j, y = i - j;
      if (i & 1) {
        uint32_t t = x;
        x = y;
        y = t;
      }
      if (y % ratio) continue;
      y /= ratio;
      if (x < cx && y < cy) continue;
      out[cur++] = y * xs + x;
    }
  }
  for (uint32_t ip = xs - 1; ip > 0; ip--) {
    uint32_t i = ip - 1;
    for (uint32_t j = 0; j <= i; j++) {
      uint32_t x = xs - 1 - (i - j), y = xs - 1 - j;
      if (i & 1) {
        uint32_t t = x;
        x = y;
        y = t;
      }
      if (y % ratio) continue;
      y /= ratio;
      out[cur++] = y * xs + x;
    }
  }
}

struct jx_vd {
  const jx_meta *m;
  const jx_frame *f;
  float lfq[3];
  uint32_t bw, bh, pw, ph, tw;
  float inv_gs, mul_dc[3];
  uint32_t gscale, qlf;
  uint32_t nlft[3], nqft, ndc, nbctx;
  int32_t lft[3][16];
  uint32_t qft[16];
  uint8_t bctx[39 * 16 * 64];
  float cfac, base_x, base_b, cfl_x, cfl_b;
  float *dc[3];
  uint8_t *dcidx, *acs, *sharp;
  int32_t *qf, *ytox, *ytob;
  float *qtab[17];
  uint32_t nhist;
  uint32_t *order[11][13][3];
  uint32_t *order_buf;
  jx_code ac[11];
  int nac;
  float *px[3];
  int32_t *coef[3];
  float xdm, bdm;
  int hs[3], vs[3], sub; /* chroma shifts per channel */
  int have_lf;
  int err;
};

void jx_vd_free(jx_vd *v) {
  if (!v) return;
  for (int c = 0; c < 3; c++) {
    free(v->dc[c]);
    free(v->px[c]);
    free(v->coef[c]);
  }
  free(v->dcidx);
  free(v->acs);
  free(v->sharp);
  free(v->qf);
  free(v->ytox);
  free(v->ytob);
  for (int t = 0; t < 17; t++) free(v->qtab[t]);
  free(v->order_buf);
  for (int p = 0; p < v->nac; p++) jx_code_free(&v->ac[p]);
  free(v);
}

int jx_vd_new(jx_vd **out, const jx_meta *m, const jx_frame *f,
              const float *lfq) {
  *out = NULL;
  jx_vd *v = (jx_vd *)calloc(1, sizeof(jx_vd));
  if (!v) return PD_ERR_NOMEM;
  *out = v;
  v->m = m;
  v->f = f;
  memcpy(v->lfq, lfq, sizeof(v->lfq));
  static const uint8_t mh[4] = {0, 1, 1, 0}, mv[4] = {0, 1, 0, 1};
  int xh = 0, xv = 0;
  for (int c = 0; c < 3; c++) {
    if (mh[f->jup[c]] > xh) xh = 1;
    if (mv[f->jup[c]] > xv) xv = 1;
  }
  for (int c = 0; c < 3; c++) {
    v->hs[c] = xh - mh[f->jup[c]];
    v->vs[c] = xv - mv[f->jup[c]];
    v->sub |= v->hs[c] | v->vs[c];
  }
  v->bw = ((f->cw + (8u << xh) - 1) / (8u << xh)) << xh;
  v->bh = ((f->ch + (8u << xv) - 1) / (8u << xv)) << xv;
  v->pw = v->bw * 8;
  v->ph = v->bh * 8;
  v->tw = (v->bw + 7) / 8;
  size_t nb = (size_t)v->bw * v->bh, np = (size_t)v->pw * v->ph;
  size_t nt = (size_t)v->tw * ((v->bh + 7) / 8);
  for (int c = 0; c < 3; c++) {
    v->dc[c] = (float *)calloc(nb, sizeof(float));
    v->px[c] = (float *)calloc(np, sizeof(float));
    if (!v->dc[c] || !v->px[c]) return PD_ERR_NOMEM;
    if (f->npass > 1) {
      v->coef[c] = (int32_t *)calloc(np, sizeof(int32_t));
      if (!v->coef[c]) return PD_ERR_NOMEM;
    }
  }
  v->dcidx = (uint8_t *)calloc(nb, 1);
  v->acs = (uint8_t *)malloc(nb);
  v->sharp = (uint8_t *)calloc(nb, 1);
  v->qf = (int32_t *)calloc(nb, sizeof(int32_t));
  v->ytox = (int32_t *)calloc(nt, sizeof(int32_t));
  v->ytob = (int32_t *)calloc(nt, sizeof(int32_t));
  if (!v->dcidx || !v->acs || !v->sharp || !v->qf || !v->ytox || !v->ytob)
    return PD_ERR_NOMEM;
  memset(v->acs, 0xFF, nb);
  float xd = 1, bd = 1;
  for (int i = 2; i < (int)f->xqm; i++) xd *= 0.8f;
  for (int i = (int)f->xqm; i < 2; i++) xd *= 1.25f;
  for (int i = 2; i < (int)f->bqm; i++) bd *= 0.8f;
  for (int i = (int)f->bqm; i < 2; i++) bd *= 1.25f;
  v->xdm = xd;
  v->bdm = bd;
  return PD_OK;
}

int jx_vd_lfglobal(jx_vd *v, jx_br *br) {
  static const uint32_t dgs[4] = {JX_BO(11, 1), JX_BO(11, 2049),
                                  JX_BO(12, 4097), JX_BO(16, 8193)};
  static const uint32_t dql[4] = {16, JX_BO(5, 1), JX_BO(8, 1),
                                  JX_BO(16, 1)};
  static const uint32_t dlt[4] = {JX_BO(4, 0), JX_BO(8, 16), JX_BO(16, 272),
                                  JX_BO(32, 65808)};
  static const uint32_t dqt[4] = {JX_BO(2, 0), JX_BO(3, 4), JX_BO(5, 12),
                                  JX_BO(8, 44)};
  static const uint32_t dcf[4] = {84, 256, JX_BO(8, 2), JX_BO(16, 258)};
  int err, fe = 0;
  v->gscale = jx_u32(br, dgs);
  v->qlf = jx_u32(br, dql);
  v->inv_gs = 65536.0f / (float)v->gscale;
  for (int c = 0; c < 3; c++)
    v->mul_dc[c] = v->inv_gs / (float)v->qlf * v->lfq[c];
  v->ndc = 1;
  if (jx_bits(br, 1)) {
    memcpy(v->bctx, default_ctx_map, 39);
    v->nbctx = 15;
  } else {
    for (int i = 0; i < 3; i++) {
      v->nlft[i] = jx_bits(br, 4);
      for (uint32_t j = 0; j < v->nlft[i]; j++)
        v->lft[i][j] = jx_unpack_signed(jx_u32(br, dlt));
      v->ndc *= v->nlft[i] + 1;
    }
    v->nqft = jx_bits(br, 4);
    for (uint32_t j = 0; j < v->nqft; j++) v->qft[j] = jx_u32(br, dqt) + 1;
    if (v->ndc * (v->nqft + 1) > 64) return PD_ERR_CORRUPT;
    uint32_t n = 39 * (v->nqft + 1) * v->ndc;
    if ((err = jx_ctx_map_read(br, n, v->bctx, &v->nbctx, 0))) return err;
    if (v->nbctx > 16) return PD_ERR_CORRUPT;
  }
  v->cfac = 84;
  v->base_x = 0;
  v->base_b = v->m->xyb ? 1.0f : 0.0f;
  int lx = 0, lb = 0;
  if (!jx_bits(br, 1)) {
    v->cfac = (float)jx_u32(br, dcf);
    v->base_x = jx_f16(br, &fe);
    v->base_b = jx_f16(br, &fe);
    lx = (int)jx_bits(br, 8) - 128;
    lb = (int)jx_bits(br, 8) - 128;
  }
  if (fe) return PD_ERR_CORRUPT;
  v->cfl_x = v->base_x + (float)lx / v->cfac;
  v->cfl_b = v->base_b + (float)lb / v->cfac;
  return jx_br_bad(br) ? PD_ERR_CORRUPT : PD_OK;
}

static int lf_dc(jx_vd *v, jx_br *br, uint32_t lg, const jx_tree *gt,
                 const jx_code *gc) {
  const jx_frame *f = v->f;
  uint32_t gd = f->gdim;
  uint32_t x0 = (lg % f->lgx) * gd, y0 = (lg / f->lgx) * gd;
  uint32_t w = v->bw - x0 < gd ? v->bw - x0 : gd;
  uint32_t h = v->bh - y0 < gd ? v->bh - y0 : gd;
  int ep = (int)jx_bits(br, 2);
  jx_mimg mi;
  memset(&mi, 0, sizeof(mi));
  mi.bitdepth = (int)v->m->bits;
  mi.nch = 3;
  mi.ch = (jx_chan *)calloc(3, sizeof(jx_chan));
  if (!mi.ch) return PD_ERR_NOMEM;
  static const int src[3] = {1, 0, 2}; /* X, Y, B in stream order Y X B */
  uint32_t cw[3], chh[3];
  for (int c = 0; c < 3; c++) {
    cw[c] = w >> v->hs[c];
    chh[c] = h >> v->vs[c];
    mi.ch[src[c]] = (jx_chan){cw[c], chh[c], 0, 0, NULL};
  }
  int err = jx_mod_stream(br, &mi, 1 + lg, gt, gc, 0, NULL);
  if (!err) err = jx_mod_undo(&mi, 0);
  if (!err && (mi.nch != 3 || !mi.ch[0].p || !mi.ch[1].p || !mi.ch[2].p))
    err = PD_ERR_CORRUPT;
  for (int c = 0; c < 3 && !err; c++)
    if (mi.ch[src[c]].w != cw[c] || mi.ch[src[c]].h != chh[c])
      err = PD_ERR_CORRUPT;
  if (err) {
    jx_mimg_free(&mi);
    return err;
  }
  float s = 1.0f / (float)(1 << ep);
  float fx = v->mul_dc[0] * s, fy = v->mul_dc[1] * s, fb = v->mul_dc[2] * s;
  if (v->sub) {
    for (int c = 0; c < 3; c++)
      for (uint32_t y = 0; y < chh[c]; y++)
        for (uint32_t x = 0; x < cw[c]; x++)
          v->dc[c][(size_t)((y0 >> v->vs[c]) + y) * v->bw +
                   (x0 >> v->hs[c]) + x] =
              (float)mi.ch[src[c]].p[(size_t)y * cw[c] + x] * v->mul_dc[c] * s;
  }
  for (uint32_t y = 0; y < h; y++) {
    const int32_t *qy = mi.ch[0].p + (size_t)(y >> v->vs[1]) * cw[1];
    const int32_t *qx = mi.ch[1].p + (size_t)(y >> v->vs[0]) * cw[0];
    const int32_t *qb = mi.ch[2].p + (size_t)(y >> v->vs[2]) * cw[2];
    size_t o = (size_t)(y0 + y) * v->bw + x0;
    for (uint32_t x = 0; x < w; x++) {
      int32_t vy = qy[x >> v->hs[1]], vx = qx[x >> v->hs[0]];
      int32_t vb = qb[x >> v->hs[2]];
      if (!v->sub) {
        float Y = (float)vy * fy;
        v->dc[1][o + x] = Y;
        v->dc[0][o + x] = (float)vx * fx + v->cfl_x * Y;
        v->dc[2][o + x] = (float)vb * fb + v->cfl_b * Y;
      }
      uint32_t bx = 0, by = 0, bb = 0;
      for (uint32_t t = 0; t < v->nlft[0]; t++) bx += vx > v->lft[0][t];
      for (uint32_t t = 0; t < v->nlft[1]; t++) by += vy > v->lft[1][t];
      for (uint32_t t = 0; t < v->nlft[2]; t++) bb += vb > v->lft[2][t];
      uint32_t k = (bx * (v->nlft[2] + 1) + bb) * (v->nlft[1] + 1) + by;
      v->dcidx[o + x] = (uint8_t)k;
    }
  }
  jx_mimg_free(&mi);
  return PD_OK;
}

static int lf_meta(jx_vd *v, jx_br *br, uint32_t lg, const jx_tree *gt,
                   const jx_code *gc) {
  const jx_frame *f = v->f;
  uint32_t gd = f->gdim;
  uint32_t x0 = (lg % f->lgx) * gd, y0 = (lg / f->lgx) * gd;
  uint32_t w = v->bw - x0 < gd ? v->bw - x0 : gd;
  uint32_t h = v->bh - y0 < gd ? v->bh - y0 : gd;
  uint32_t nbl = 1 + jx_bits(br, jx_ceillog2(w * h));
  jx_mimg mi;
  memset(&mi, 0, sizeof(mi));
  mi.bitdepth = (int)v->m->bits;
  mi.nch = 4;
  mi.ch = (jx_chan *)calloc(4, sizeof(jx_chan));
  if (!mi.ch) return PD_ERR_NOMEM;
  uint32_t cw = (w + 7) / 8, chh = (h + 7) / 8;
  mi.ch[0] = (jx_chan){cw, chh, 3, 3, NULL};
  mi.ch[1] = (jx_chan){cw, chh, 3, 3, NULL};
  mi.ch[2] = (jx_chan){nbl, 2, 0, 0, NULL};
  mi.ch[3] = (jx_chan){w, h, 0, 0, NULL};
  int err = jx_mod_stream(br, &mi, 1 + 2 * f->nlf + lg, gt, gc, 0, NULL);
  if (!err) err = jx_mod_undo(&mi, 0);
  if (!err && mi.nch != 4) err = PD_ERR_CORRUPT;
  for (int c = 0; c < 4 && !err; c++)
    if (!mi.ch[c].p) err = PD_ERR_CORRUPT;
  if (!err && (mi.ch[0].w != cw || mi.ch[0].h != chh || mi.ch[1].w != cw ||
               mi.ch[1].h != chh || mi.ch[2].w != nbl || mi.ch[2].h != 2 ||
               mi.ch[3].w != w || mi.ch[3].h != h))
    err = PD_ERR_CORRUPT;
  if (err) {
    jx_mimg_free(&mi);
    return err;
  }
  uint32_t tx0 = x0 / 8, ty0 = y0 / 8;
  for (uint32_t y = 0; y < chh; y++)
    for (uint32_t x = 0; x < cw; x++) {
      size_t o = (size_t)(ty0 + y) * v->tw + tx0 + x;
      v->ytox[o] = mi.ch[0].p[(size_t)y * cw + x];
      v->ytob[o] = mi.ch[1].p[(size_t)y * cw + x];
    }
  const int32_t *ra = mi.ch[2].p, *rq = mi.ch[2].p + nbl;
  uint32_t num = 0;
  uint32_t gb = gd / 8;
  for (uint32_t y = 0; y < h && !err; y++) {
    for (uint32_t x = 0; x < w; x++) {
      size_t o = (size_t)(y0 + y) * v->bw + x0 + x;
      int32_t sh = mi.ch[3].p[(size_t)y * w + x];
      if (sh < 0 || sh > 7) {
        err = PD_ERR_CORRUPT;
        break;
      }
      v->sharp[o] = (uint8_t)sh;
      if (v->acs[o] != 0xFF) continue;
      if (num >= nbl) {
        err = PD_ERR_CORRUPT;
        break;
      }
      int32_t a = ra[num], q = rq[num] + 1;
      num++;
      if (a < 0 || a > 26 || q < 1 || q > 256) {
        err = PD_ERR_CORRUPT;
        break;
      }
      uint32_t cx = acs_cx[a], cy = acs_cy[a];
      uint32_t ax = x0 + x, ay = y0 + y;
      if (x + cx > w || y + cy > h || (ax % gb) + cx > gb ||
          (ay % gb) + cy > gb) {
        err = PD_ERR_CORRUPT;
        break;
      }
      for (uint32_t iy = 0; iy < cy && !err; iy++)
        for (uint32_t ix = 0; ix < cx; ix++) {
          size_t p = o + (size_t)iy * v->bw + ix;
          if (v->acs[p] != 0xFF) {
            err = PD_ERR_CORRUPT;
            break;
          }
          v->acs[p] = (uint8_t)(a | (ix || iy ? 0x80 : 0));
          v->qf[p] = q;
        }
    }
  }
  jx_mimg_free(&mi);
  return err;
}

int jx_vd_lfgroup(jx_vd *v, jx_br *br, uint32_t lg, int part,
                  const jx_tree *gt, const jx_code *gc) {
  if (part == 0 && v->have_lf) return PD_OK;
  int err = part == 0 ? lf_dc(v, br, lg, gt, gc) : lf_meta(v, br, lg, gt, gc);
  if (!err && jx_br_bad(br)) err = PD_ERR_CORRUPT;
  return err;
}

int jx_vd_set_lf(jx_vd *v, const float *p, uint32_t w, uint32_t h) {
  if (!p || w != v->bw || h != v->bh || v->sub) return PD_ERR_CORRUPT;
  size_t n = (size_t)w * h;
  for (int c = 0; c < 3; c++) memcpy(v->dc[c], p + n * c, n * sizeof(float));
  v->have_lf = 1;
  return PD_OK;
}

static void dc_smooth(jx_vd *v) {
  uint32_t w = v->bw, h = v->bh;
  if (w <= 2 || h <= 2) return;
  const float w1 = 0.20345139757231578f, w2 = 0.0334829185968739f;
  const float w0 = 1.0f - 4.0f * (w1 + w2);
  float *out[3];
  for (int c = 0; c < 3; c++) {
    out[c] = (float *)malloc((size_t)w * h * sizeof(float));
    if (!out[c]) {
      for (int k = 0; k < c; k++) free(out[k]);
      v->err = PD_ERR_NOMEM;
      return;
    }
    memcpy(out[c], v->dc[c], (size_t)w * h * sizeof(float));
  }
  for (uint32_t y = 1; y + 1 < h; y++) {
    for (uint32_t x = 1; x + 1 < w; x++) {
      float sm[3], mc[3], gap = 0.5f;
      for (int c = 0; c < 3; c++) {
        const float *r = v->dc[c] + (size_t)y * w + x;
        const float *t = r - w, *b = r + w;
        float corner = (t[-1] + t[1]) + (b[-1] + b[1]);
        float side = (r[-1] + r[1]) + (t[0] + b[0]);
        mc[c] = r[0];
        sm[c] = corner * w2 + (side * w1 + mc[c] * w0);
        float g = (mc[c] - sm[c]) / v->mul_dc[c];
        if (g < 0) g = -g;
        if (g > gap) gap = g;
      }
      float fac = 3.0f - 4.0f * gap;
      if (fac < 0) fac = 0;
      for (int c = 0; c < 3; c++)
        out[c][(size_t)y * w + x] = (sm[c] - mc[c]) * fac + mc[c];
    }
  }
  for (int c = 0; c < 3; c++) {
    free(v->dc[c]);
    v->dc[c] = out[c];
  }
}

static int build_qtab(jx_vd *v, int t, const jx_qparam *qp) {
  if (v->qtab[t]) return PD_OK;
  size_t n = (size_t)qt_r[t] * qt_c[t] * 64;
  double *w = (double *)malloc(3 * n * sizeof(double));
  float *q = (float *)malloc(3 * n * sizeof(float));
  if (!w || !q) {
    free(w);
    free(q);
    return PD_ERR_NOMEM;
  }
  int err = qp ? table_weights(t, qp, w) : default_weights(t, w);
  for (size_t i = 0; i < 3 * n && !err; i++) {
    if (!(w[i] > 0)) err = PD_ERR_CORRUPT;
    else q[i] = (float)(1.0 / w[i]);
  }
  free(w);
  if (err) {
    free(q);
    return err;
  }
  v->qtab[t] = q;
  return PD_OK;
}

static const uint32_t ord_size[13] = {64,   64,   256,   1024, 128,
                                      256,  512,  4096,  2048, 16384,
                                      8192, 65536, 32768};

static void read_bands(jx_br *br, jx_bands *b, int *fe) {
  b->n = (int)jx_bits(br, 4) + 1;
  for (int c = 0; c < 3; c++) {
    for (int i = 0; i < b->n; i++) b->b[c][i] = jx_f16(br, fe);
    b->b[c][0] *= 64;
  }
}

static int read_qtab(jx_vd *v, jx_br *br, int t, const jx_tree *gt,
                     const jx_code *gc) {
  uint32_t mode = jx_bits(br, 3);
  if (mode == 0) return PD_OK;
  int fe = 0;
  if (mode != 7) {
    static const uint8_t na[7] = {0, 3, 6, 2, 1, 9, 0};
    static const uint8_t scaled[7] = {0, 3, 6, 0, 0, 6, 0};
    if (mode < 6 && qt_c[t] * qt_r[t] != 1) return PD_ERR_CORRUPT;
    jx_qparam q;
    memset(&q, 0, sizeof(q));
    q.mode = (int)mode;
    for (int c = 0; c < 3; c++)
      for (int i = 0; i < na[mode]; i++) {
        q.a[c][i] = jx_f16(br, &fe);
        if (i < scaled[mode]) q.a[c][i] *= 64;
        else if (mode < 5 && !(q.a[c][i] > 1e-8)) return PD_ERR_CORRUPT;
      }
    if (mode >= 3) read_bands(br, &q.b, &fe);
    if (mode == 5) read_bands(br, &q.b2, &fe);
    return fe || jx_br_bad(br) ? PD_ERR_CORRUPT : build_qtab(v, t, &q);
  }
  float den = jx_f16(br, &fe);
  if (fe || !(den > 1e-8f)) return PD_ERR_CORRUPT;
  uint32_t w = qt_c[t] * 8u, h = qt_r[t] * 8u;
  size_t n = (size_t)w * h;
  jx_mimg mi;
  memset(&mi, 0, sizeof(mi));
  mi.bitdepth = 8;
  mi.nch = 3;
  mi.ch = (jx_chan *)calloc(3, sizeof(jx_chan));
  float *q = (float *)malloc(3 * n * sizeof(float));
  int err = mi.ch && q ? PD_OK : PD_ERR_NOMEM;
  for (int c = 0; c < 3 && !err; c++) mi.ch[c] = (jx_chan){w, h, 0, 0, NULL};
  if (!err)
    err = jx_mod_stream(br, &mi, 1 + 3 * v->f->nlf + (uint32_t)t, gt, gc, 0,
                        NULL);
  if (!err) err = jx_mod_undo(&mi, 0);
  if (!err && mi.nch != 3) err = PD_ERR_CORRUPT;
  for (int c = 0; c < 3 && !err; c++) {
    if (!mi.ch[c].p || mi.ch[c].w != w || mi.ch[c].h != h) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (size_t i = 0; i < n; i++) {
      if (mi.ch[c].p[i] <= 0) err = PD_ERR_CORRUPT;
      q[n * c + i] = (float)mi.ch[c].p[i] * den;
    }
  }
  jx_mimg_free(&mi);
  if (err) free(q);
  else v->qtab[t] = q;
  return err;
}

int jx_vd_hfglobal(jx_vd *v, jx_br *br, const jx_tree *gt, const jx_code *gc) {
  const jx_frame *f = v->f;
  int err;
  if (!(f->flags & JX_SKIP_ALF) && !v->have_lf && !v->sub) dc_smooth(v);
  if (v->err) return v->err;
  if (!jx_bits(br, 1))
    for (int t = 0; t < 17; t++)
      if ((err = read_qtab(v, br, t, gt, gc))) return err;
  int used[17] = {0};
  size_t nb = (size_t)v->bw * v->bh;
  for (size_t i = 0; i < nb; i++) {
    if (v->acs[i] == 0xFF) return PD_ERR_CORRUPT;
    if (v->sub && acs_cx[v->acs[i] & 0x7F] * acs_cy[v->acs[i] & 0x7F] > 1)
      return PD_ERR_CORRUPT;
    used[acs_qt[v->acs[i] & 0x7F]] = 1;
  }
  for (int t = 0; t < 17; t++)
    if (used[t] && (err = build_qtab(v, t, NULL))) return err;
  v->nhist = 1 + jx_bits(br, jx_ceillog2(f->ngroups));
  size_t per = 0;
  for (int o = 0; o < 13; o++) per += ord_size[o];
  v->order_buf = (uint32_t *)malloc(per * 3 * (f->npass + 1) *
                                    sizeof(uint32_t));
  uint32_t *perm = (uint32_t *)malloc(65536 * sizeof(uint32_t));
  if (!v->order_buf || !perm) {
    free(perm);
    return PD_ERR_NOMEM;
  }
  uint32_t *nat[13], *cur = v->order_buf;
  for (int o = 0; o < 13; o++) {
    nat[o] = cur;
    natural_order(o, cur);
    cur += ord_size[o];
  }
  static const uint32_t duo[4] = {0x5F, 0x13, 0, JX_BO(13, 0)};
  err = PD_OK;
  for (uint32_t p = 0; p < f->npass && !err; p++) {
    uint32_t uo = jx_u32(br, duo);
    jx_code c;
    jx_dec d;
    memset(&c, 0, sizeof(c));
    memset(&d, 0, sizeof(d));
    if (uo && !(err = jx_code_read(br, 8, &c, 0)))
      err = jx_dec_init(&d, &c, br);
    for (int o = 0; o < 13 && !err; o++) {
      for (int ch = 0; ch < 3 && !err; ch++) {
        if (!(uo >> o & 1)) {
          v->order[p][o][ch] = nat[o];
          continue;
        }
        uint32_t llf = ord_size[o] / 64;
        err = jx_perm_dec(&d, br, ord_size[o], llf, perm);
        if (err) break;
        v->order[p][o][ch] = cur;
        for (uint32_t i = 0; i < ord_size[o]; i++) cur[i] = nat[o][perm[i]];
        cur += ord_size[o];
      }
    }
    if (uo && !err) err = jx_dec_end(&d);
    jx_dec_free(&d);
    jx_code_free(&c);
    if (err) break;
    err = jx_code_read(br, v->nhist * v->nbctx * 495, &v->ac[p], 0);
    if (!err) v->nac = (int)p + 1;
  }
  free(perm);
  if (!err && jx_br_bad(br)) err = PD_ERR_CORRUPT;
  return err;
}

typedef struct {
  float *m[9]; /* m[log2 N][n * N + k] = c_k cos(pi (2n + 1) k / 2N) */
  float *sec[9]; /* sec[log2 N][n] = 1 / (2 cos(pi (2n + 1) / 2N)) */
  float llf[6][32]; /* DC grid to low frequency gain, by log2 N and k */
} jx_cos;

static jx_cos g_cos;
static int g_cos_ready;

static double resample_scale(uint32_t N, uint32_t k) {
  double s = 0;
  for (int i = 0; i < 8; i++)
    s += cos_pi_frac((int64_t)(2 * i - 7) * k, 16 * (int64_t)N);
  return 8 / s;
}

static int cos_init(void) {
  if (__atomic_load_n(&g_cos_ready, __ATOMIC_ACQUIRE)) return PD_OK;
  jx_cos t;
  memset(&t, 0, sizeof(t));
  for (int l = 0; l <= 8; l++) {
    uint32_t N = 1u << l;
    t.m[l] = (float *)malloc((size_t)N * N * sizeof(float));
    if (!t.m[l]) {
      for (int k = 0; k < l; k++) free(t.m[k]);
      return PD_ERR_NOMEM;
    }
    for (uint32_t n = 0; n < N; n++)
      for (uint32_t k = 0; k < N; k++) {
        double v = cos_pi_frac((int64_t)(2 * n + 1) * k, 2 * (int64_t)N);
        if (k) v *= 1.4142135623730951;
        t.m[l][n * N + k] = (float)v;
      }
  }
  static float sec[256];
  for (int l = 1; l <= 8; l++) t.sec[l] = sec + (1 << (l - 1)) - 1;
  float sv[256];
  for (uint32_t h = 1; h <= 128; h *= 2)
    for (uint32_t k = 0; k < h; k++)
      sv[h - 1 + k] =
          (float)(0.5 / cos_pi_frac((int64_t)2 * k + 1, 4 * (int64_t)h));
  for (int l = 0; l < 6; l++)
    for (uint32_t k = 0; k < 1u << l; k++)
      t.llf[l][k] = (float)resample_scale(1u << l, k);
  static int lock;
  while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) {
  }
  if (!g_cos_ready) {
    memcpy(sec, sv, 255 * sizeof(float));
    g_cos = t;
    __atomic_store_n(&g_cos_ready, 1, __ATOMIC_RELEASE);
  } else {
    for (int l = 0; l <= 8; l++) free(t.m[l]);
  }
  __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
  return PD_OK;
}

/* storage puts the shorter side's frequency on rows; square: horizontal */
PD_INLINE size_t sidx(uint32_t H, uint32_t W, uint32_t ky, uint32_t kx) {
  return W > H ? (size_t)ky * W + kx : (size_t)kx * H + ky;
}

typedef float vf4 __attribute__((vector_size(16)));

/* Lee's recursion; t must hold 2n */
static void idct_vec(uint32_t n, vf4 *x, vf4 *t) {
  if (n == 1) return;
  if (n == 2) {
    vf4 a = x[0], b = x[1];
    x[0] = a + b;
    x[1] = a - b;
    return;
  }
  uint32_t h = n / 2;
  vf4 *e = t, *o = t + h;
  const float *sc = g_cos.sec[jx_floorlog2(n)];
  e[0] = x[0];
  o[0] = x[1] * 1.41421356237309505f;
  for (uint32_t k = 1; k < h; k++) {
    e[k] = x[2 * k];
    o[k] = x[2 * k + 1] + x[2 * k - 1];
  }
  idct_vec(h, e, x);
  idct_vec(h, o, x);
  for (uint32_t k = 0; k < h; k++) {
    vf4 q = o[k] * sc[k];
    x[k] = e[k] + q;
    x[n - 1 - k] = e[k] - q;
  }
}

static void idct_rows(uint32_t n, uint32_t m, const float *in, size_t is,
                      float *out, size_t os, int transpose) {
  vf4 x[256], t[512];
  for (uint32_t c = 0; c < m; c += 4) {
    uint32_t top = 0;
    for (uint32_t r = 0; r < n; r++) {
      const float *q = in + r * is + c;
      memcpy(&x[r], q, 16);
      if (q[0] != 0 || q[1] != 0 || q[2] != 0 || q[3] != 0) top = r;
    }
    if (top) idct_vec(n, x, t);
    else
      for (uint32_t r = 1; r < n; r++) x[r] = x[0];
    if (!transpose) {
      for (uint32_t r = 0; r < n; r++) memcpy(out + r * os + c, &x[r], 16);
      continue;
    }
    for (uint32_t r = 0; r < n; r++)
      for (uint32_t k = 0; k < 4; k++) out[(c + k) * os + r] = x[r][k];
  }
}

/* H and W must be at least 4; tmp must hold H * W floats */
static void idct2d(uint32_t H, uint32_t W, const float *S, float *out,
                   size_t stride, float *tmp) {
  if (W > H) {
    idct_rows(H, W, S, W, tmp, H, 1);
    idct_rows(W, H, tmp, H, out, stride, 1);
  } else {
    idct_rows(W, H, S, H, tmp, W, 1);
    idct_rows(H, W, tmp, W, out, stride, 0);
  }
}

static void idct2_top(float *b, uint32_t S) {
  float t[64];
  uint32_t n = S / 2;
  for (uint32_t y = 0; y < n; y++)
    for (uint32_t x = 0; x < n; x++) {
      float c00 = b[y * 8 + x], c01 = b[y * 8 + n + x];
      float c10 = b[(y + n) * 8 + x], c11 = b[(y + n) * 8 + n + x];
      t[y * 16 + x * 2] = c00 + c01 + c10 + c11;
      t[y * 16 + x * 2 + 1] = c00 + c01 - c10 - c11;
      t[(y * 2 + 1) * 8 + x * 2] = c00 - c01 + c10 - c11;
      t[(y * 2 + 1) * 8 + x * 2 + 1] = c00 - c01 - c10 + c11;
    }
  for (uint32_t y = 0; y < S; y++)
    for (uint32_t x = 0; x < S; x++) b[y * 8 + x] = t[y * 8 + x];
}

static const float afv_basis[16][16] = {
    {0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f,
     0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f},
    {0.876902929799142f, 0.2206518106944235f, -0.10140050393753763f,
     -0.1014005039375375f, 0.2206518106944236f, -0.10140050393753777f,
     -0.10140050393753772f, -0.10140050393753763f, -0.10140050393753758f,
     -0.10140050393753769f, -0.1014005039375375f, -0.10140050393753768f,
     -0.10140050393753768f, -0.10140050393753759f, -0.10140050393753763f,
     -0.10140050393753741f},
    {0.0f, 0.0f, 0.40670075830260755f, 0.44444816619734445f, 0.0f, 0.0f,
     0.19574399372042936f, 0.2929100136981264f, -0.40670075830260716f,
     -0.19574399372042872f, 0.0f, 0.11379074460448091f,
     -0.44444816619734384f, -0.29291001369812636f, -0.1137907446044814f,
     0.0f},
    {0.0f, 0.0f, -0.21255748058288748f, 0.3085497062849767f, 0.0f,
     0.4706702258572536f, -0.1621205195722993f, 0.0f, -0.21255748058287047f,
     -0.16212051957228327f, -0.47067022585725277f, -0.1464291867126764f,
     0.3085497062849487f, 0.0f, -0.14642918671266536f, 0.4251149611657548f},
    {0.0f, -0.7071067811865474f, 0.0f, 0.0f, 0.7071067811865476f, 0.0f, 0.0f,
     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {-0.4105377591765233f, 0.6235485373547691f, -0.06435071657946274f,
     -0.06435071657946266f, 0.6235485373547694f, -0.06435071657946284f,
     -0.0643507165794628f, -0.06435071657946274f, -0.06435071657946272f,
     -0.06435071657946279f, -0.06435071657946266f, -0.06435071657946277f,
     -0.06435071657946277f, -0.06435071657946273f, -0.06435071657946274f,
     -0.0643507165794626f},
    {0.0f, 0.0f, -0.4517556589999482f, 0.15854503551840063f, 0.0f,
     -0.04038515160822202f, 0.0074182263792423875f, 0.39351034269210167f,
     -0.45175565899994635f, 0.007418226379244351f, 0.1107416575309343f,
     0.08298163094882051f, 0.15854503551839705f, 0.3935103426921022f,
     0.0829816309488214f, -0.45175565899994796f},
    {0.0f, 0.0f, -0.304684750724869f, 0.5112616136591823f, 0.0f, 0.0f,
     -0.290480129728998f, -0.06578701549142804f, 0.304684750724884f,
     0.2904801297290076f, 0.0f, -0.23889773523344604f, -0.5112616136592012f,
     0.06578701549142545f, 0.23889773523345467f, 0.0f},
    {0.0f, 0.0f, 0.3017929516615495f, 0.25792362796341184f, 0.0f,
     0.16272340142866204f, 0.09520022653475037f, 0.0f, 0.3017929516615503f,
     0.09520022653475055f, -0.16272340142866173f, -0.35312385449816297f,
     0.25792362796341295f, 0.0f, -0.3531238544981624f, -0.6035859033230976f},
    {0.0f, 0.0f, 0.40824829046386274f, 0.0f, 0.0f, 0.0f, 0.0f,
     -0.4082482904638628f, -0.4082482904638635f, 0.0f, 0.0f,
     -0.40824829046386296f, 0.0f, 0.4082482904638634f, 0.408248290463863f,
     0.0f},
    {0.0f, 0.0f, 0.1747866975480809f, 0.0812611176717539f, 0.0f, 0.0f,
     -0.3675398009862027f, -0.307882213957909f, -0.17478669754808135f,
     0.3675398009862011f, 0.0f, 0.4826689115059883f, -0.08126111767175039f,
     0.30788221395790305f, -0.48266891150598584f, 0.0f},
    {0.0f, 0.0f, -0.211056010493359f, 0.185671809161103f, 0.0f, 0.0f,
     0.492158590137384f, -0.385250137092521f, 0.21105601049336f,
     -0.492158590137389f, 0.0f, 0.174194126599159f, -0.185671809161099f,
     0.38525013709252f, -0.174194126599163f, 0.0f},
    {0.0f, 0.0f, -0.14266084808807264f, -0.3416446842253372f, 0.0f,
     0.7367497537172237f, 0.24627107722075148f, -0.08574019035519306f,
     -0.14266084808807344f, 0.24627107722075137f, 0.14883399227113567f,
     -0.04768680350229251f, -0.3416446842253373f, -0.08574019035519267f,
     -0.047686803502292804f, -0.14266084808807242f},
    {0.0f, 0.0f, -0.13813540350758585f, 0.3302282550303788f, 0.0f,
     0.08755115000587084f, -0.07946706605909573f, -0.4613374887461511f,
     -0.13813540350758294f, -0.07946706605910261f, 0.49724647109535086f,
     0.12538059448563663f, 0.3302282550303805f, -0.4613374887461554f,
     0.12538059448564315f, -0.13813540350758452f},
    {0.0f, 0.0f, -0.17437602599651067f, 0.0702790691196284f, 0.0f,
     -0.2921026642334881f, 0.3623817333531167f, 0.0f, -0.1743760259965108f,
     0.36238173335311646f, 0.29210266423348785f, -0.4326608024727445f,
     0.07027906911962818f, 0.0f, -0.4326608024727457f, 0.34875205199302267f},
    {0.0f, 0.0f, 0.11354987314994337f, -0.07417504595810355f, 0.0f,
     0.19402893032594343f, -0.435190496523228f, 0.21918684838857466f,
     0.11354987314994257f, -0.4351904965232251f, 0.5550443808910661f,
     -0.25468277124066463f, -0.07417504595810233f, 0.2191868483885728f,
     -0.25468277124066413f, 0.1135498731499429f}};

static void afv_idct(int kind, const float *co, float *out, size_t st) {
  int ax = kind & 1, ay = kind / 2;
  float d0 = (co[0] + co[8] + co[1]) * 4.0f;
  float d1 = co[0] + co[8] - co[1], d2 = co[0] - co[8];
  float c16[16], px[16], blk[32], tmp[32];
  c16[0] = d0;
  for (int iy = 0; iy < 4; iy++)
    for (int ix = 0; ix < 4; ix++)
      if (ix || iy) c16[iy * 4 + ix] = co[iy * 16 + ix * 2];
  for (int i = 0; i < 16; i++) {
    float s = 0;
    for (int j = 0; j < 16; j++) s += c16[j] * afv_basis[j][i];
    px[i] = s;
  }
  for (int iy = 0; iy < 4; iy++)
    for (int ix = 0; ix < 4; ix++)
      out[(size_t)(iy + ay * 4) * st + ax * 4 + ix] =
          px[(ay ? 3 - iy : iy) * 4 + (ax ? 3 - ix : ix)];
  blk[0] = d1;
  for (int iy = 0; iy < 4; iy++)
    for (int ix = 0; ix < 4; ix++)
      if (ix || iy) blk[iy * 4 + ix] = co[iy * 16 + ix * 2 + 1];
  idct2d(4, 4, blk, out + (size_t)(ay * 4) * st + (ax ? 0 : 4), st, tmp);
  blk[0] = d2;
  for (int iy = 0; iy < 4; iy++)
    for (int ix = 0; ix < 8; ix++)
      if (ix || iy) blk[iy * 8 + ix] = co[(1 + iy * 2) * 8 + ix];
  idct2d(4, 8, blk, out + (size_t)(ay ? 0 : 4) * st, st, tmp);
}

/* pixels of one 8x8-sized special transform */
static int small_idct(int a, const float *co, float *out, size_t st) {
  float blk[64], tmp[64];
  if (a == 0) {
    idct2d(8, 8, co, out, st, tmp);
  } else if (a == 1) {
    float d[4];
    d[0] = co[0] + co[1] + co[8] + co[9];
    d[1] = co[0] + co[1] - co[8] - co[9];
    d[2] = co[0] - co[1] + co[8] - co[9];
    d[3] = co[0] - co[1] - co[8] + co[9];
    for (int y = 0; y < 2; y++)
      for (int x = 0; x < 2; x++) {
        float rs = 0;
        for (int iy = 0; iy < 4; iy++)
          for (int ix = 0; ix < 4; ix++)
            if (ix || iy) rs += co[(y + iy * 2) * 8 + x + ix * 2];
        float *p = out + (size_t)(4 * y) * st + 4 * x;
        float ctr = d[y * 2 + x] - rs * (1.0f / 16);
        p[st + 1] = ctr;
        for (int iy = 0; iy < 4; iy++)
          for (int ix = 0; ix < 4; ix++) {
            if (ix == 1 && iy == 1) continue;
            p[iy * st + ix] = co[(y + iy * 2) * 8 + x + ix * 2] + ctr;
          }
        p[0] = co[(y + 2) * 8 + x + 2] + ctr;
      }
  } else if (a == 2) {
    memcpy(blk, co, sizeof(blk));
    idct2_top(blk, 2);
    idct2_top(blk, 4);
    idct2_top(blk, 8);
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++) out[y * st + x] = blk[y * 8 + x];
  } else if (a == 3) {
    float d[4] = {co[0] + co[1] + co[8] + co[9], co[0] + co[1] - co[8] - co[9],
                  co[0] - co[1] + co[8] - co[9],
                  co[0] - co[1] - co[8] + co[9]};
    for (int y = 0; y < 2; y++)
      for (int x = 0; x < 2; x++) {
        blk[0] = d[y * 2 + x];
        for (int iy = 0; iy < 4; iy++)
          for (int ix = 0; ix < 4; ix++)
            if (ix || iy) blk[iy * 4 + ix] = co[(y + iy * 2) * 8 + x + ix * 2];
        idct2d(4, 4, blk, out + (size_t)(4 * y) * st + 4 * x, st, tmp);
      }
  } else if (a == 12 || a == 13) {
    float d[2] = {co[0] + co[8], co[0] - co[8]};
    for (int h = 0; h < 2; h++) {
      blk[0] = d[h];
      for (int iy = 0; iy < 4; iy++)
        for (int ix = 0; ix < 8; ix++)
          if (ix || iy) blk[iy * 8 + ix] = co[(h + iy * 2) * 8 + ix];
      if (a == 12) idct2d(4, 8, blk, out + (size_t)(4 * h) * st, st, tmp);
      else idct2d(8, 4, blk, out + 4 * h, st, tmp);
    }
  } else {
    afv_idct(a - 14, co, out, st);
  }
  return PD_OK;
}

/* dequantizes and reconstructs the block at (bx, by); q is 3 x size */
static int recon_block(jx_vd *v, uint32_t bx, uint32_t by, const int32_t *q,
                       float *co, float *tmp) {
  size_t o = (size_t)by * v->bw + bx;
  int a = v->acs[o] & 0x7F;
  uint32_t cx = acs_cx[a], cy = acs_cy[a], cov = cx * cy, n = 64 * cov;
  uint32_t H = cy * 8, W = cx * 8;
  const float *tab = v->qtab[acs_qt[a]];
  const float *qb = v->m->qbias;
  float scale = v->inv_gs / (float)v->qf[o];
  size_t tile = (size_t)(by / 8) * v->tw + bx / 8;
  float xcc = v->base_x + (float)v->ytox[tile] / v->cfac;
  float bcc = v->base_b + (float)v->ytob[tile] / v->cfac;
  static const int corder[3] = {1, 0, 2};
  for (int ci = 0; ci < 3; ci++) {
    int c = corder[ci];
    float mul = scale * (c == 0 ? v->xdm : c == 2 ? v->bdm : 1.0f);
    const int32_t *qc = q + (size_t)c * n;
    float *oc = co + (size_t)c * n;
    const float *tc = tab + (size_t)c * n;
    float b1 = qb[c], b3 = qb[3];
    for (uint32_t i = 0; i < n; i++) {
      float qv = (float)qc[i], mag = __builtin_fabsf(qv);
      float adj = mag > 1 ? qv - b3 / (mag > 1 ? qv : 1.0f) : qv * b1;
      oc[i] = adj * tc[i] * mul;
    }
  }
  for (uint32_t i = 0; i < n; i++) {
    co[i] += xcc * co[n + i];
    co[2 * n + i] += bcc * co[n + i];
  }
  for (int c = 0; c < 3; c++) {
    float *oc = co + (size_t)c * n;
    const float *dc = v->dc[c] + (size_t)(by >> v->vs[c]) * v->bw +
                      (bx >> v->hs[c]);
    if (cov == 1) {
      oc[0] = dc[0];
      continue;
    }
    /* LLF: scaled DCT of the block's DC grid */
    const float *ccx = g_cos.m[jx_floorlog2(cx)];
    const float *ccy = g_cos.m[jx_floorlog2(cy)];
    const float *lx = g_cos.llf[jx_floorlog2(cx)];
    const float *ly = g_cos.llf[jx_floorlog2(cy)];
    for (uint32_t ky = 0; ky < cy; ky++)
      for (uint32_t kx = 0; kx < cx; kx++) {
        double s = 0;
        for (uint32_t iy = 0; iy < cy; iy++)
          for (uint32_t ix = 0; ix < cx; ix++)
            s += (double)dc[(size_t)iy * v->bw + ix] * ccy[iy * cy + ky] *
                 ccx[ix * cx + kx];
        s /= (double)cov;
        s *= (double)ly[ky] * lx[kx];
        oc[sidx(H, W, ky, kx)] = (float)s;
      }
  }
  for (int c = 0; c < 3; c++) {
    uint32_t sx = bx >> v->hs[c], sy = by >> v->vs[c];
    if (sx << v->hs[c] != bx || sy << v->vs[c] != by) continue;
    float *dst = v->px[c] + (size_t)sy * 8 * v->pw + (size_t)sx * 8;
    const float *oc = co + (size_t)c * n;
    if (cov == 1) {
      int err = small_idct(a, oc, dst, v->pw);
      if (err) return err;
    } else {
      idct2d(H, W, oc, dst, v->pw, tmp);
    }
  }
  return PD_OK;
}

int jx_vd_group(jx_vd *v, jx_br *br, uint32_t pass, uint32_t g) {
  const jx_frame *f = v->f;
  int err = cos_init();
  if (err) return err;
  uint32_t gb = f->gdim / 8;
  uint32_t bx0 = (g % f->gx) * gb, by0 = (g / f->gx) * gb;
  uint32_t gw = v->bw - bx0 < gb ? v->bw - bx0 : gb;
  uint32_t gh = v->bh - by0 < gb ? v->bh - by0 : gb;
  uint32_t sel = jx_bits(br, jx_ceillog2(v->nhist));
  if (sel >= v->nhist || (int)pass >= v->nac) return PD_ERR_CORRUPT;
  int last = pass + 1 == f->npass;
  int shift = last ? 0 : (int)f->shift[pass];
  uint32_t nb = v->nbctx, base = sel * 495 * nb;
  uint8_t *nzm = (uint8_t *)malloc((size_t)3 * gb * gb);
  int32_t *q = (int32_t *)malloc((size_t)3 * 65536 * sizeof(int32_t));
  float *co = (float *)malloc((size_t)3 * 65536 * sizeof(float));
  float *tmp = (float *)malloc((size_t)65536 * sizeof(float));
  jx_dec d;
  memset(&d, 0, sizeof(d));
  if (!nzm || !q || !co || !tmp) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  if ((err = jx_dec_init(&d, &v->ac[pass], br))) goto out;
  for (uint32_t by = 0; by < gh && !err; by++) {
    if (jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (uint32_t bx = 0; bx < gw && !err; bx++) {
      size_t o = (size_t)(by0 + by) * v->bw + bx0 + bx;
      if (v->acs[o] & 0x80) continue;
      int a = v->acs[o];
      uint32_t cx = acs_cx[a], cy = acs_cy[a], cov = cx * cy;
      uint32_t lc = (uint32_t)jx_ceillog2(cov), size = 64 * cov;
      uint32_t ord = acs_ord[a], qi = 0, qfv = (uint32_t)v->qf[o];
      for (uint32_t t = 0; t < v->nqft; t++) qi += qfv > v->qft[t];
      static const int corder[3] = {1, 0, 2};
      for (int ci = 0; ci < 3 && !err; ci++) {
        int c = corder[ci];
        uint32_t sx = bx >> v->hs[c], sy = by >> v->vs[c];
        if (sx << v->hs[c] != bx || sy << v->vs[c] != by) {
          memset(q + (size_t)c * size, 0, size * sizeof(int32_t));
          continue;
        }
        uint32_t cm = c < 2 ? (uint32_t)(c ^ 1) : 2;
        uint32_t bc = v->bctx[((cm * 13 + ord) * (v->nqft + 1) + qi) *
                                  v->ndc +
                              v->dcidx[o]];
        uint8_t *nz = nzm + (size_t)c * gb * gb;
        uint32_t pred;
        if (sx == 0 && sy == 0) pred = 32;
        else if (sx == 0) pred = nz[(sy - 1) * gb];
        else if (sy == 0) pred = nz[sx - 1];
        else pred = (nz[(sy - 1) * gb + sx] + nz[sy * gb + sx - 1] + 1) / 2;
        if (pred > 64) pred = 64;
        uint32_t pc = pred < 8 ? pred : 4 + pred / 2;
        uint32_t nzc = jx_dec_uint(&d, br, base + pc * nb + bc);
        if (nzc > size - cov) {
          err = PD_ERR_CORRUPT;
          break;
        }
        uint8_t st = (uint8_t)((nzc + cov - 1) >> lc);
        for (uint32_t iy = 0; iy < cy; iy++)
          for (uint32_t ix = 0; ix < cx; ix++)
            nz[(sy + iy) * gb + sx + ix] = st;
        int32_t *qc;
        if (v->coef[c]) {
          qc = v->coef[c] + ((size_t)(by0 + by) * 8) * v->pw +
               (size_t)(bx0 + bx) * 8;
        } else {
          qc = q + (size_t)c * size;
          memset(qc, 0, size * sizeof(int32_t));
        }
        uint32_t W8 = cx * 8;
        const uint32_t *order = v->order[pass][ord][c];
        uint32_t ho = base + nb * 37 + 458 * bc;
        uint32_t prev = nzc > size / 16 ? 0 : 1;
        for (uint32_t k = cov; k < size && nzc > 0; k++) {
          if (nzc > size - k) break;
          uint32_t nl = (nzc + cov - 1) >> lc, kk = k >> lc;
          uint32_t ctx = ho + (nz_ctx[nl] + freq_ctx[kk]) * 2 + prev;
          uint32_t u = jx_dec_uint(&d, br, ctx);
          int32_t cv = jx_unpack_signed(u);
          uint32_t pos = order[k];
          if (v->coef[c])
            qc[(size_t)(pos / W8) * v->pw + pos % W8] +=
                (int32_t)((uint32_t)cv << shift);
          else
            qc[pos] = cv;
          prev = u != 0;
          nzc -= prev;
        }
        if (nzc || d.err) err = PD_ERR_CORRUPT;
      }
      if (err || !last) continue;
      if (v->coef[0]) {
        for (int c = 0; c < 3; c++) {
          const int32_t *src = v->coef[c] + ((size_t)(by0 + by) * 8) * v->pw +
                               (size_t)(bx0 + bx) * 8;
          uint32_t W8 = cx * 8;
          for (uint32_t i = 0; i < size; i++)
            q[(size_t)c * size + i] = src[(size_t)(i / W8) * v->pw + i % W8];
        }
      }
      err = recon_block(v, bx0 + bx, by0 + by, q, co, tmp);
    }
  }
  if (!err) err = jx_dec_end(&d);
out:
  jx_dec_free(&d);
  free(nzm);
  free(q);
  free(co);
  free(tmp);
  return err;
}

PD_INLINE uint32_t mirror(int64_t x, int64_t n) {
  while (x < 0 || x >= n) x = x < 0 ? -x - 1 : 2 * n - 1 - x;
  return (uint32_t)x;
}

enum { PAD = 3, BAND = 32 };

typedef struct {
  const jx_frame *f;
  uint32_t w, h, bw;
  float *const *out;
  float *in[3];
  const float *isig;
  float cs[3], sm, bsm;
  int kind, err;
} filt;

/* copies the planes with a mirrored border: the filters skip edge cases */
static void pad_task(void *ctx, int i) {
  filt *t = (filt *)ctx;
  uint32_t w = t->w;
  size_t s = (size_t)w + 2 * PAD;
  int64_t y0 = (int64_t)i * BAND, y1 = y0 + BAND, end = (int64_t)t->h + PAD;
  if (i == 0) y0 = -PAD;
  if (y1 >= (int64_t)t->h) y1 = end;
  for (int c = 0; c < 3; c++)
    for (int64_t y = y0; y < y1; y++) {
      const float *r = t->out[c] + (size_t)mirror(y, t->h) * w;
      float *d = t->in[c] + (size_t)(y + PAD) * s;
      memcpy(d + PAD, r, w * sizeof(float));
      for (int k = 1; k <= PAD; k++) {
        d[PAD - k] = r[mirror(-k, w)];
        d[PAD + w - 1 + k] = r[mirror((int64_t)w - 1 + k, w)];
      }
    }
}

static void gab_task(void *ctx, int i) {
  filt *t = (filt *)ctx;
  const jx_frame *f = t->f;
  size_t s = (size_t)t->w + 2 * PAD;
  uint32_t y1 = (uint32_t)(i + 1) * BAND < t->h ? (uint32_t)(i + 1) * BAND
                                                : t->h;
  for (int c = 0; c < 3; c++) {
    float w1 = 0.115169525f, w2 = 0.061248592f;
    if (f->gab_custom) {
      w1 = f->gab_w[2 * c];
      w2 = f->gab_w[2 * c + 1];
    }
    float k0 = 1.0f / (1.0f + 4.0f * (w1 + w2)), k1 = w1 * k0, k2 = w2 * k0;
    for (uint32_t y = (uint32_t)i * BAND; y < y1; y++) {
      const float *m = t->in[c] + (size_t)(y + PAD) * s + PAD;
      const float *a = m - s, *b = m + s;
      float *o = t->out[c] + (size_t)y * t->w;
      for (uint32_t x = 0; x < t->w; x++) {
        float side = (m[(int64_t)x - 1] + m[x + 1]) + (a[x] + b[x]);
        float corner = (a[(int64_t)x - 1] + a[x + 1]) +
                       (b[(int64_t)x - 1] + b[x + 1]);
        o[x] = m[x] * k0 + side * k1 + corner * k2;
      }
    }
  }
}

/* one EPF pass; kind 0 uses 12 neighbours, 1 and 2 use 4 */
static void epf_task(void *ctx, int i) {
  static const int8_t k12[12][2] = {{-2, 0}, {-1, -1}, {-1, 0}, {-1, 1},
                                    {0, -2}, {0, -1},  {0, 1},  {0, 2},
                                    {1, -1}, {1, 0},   {1, 1},  {2, 0}};
  static const int8_t k4[4][2] = {{-1, 0}, {0, -1}, {0, 1}, {1, 0}};
  filt *t = (filt *)ctx;
  uint32_t w = t->w;
  int64_t s = (int64_t)w + 2 * PAD;
  int nk = t->kind == 0 ? 12 : 4;
  const int8_t(*kn)[2] = t->kind == 0 ? k12 : k4;
  uint32_t y1 = (uint32_t)(i + 1) * BAND < t->h ? (uint32_t)(i + 1) * BAND
                                                : t->h;
  int nr = t->kind == 2 ? 1 : 3;
  size_t rw = (size_t)w + 2;
  float *buf = (float *)malloc(rw * (size_t)(nk * nr + 5) * sizeof(float));
  if (!buf) {
    t->err = PD_ERR_NOMEM;
    return;
  }
  /* rows are kept because each one is needed by three values of y */
  float *dist = buf + 5 * rw, *inv = buf + 3 * rw, *ws = inv + rw;
  float *acc[3] = {buf, buf + rw, buf + 2 * rw};
  uint32_t y0 = (uint32_t)i * BAND;
  for (uint32_t y = y0; y < y1; y++) {
    const float *in[3];
    for (int c = 0; c < 3; c++) {
      in[c] = t->in[c] + (int64_t)(y + PAD) * s + PAD;
      memcpy(acc[c], in[c], w * sizeof(float));
    }
    int edge = (y & 7) == 0 || (y & 7) == 7;
    const float *sg = t->isig + (size_t)(y / 8) * t->bw;
    for (uint32_t x = 0; x < w; x++) {
      int e = edge || (x & 7) == 0 || (x & 7) == 7;
      float is = t->bw ? sg[x / 8] : t->isig[0];
      /* the spec leaves blocks below this sigma unfiltered */
      inv[x] = is < -3.90524291751269967f ? -1e30f : is * (e ? t->bsm : t->sm);
      ws[x] = 1.0f;
    }
    for (int k = 0; k < nk; k++) {
      int64_t off = kn[k][0] * s + kn[k][1];
      const float *d[3];
      for (int r = 0; r < nr; r++) {
        int64_t dy = nr == 1 ? 0 : r - 1;
        float *o = dist + (size_t)(k * nr) * rw +
                   (size_t)((y + (uint32_t)r) % (uint32_t)nr) * rw + 1;
        d[r] = o;
        if (y > y0 && r + 1 < nr) continue;
        const float *a = in[0] + dy * s, *b = in[1] + dy * s;
        const float *e = in[2] + dy * s;
        float c0 = t->cs[0], c1 = t->cs[1], c2 = t->cs[2];
        for (int64_t x = -1; x <= (int64_t)w; x++)
          o[x] = __builtin_fabsf(a[x] - a[x + off]) * c0 +
                 __builtin_fabsf(b[x] - b[x + off]) * c1 +
                 __builtin_fabsf(e[x] - e[x + off]) * c2;
      }
      const float *n0 = in[0] + off, *n1 = in[1] + off, *n2 = in[2] + off;
      float *a0 = acc[0], *a1 = acc[1], *a2 = acc[2];
      const float *m = d[nr / 2], *u = d[0], *l = d[nr - 1];
      for (int64_t x = 0; x < (int64_t)w; x++) {
        float sad = m[x];
        if (nr == 3) sad += (m[x - 1] + m[x + 1]) + (u[x] + l[x]);
        float wt = sad * inv[x] + 1.0f;
        wt = wt > 0 && inv[x] > -1e29f ? wt : 0;
        a0[x] += wt * n0[x];
        a1[x] += wt * n1[x];
        a2[x] += wt * n2[x];
        ws[x] += wt;
      }
    }
    for (int c = 0; c < 3; c++) {
      float *o = t->out[c] + (size_t)y * w;
      for (uint32_t x = 0; x < w; x++) o[x] = acc[c][x] / ws[x];
    }
  }
  free(buf);
}

int jx_filters(const jx_vd *v, const jx_frame *f, float *const *planes,
               int threads) {
  if (!f->gab && !f->epf_iters) return PD_OK;
  filt t;
  memset(&t, 0, sizeof(t));
  t.f = f;
  t.w = f->cw;
  t.h = f->ch;
  t.out = planes;
  size_t pn = ((size_t)t.w + 2 * PAD) * ((size_t)t.h + 2 * PAD);
  size_t nb = v ? (size_t)v->bw * v->bh : 1;
  float *buf = (float *)malloc(3 * pn * sizeof(float));
  float *isig = (float *)malloc(nb * sizeof(float));
  if (!buf || !isig) {
    free(buf);
    free(isig);
    return PD_ERR_NOMEM;
  }
  for (int c = 0; c < 3; c++) t.in[c] = buf + pn * c;
  int bands = (int)((t.h + BAND - 1) / BAND);
  if (f->gab) {
    pd_parallel_for(bands, threads, pad_task, &t);
    pd_parallel_for(bands, threads, gab_task, &t);
  }
  t.isig = isig;
  if (v && f->epf_iters) {
    float qmul = f->epf_s0 >= 0 && f->epf_qmul > 0 ? f->epf_qmul : 0.46f;
    float qscale = (float)v->gscale / 65536.0f;
    t.bw = v->bw;
    for (size_t i = 0; i < nb; i++) {
      float sq = qmul / (qscale * (float)v->qf[i] * -1.1715728752538099f);
      float lut = f->epf_sharp[0] >= 0 ? f->epf_sharp[v->sharp[i]]
                                       : (float)v->sharp[i] / 7.0f;
      float sg = sq * lut;
      if (sg > -1e-4f) sg = -1e-4f;
      isig[i] = 1.0f / sg;
    }
  } else {
    float sg = f->epf_mod_sigma > 1e-4f ? f->epf_mod_sigma : 1e-4f;
    isig[0] = -1.1715728752538099f / sg;
  }
  float s0 = 0.9f, s2 = 6.5f, bm = 2.0f / 3.0f;
  if (f->epf_s0 >= 0) {
    s0 = f->epf_s0;
    s2 = f->epf_s2;
    bm = f->epf_border;
  }
  static const float dcs[3] = {40.0f, 5.0f, 3.5f};
  for (int c = 0; c < 3; c++)
    t.cs[c] = f->epf_chan[0] >= 0 ? f->epf_chan[c] : dcs[c];
  for (int k = f->epf_iters >= 3 ? 0 : 1; f->epf_iters && k < 3; k++) {
    if (k == 2 && f->epf_iters < 2) break;
    t.kind = k;
    t.sm = 1.65f * (k == 0 ? s0 : k == 2 ? s2 : 1.0f);
    t.bsm = t.sm * bm;
    pd_parallel_for(bands, threads, pad_task, &t);
    pd_parallel_for(bands, threads, epf_task, &t);
  }
  free(buf);
  free(isig);
  return t.err;
}

#define TF_LUT 4096

/* encoded value as a function of sqrt(linear), sampled for interpolation */
static void build_tf(const jx_meta *m, float *lut) {
  for (int i = 0; i <= TF_LUT; i++) {
    double t = (double)i / TF_LUT, lin = t * t, e;
    if (m->tf == -1) {
      e = lin > 0 ? pd_pow(lin, (double)m->gamma * 1e-7) : 0;
    } else if (m->tf == 8) {
      e = lin;
    } else if (m->tf == 17) {
      e = lin > 0 ? pd_pow(lin, 1 / 2.6) : 0;
    } else if (m->tf == 1) {
      e = lin < 0.018053968510807 ? lin * 4.5
                                  : 1.09929682680944 * pd_pow(lin, 0.45) -
                                        0.09929682680944;
    } else {
      e = lin <= 0.0031308 ? lin * 12.92
                           : 1.055 * pd_pow(lin, 1 / 2.4) - 0.055;
    }
    lut[i] = (float)e;
  }
  lut[TF_LUT + 1] = lut[TF_LUT];
}

typedef struct {
  const jx_meta *m;
  float *const *p;
  size_t n;
  float cb[3], mat[9], lut[TF_LUT + 2];
} ct_ctx;

enum { CT_RUN = 1 << 16 };

static void xyb_task(void *ctx, int k) {
  ct_ctx *t = (ct_ctx *)ctx;
  const float *b = t->m->obias, *cb = t->cb, *mat = t->mat, *lut = t->lut;
  size_t end = (size_t)(k + 1) * CT_RUN < t->n ? (size_t)(k + 1) * CT_RUN
                                               : t->n;
  enum { RUN = 256 };
  float v[3][RUN];
  int32_t ix[RUN];
  for (size_t at = (size_t)k * CT_RUN; at < end; at += RUN) {
    float *p0 = t->p[0] + at, *p1 = t->p[1] + at, *p2 = t->p[2] + at;
    size_t n = end - at < RUN ? end - at : RUN;
    for (size_t i = 0; i < n; i++) {
      float l = (p1[i] + p0[i]) - cb[0], mm = (p1[i] - p0[i]) - cb[1];
      float s = p2[i] - cb[2];
      l = l * l * l + b[0];
      mm = mm * mm * mm + b[1];
      s = s * s * s + b[2];
      v[0][i] = mat[0] * l + mat[1] * mm + mat[2] * s;
      v[1][i] = mat[3] * l + mat[4] * mm + mat[5] * s;
      v[2][i] = mat[6] * l + mat[7] * mm + mat[8] * s;
    }
    for (int c = 0; c < 3; c++) {
      float *q = v[c], *o = t->p[c] + at;
      for (size_t i = 0; i < n; i++) {
        float x = q[i] > 0 ? q[i] : 0;
        x = __builtin_sqrtf(x < 1 ? x : 1) * TF_LUT;
        ix[i] = (int32_t)x;
        q[i] = x - (float)ix[i];
      }
      for (size_t i = 0; i < n; i++) {
        const float *e = lut + ix[i];
        o[i] = e[0] + (e[1] - e[0]) * q[i];
      }
    }
  }
}

static void ycc_task(void *ctx, int k) {
  ct_ctx *t = (ct_ctx *)ctx;
  size_t end = (size_t)(k + 1) * CT_RUN < t->n ? (size_t)(k + 1) * CT_RUN
                                               : t->n;
  float *p0 = t->p[0], *p1 = t->p[1], *p2 = t->p[2];
  for (size_t i = (size_t)k * CT_RUN; i < end; i++) {
    float y = p1[i] + 128.0f / 255, cb = p0[i], cr = p2[i];
    p0[i] = y + 1.402f * cr;
    p1[i] = y - (0.114f * 1.772f / 0.587f) * cb -
            (0.299f * 1.402f / 0.587f) * cr;
    p2[i] = y + 1.772f * cb;
  }
}

int jx_to_rgb(const jx_meta *m, const jx_frame *f, float *const *p, size_t n,
              int threads) {
  if (!m->xyb && !f->ycbcr) return PD_OK;
  ct_ctx *t = (ct_ctx *)malloc(sizeof(ct_ctx));
  if (!t) return PD_ERR_NOMEM;
  t->m = m;
  t->p = p;
  t->n = n;
  int runs = (int)((n + CT_RUN - 1) / CT_RUN);
  if (f->ycbcr) {
    pd_parallel_for(runs, threads, ycc_task, t);
  } else {
    build_tf(m, t->lut);
    for (int i = 0; i < 3; i++) t->cb[i] = (float)cbrt_d(m->obias[i]);
    float isc = 255.0f / (m->intensity > 0 ? m->intensity : 255.0f);
    for (int i = 0; i < 9; i++) t->mat[i] = m->opsin[i] * isc;
    pd_parallel_for(runs, threads, xyb_task, t);
  }
  free(t);
  return PD_OK;
}

typedef struct {
  const jx_vd *v;
  float *const *planes;
} fin_ctx;

/* crops to the image and doubles subsampled chroma with 3/4, 1/4 weights */
static void fin_task(void *ctx, int i) {
  const fin_ctx *t = (const fin_ctx *)ctx;
  const jx_vd *v = t->v;
  uint32_t w = v->f->cw, h = v->f->ch, st = v->pw;
  uint32_t y1 = (uint32_t)(i + 1) * BAND < h ? (uint32_t)(i + 1) * BAND : h;
  for (int c = 0; c < 3; c++) {
    int hs = v->hs[c], vs = v->vs[c];
    uint32_t sw = (w + (1u << hs) - 1) >> hs, sh = (h + (1u << vs) - 1) >> vs;
    for (uint32_t y = (uint32_t)i * BAND; y < y1; y++) {
      float *o = t->planes[c] + (size_t)y * w;
      uint32_t sy = y >> vs, ny = sy;
      if (vs) ny = y & 1 ? (sy + 1 < sh ? sy + 1 : sy) : (sy ? sy - 1 : 0);
      const float *a = v->px[c] + (size_t)sy * st;
      const float *b = v->px[c] + (size_t)ny * st;
      if (!hs) {
        if (!vs) memcpy(o, a, w * sizeof(float));
        else
          for (uint32_t x = 0; x < w; x++) o[x] = a[x] * 0.75f + b[x] * 0.25f;
        continue;
      }
      float q = vs ? 0.75f : 1.0f, r = vs ? 0.25f : 0.0f;
      float prev = a[0] * q + b[0] * r, cur = prev;
      for (uint32_t x = 0; x < sw; x++) {
        uint32_t nx = x + 1 < sw ? x + 1 : x;
        float next = a[nx] * q + b[nx] * r;
        o[2 * x] = cur * 0.75f + prev * 0.25f;
        if (2 * x + 1 < w) o[2 * x + 1] = cur * 0.75f + next * 0.25f;
        prev = cur;
        cur = next;
      }
    }
  }
}

void jx_vd_finish(const jx_vd *v, float *const *planes, int threads) {
  fin_ctx t = {v, planes};
  pd_parallel_for((int)((v->f->ch + BAND - 1) / BAND), threads, fin_task, &t);
}

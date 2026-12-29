#include "jxl.h"

static void wr32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i));
}

/* ---- 3x3 matrices, row major ---- */

static void mul33(const double *a, const double *b, double *o) {
  double t[9];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] +
                     a[i * 3 + 2] * b[6 + j];
  memcpy(o, t, sizeof(t));
}

static int inv33(const double *m, double *o) {
  double a = m[4] * m[8] - m[5] * m[7], b = m[5] * m[6] - m[3] * m[8];
  double c = m[3] * m[7] - m[4] * m[6];
  double det = m[0] * a + m[1] * b + m[2] * c;
  if (det < 1e-9 && det > -1e-9) return PD_ERR_CORRUPT;
  double t[9] = {a, m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                 b, m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                 c, m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
  for (int i = 0; i < 9; i++) o[i] = t[i] / det;
  return PD_OK;
}

static void white_xy(const jx_meta *m, double *x, double *y) {
  *x = 0.3127, *y = 0.3290;
  if (m->white == 2) *x = m->wxy[0] * 1e-6, *y = m->wxy[1] * 1e-6;
  if (m->white == 10) *x = *y = 1.0 / 3;
  if (m->white == 11) *x = 0.314, *y = 0.351;
}

/* Bradford adaptation from white (x, y) to the ICC D50 white */
static int adapt_d50(double x, double y, double *o) {
  static const double br[9] = {0.8951,  0.2664, -0.1614, -0.7502, 1.7135,
                               0.0367, 0.0389, -0.0685, 1.0296};
  static const double d50[3] = {0.9642, 1.0, 0.8249};
  if (y < 1e-6) return PD_ERR_CORRUPT;
  double w[3] = {x / y, 1, (1 - x - y) / y}, s[9] = {0}, bi[9];
  for (int i = 0; i < 3; i++) {
    double a = 0, b = 0;
    for (int j = 0; j < 3; j++) {
      a += br[i * 3 + j] * d50[j];
      b += br[i * 3 + j] * w[j];
    }
    if (b < 1e-6) return PD_ERR_CORRUPT;
    s[i * 4] = a / b;
  }
  int err = inv33(br, bi);
  if (err) return err;
  mul33(s, br, s);
  mul33(bi, s, o);
  return PD_OK;
}

/* linear RGB to D50 XYZ; its columns are the ICC colorants */
static int rgb_to_d50(const jx_meta *m, double *o) {
  static const double srgb[6] = {0.639998656, 0.330010138, 0.300003784,
                                 0.600003357, 0.150002046, 0.059997204};
  static const double p3[6] = {0.68, 0.32, 0.265, 0.69, 0.15, 0.06};
  static const double bt2100[6] = {0.708, 0.292, 0.17, 0.797, 0.131, 0.046};
  double p[6], wx, wy, a[9], c[9], ci[9];
  memcpy(p, m->prim == 11 ? p3 : m->prim == 9 ? bt2100 : srgb, sizeof(p));
  if (m->prim == 2)
    for (int i = 0; i < 6; i++) p[i] = m->pxy[i] * 1e-6;
  white_xy(m, &wx, &wy);
  int err = adapt_d50(wx, wy, a);
  if (err) return err;
  for (int i = 0; i < 3; i++) {
    double x = p[2 * i], y = p[2 * i + 1];
    if (y < 1e-6) return PD_ERR_CORRUPT;
    c[i] = x / y;
    c[3 + i] = 1;
    c[6 + i] = (1 - x - y) / y;
  }
  if ((err = inv33(c, ci))) return err;
  double w[3] = {wx / wy, 1, (1 - wx - wy) / wy};
  for (int i = 0; i < 3; i++) {
    double s = ci[i * 3] * w[0] + ci[i * 3 + 1] * w[1] + ci[i * 3 + 2] * w[2];
    for (int k = 0; k < 3; k++) c[k * 3 + i] *= s;
  }
  mul33(a, c, o);
  return PD_OK;
}

/* ---- ICC profile for the enumerated color spaces ---- */

static uint32_t s15f16(double v) {
  return (uint32_t)(int32_t)(v * 65536 + (v < 0 ? -0.5 : 0.5));
}

static void put_xyz(uint8_t *p, double x, double y, double z) {
  memcpy(p, "XYZ ", 4);
  wr32(p + 8, s15f16(x));
  wr32(p + 12, s15f16(y));
  wr32(p + 16, s15f16(z));
}

static void put_mluc(uint8_t *p, const char *s, uint32_t n) {
  memcpy(p, "mluc", 4);
  wr32(p + 8, 1);
  wr32(p + 12, 12);
  memcpy(p + 16, "enUS", 4);
  wr32(p + 20, 2 * n);
  wr32(p + 24, 28);
  for (uint32_t i = 0; i < n; i++) p[29 + 2 * i] = (uint8_t)s[i];
}

static int make_icc(jx_meta *m) {
  double c[9], ad[9], wx, wy;
  int gray = m->cspace == 1, err;
  white_xy(m, &wx, &wy);
  if ((err = adapt_d50(wx, wy, ad))) return err;
  if (!gray && (err = rgb_to_d50(m, c))) return err;
  enum { DESC = 48, CPRT = 40, CHAD = 44, TRC = 32 };
  uint32_t nt = gray ? 5 : 10;
  uint32_t pos = 128 + 4 + 12 * nt;
  uint32_t total = pos + DESC + CPRT + CHAD + 20 + TRC + (gray ? 0 : 60);
  uint8_t *b = (uint8_t *)calloc(total, 1);
  if (!b) return PD_ERR_NOMEM;
  wr32(b, total);
  wr32(b + 8, 0x04300000);
  memcpy(b + 12, gray ? "mntrGRAYXYZ " : "mntrRGB XYZ ", 12);
  b[24] = 0x07, b[25] = 0xE0, b[27] = 1, b[29] = 1;
  memcpy(b + 36, "acsp", 4);
  wr32(b + 64, (uint32_t)m->intent);
  wr32(b + 68, 0xF6D6);
  wr32(b + 72, 0x10000);
  wr32(b + 76, 0xD32D);
  wr32(b + 128, nt);
  uint8_t *t = b + 132;
#define TAG(sig, len)                                                          \
  (memcpy(t, sig, 4), wr32(t + 4, pos), wr32(t + 8, (len)), t += 12)
  const char *name = m->prim == 11 ? "Display P3" : "pied";
  uint32_t nl = (uint32_t)strlen(name);
  TAG("desc", 28 + 2 * nl);
  put_mluc(b + pos, name, nl);
  pos += DESC;
  TAG("cprt", 34);
  put_mluc(b + pos, "CC0", 3);
  pos += CPRT;
  TAG("wtpt", 20);
  put_xyz(b + pos, 0.9642, 1, 0.8249);
  pos += 20;
  TAG("chad", 44);
  memcpy(b + pos, "sf32", 4);
  for (int i = 0; i < 9; i++) wr32(b + pos + 8 + 4 * i, s15f16(ad[i]));
  pos += CHAD;
  if (!gray) {
    static const char *const nm[3] = {"rXYZ", "gXYZ", "bXYZ"};
    for (int i = 0; i < 3; i++) {
      TAG(nm[i], 20);
      put_xyz(b + pos, c[i], c[3 + i], c[6 + i]);
      pos += 20;
    }
  }
  double g = 1, par[4] = {0};
  int nr = 0;
  if (m->tf == -1) g = 1e7 / m->gamma;
  if (m->tf == 17) g = 2.6;
  if (m->tf == 1 || m->tf == 13) {
    static const double p709[4] = {1 / 1.099, 0.099 / 1.099, 1 / 4.5, 0.081};
    static const double psrgb[4] = {1 / 1.055, 0.055 / 1.055, 1 / 12.92,
                                    0.04045};
    g = m->tf == 1 ? 1 / 0.45 : 2.4;
    memcpy(par, m->tf == 1 ? p709 : psrgb, sizeof(par));
    nr = 4;
  }
  uint32_t tl = 16 + 4 * (uint32_t)nr;
  if (gray) {
    TAG("kTRC", tl);
  } else {
    TAG("rTRC", tl);
    TAG("gTRC", tl);
    TAG("bTRC", tl);
  }
#undef TAG
  memcpy(b + pos, "para", 4);
  b[pos + 9] = nr ? 3 : 0;
  wr32(b + pos + 12, s15f16(g));
  for (int i = 0; i < nr; i++)
    wr32(b + pos + 16 + 4 * i, s15f16(par[i]));
  m->icc = b;
  m->icc_len = total;
  return PD_OK;
}

/* picks the output space and folds its primaries into the opsin matrix */
int jx_color_setup(jx_meta *m) {
  if (m->xyb && (m->want_icc || m->tf == 16 || m->tf == 18 || m->tf == 2)) {
    /* no color management here: these XYB files come out as sRGB */
    free(m->icc);
    m->icc = NULL;
    m->icc_len = 0;
    m->white = m->prim = 1;
    m->tf = 13;
    return PD_OK;
  }
  if (m->want_icc || m->cspace > 1 || m->tf == 2 || m->tf == 16 ||
      m->tf == 18)
    return PD_OK;
  int wide = m->cspace == 0 && (m->prim != 1 || m->white != 1), err;
  if (m->xyb && wide) {
    jx_meta s = *m;
    double from[9], to[9], op[9];
    s.white = s.prim = 1;
    if ((err = rgb_to_d50(&s, from)) || (err = rgb_to_d50(m, to)) ||
        (err = inv33(to, to)))
      return err;
    mul33(to, from, to);
    for (int i = 0; i < 9; i++) op[i] = m->opsin[i];
    mul33(to, op, op);
    for (int i = 0; i < 9; i++) m->opsin[i] = (float)op[i];
  }
  return wide || m->tf != 13 ? make_icc(m) : PD_OK;
}

/* ---- embedded ICC profile: undo the prediction ---- */

typedef struct {
  const uint8_t *p;
  size_t n, i;
  int bad;
} rd;

static uint64_t rd_var(rd *r) {
  uint64_t v = 0;
  for (int s = 0; s < 63; s += 7) {
    if (r->i >= r->n) break;
    uint8_t b = r->p[r->i++];
    v |= (uint64_t)(b & 127) << s;
    if (!(b & 128)) return v;
  }
  r->bad = 1;
  return 0;
}

static int rd_copy(rd *r, uint64_t n, pd_buf *o) {
  if (r->bad || n > r->n - r->i) return PD_ERR_CORRUPT;
  if (n && pd_buf_put(o, r->p + r->i, (size_t)n)) return PD_ERR_NOMEM;
  r->i += (size_t)n;
  return PD_OK;
}

/* n bytes stored as w interleaved planes */
static int rd_shuffled(rd *r, uint64_t n, uint32_t w, pd_buf *o) {
  if (r->bad || n > r->n - r->i) return PD_ERR_CORRUPT;
  const uint8_t *s = r->p + r->i;
  size_t h = ((size_t)n + w - 1) / w, j = 0, col = 0;
  for (size_t i = 0; i < n; i++) {
    if (pd_buf_put(o, s + j, 1)) return PD_ERR_NOMEM;
    if ((j += h) >= n) j = ++col;
  }
  r->i += (size_t)n;
  return PD_OK;
}

static uint32_t load_be(const uint8_t *p, uint32_t w) {
  uint32_t v = 0;
  for (uint32_t i = 0; i < w; i++) v = v << 8 | p[i];
  return v;
}

static int put_tag(pd_buf *o, const char *name, uint64_t at, uint64_t len) {
  uint8_t t[12];
  memcpy(t, name, 4);
  wr32(t + 4, (uint32_t)at);
  wr32(t + 8, (uint32_t)len);
  return pd_buf_put(o, t, 12);
}

static int unpack_header(rd *d, uint64_t size, pd_buf *o) {
  uint8_t h[128] = {0};
  wr32(h, (uint32_t)size);
  h[8] = 4;
  memcpy(h + 12, "mntrRGB XYZ ", 12);
  memcpy(h + 36, "acsp", 4);
  wr32(h + 68, 0xF6D6);
  wr32(h + 72, 0x10000);
  wr32(h + 76, 0xD32D);
  for (uint32_t i = 0; i < 128 && i < size; i++) {
    if (i == 8) memcpy(h + 80, o->p + 4, 4);
    if (i == 41 && o->p[40] == 'A') memcpy(h + 41, "PPL", 3);
    if (i == 41 && o->p[40] == 'M') memcpy(h + 41, "SFT", 3);
    if (i == 42 && o->p[40] == 'S' && o->p[41] == 'G') memcpy(h + 42, "I ", 2);
    if (i == 42 && o->p[40] == 'S' && o->p[41] == 'U') memcpy(h + 42, "NW", 2);
    if (d->i >= d->n) return PD_ERR_CORRUPT;
    uint8_t v = (uint8_t)(h[i] + d->p[d->i++]);
    if (pd_buf_put(o, &v, 1)) return PD_ERR_NOMEM;
  }
  return PD_OK;
}

static int unpack_tags(rd *c, rd *d, pd_buf *o) {
  static const char names[17][5] = {
      "cprt", "wtpt", "bkpt", "rXYZ", "gXYZ", "bXYZ", "kXYZ", "rTRC", "gTRC",
      "bTRC", "kTRC", "chad", "desc", "chrm", "dmnd", "dmdd", "lumi"};
  uint64_t nt = rd_var(c);
  if (c->bad) return PD_ERR_CORRUPT;
  if (!nt--) return PD_OK;
  uint8_t t[4];
  wr32(t, (uint32_t)nt);
  if (pd_buf_put(o, t, 4)) return PD_ERR_NOMEM;
  uint64_t at = 128 + nt * 12, len = 0;
  while (c->i < c->n) {
    uint8_t cmd = c->p[c->i++], code = cmd & 63;
    char nm[5] = {0};
    if (!code) break;
    if (code == 1) {
      if (d->n - d->i < 4) return PD_ERR_CORRUPT;
      memcpy(nm, d->p + d->i, 4);
      d->i += 4;
    } else if (code < 4) {
      memcpy(nm, code == 2 ? "rTRC" : "rXYZ", 4);
    } else if (code < 21) {
      memcpy(nm, names[code - 4], 4);
    } else {
      return PD_ERR_CORRUPT;
    }
    at += len;
    if (!memcmp(nm + 1, "XYZ", 3) || !memcmp(nm + 1, "tpt", 3) ||
        !memcmp(nm, "bkpt", 4) || !memcmp(nm, "lumi", 4))
      len = 20;
    if (cmd & 64) at = rd_var(c);
    if (cmd & 128) len = rd_var(c);
    if (c->bad || at > UINT32_MAX || len > UINT32_MAX) return PD_ERR_CORRUPT;
    if (put_tag(o, nm, at, len)) return PD_ERR_NOMEM;
    if (code == 2 && (put_tag(o, "gTRC", at, len) ||
                      put_tag(o, "bTRC", at, len)))
      return PD_ERR_NOMEM;
    if (code == 3 && (put_tag(o, "gXYZ", at + len, len) ||
                      put_tag(o, "bXYZ", at + 2 * len, len)))
      return PD_ERR_NOMEM;
  }
  return PD_OK;
}

static int unpack_predict(rd *c, rd *d, pd_buf *o) {
  if (c->i >= c->n) return PD_ERR_CORRUPT;
  uint8_t fl = c->p[c->i++];
  uint32_t w = (fl & 3u) + 1, ord = fl >> 2 & 3;
  if (w == 3 || ord == 3) return PD_ERR_CORRUPT;
  uint64_t stride = fl & 16 ? rd_var(c) : w, n = rd_var(c);
  if (c->bad || stride < w || stride > o->n / 4 || stride * 4 >= o->n)
    return PD_ERR_CORRUPT;
  size_t base = o->n;
  int err = rd_shuffled(d, n, w, o);
  if (err) return err;
  for (size_t i = 0; i < n; i += w) {
    const uint8_t *q = o->p + base + i;
    uint32_t a = load_be(q - stride, w), b = load_be(q - 2 * stride, w);
    uint32_t e = load_be(q - 3 * stride, w);
    uint32_t v = ord == 0 ? a : ord == 1 ? 2 * a - b : 3 * (a - b) + e;
    for (uint32_t k = 0; k < w && i + k < n; k++)
      o->p[base + i + k] += (uint8_t)(v >> (8 * (w - 1 - k)));
  }
  return PD_OK;
}

int jx_icc_unpack(const uint8_t *enc, size_t n, pd_buf *out) {
  static const char types[8][5] = {"XYZ ", "desc", "text", "mluc",
                                   "para", "curv", "sf32", "gbd "};
  static const uint8_t zero[4] = {0};
  rd h = {enc, n, 0, 0};
  uint64_t size = rd_var(&h), clen = rd_var(&h);
  if (h.bad || clen > n - h.i || size > (1u << 24)) return PD_ERR_CORRUPT;
  rd c = {enc + h.i, (size_t)clen, 0, 0};
  rd d = {enc + h.i + clen, n - h.i - (size_t)clen, 0, 0};
  int err = unpack_header(&d, size, out);
  if (!err && size > 128) err = unpack_tags(&c, &d, out);
  while (!err && c.i < c.n && out->n <= size) {
    uint8_t cmd = c.p[c.i++];
    if (cmd == 1) {
      err = rd_copy(&d, rd_var(&c), out);
    } else if (cmd == 2 || cmd == 3) {
      err = rd_shuffled(&d, rd_var(&c), cmd == 2 ? 2 : 4, out);
    } else if (cmd == 4) {
      err = unpack_predict(&c, &d, out);
    } else if (cmd == 10 || (cmd >= 16 && cmd < 24)) {
      if (pd_buf_put(out, types[cmd == 10 ? 0 : cmd - 16], 4) ||
          pd_buf_put(out, zero, 4))
        err = PD_ERR_NOMEM;
      else if (cmd == 10) err = rd_copy(&d, 12, out);
    } else {
      err = PD_ERR_CORRUPT;
    }
    if (c.bad) err = PD_ERR_CORRUPT;
  }
  return !err && out->n != size ? PD_ERR_CORRUPT : err;
}

#include "internal.h"
#include <pthread.h>
#include <stdio.h>

typedef struct {
  const uint8_t *p;
  size_t n;
} tab_t;

struct pd_font {
  uint8_t *own;
  const uint8_t *d;
  size_t n;
  tab_t loca, glyf, hmtx, cmap, kern, gpos;
  int long_loca, nglyph, nhm;
  double upem;
  size_t sub; /* cmap subtable */
  int fmt;
  uint16_t kern_l[64], mark_l[32], mkmk_l[32];
  int nkern, nmark, nmkmk;
};

static uint32_t u16(const tab_t *t, size_t o) {
  return o + 2 <= t->n ? pd_rd_be16(t->p + o) : 0;
}

static int s16(const tab_t *t, size_t o) { return (int16_t)u16(t, o); }

static uint32_t u32(const tab_t *t, size_t o) {
  return o + 4 <= t->n ? pd_rd_be32(t->p + o) : 0;
}

/* ---- opening ---- */

static int cmap_pick(pd_font *f) {
  int best = 0;
  uint32_t k = u16(&f->cmap, 2);
  for (uint32_t i = 0; i < k; i++) {
    size_t r = 4 + 8 * (size_t)i;
    uint32_t pid = u16(&f->cmap, r), eid = u16(&f->cmap, r + 2);
    size_t off = u32(&f->cmap, r + 4);
    uint32_t fmt = u16(&f->cmap, off);
    if (pid != 0 && !(pid == 3 && (eid == 1 || eid == 10))) continue;
    int score = fmt == 12 ? 2 : fmt == 4 ? 1 : 0;
    if (score > best) {
      best = score;
      f->sub = off;
      f->fmt = (int)fmt;
    }
  }
  return best;
}

static void add_lookup(uint16_t *l, int *n, int max, uint32_t v) {
  for (int i = 0; i < *n; i++)
    if (l[i] == v) return;
  if (*n < max) l[(*n)++] = (uint16_t)v;
}

static void gpos_pick(pd_font *f) {
  const tab_t *t = &f->gpos;
  size_t fl = u16(t, 6);
  uint32_t k = fl ? u16(t, fl) : 0;
  for (uint32_t i = 0; i < k; i++) {
    size_t r = fl + 2 + 6 * (size_t)i;
    uint32_t tag = u32(t, r);
    size_t ft = fl + u16(t, r + 4);
    uint32_t c = u16(t, ft + 2);
    for (uint32_t j = 0; j < c; j++) {
      uint32_t v = u16(t, ft + 4 + 2 * (size_t)j);
      if (tag == 0x6B65726E) add_lookup(f->kern_l, &f->nkern, 64, v);
      if (tag == 0x6D61726B) add_lookup(f->mark_l, &f->nmark, 32, v);
      if (tag == 0x6D6B6D6B) add_lookup(f->mkmk_l, &f->nmkmk, 32, v);
    }
  }
}

int pd_font_open(const uint8_t *d, size_t n, pd_font **out) {
  *out = NULL;
  size_t base = 0;
  if (n >= 16 && !memcmp(d, "ttcf", 4)) base = pd_rd_be32(d + 12);
  if (base > n || n - base < 12) return PD_ERR_CORRUPT;
  uint32_t v = pd_rd_be32(d + base);
  if (v != 0x00010000 && v != 0x74727565) return PD_ERR_UNSUPPORTED;
  pd_font *f = (pd_font *)calloc(1, sizeof(*f));
  if (!f) return PD_ERR_NOMEM;
  f->d = d;
  f->n = n;
  tab_t head = {0}, maxp = {0}, hhea = {0};
  const struct {
    const char *tag;
    tab_t *t;
  } want[] = {{"head", &head},    {"maxp", &maxp},    {"hhea", &hhea},
              {"loca", &f->loca}, {"glyf", &f->glyf}, {"hmtx", &f->hmtx},
              {"cmap", &f->cmap}, {"kern", &f->kern}, {"GPOS", &f->gpos}};
  uint32_t nt = pd_rd_be16(d + base + 4);
  for (uint32_t i = 0; i < nt; i++) {
    size_t r = base + 12 + 16 * (size_t)i;
    if (r + 16 > n) break;
    size_t off = pd_rd_be32(d + r + 8), len = pd_rd_be32(d + r + 12);
    if (off > n) continue;
    if (len > n - off) len = n - off;
    for (size_t k = 0; k < sizeof(want) / sizeof(want[0]); k++)
      if (!memcmp(d + r, want[k].tag, 4)) *want[k].t = (tab_t){d + off, len};
  }
  f->upem = u16(&head, 18);
  f->long_loca = (int)u16(&head, 50);
  f->nglyph = (int)u16(&maxp, 4);
  f->nhm = (int)u16(&hhea, 34);
  if (f->upem < 16 || !f->nglyph || !f->nhm || !f->loca.n || !f->glyf.n ||
      !cmap_pick(f)) {
    free(f);
    return PD_ERR_UNSUPPORTED;
  }
  gpos_pick(f);
  *out = f;
  return PD_OK;
}

void pd_font_close(pd_font *f) {
  if (!f) return;
  free(f->own);
  free(f);
}

/* ---- glyph lookup ---- */

static uint32_t glyph_of(const pd_font *f, uint32_t cp) {
  const tab_t *t = &f->cmap;
  size_t s = f->sub;
  if (f->fmt == 12) {
    uint32_t lo = 0, hi = u32(t, s + 12);
    while (lo < hi) {
      uint32_t mid = lo + (hi - lo) / 2;
      size_t g = s + 16 + 12 * (size_t)mid;
      if (cp > u32(t, g + 4)) lo = mid + 1;
      else if (cp < u32(t, g)) hi = mid;
      else return u32(t, g + 8) + (cp - u32(t, g));
    }
    return 0;
  }
  if (cp > 0xFFFF) return 0;
  uint32_t sc = u16(t, s + 6) / 2;
  for (uint32_t i = 0; i < sc; i++) {
    size_t e = s + 14 + 2 * (size_t)i;
    if (cp > u16(t, e)) continue;
    size_t st = e + 2 * (size_t)sc + 2, dl = st + 2 * (size_t)sc;
    size_t ro = dl + 2 * (size_t)sc;
    uint32_t start = u16(t, st), delta = u16(t, dl), off = u16(t, ro);
    if (cp < start) return 0;
    if (!off) return (cp + delta) & 0xFFFF;
    uint32_t g = u16(t, ro + off + 2 * (size_t)(cp - start));
    return g ? (g + delta) & 0xFFFF : 0;
  }
  return 0;
}

static int advance_of(const pd_font *f, uint32_t g) {
  if (g >= (uint32_t)f->nhm) g = (uint32_t)f->nhm - 1;
  return (int)u16(&f->hmtx, 4 * (size_t)g);
}

static size_t glyph_at(const pd_font *f, uint32_t g, size_t *len) {
  *len = 0;
  if (g >= (uint32_t)f->nglyph) return 0;
  size_t a, b;
  if (f->long_loca) {
    a = u32(&f->loca, 4 * (size_t)g);
    b = u32(&f->loca, 4 * (size_t)g + 4);
  } else {
    a = 2 * (size_t)u16(&f->loca, 2 * (size_t)g);
    b = 2 * (size_t)u16(&f->loca, 2 * (size_t)g + 2);
  }
  if (b <= a || b > f->glyf.n || b - a < 10) return 0;
  *len = b - a;
  return a;
}

/* ---- outlines ---- */

typedef struct {
  double x, y;
  int on;
} pt_t;

static void put_pt(const double m[6], double x, double y, double *ox,
                   double *oy) {
  *ox = m[0] * x + m[2] * y + m[4];
  *oy = m[1] * x + m[3] * y + m[5];
}

static void contour(const pt_t *p, int n, const double m[6], pd_path *out) {
  if (n < 2) return;
  pt_t s = p[0];
  int first = 1, count = n - 1;
  if (!s.on) {
    pt_t l = p[n - 1];
    if (l.on) {
      s = l;
      first = 0;
    } else {
      s.x = (s.x + l.x) / 2;
      s.y = (s.y + l.y) / 2;
      first = 0;
      count = n;
    }
  }
  double x, y, cx = 0, cy = 0;
  put_pt(m, s.x, s.y, &x, &y);
  pd_path_move(out, x, y);
  int have = 0;
  for (int i = 0; i < count; i++) {
    pt_t q = p[first + i];
    double qx, qy;
    put_pt(m, q.x, q.y, &qx, &qy);
    if (q.on) {
      if (have) pd_path_quad(out, cx, cy, qx, qy);
      else pd_path_line(out, qx, qy);
      have = 0;
    } else {
      if (have) pd_path_quad(out, cx, cy, (cx + qx) / 2, (cy + qy) / 2);
      cx = qx;
      cy = qy;
      have = 1;
    }
  }
  if (have) pd_path_quad(out, cx, cy, x, y);
  else pd_path_line(out, x, y);
}

static void glyph_path(const pd_font *f, uint32_t g, const double m[6],
                       pd_path *out, int depth, int *budget);

static void composite(const pd_font *f, const tab_t *t, const double m[6],
                      pd_path *out, int depth, int *budget) {
  size_t o = 10;
  uint32_t fl;
  do {
    fl = u16(t, o);
    uint32_t g = u16(t, o + 2);
    double c[6] = {1, 0, 0, 1, 0, 0};
    o += 4;
    if (fl & 1) {
      if (fl & 2) c[4] = s16(t, o), c[5] = s16(t, o + 2);
      o += 4;
    } else {
      if (fl & 2) {
        c[4] = (int8_t)(u16(t, o) >> 8);
        c[5] = (int8_t)(u16(t, o) & 255);
      }
      o += 2;
    }
    if (fl & 8) {
      c[0] = c[3] = s16(t, o) / 16384.0;
      o += 2;
    } else if (fl & 0x40) {
      c[0] = s16(t, o) / 16384.0;
      c[3] = s16(t, o + 2) / 16384.0;
      o += 4;
    } else if (fl & 0x80) {
      for (int i = 0; i < 4; i++) c[i] = s16(t, o + 2 * (size_t)i) / 16384.0;
      o += 8;
    }
    double r[6] = {m[0] * c[0] + m[2] * c[1], m[1] * c[0] + m[3] * c[1],
                   m[0] * c[2] + m[2] * c[3], m[1] * c[2] + m[3] * c[3], 0, 0};
    put_pt(m, c[4], c[5], &r[4], &r[5]);
    glyph_path(f, g, r, out, depth + 1, budget);
  } while ((fl & 0x20) && o + 4 <= t->n && *budget > 0);
}

static void glyph_path(const pd_font *f, uint32_t g, const double m[6],
                       pd_path *out, int depth, int *budget) {
  size_t len, at = glyph_at(f, g, &len);
  if (!len || depth > 6 || --*budget < 0) return;
  tab_t t = {f->glyf.p + at, len};
  int nc = s16(&t, 0);
  if (nc < 0) {
    composite(f, &t, m, out, depth, budget);
    return;
  }
  if (!nc) return;
  int np = (int)u16(&t, 10 + 2 * (size_t)(nc - 1)) + 1;
  size_t o = 10 + 2 * (size_t)nc;
  o += 2 + u16(&t, o);
  pt_t *p = (pt_t *)calloc((size_t)np, sizeof(pt_t));
  uint8_t *fl = (uint8_t *)calloc((size_t)np, 1);
  if (!p || !fl) {
    out->err = PD_ERR_NOMEM;
    goto done;
  }
  for (int i = 0; i < np && o < t.n;) {
    uint8_t b = t.p[o++];
    int rep = 1;
    if ((b & 8) && o < t.n) rep += t.p[o++];
    while (rep-- && i < np) fl[i++] = b;
  }
  for (int axis = 0; axis < 2; axis++) {
    int v = 0, sh = axis ? 4 : 2, same = axis ? 32 : 16;
    for (int i = 0; i < np; i++) {
      if (fl[i] & sh) {
        int dv = o < t.n ? t.p[o] : 0;
        o++;
        v += fl[i] & same ? dv : -dv;
      } else if (!(fl[i] & same)) {
        v += s16(&t, o);
        o += 2;
      }
      if (axis) p[i].y = v;
      else p[i].x = v;
      p[i].on = fl[i] & 1;
    }
  }
  if (o > t.n) goto done;
  int s = 0;
  for (int i = 0; i < nc; i++) {
    int e = (int)u16(&t, 10 + 2 * (size_t)i);
    if (e < s || e >= np) break;
    contour(p + s, e - s + 1, m, out);
    s = e + 1;
  }
done:
  free(p);
  free(fl);
}

/* ---- positioning ---- */

static int coverage(const tab_t *t, size_t o, uint32_t g) {
  uint32_t fmt = u16(t, o), n = u16(t, o + 2), lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    if (fmt == 1) {
      uint32_t v = u16(t, o + 4 + 2 * (size_t)mid);
      if (v == g) return (int)mid;
      if (v < g) lo = mid + 1;
      else hi = mid;
    } else {
      size_t r = o + 4 + 6 * (size_t)mid;
      if (g < u16(t, r)) hi = mid;
      else if (g > u16(t, r + 2)) lo = mid + 1;
      else return (int)(u16(t, r + 4) + g - u16(t, r));
    }
  }
  return -1;
}

static uint32_t class_of(const tab_t *t, size_t o, uint32_t g) {
  if (u16(t, o) == 1) {
    uint32_t s = u16(t, o + 2);
    if (g < s || g - s >= u16(t, o + 4)) return 0;
    return u16(t, o + 6 + 2 * (size_t)(g - s));
  }
  uint32_t lo = 0, hi = u16(t, o + 2);
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    size_t r = o + 4 + 6 * (size_t)mid;
    if (g < u16(t, r)) hi = mid;
    else if (g > u16(t, r + 2)) lo = mid + 1;
    else return u16(t, r + 4);
  }
  return 0;
}

static int bits(uint32_t v) {
  int n = 0;
  for (; v; v &= v - 1) n++;
  return n;
}

static int xadv_of(const tab_t *t, size_t o, uint32_t fmt) {
  if (!(fmt & 4)) return 0;
  return s16(t, o + 2 * (size_t)bits(fmt & 3));
}

static int pair_sub(const tab_t *t, size_t o, uint32_t a, uint32_t b,
                    int *adv) {
  int ci = coverage(t, o + u16(t, o + 2), a);
  if (ci < 0) return 0;
  uint32_t f1 = u16(t, o + 4), f2 = u16(t, o + 6);
  size_t rec = 2 * (size_t)(bits(f1) + bits(f2));
  if (u16(t, o) == 1) {
    if ((uint32_t)ci >= u16(t, o + 8)) return 0;
    size_t ps = o + u16(t, o + 10 + 2 * (size_t)ci);
    uint32_t lo = 0, hi = u16(t, ps);
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2, g;
      size_t r = ps + 2 + (rec + 2) * mid;
      g = u16(t, r);
      if (g == b) {
        *adv = xadv_of(t, r + 2, f1);
        return 1;
      }
      if (g < b) lo = mid + 1;
      else hi = mid;
    }
    return 0;
  }
  uint32_t c1 = class_of(t, o + u16(t, o + 8), a);
  uint32_t c2 = class_of(t, o + u16(t, o + 10), b);
  uint32_t n1 = u16(t, o + 12), n2 = u16(t, o + 14);
  if (c1 >= n1 || c2 >= n2) return 0;
  *adv = xadv_of(t, o + 16 + rec * ((size_t)c1 * n2 + c2), f1);
  return 1;
}

/* mark b onto glyph a: mark-to-base and mark-to-mark share a layout */
static int mark_sub(const tab_t *t, size_t o, uint32_t a, uint32_t b, int *dx,
                    int *dy) {
  int mi = coverage(t, o + u16(t, o + 2), b);
  int bi = coverage(t, o + u16(t, o + 4), a);
  if (mi < 0 || bi < 0) return 0;
  uint32_t nc = u16(t, o + 6);
  size_t ma = o + u16(t, o + 8), ba = o + u16(t, o + 10);
  uint32_t cls = u16(t, ma + 2 + 4 * (size_t)mi);
  size_t man = ma + u16(t, ma + 4 + 4 * (size_t)mi);
  if (cls >= nc) return 0;
  uint32_t bo = u16(t, ba + 2 + 2 * ((size_t)bi * nc + cls));
  if (!bo) return 0;
  *dx = s16(t, ba + bo + 2) - s16(t, man + 2);
  *dy = s16(t, ba + bo + 4) - s16(t, man + 4);
  return 1;
}

static int gpos_apply(const pd_font *f, const uint16_t *l, int n, uint32_t a,
                      uint32_t b, int *x, int *y) {
  const tab_t *t = &f->gpos;
  size_t ll = u16(t, 8);
  uint32_t cnt = u16(t, ll);
  for (int i = 0; i < n; i++) {
    if (l[i] >= cnt) continue;
    size_t lk = ll + u16(t, ll + 2 + 2 * (size_t)l[i]);
    uint32_t subs = u16(t, lk + 4);
    for (uint32_t s = 0; s < subs; s++) {
      uint32_t type = u16(t, lk);
      size_t o = lk + u16(t, lk + 6 + 2 * (size_t)s);
      if (type == 9) {
        type = u16(t, o + 2);
        o += u32(t, o + 4);
      }
      if (o >= t->n) continue;
      if (type == 2 && y == NULL && pair_sub(t, o, a, b, x)) return 1;
      if ((type == 4 || type == 6) && y && mark_sub(t, o, a, b, x, y)) return 1;
    }
  }
  return 0;
}

static int kerning(const pd_font *f, uint32_t a, uint32_t b) {
  int v = 0;
  if (f->nkern) {
    gpos_apply(f, f->kern_l, f->nkern, a, b, &v, NULL);
    return v;
  }
  const tab_t *t = &f->kern;
  if (t->n < 18 || u16(t, 0) || (u16(t, 8) >> 8) || !(u16(t, 8) & 1)) return 0;
  uint32_t lo = 0, hi = u16(t, 10), key = a << 16 | b;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2, k = u32(t, 18 + 6 * (size_t)mid);
    if (k == key) return s16(t, 22 + 6 * (size_t)mid);
    if (k < key) lo = mid + 1;
    else hi = mid;
  }
  return 0;
}

static uint32_t next_cp(const char **s) {
  const uint8_t *p = (const uint8_t *)*s;
  uint32_t c = *p++;
  int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (c >= 0x80) c = more ? c & (0x3Fu >> more) : 0xFFFD;
  while (more--) {
    if ((*p & 0xC0) != 0x80) {
      c = 0xFFFD;
      break;
    }
    c = c << 6 | (*p++ & 0x3F);
  }
  *s = (const char *)p;
  return c;
}

static int is_mark(uint32_t c) {
  return (c >= 0x300 && c <= 0x36F) || (c >= 0x1AB0 && c <= 0x1AFF) ||
         (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) ||
         (c >= 0xFE20 && c <= 0xFE2F);
}

static int is_hidden(uint32_t c) {
  return c < 32 || (c >= 0x200B && c <= 0x200F) ||
         (c >= 0x202A && c <= 0x202E) ||
         c == 0xFEFF || (c >= 0xFE00 && c <= 0xFE0F);
}

double pd_font_text(const pd_font *f, const char *text, double size, double x,
                    double y, const double m[6], pd_path *out) {
  double k = size / f->upem, pen = x;
  uint32_t prev = 0, base = 0, mark = 0;
  double bx = 0, mx = 0, my = 0;
  while (*text) {
    uint32_t c = next_cp(&text);
    if (is_hidden(c)) continue;
    uint32_t g = glyph_of(f, c);
    double gx, gy = 0;
    if (is_mark(c) && base) {
      int dx, dy;
      if (mark && gpos_apply(f, f->mkmk_l, f->nmkmk, mark, g, &dx, &dy)) {
        gx = mx + dx;
        gy = my + dy;
      } else if (gpos_apply(f, f->mark_l, f->nmark, base, g, &dx, &dy)) {
        gx = bx + dx;
        gy = dy;
      } else {
        /* no anchors: centre a zero-width accent over its letter */
        gx = bx + (advance_of(f, base) - advance_of(f, g)) / 2.0;
      }
      mark = g;
      mx = gx;
      my = gy;
      gx = x + gx * k;
    } else {
      if (prev) pen += kerning(f, prev, g) * k;
      bx = (pen - x) / k;
      gx = pen;
      pen += advance_of(f, g) * k;
      base = prev = g;
      mark = 0;
    }
    if (!out) continue;
    double t[6] = {m[0] * k, m[1] * k, -m[2] * k, -m[3] * k, 0, 0};
    put_pt(m, gx, y - gy * k, &t[4], &t[5]);
    int budget = 64;
    glyph_path(f, g, t, out, 0, &budget);
  }
  return pen - x;
}

/* ---- system fonts ---- */

typedef struct {
  const char *path;
  int serif, bold, mono;
} face_t;

#define DJV(dir)                                                              \
  {dir "DejaVuSans-Bold.ttf", 0, 1, 0}, {dir "DejaVuSans.ttf", 0, 0, 0},      \
      {dir "DejaVuSerif-Bold.ttf", 1, 1, 0}, {dir "DejaVuSerif.ttf", 1, 0, 0},\
      {dir "DejaVuSansMono-Bold.ttf", 0, 1, 1},                               \
      {dir "DejaVuSansMono.ttf", 0, 0, 1}
#define LIB(dir)                                                              \
  {dir "LiberationSans-Bold.ttf", 0, 1, 0},                                   \
      {dir "LiberationSans-Regular.ttf", 0, 0, 0},                            \
      {dir "LiberationSerif-Bold.ttf", 1, 1, 0},                              \
      {dir "LiberationSerif-Regular.ttf", 1, 0, 0},                           \
      {dir "LiberationMono-Bold.ttf", 0, 1, 1},                               \
      {dir "LiberationMono-Regular.ttf", 0, 0, 1}
#define MAC "/System/Library/Fonts/Supplemental/"

static const face_t faces[] = {
    DJV("/usr/share/fonts/truetype/dejavu/"),
    DJV("/usr/share/fonts/dejavu/"),
    DJV("/usr/share/fonts/TTF/"),
    DJV("/usr/share/fonts/dejavu-sans-fonts/"),
    LIB("/usr/share/fonts/truetype/liberation/"),
    LIB("/usr/share/fonts/liberation/"),
    LIB("/usr/share/fonts/liberation-fonts/"),
    {"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", 0, 1, 0},
    {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", 0, 0, 0},
    {"/usr/share/fonts/noto/NotoSans-Bold.ttf", 0, 1, 0},
    {"/usr/share/fonts/noto/NotoSans-Regular.ttf", 0, 0, 0},
    {MAC "Verdana Bold.ttf", 0, 1, 0},
    {MAC "Verdana.ttf", 0, 0, 0},
    {MAC "Arial Bold.ttf", 0, 1, 0},
    {MAC "Arial.ttf", 0, 0, 0},
    {MAC "Times New Roman Bold.ttf", 1, 1, 0},
    {MAC "Times New Roman.ttf", 1, 0, 0},
    {MAC "Courier New Bold.ttf", 0, 1, 1},
    {MAC "Courier New.ttf", 0, 0, 1},
    {MAC "Arial Unicode.ttf", 0, 0, 0},
};
enum { NFACES = sizeof(faces) / sizeof(faces[0]) };

static pd_font *loaded[NFACES + 2];
static uint8_t tried[NFACES + 2];
static pthread_mutex_t font_mu = PTHREAD_MUTEX_INITIALIZER;

static pd_font *load_file(const char *path) {
  FILE *fp = path && *path ? fopen(path, "rb") : NULL;
  if (!fp) return NULL;
  pd_buf b = {0};
  uint8_t tmp[1 << 15];
  size_t k;
  while ((k = fread(tmp, 1, sizeof(tmp), fp)) > 0 && b.n < (64u << 20))
    if (pd_buf_put(&b, tmp, k)) break;
  fclose(fp);
  pd_font *f = NULL;
  if (!b.p || pd_font_open(b.p, b.n, &f)) {
    pd_buf_free(&b);
    return NULL;
  }
  f->own = b.p;
  return f;
}

static int covers(const pd_font *f, const char *text) {
  while (text && *text) {
    uint32_t c = next_cp(&text);
    if (!is_hidden(c) && !glyph_of(f, c)) return 0;
  }
  return 1;
}

static int has_word(const char *s, const char *w) {
  size_t n = strlen(w);
  for (; s && *s; s++) {
    size_t i = 0;
    while (i < n && (s[i] | 32) == w[i]) i++;
    if (i == n) return 1;
  }
  return 0;
}

const pd_font *pd_font_system(const char *family, int bold, const char *text) {
  int mono = has_word(family, "mono") || has_word(family, "courier");
  int serif = !mono && !has_word(family, "sans") &&
              (has_word(family, "serif") || has_word(family, "times") ||
               has_word(family, "georgia"));
  const pd_font *first = NULL, *hit = NULL;
  pthread_mutex_lock(&font_mu);
  /* pass 0: PIED_FONT(_BOLD), 1: right style, 2: right weight, 3: any */
  for (int pass = 0; pass < 4 && !hit; pass++) {
    int n = pass ? NFACES : 1;
    for (int i = 0; i < n && !hit; i++) {
      int slot = pass ? i : NFACES + (bold ? 1 : 0);
      const char *path = pass ? faces[i].path
                              : getenv(bold ? "PIED_FONT_BOLD" : "PIED_FONT");
      if (pass == 1 && (faces[i].bold != bold || faces[i].serif != serif ||
                        faces[i].mono != mono))
        continue;
      if (pass == 2 && faces[i].bold != bold) continue;
      if (!tried[slot]) {
        tried[slot] = 1;
        loaded[slot] = load_file(path);
      }
      if (!loaded[slot]) continue;
      if (!first) first = loaded[slot];
      if (covers(loaded[slot], text)) hit = loaded[slot];
    }
  }
  pthread_mutex_unlock(&font_mu);
  return hit ? hit : first;
}

/* ---- standalone text images ---- */

typedef struct {
  pd_image *img;
  const uint8_t *color;
} ink_t;

static void ink_span(void *ctx, int y, int x, int len, const uint8_t *cov) {
  const ink_t *k = (const ink_t *)ctx;
  uint8_t *d = k->img->pixels + ((size_t)y * k->img->width + (size_t)x) * 4;
  for (int i = 0; i < len; i++, d += 4) {
    if (!cov[i]) continue;
    memcpy(d, k->color, 3);
    d[3] = (uint8_t)((cov[i] * k->color[3] + 127) / 255);
  }
}

int pd_draw_text(const pd_text *t, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (!t->text || !(t->size > 0) || t->size > 4096) return PD_ERR_ARG;
  pd_font *own = NULL;
  const pd_font *f;
  if (t->font) {
    int e = pd_font_open(t->font, t->font_len, &own);
    if (e) return e;
    f = own;
  } else {
    f = pd_font_system(t->family, t->bold != 0, t->text);
  }
  if (!f) return PD_ERR_IO;
  double id[6] = {1, 0, 0, 1, 0, 0};
  pd_path p;
  memset(&p, 0, sizeof(p));
  pd_font_text(f, t->text, t->size, 0, 0, id, &p);
  pd_path_close(&p);
  int err = p.err ? p.err : p.n ? PD_OK : PD_ERR_ARG;
  if (!err) {
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (size_t i = 0; i < p.n; i++) {
      const pd_edge *e = &p.e[i];
      double lx = e->x0 < e->x1 ? e->x0 : e->x1, hx = e->x0 + e->x1 - lx;
      double ly = e->y0 < e->y1 ? e->y0 : e->y1, hy = e->y0 + e->y1 - ly;
      if (lx < x0) x0 = lx;
      if (hx > x1) x1 = hx;
      if (ly < y0) y0 = ly;
      if (hy > y1) y1 = hy;
    }
    int64_t ox = (int64_t)(x0 + 1e8) - 100000000;
    int64_t oy = (int64_t)(y0 + 1e8) - 100000000;
    int64_t w = (int64_t)(x1 - (double)ox + 0.999);
    int64_t h = (int64_t)(y1 - (double)oy + 0.999);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w * h > (1 << 26)) err = PD_ERR_LIMIT;
    if (!err) err = pd_image_alloc(out, (uint32_t)w, (uint32_t)h, 4, 8);
    if (!err) {
      memset(out->pixels, 0, (size_t)w * (size_t)h * 4);
      for (size_t i = 0; i < p.n; i++) {
        p.e[i].x0 -= (double)ox;
        p.e[i].x1 -= (double)ox;
        p.e[i].y0 -= (double)oy;
        p.e[i].y1 -= (double)oy;
      }
      p.x = p.sx = p.y = p.sy = 0;
      ink_t k = {out, t->color};
      err = pd_path_fill(&p, (int)w, (int)h, 0, ink_span, &k);
      if (err) pd_image_free(out);
    }
  }
  pd_path_free(&p);
  pd_font_close(own);
  return err;
}

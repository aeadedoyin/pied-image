#include "internal.h"
#include <math.h>
#include <pthread.h>

/* PIED: error-weighted predictor blend, context-mixed range coding */

#define PIED_VERSION 1
#define NQ 16
#define MAXE 18
#define NSUB 4
#define NSUBX 11
#define NLMS 11
#define NPROP 19
#define MAXLEAF 192
#define NTOK (2 * MAXE + 1)
#define NTHR 15
#define FL_ICC 1
#define FL_EXPAND16 2
#define FL_GRAY 4
#define FL_OPAQUE 8
#define FL_CMAP 16

typedef struct {
  uint16_t a, b;
  uint8_t n;
} bctx;

static uint8_t sh_fast[256], sh_slow[256];
static pthread_once_t sh_once = PTHREAD_ONCE_INIT;

static void stretch_init(void);

static void shifts_init(void) {
  stretch_init();
  for (int n = 0; n < 256; n++) {
    int l = 0;
    while ((2 << l) <= n + 2) l++;
    sh_fast[n] = (uint8_t)(l < 1 ? 1 : l > 4 ? 4 : l);
    sh_slow[n] = (uint8_t)(l < 1 ? 1 : l > 7 ? 7 : l);
  }
}

PD_INLINE uint32_t bctx_p(const bctx *c) {
  uint32_t p = ((uint32_t)c->a + c->b) >> 1;
  return p < 64 ? 64 : p > 65472 ? 65472 : p;
}

PD_INLINE void bctx_up(bctx *c, int bit) {
  int sf = sh_fast[c->n], ss = sh_slow[c->n];
  if (bit) {
    c->a = (uint16_t)(c->a - (c->a >> sf));
    c->b = (uint16_t)(c->b - (c->b >> ss));
  } else {
    c->a = (uint16_t)(c->a + ((65535 - c->a) >> sf));
    c->b = (uint16_t)(c->b + ((65535 - c->b) >> ss));
  }
  if (c->n < 255) c->n++;
}

static void bctx_reset(bctx *c, size_t n) {
  for (size_t i = 0; i < n; i++) {
    c[i].a = c[i].b = 32768;
    c[i].n = 0;
  }
}

typedef struct {
  uint64_t low;
  uint32_t range;
  uint8_t cache;
  uint64_t csize;
  pd_buf *out;
  int err;
  const uint8_t *p, *end;
  uint32_t code;
  uint32_t over;
} rcoder;

static void rc_shift(rcoder *r) {
  if ((uint32_t)r->low < 0xFF000000u || (r->low >> 32)) {
    uint8_t carry = (uint8_t)(r->low >> 32);
    uint8_t t = r->cache;
    do {
      if (pd_buf_u8(r->out, (uint8_t)(t + carry))) r->err = PD_ERR_NOMEM;
      t = 0xFF;
    } while (--r->csize);
    r->cache = (uint8_t)(r->low >> 24);
  }
  r->csize++;
  r->low = (r->low & 0x00FFFFFFu) << 8;
}

static void rc_enc_init(rcoder *r, pd_buf *out) {
  memset(r, 0, sizeof(*r));
  r->range = 0xFFFFFFFFu;
  r->csize = 1;
  r->out = out;
}

static void rc_enc_flush(rcoder *r) {
  for (int i = 0; i < 5; i++) rc_shift(r);
}

PD_INLINE uint8_t rc_byte(rcoder *r) {
  if (PD_LIKELY(r->p < r->end)) return *r->p++;
  r->over++;
  return 0;
}

static void rc_dec_init(rcoder *r, const uint8_t *p, size_t n) {
  memset(r, 0, sizeof(*r));
  r->p = p;
  r->end = p + n;
  r->range = 0xFFFFFFFFu;
  rc_byte(r);
  for (int i = 0; i < 4; i++) r->code = r->code << 8 | rc_byte(r);
}


PD_INLINE int rc_bit(rcoder *r, bctx *c, int bit, const int dec) {
  uint32_t bound = (r->range >> 16) * bctx_p(c);
  if (dec) {
    if (r->code < bound) {
      r->range = bound;
      bit = 0;
    } else {
      r->code -= bound;
      r->range -= bound;
      bit = 1;
    }
    while (r->range < (1u << 24)) {
      r->range <<= 8;
      r->code = r->code << 8 | rc_byte(r);
    }
  } else {
    if (!bit) {
      r->range = bound;
    } else {
      r->low += bound;
      r->range -= bound;
    }
    while (r->range < (1u << 24)) {
      r->range <<= 8;
      rc_shift(r);
    }
  }
  bctx_up(c, bit);
  return bit;
}

PD_INLINE int rc_bit_p(rcoder *r, uint32_t p0, int bit, const int dec) {
  uint32_t bound = (r->range >> 16) * p0;
  if (dec) {
    if (r->code < bound) {
      r->range = bound;
      bit = 0;
    } else {
      r->code -= bound;
      r->range -= bound;
      bit = 1;
    }
    while (r->range < (1u << 24)) {
      r->range <<= 8;
      r->code = r->code << 8 | rc_byte(r);
    }
  } else {
    if (!bit) {
      r->range = bound;
    } else {
      r->low += bound;
      r->range -= bound;
    }
    while (r->range < (1u << 24)) {
      r->range <<= 8;
      rc_shift(r);
    }
  }
  return bit;
}

static const int sq_t[33] = {1,    2,    3,    6,    10,   16,   27,
                             45,   73,   120,  194,  310,  488,  747,
                             1101, 1546, 2047, 2549, 2994, 3348, 3607,
                             3785, 3901, 3975, 4024, 4050, 4068, 4079,
                             4085, 4089, 4092, 4093, 4094};
static int16_t st_tab[4096];

PD_INLINE int squash(int d) {
  if (d > 2047) return 4095;
  if (d < -2047) return 1;
  int w = d & 127;
  d = (d >> 7) + 16;
  return (sq_t[d] * (128 - w) + sq_t[d + 1] * w + 64) >> 7;
}

static void stretch_init(void) {
  int pi = 0;
  for (int x = -2047; x <= 2047; x++) {
    int v = squash(x);
    for (int i = pi; i <= v; i++) st_tab[i] = (int16_t)x;
    pi = v + 1;
  }
  for (int i = pi; i < 4096; i++) st_tab[i] = 2047;
}

/* mixer inputs live in the 12-bit stretch domain */
PD_INLINE int model_st(const bctx *c) {
  int p1 = (int)((65536 - bctx_p(c)) >> 4);
  return st_tab[p1 < 1 ? 1 : p1 > 4095 ? 4095 : p1];
}

#define NIN 4

typedef struct {
  int32_t w[NIN];
} mixw;

PD_INLINE int mix_bit(rcoder *rc, mixw *mw, bctx *a, bctx *b, bctx *c,
                      int bit, const int dec) {
  int st[NIN] = {model_st(a), model_st(b), model_st(c), 256};
  int64_t dot = 0;
  for (int i = 0; i < NIN; i++) dot += (int64_t)mw->w[i] * st[i];
  int p1 = squash((int)(dot >> 16));
  if (p1 < 1) p1 = 1;
  if (p1 > 4095) p1 = 4095;
  uint32_t p0 = (uint32_t)(4096 - p1) << 4;
  if (p0 < 64) p0 = 64;
  if (p0 > 65472) p0 = 65472;
  bit = rc_bit_p(rc, p0, bit, dec);
  int err = ((bit << 12) - p1) * 7;
  for (int i = 0; i < NIN; i++) mw->w[i] += (st[i] * err + 0x8000) >> 16;
  bctx_up(a, bit);
  bctx_up(b, bit);
  bctx_up(c, bit);
  return bit;
}

#define NCTX (NQ * 3 * 4)

#define NCB 75
#define NCC 192
#define NSLOT (2 + 2 * MAXE)

typedef struct {
  bctx zero, sign, expo[MAXE], m1[MAXE];
} ctxset;

typedef struct {
  bctx zero[NCTX];
  bctx sign[NCTX];
  bctx expo[NCTX][MAXE];
  bctx m1[NCTX][MAXE];
  bctx m2[NCTX][MAXE][2];
  bctx mr[MAXE][MAXE];
  ctxset cb[NCB];
  ctxset cc[NCC];
  int32_t bsum[NQ * 16];
  int32_t bcnt[NQ * 16];
  mixw mw[NQ][NSLOT];
} chmodel;

typedef struct {
  bctx eqw[32];
  bctx eqn[32];
  bctx cand[4][64];
  bctx tree[256][9];
  bctx roweq[2];
} pxmodel;

typedef struct {
  int nch;            /* coded channels */
  int maxv;           /* coded sample max */
  int transform;      /* 0 none, 1 YCoCg-R, 2 subtract green */
  int palette;        /* index mode */
  int run;            /* whole-pixel W/N copy flags */
  int nsub;           /* sub-predictors in use */
  int mix;            /* context mixing */
  int wide;           /* extra extrapolating sub-predictors */
  int lms;
  int lms_shift;
  int flags;
  int alpha_ch;       /* coded index of alpha channel or -1 */
  int npal;
  uint32_t pal[256];  /* coded palette, A<<24|R<<16|G<<8|B */
  int32_t cmin[4], cmax[4];
  int emax[4];
  int qshift;
  uint16_t *fwd[4];   /* sample -> rank, NULL when unmapped */
  uint16_t *inv[4];
  int ninv[4];
  int ntree;
  struct tnode {
    uint8_t prop;      /* 255 marks a leaf */
    int32_t thr;       /* leaf id for leaves */
    uint16_t left, right;
  } tree[2 * MAXLEAF];
} pcfg;

typedef struct {
  int32_t p[NPROP];
  uint8_t tok;
} tsample;

static const int qthr[NQ - 1] = {1, 2, 3, 4, 6, 8, 11, 15, 20, 27, 36,
                                 50, 70, 100, 150};

PD_INLINE int quant_act(int a) {
  int q = 0;
  while (q < NQ - 1 && a >= qthr[q]) q++;
  return q;
}

PD_INLINE int ilog2u(uint32_t v) { return 31 - __builtin_clz(v); }

PD_INLINE int clampi(int v, int lo, int hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

static int code_residual(rcoder *rc, chmodel *m, int ctx, int emax, int r,
                         const int dec) {
  int nz = rc_bit(rc, &m->zero[ctx], r != 0, dec);
  if (!nz) return 0;
  int neg = rc_bit(rc, &m->sign[ctx], r < 0, dec);
  uint32_t mag = dec ? 0 : (uint32_t)(r < 0 ? -r : r);
  int e = dec ? 0 : ilog2u(mag);
  int i = 0;
  for (; i < emax; i++)
    if (!rc_bit(rc, &m->expo[ctx][i], e > i, dec)) break;
  if (dec) e = i;
  uint32_t v = 1;
  for (int b = e - 1; b >= 0; b--) {
    int bit = dec ? 0 : (int)((mag >> b) & 1);
    bctx *c;
    if (b == e - 1)
      c = &m->m1[ctx][e];
    else if (b == e - 2)
      c = &m->m2[ctx][e][v & 1];
    else
      c = &m->mr[e][b];
    bit = rc_bit(rc, c, bit, dec);
    v = v << 1 | (uint32_t)bit;
  }
  return neg ? -(int)v : (int)v;
}

static int code_residual_mix(rcoder *rc, chmodel *m, int ca, int cb, int cc,
                             int q, int emax, int r, const int dec) {
  ctxset *B = &m->cb[cb], *C = &m->cc[cc];
  mixw *mw = m->mw[q];
  int nz = mix_bit(rc, &mw[0], &m->zero[ca], &B->zero, &C->zero, r != 0, dec);
  if (!nz) return 0;
  int neg = mix_bit(rc, &mw[1], &m->sign[ca], &B->sign, &C->sign, r < 0, dec);
  uint32_t mag = dec ? 0 : (uint32_t)(r < 0 ? -r : r);
  int e = dec ? 0 : ilog2u(mag);
  int i = 0;
  for (; i < emax; i++)
    if (!mix_bit(rc, &mw[2 + i], &m->expo[ca][i], &B->expo[i], &C->expo[i],
                 e > i, dec))
      break;
  if (dec) e = i;
  uint32_t v = 1;
  for (int b = e - 1; b >= 0; b--) {
    int bit = dec ? 0 : (int)((mag >> b) & 1);
    if (b == e - 1)
      bit = mix_bit(rc, &mw[2 + MAXE + e], &m->m1[ca][e], &B->m1[e],
                    &C->m1[e], bit, dec);
    else if (b == e - 2)
      bit = rc_bit(rc, &m->m2[ca][e][v & 1], bit, dec);
    else
      bit = rc_bit(rc, &m->mr[e][b], bit, dec);
    v = v << 1 | (uint32_t)bit;
  }
  return neg ? -(int)v : (int)v;
}

typedef struct {
  const pcfg *c;
  pd_image *img;
  uint32_t y0, y1;
  pd_buf out;
  const uint8_t *in;
  size_t inlen;
  int err;
  tsample *samp;
  size_t ns, scap;
  uint32_t stride, tick;
} stripe_job;

static void load_row(const pcfg *c, const pd_image *img, uint32_t y,
                     int32_t **row) {
  const uint32_t w = img->width, ch = img->channels;
  const int shift = (c->flags & FL_EXPAND16) ? 8 : 0;
  for (uint32_t x = 0; x < w; x++) {
    size_t i = ((size_t)y * w + x) * ch;
    int32_t v[4] = {0, 0, 0, 0};
    for (uint32_t k = 0; k < ch; k++) {
      v[k] = img->depth == 16 ? ((const uint16_t *)img->pixels)[i + k] >> shift
                              : img->pixels[i + k];
      if (c->fwd[k]) v[k] = c->fwd[k][v[k]];
    }
    int32_t r, g, b, a;
    if (ch <= 2) {
      r = g = b = v[0];
      a = ch == 2 ? v[1] : c->maxv;
    } else {
      r = v[0];
      g = v[1];
      b = v[2];
      a = ch == 4 ? v[3] : c->maxv;
    }
    if (c->palette) {
      uint32_t key = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 |
                     (uint32_t)b;
      int lo = 0, hi = c->npal - 1, k = 0;
      while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (c->pal[mid] == key) {
          k = mid;
          break;
        }
        if (c->pal[mid] < key)
          lo = mid + 1;
        else
          hi = mid - 1;
      }
      row[0][x] = k;
      continue;
    }
    int n = 0;
    if (c->flags & FL_GRAY || ch <= 2) {
      row[n++][x] = r;
    } else if (c->transform == 1) {
      int32_t co = r - b, t = b + (co >> 1), cg = g - t, yy = t + (cg >> 1);
      row[n++][x] = yy;
      row[n++][x] = co;
      row[n++][x] = cg;
    } else if (c->transform == 2) {
      row[n++][x] = g;
      row[n++][x] = r - g;
      row[n++][x] = b - g;
    } else {
      row[n++][x] = r;
      row[n++][x] = g;
      row[n++][x] = b;
    }
    if (c->alpha_ch >= 0) row[n][x] = a;
  }
}

static void store_row(const pcfg *c, pd_image *img, uint32_t y,
                      int32_t *const *row) {
  const uint32_t w = img->width, ch = img->channels;
  const int expand = (c->flags & FL_EXPAND16) != 0;
  const uint32_t omax = img->depth == 16 ? 65535 : 255;
  for (uint32_t x = 0; x < w; x++) {
    int32_t r, g, b, a = (int32_t)omax;
    if (c->palette) {
      uint32_t p = c->pal[clampi(row[0][x], 0, c->npal - 1)];
      a = (int32_t)(p >> 24);
      r = (int32_t)((p >> 16) & 255);
      g = (int32_t)((p >> 8) & 255);
      b = (int32_t)(p & 255);
    } else {
      int n = 0;
      if (c->flags & FL_GRAY || ch <= 2) {
        r = g = b = row[n++][x];
      } else if (c->transform == 1) {
        int32_t yy = row[0][x], co = row[1][x], cg = row[2][x];
        int32_t t = yy - (cg >> 1);
        g = cg + t;
        b = t - (co >> 1);
        r = b + co;
        n = 3;
      } else if (c->transform == 2) {
        g = row[0][x];
        r = row[1][x] + g;
        b = row[2][x] + g;
        n = 3;
      } else {
        r = row[0][x];
        g = row[1][x];
        b = row[2][x];
        n = 3;
      }
      if (c->alpha_ch >= 0) a = row[n][x];
    }
    if (!c->palette) {
      int32_t *t[4] = {&r, &g, &b, &a};
      int gray3 = ch >= 3 && (c->flags & FL_GRAY);
      for (uint32_t k = 0; k < ch; k++) {
        int src = gray3 && k < 3 ? 0 : (int)k;
        int32_t *dst = ch <= 2 ? (k == 0 ? &r : &a) : t[k];
        if (c->inv[src] && !(ch >= 3 && k == 3 && c->alpha_ch < 0) &&
            !(ch == 2 && k == 1 && c->alpha_ch < 0))
          *dst = c->inv[src][clampi(*dst, 0, c->ninv[src] - 1)];
      }
      if (gray3) g = b = r;
    }
    if (expand) {
      r *= 257; g *= 257; b *= 257;
      if (c->alpha_ch >= 0 || c->palette) a *= 257;
    }
    int32_t px[4];
    if (ch <= 2) {
      px[0] = r;
      px[1] = a;
    } else {
      px[0] = r;
      px[1] = g;
      px[2] = b;
      px[3] = a;
    }
    size_t i = ((size_t)y * w + x) * ch;
    for (uint32_t k = 0; k < ch; k++) {
      int32_t v = clampi(px[k], 0, (int)omax);
      if (img->depth == 16)
        ((uint16_t *)img->pixels)[i + k] = (uint16_t)v;
      else
        img->pixels[i + k] = (uint8_t)v;
    }
  }
}

typedef struct {
  int32_t *rows[3][4];
  int32_t *err[2][4][NSUBX];
  int32_t *ferr[2][4];
  int32_t lw[4][NLMS];
  int32_t lw2[4][NLMS];
  int32_t *res[2][4];
  chmodel *cm;
  pxmodel *pm;
} stripe_state;

static int state_alloc(stripe_state *s, const pcfg *c, uint32_t w) {
  memset(s, 0, sizeof(*s));
  size_t per = (size_t)w + 4;
  size_t nint = per * (3 * 4 + 2 * 4 * NSUBX + 2 * 4 * 2);
  int32_t *mem = (int32_t *)calloc(nint, sizeof(int32_t));
  s->cm = (chmodel *)calloc((size_t)c->nch, sizeof(chmodel));
  s->pm = (pxmodel *)calloc(1, sizeof(pxmodel));
  if (!mem || !s->cm || !s->pm) {
    free(mem);
    free(s->cm);
    free(s->pm);
    return PD_ERR_NOMEM;
  }
  int32_t *p = mem;
  for (int r = 0; r < 3; r++)
    for (int k = 0; k < 4; k++, p += per) s->rows[r][k] = p + 2;
  for (int r = 0; r < 2; r++)
    for (int k = 0; k < 4; k++) {
      for (int j = 0; j < NSUBX; j++, p += per) s->err[r][k][j] = p + 2;
      s->ferr[r][k] = p + 2;
      p += per;
      s->res[r][k] = p + 2;
      p += per;
    }
  for (int k = 0; k < c->nch; k++) {
    bctx_reset((bctx *)&s->cm[k],
               offsetof(chmodel, bsum) / sizeof(bctx));
    for (int q = 0; q < NQ; q++)
      for (int j = 0; j < NSLOT; j++) {
        for (int i = 0; i < NIN - 1; i++) s->cm[k].mw[q][j].w[i] = 22000;
        s->cm[k].mw[q][j].w[NIN - 1] = 0;
      }
  }
  bctx_reset((bctx *)s->pm, sizeof(pxmodel) / sizeof(bctx));
  for (int k = 0; k < 4; k++) {
    s->lw[k][0] = s->lw2[k][0] = 65536;
    s->lw[k][1] = s->lw2[k][1] = -65536;
  }
  return PD_OK;
}

static void state_free(stripe_state *s) {
  free(s->rows[0][0] - 2);
  free(s->cm);
  free(s->pm);
}

PD_INLINE int px_equal(int32_t *const *a, int xa, int32_t *const *b, int xb,
                       int nch) {
  for (int k = 0; k < nch; k++)
    if (a[k][xa] != b[k][xb]) return 0;
  return 1;
}

PD_INLINE void code_stripe(stripe_job *job, rcoder *rc, stripe_state *st,
                           const int dec) {
  const pcfg *c = job->c;
  const uint32_t w = job->img->width;
  const int nch = c->nch;
  int prev_eq = 0, prev_row_eq = 0;
  for (uint32_t y = job->y0; y < job->y1; y++) {
    const uint32_t ly = y - job->y0;
    int32_t **cur = st->rows[ly % 3];
    int32_t **up = ly >= 1 ? st->rows[(ly + 2) % 3] : NULL;
    int32_t **up2 = ly >= 2 ? st->rows[(ly + 1) % 3] : NULL;
    int32_t *(*ec)[NSUBX] = st->err[ly & 1];
    int32_t *(*eu)[NSUBX] = st->err[(ly + 1) & 1];
    int32_t **fc = st->ferr[ly & 1];
    int32_t **fu = st->ferr[(ly + 1) & 1];
    int32_t **rsc = st->res[ly & 1];
    int32_t **rsu = st->res[(ly + 1) & 1];
    if (!dec) load_row(c, job->img, y, cur);
    if (c->run && up) {
      int eq = 1;
      for (int k = 0; !dec && k < nch && eq; k++)
        eq = !memcmp(cur[k], up[k], w * sizeof(int32_t));
      eq = rc_bit(rc, &st->pm->roweq[prev_row_eq], dec ? 0 : eq, dec);
      prev_row_eq = eq;
      if (eq) {
        for (int k = 0; k < nch; k++) {
          memcpy(cur[k], up[k], w * sizeof(int32_t));
          memset(fc[k], 0, w * sizeof(int32_t));
          memset(rsc[k], 0, w * sizeof(int32_t));
          for (int j = 0; j < NSUBX; j++) memset(ec[k][j], 0, w * sizeof(int32_t));
        }
        if (dec) {
          store_row(c, job->img, y, cur);
          if (rc->over > 16) {
            job->err = PD_ERR_CORRUPT;
            return;
          }
        }
        continue;
      }
    }
    for (uint32_t x = 0; x < w; x++) {
      if (dec && !(x & 4095) && rc->over > 16) {
        job->err = PD_ERR_CORRUPT;
        return;
      }
      int copy = 0;
      if (c->palette) {
        int32_t *p0 = cur[0], *p1 = up ? up[0] : NULL;
        int32_t W = x ? p0[x - 1] : (p1 ? p1[x] : 0);
        int32_t N = p1 ? p1[x] : W;
        int32_t NW = (p1 && x) ? p1[x - 1] : N;
        int32_t NE = (p1 && x + 1 < w) ? p1[x + 1] : N;
        int32_t cands[4] = {W, N, NW, NE}, nc = 0, uniq[4];
        for (int k = 0; k < 4; k++) {
          int dup = 0;
          for (int j = 0; j < nc; j++) dup |= uniq[j] == cands[k];
          if (!dup) uniq[nc++] = cands[k];
        }
        int pat = (W == N) | (N == NW) << 1 | (N == NE) << 2 | (W == NW) << 3 |
                  prev_eq << 4;
        int32_t v = dec ? 0 : p0[x];
        int hit = -1;
        for (int k = 0; k < nc; k++) {
          if (rc_bit(rc, &st->pm->cand[k][pat], dec ? 0 : v == uniq[k], dec)) {
            hit = k;
            break;
          }
        }
        if (hit >= 0) {
          v = uniq[hit];
        } else {
          int node = 1;
          for (int b = 7; b >= 0; b--) {
            int pre = node & ((1 << (7 - b)) - 1);
            int wm = ((W >> (b + 1)) & ((1 << (7 - b)) - 1)) == pre
                         ? 1 + ((W >> b) & 1) : 0;
            int nm = ((N >> (b + 1)) & ((1 << (7 - b)) - 1)) == pre
                         ? 1 + ((N >> b) & 1) : 0;
            int bit = rc_bit(rc, &st->pm->tree[node][wm * 3 + nm],
                             dec ? 0 : (v >> b) & 1, dec);
            node = node << 1 | bit;
          }
          v = node & 255;
        }
        prev_eq = hit == 0;
        p0[x] = v;
        continue;
      }
      if (c->run && (x || up)) {
        int hasn = up != NULL;
        int wx = x ? (int)x - 1 : -1;
        int eqwn = wx >= 0 && hasn && px_equal(cur, wx, up, (int)x, nch);
        int ctxw = eqwn | (hasn && x && px_equal(up, (int)x - 1, up, (int)x, nch)) << 1 |
                   (hasn && x + 1 < w && px_equal(up, (int)x + 1, up, (int)x, nch)) << 2 |
                   prev_eq << 3 | (x == 0) << 4;
        if (wx >= 0) {
          int eq = dec ? 0 : px_equal(cur, wx, cur, (int)x, nch);
          if (rc_bit(rc, &st->pm->eqw[ctxw], eq, dec)) copy = 1;
        }
        if (!copy && hasn && !eqwn) {
          int eq = dec ? 0 : px_equal(up, (int)x, cur, (int)x, nch);
          if (rc_bit(rc, &st->pm->eqn[ctxw], eq, dec)) copy = 2;
        }
        prev_eq = copy != 0;
        if (dec && copy)
          for (int k = 0; k < nch; k++)
            cur[k][x] = copy == 1 ? cur[k][x - 1] : up[k][x];
      }
      int lres = 0;
      int32_t r0s = 0;
      for (int k = 0; k < nch; k++) {
        int32_t *p0 = cur[k], *p1 = up ? up[k] : NULL, *p2 = up2 ? up2[k] : NULL;
        const int32_t def = (c->cmin[k] + c->cmax[k] + 1) >> 1;
        int32_t W = x ? p0[x - 1] : (p1 ? p1[x] : def);
        int32_t N = p1 ? p1[x] : W;
        int32_t NW = (p1 && x) ? p1[x - 1] : N;
        int32_t NE = (p1 && x + 1 < w) ? p1[x + 1] : N;
        int32_t NN = p2 ? p2[x] : N;
        int32_t NNE = (p2 && x + 1 < w) ? p2[x + 1] : NE;
        int32_t WW = x >= 2 ? p0[x - 2] : W;
        int32_t sub[NSUBX];
        sub[0] = W + N - NW;
        sub[1] = W + NE - N;
        sub[2] = N + NE - NNE;
        sub[3] = (W + NE + 1) >> 1;
        int nsub = c->nsub;
        if (nsub > 1 && c->wide) {
          sub[4] = N + ((N - NN) >> 1);
          sub[5] = W + ((W - WW) >> 1);
          nsub = 6;
        }
        int32_t X0 = 0, W0 = 0, N0 = 0;
        const int cross = nsub > 1 && k > 0 && k != c->alpha_ch;
        if (cross) {
          int32_t *q0 = cur[0], *q1 = up ? up[0] : NULL;
          X0 = q0[x];
          W0 = x ? q0[x - 1] : (q1 ? q1[x] : X0);
          N0 = q1 ? q1[x] : W0;
          int32_t NW0 = (q1 && x) ? q1[x - 1] : N0;
          sub[nsub] = N + X0 - N0;
          sub[nsub + 1] = W + X0 - W0;
          sub[nsub + 2] = sub[0] + X0 - (W0 + N0 - NW0);
          nsub += 3;
        }
        int32_t ld[NLMS], nld = 0, lms_j = -1, lms_p = 0, lms_p2 = 0;
        if (c->lms && nsub > 1) {
          ld[nld++] = N - W;
          ld[nld++] = NW - W;
          ld[nld++] = NE - W;
          ld[nld++] = NN - W;
          ld[nld++] = WW - W;
          ld[nld++] = NNE - W;
          ld[nld++] = (p1 && x + 2 < w ? p1[x + 2] : NE) - W;
          ld[nld++] = (p1 && x >= 2 ? p1[x - 2] : NW) - W;
          ld[nld++] = (p2 && x ? p2[x - 1] : NN) - W;
          if (cross) {
            ld[nld++] = X0 - W0;
            ld[nld++] = X0 - N0;
          }
          int64_t acc = 0;
          for (int i = 0; i < nld; i++) acc += (int64_t)st->lw[k][i] * ld[i];
          lms_p = W + (int32_t)((acc + 32768) >> 16);
          lms_p = clampi(lms_p, c->cmin[k], c->cmax[k]);
          lms_j = nsub;
          sub[nsub++] = lms_p;
          acc = 0;
          for (int i = 0; i < nld; i++) acc += (int64_t)st->lw2[k][i] * ld[i];
          lms_p2 = W + (int32_t)((acc + 32768) >> 16);
          lms_p2 = clampi(lms_p2, c->cmin[k], c->cmax[k]);
          sub[nsub++] = lms_p2;
        }
        int32_t pred;
        int act;
        {
          int32_t fW = x ? fc[k][x - 1] : (up ? fu[k][x] : 0);
          int32_t fN = up ? fu[k][x] : fW;
          int32_t fNW = (up && x) ? fu[k][x - 1] : fN;
          int32_t fNE = (up && x + 1 < w) ? fu[k][x + 1] : fN;
          act = (2 * (fW + fN) + fNW + fNE) >> (2 + c->qshift);
        }
        if (c->nsub > 1) {
          int64_t ws = 0, ps = 0;
          for (int j = 0; j < nsub; j++) {
            int32_t eW = x ? ec[k][j][x - 1] : (up ? eu[k][j][x] : 0);
            int32_t eN = up ? eu[k][j][x] : eW;
            int32_t eNW = (up && x) ? eu[k][j][x - 1] : eN;
            int32_t eNE = (up && x + 1 < w) ? eu[k][j][x + 1] : eN;
            uint64_t e = (uint64_t)((2 * (eW + eN) + eNW + eNE) >> c->qshift) + 1;
            int64_t wt = (int64_t)(((uint64_t)1 << 32) / (e * e + 1));
            ws += wt;
            ps += wt * sub[j];
          }
          if (ws > 0) {
            int64_t t = ps + ws / 2;
            pred = (int32_t)(t >= 0 ? t / ws : -((-t + ws - 1) / ws));
          } else {
            pred = sub[0];
          }
          int32_t lo = W < N ? W : N, hi = W < N ? N : W;
          if (NE < lo) lo = NE;
          if (NE > hi) hi = NE;
          pred = clampi(pred, lo, hi);
        } else {
          int32_t mx = W > N ? W : N, mn = W > N ? N : W;
          pred = NW >= mx ? mn : NW <= mn ? mx : W + N - NW;
        }
        int q = quant_act(act);
        int pat = (N > pred) | (W > pred) << 1 | (NW > pred) << 2 |
                  (NE > pred) << 3;
        int bi = q * 16 + pat;
        chmodel *m = &st->cm[k];
        int32_t bc = m->bcnt[bi];
        int32_t corr = 0;
        if (bc) {
          int32_t s = m->bsum[bi];
          corr = s >= 0 ? (s + bc / 2) / bc : -((-s + bc / 2) / bc);
        }
        int32_t fp = clampi(pred + corr, c->cmin[k], c->cmax[k]);
        int32_t smin = sub[0], smax = sub[0];
        for (int j = 1; j < nsub; j++) {
          if (sub[j] < smin) smin = sub[j];
          if (sub[j] > smax) smax = sub[j];
        }
        int spread = (smax - smin) >> c->qshift;
        int sb = spread < 2 ? 0 : spread < 8 ? 1 : spread < 32 ? 2 : 3;
        int ctx = (q * 4 + sb) * 3 + (k ? lres : 0);
        int32_t props[NPROP];
        if (c->ntree || job->stride) {
          props[0] = k;
          props[1] = act;
          props[2] = k ? lres : 0;
          props[3] = N - W;
          props[4] = W - NW;
          props[5] = N - NW;
          props[6] = NE - N;
          props[7] = spread;
          props[8] = fp - W;
          props[9] = lms_j >= 0 ? lms_p - pred : 0;
          props[10] = x ? rsc[k][x - 1] : (up ? rsu[k][x] : 0);
          props[11] = up ? rsu[k][x] : props[10];
          props[12] = N;
          props[13] = k ? cur[0][x] : 0;
          props[14] = W;
          props[15] = WW - W;
          props[16] = NN - N;
          props[17] = k ? r0s : 0;
          props[18] = k >= 2 ? cur[1][x] : 0;
        }
        if (c->ntree) {
          int nd = 0;
          while (c->tree[nd].prop != 255)
            nd = props[c->tree[nd].prop] > c->tree[nd].thr ? c->tree[nd].right
                                                         : c->tree[nd].left;
          ctx = c->tree[nd].thr;
        }
        int ctxb = 0, ctxc = 0;
        if (c->mix) {
          int T = 2 << c->qshift;
          int32_t rW = x ? rsc[k][x - 1] : (up ? rsu[k][x] : 0);
          int32_t rN = up ? rsu[k][x] : rW;
          int qw = rW == 0 ? 0 : rW > 0 ? (rW <= T ? 1 : 2) : (rW >= -T ? 3 : 4);
          int qn = rN == 0 ? 0 : rN > 0 ? (rN <= T ? 1 : 2) : (rN >= -T ? 3 : 4);
          ctxb = (qw * 5 + qn) * 3 + (k ? lres : 0);
          ctxc = (pat * 4 + (q >> 2)) * 3 + (k ? lres : 0);
        }
        int32_t v;
        if (copy) {
          v = p0[x];
        } else if (dec) {
          v = fp + (c->mix ? code_residual_mix(rc, m, ctx, ctxb, ctxc, q,
                                               c->emax[k], 0, 1)
                           : code_residual(rc, m, ctx, c->emax[k], 0, 1));
          v = clampi(v, c->cmin[k], c->cmax[k]);
          p0[x] = v;
        } else {
          v = p0[x];
          if (c->mix)
            code_residual_mix(rc, m, ctx, ctxb, ctxc, q, c->emax[k], v - fp, 0);
          else
            code_residual(rc, m, ctx, c->emax[k], v - fp, 0);
        }
        int32_t r = v - fp;
        if (job->stride && !copy && ++job->tick >= job->stride) {
          job->tick = 0;
          if (job->ns == job->scap) {
            size_t nc = job->scap ? job->scap * 2 : 65536;
            tsample *t = (tsample *)realloc(job->samp, nc * sizeof(tsample));
            if (t) {
              job->samp = t;
              job->scap = nc;
            }
          }
          if (job->ns < job->scap) {
            tsample *ts = &job->samp[job->ns++];
            memcpy(ts->p, props, sizeof(props));
            int ar = r < 0 ? -r : r;
            ts->tok = (uint8_t)(r == 0 ? 0 : 1 + 2 * ilog2u((uint32_t)ar) + (r < 0));
          }
        }
        if (k == 0) {
          r0s = r;
          int ar = r < 0 ? -r : r;
          lres = ar == 0 ? 0 : ar <= (2 << c->qshift) ? 1 : 2;
        }
        m->bsum[bi] += v - pred;
        if (++m->bcnt[bi] >= 64) {
          m->bsum[bi] /= 2;
          m->bcnt[bi] = 32;
        }
        int32_t af = r < 0 ? -r : r;
        fc[k][x] = af;
        rsc[k][x] = r;
        if (lms_j >= 0) {
          int64_t norm = 1;
          for (int i = 0; i < nld; i++) norm += (int64_t)ld[i] * ld[i];
          int64_t g = ((int64_t)(v - lms_p) * (1 << 26)) / norm;
          int64_t g2 = ((int64_t)(v - lms_p2) * (1 << 26)) / norm;
          for (int i = 0; i < nld; i++) {
            int64_t nw = st->lw[k][i] + ((g * ld[i]) >> c->lms_shift);
            st->lw[k][i] = (int32_t)(nw > (8 << 16) ? (8 << 16)
                                     : nw < -(8 << 16) ? -(8 << 16) : nw);
            nw = st->lw2[k][i] + ((g2 * ld[i]) >> (c->lms_shift - 2));
            st->lw2[k][i] = (int32_t)(nw > (8 << 16) ? (8 << 16)
                                      : nw < -(8 << 16) ? -(8 << 16) : nw);
          }
        }
        for (int j = 0; j < nsub; j++) {
          int32_t d = v - sub[j];
          ec[k][j][x] = d < 0 ? -d : d;
        }
      }
    }
    if (dec) {
      store_row(c, job->img, y, cur);
      /* reading far past the stripe means corrupt input: stop early */
      if (rc->over > 16) {
        job->err = PD_ERR_CORRUPT;
        return;
      }
    }
  }
}

static void enc_job(void *ctx, int i) {
  stripe_job *j = (stripe_job *)ctx + i;
  stripe_state st;
  if ((j->err = state_alloc(&st, j->c, j->img->width))) return;
  rcoder rc;
  rc_enc_init(&rc, &j->out);
  code_stripe(j, &rc, &st, 0);
  rc_enc_flush(&rc);
  if (rc.err) j->err = rc.err;
  state_free(&st);
}

static void dec_job(void *ctx, int i) {
  stripe_job *j = (stripe_job *)ctx + i;
  stripe_state st;
  if ((j->err = state_alloc(&st, j->c, j->img->width))) return;
  rcoder rc;
  rc_dec_init(&rc, j->in, j->inlen);
  code_stripe(j, &rc, &st, 1);
  state_free(&st);
}

static int cmp_u32(const void *a, const void *b) {
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : x > y;
}

static void cfg_ranges(pcfg *c) {
  for (int k = 0; k < 4; k++) {
    c->cmin[k] = 0;
    c->cmax[k] = c->maxv;
  }
  if (c->palette) {
    c->cmax[0] = c->npal - 1;
  } else if (!(c->flags & FL_GRAY) && c->nch >= 3 && c->transform) {
    c->cmin[1] = c->cmin[2] = -c->maxv;
  }
  for (int k = 0; k < 4; k++) {
    uint32_t span = (uint32_t)(c->cmax[k] - c->cmin[k]);
    c->emax[k] = span ? ilog2u(span) : 0;
  }
  c->qshift = c->maxv > 255 ? 8 : 0;
}

static uint32_t stripe_rows_for(uint32_t w, uint32_t h, int effort) {
  uint64_t r = ((uint64_t)1 << (effort >= 7 ? 22 : 20)) / w;
  if (r < 8) r = 8;
  if (r > h) r = h;
  return (uint32_t)r;
}

static double ent(const uint32_t *h, uint32_t n) {
  if (!n) return 0;
  double e = (double)n * pd_log2((double)n);
  for (int t = 0; t < NTOK; t++)
    if (h[t]) e -= (double)h[t] * pd_log2((double)h[t]);
  return e;
}

typedef struct {
  uint32_t *idx;
  uint32_t n;
  int node;
  double gain;
  int prop;
  int32_t thr;
} tleaf;

static void best_split(const tsample *sm, tleaf *lf, int32_t thr[NPROP][NTHR],
                       const int *nthr) {
  lf->gain = 0;
  lf->prop = -1;
  if (lf->n < 64) return;
  uint32_t tot[NTOK] = {0};
  for (uint32_t i = 0; i < lf->n; i++) tot[sm[lf->idx[i]].tok]++;
  double base = ent(tot, lf->n);
  static const int skip_k = 0;
  (void)skip_k;
  for (int pr = 0; pr < NPROP; pr++) {
    int nt = nthr[pr];
    if (!nt) continue;
    uint32_t h[NTHR + 1][NTOK];
    memset(h, 0, sizeof(h));
    for (uint32_t i = 0; i < lf->n; i++) {
      const tsample *t = &sm[lf->idx[i]];
      int b = 0;
      while (b < nt && t->p[pr] > thr[pr][b]) b++;
      h[b][t->tok]++;
    }
    uint32_t left[NTOK] = {0}, nl = 0;
    for (int b = 0; b < nt; b++) {
      for (int t = 0; t < NTOK; t++) {
        left[t] += h[b][t];
        nl += h[b][t];
      }
      if (nl < 16 || lf->n - nl < 16) continue;
      uint32_t right[NTOK];
      for (int t = 0; t < NTOK; t++) right[t] = tot[t] - left[t];
      double g = base - ent(left, nl) - ent(right, lf->n - nl);
      if (g > lf->gain) {
        lf->gain = g;
        lf->prop = pr;
        lf->thr = thr[pr][b];
      }
    }
  }
}

static int cmp_i32(const void *a, const void *b) {
  int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
  return x < y ? -1 : x > y;
}

static void learn_tree(pcfg *c, const tsample *sm, size_t ns, double scale) {
  c->ntree = 0;
  if (ns < 4096) return;
  int32_t thr[NPROP][NTHR];
  int nthr[NPROP];
  size_t qn = ns < 65536 ? ns : 65536;
  int32_t *vals = (int32_t *)malloc(qn * sizeof(int32_t));
  uint32_t *idx = (uint32_t *)malloc(ns * sizeof(uint32_t));
  tleaf *lv = (tleaf *)calloc(MAXLEAF, sizeof(tleaf));
  if (!vals || !idx || !lv) {
    free(vals);
    free(idx);
    free(lv);
    return;
  }
  for (int pr = 0; pr < NPROP; pr++) {
    for (size_t i = 0; i < qn; i++) vals[i] = sm[i * (ns / qn)].p[pr];
    qsort(vals, qn, sizeof(int32_t), cmp_i32);
    int n = 0;
    for (int j = 1; j <= NTHR; j++) {
      int32_t v = vals[(qn - 1) * j / (NTHR + 1)];
      if (n == 0 || v > thr[pr][n - 1]) thr[pr][n++] = v;
    }
    if (n && thr[pr][n - 1] >= vals[qn - 1]) n--;
    nthr[pr] = n;
  }
  for (size_t i = 0; i < ns; i++) idx[i] = (uint32_t)i;
  int nl = 1, nn = 1;
  lv[0].idx = idx;
  lv[0].n = (uint32_t)ns;
  lv[0].node = 0;
  c->tree[0].prop = 255;
  best_split(sm, &lv[0], thr, nthr);
  /* a split must pay for its own context learning cost */
  const double mingain = 300.0 / scale;
  while (nl < MAXLEAF) {
    int bi = -1;
    for (int i = 0; i < nl; i++)
      if (lv[i].prop >= 0 && (bi < 0 || lv[i].gain > lv[bi].gain)) bi = i;
    if (bi < 0 || lv[bi].gain < mingain) break;
    tleaf L = lv[bi];
    uint32_t a = 0, b = L.n;
    while (a < b) {
      if (sm[L.idx[a]].p[L.prop] > L.thr) {
        uint32_t t = L.idx[a];
        L.idx[a] = L.idx[--b];
        L.idx[b] = t;
      } else {
        a++;
      }
    }
    struct tnode *nd = &c->tree[L.node];
    nd->prop = (uint8_t)L.prop;
    nd->thr = L.thr;
    nd->left = (uint16_t)nn;
    nd->right = (uint16_t)(nn + 1);
    c->tree[nn].prop = c->tree[nn + 1].prop = 255;
    lv[bi].idx = L.idx;
    lv[bi].n = a;
    lv[bi].node = nn;
    lv[nl].idx = L.idx + a;
    lv[nl].n = L.n - a;
    lv[nl].node = nn + 1;
    best_split(sm, &lv[bi], thr, nthr);
    best_split(sm, &lv[nl], thr, nthr);
    nl++;
    nn += 2;
  }
  for (int i = 0; i < nl; i++) c->tree[lv[i].node].thr = i;
  c->ntree = nn;
  free(vals);
  free(idx);
  free(lv);
}

static int run_stripes(const pcfg *c, const pd_image *img, uint32_t srows,
                       const uint32_t *ys, int nys, int threads,
                       stripe_job **jobs_out, size_t *total) {
  int ns = nys ? nys : (int)((img->height + srows - 1) / srows);
  stripe_job *jobs = (stripe_job *)calloc((size_t)ns, sizeof(stripe_job));
  if (!jobs) return PD_ERR_NOMEM;
  for (int i = 0; i < ns; i++) {
    jobs[i].c = c;
    jobs[i].img = (pd_image *)img;
    jobs[i].y0 = nys ? ys[i] : (uint32_t)i * srows;
    jobs[i].y1 = jobs[i].y0 + srows;
    if (jobs[i].y1 > img->height) jobs[i].y1 = img->height;
  }
  pd_parallel_for(ns, threads, enc_job, jobs);
  int err = PD_OK;
  size_t sum = 0;
  for (int i = 0; i < ns; i++) {
    if (jobs[i].err) err = jobs[i].err;
    sum += jobs[i].out.n;
  }
  *total = sum;
  if (err || !jobs_out) {
    for (int i = 0; i < ns; i++) pd_buf_free(&jobs[i].out);
    free(jobs);
    if (jobs_out) *jobs_out = NULL;
    return err;
  }
  *jobs_out = jobs;
  return PD_OK;
}

static int tree_put(const pcfg *c, int nd, int *leaf, pcfg *re, int *nre,
                    pd_buf *b) {
  const struct tnode *t = &c->tree[nd];
  int me = (*nre)++;
  re->tree[me].prop = t->prop;
  if (t->prop == 255) {
    re->tree[me].thr = (*leaf)++;
    return pd_buf_u8(b, 255);
  }
  re->tree[me].thr = t->thr;
  uint32_t z = (uint32_t)((t->thr << 1) ^ (t->thr >> 31));
  int err = pd_buf_u8(b, t->prop);
  while (!err && z >= 128) {
    err = pd_buf_u8(b, (uint8_t)(z | 128));
    z >>= 7;
  }
  if (!err) err = pd_buf_u8(b, (uint8_t)z);
  re->tree[me].left = (uint16_t)*nre;
  if (!err) err = tree_put(c, t->left, leaf, re, nre, b);
  re->tree[me].right = (uint16_t)*nre;
  if (!err) err = tree_put(c, t->right, leaf, re, nre, b);
  return err;
}

/* renumbers the tree into preorder so the decoder can rebuild ids */
static int tree_serialize(pcfg *c, pd_buf *b) {
  pcfg *re = (pcfg *)malloc(sizeof(pcfg));
  if (!re) return PD_ERR_NOMEM;
  int leaf = 0, nre = 0;
  int err = tree_put(c, 0, &leaf, re, &nre, b);
  if (!err) memcpy(c->tree, re->tree, sizeof(c->tree));
  free(re);
  return err;
}

static int tree_parse(pcfg *c, const uint8_t *d, size_t n, size_t *p) {
  int stack[2 * MAXLEAF + 2], sp = 0, nn = 0, leaf = 0;
  int pend[2 * MAXLEAF + 2];
  stack[sp] = -1;
  pend[sp++] = 0;
  while (sp) {
    sp--;
    int parent = stack[sp], side = pend[sp];
    if (nn >= 2 * MAXLEAF || *p >= n) return PD_ERR_CORRUPT;
    int me = nn++;
    if (parent >= 0) {
      if (side) c->tree[parent].right = (uint16_t)me;
      else c->tree[parent].left = (uint16_t)me;
    }
    struct tnode *t = &c->tree[me];
    t->prop = d[(*p)++];
    if (t->prop == 255) {
      if (leaf >= NCTX) return PD_ERR_CORRUPT;
      t->thr = leaf++;
      continue;
    }
    if (t->prop >= NPROP) return PD_ERR_CORRUPT;
    uint32_t z = 0;
    for (int sh = 0;; sh += 7) {
      if (*p >= n || sh > 28) return PD_ERR_CORRUPT;
      uint8_t byte = d[(*p)++];
      z |= (uint32_t)(byte & 127) << sh;
      if (!(byte & 128)) break;
    }
    t->thr = (int32_t)(z >> 1) ^ -(int32_t)(z & 1);
    if (sp + 2 > 2 * MAXLEAF + 2) return PD_ERR_CORRUPT;
    stack[sp] = me;
    pend[sp++] = 1;
    stack[sp] = me;
    pend[sp++] = 0;
  }
  c->ntree = nn;
  return PD_OK;
}

static void train_tree(pcfg *c, const pd_image *img, int threads) {
  uint32_t w = img->width, h = img->height;
  uint64_t px = (uint64_t)w * h;
  uint32_t nb, sr, ys[8];
  if (px <= (1u << 20)) {
    nb = 1;
    sr = h;
    ys[0] = 0;
  } else {
    nb = 8;
    sr = (uint32_t)(((uint64_t)1 << 17) / w);
    if (sr < 4) sr = 4;
    if (sr > h / nb) sr = h / nb ? h / nb : 1;
    for (uint32_t k = 0; k < nb; k++)
      ys[k] = (uint32_t)((uint64_t)(h - sr) * k / (nb - 1));
  }
  uint64_t covered = (uint64_t)nb * sr * w;
  uint32_t stride = covered > (1u << 18) ? (uint32_t)(covered >> 18) : 1;
  stripe_job *jobs = (stripe_job *)calloc(nb, sizeof(stripe_job));
  if (!jobs) return;
  pcfg tmp = *c;
  tmp.ntree = 0;
  for (uint32_t i = 0; i < nb; i++) {
    jobs[i].c = &tmp;
    jobs[i].img = (pd_image *)img;
    jobs[i].y0 = ys[i];
    jobs[i].y1 = ys[i] + sr > h ? h : ys[i] + sr;
    jobs[i].stride = stride;
  }
  pd_parallel_for((int)nb, threads, enc_job, jobs);
  size_t total = 0;
  for (uint32_t i = 0; i < nb; i++) total += jobs[i].ns;
  tsample *all = (tsample *)malloc((total ? total : 1) * sizeof(tsample));
  size_t k = 0;
  for (uint32_t i = 0; i < nb; i++) {
    if (all && jobs[i].ns)
      memcpy(all + k, jobs[i].samp, jobs[i].ns * sizeof(tsample));
    k += jobs[i].ns;
    free(jobs[i].samp);
    pd_buf_free(&jobs[i].out);
  }
  free(jobs);
  if (all && total) {
    double scale = (double)px * c->nch / (double)total;
    learn_tree(c, all, total, scale);
  }
  free(all);
}

int pd_pied_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  pthread_once(&sh_once, shifts_init);
  int effort = o ? o->effort : 6;
  int threads = o && o->threads > 0 ? o->threads : pd_cpu_count();
  pd_image_info info;
  pd_image_analyze(img, &info);

  pcfg base;
  memset(&base, 0, sizeof(base));
  base.alpha_ch = -1;
  int ch = (int)img->channels;
  int has_rgb = ch >= 3;
  int alpha_in = ch == 2 || ch == 4;
  if (img->depth == 16 && info.depth8_exact) base.flags |= FL_EXPAND16;
  base.maxv = (img->depth == 16 && !(base.flags & FL_EXPAND16)) ? 65535 : 255;
  if (has_rgb && info.is_gray) base.flags |= FL_GRAY;
  if (alpha_in && !info.has_alpha) base.flags |= FL_OPAQUE;
  int ncolor = (has_rgb && !(base.flags & FL_GRAY)) ? 3 : 1;
  base.nch = ncolor;
  if (alpha_in && info.has_alpha) base.alpha_ch = base.nch++;
  base.nsub = effort <= 2 ? 1 : NSUB;
  base.mix = effort >= 5;
  base.wide = effort >= 3;
  base.lms = effort >= 4;
  base.lms_shift = 16;
  if (img->icc_len && !(o && o->strip)) base.flags |= FL_ICC;
  uint16_t *maps = NULL;
  {
    const int sh = (base.flags & FL_EXPAND16) ? 8 : 0;
    const size_t nv = base.maxv + 1u;
    maps = (uint16_t *)calloc(nv * 2 * 4, sizeof(uint16_t));
    uint32_t *hist = (uint32_t *)calloc(nv, sizeof(uint32_t));
    if (!maps || !hist) {
      free(maps);
      free(hist);
      return PD_ERR_NOMEM;
    }
    int32_t newmax = 0, anymap = 0;
    size_t np = (size_t)img->width * img->height;
    for (int k = 0; k < ch; k++) {
      int coded = (base.flags & FL_GRAY) ? (k == 0 || k == 3)
                                        : 1;
      if (alpha_in && k == ch - 1 && (base.flags & FL_OPAQUE)) coded = 0;
      int32_t chmax = base.maxv;
      if (coded) {
        memset(hist, 0, nv * sizeof(uint32_t));
        for (size_t i = 0; i < np; i++) {
          size_t j = i * (size_t)ch + (size_t)k;
          uint32_t v = img->depth == 16
                           ? (uint32_t)(((const uint16_t *)img->pixels)[j] >> sh)
                           : img->pixels[j];
          hist[v]++;
        }
        uint32_t lo = 0, hi = (uint32_t)base.maxv, cnt = 0;
        while (!hist[lo]) lo++;
        while (!hist[hi]) hi--;
        for (uint32_t v = lo; v <= hi; v++) cnt += hist[v] != 0;
        if (cnt * 2 <= hi - lo + 1) {
          uint16_t *f = maps + (size_t)k * 2 * nv, *iv = f + nv;
          uint32_t r = 0;
          for (uint32_t v = 0; v < nv; v++)
            if (hist[v]) {
              f[v] = (uint16_t)r;
              iv[r++] = (uint16_t)v;
            }
          base.fwd[k] = f;
          base.inv[k] = iv;
          base.ninv[k] = (int)cnt;
          chmax = (int32_t)cnt - 1;
          anymap = 1;
        }
      }
      if (coded && chmax > newmax) newmax = chmax;
    }
    free(hist);
    if (anymap) {
      base.flags |= FL_CMAP;
      base.maxv = newmax < 1 ? 1 : newmax;
    }
  }

  pcfg cands[8];
  int nc = 0;
  int tlist[3] = {1, 2, 0};
  int nt = ncolor == 3 ? (effort <= 2 ? 1 : 3) : 1;
  for (int t = 0; t < nt; t++)
    for (int run = 0; run < (effort <= 2 ? 1 : 2); run++) {
      pcfg c = base;
      c.transform = ncolor == 3 ? tlist[t] : 0;
      c.run = effort <= 2 ? 1 : run;
      cfg_ranges(&c);
      cands[nc++] = c;
    }
  if (info.ncolors <= 256 && img->depth == 8 && effort > 0) {
    pcfg c = base;
    c.palette = 1;
    c.npal = info.ncolors;
    memcpy(c.pal, info.palette, sizeof(uint32_t) * (size_t)info.ncolors);
    qsort(c.pal, (size_t)c.npal, sizeof(uint32_t), cmp_u32);
    c.nch = 1;
    c.alpha_ch = -1;
    c.maxv = 255;
    c.flags &= ~(FL_EXPAND16 | FL_GRAY | FL_OPAQUE | FL_CMAP);
    memset(c.fwd, 0, sizeof(c.fwd));
    memset(c.inv, 0, sizeof(c.inv));
    cfg_ranges(&c);
    cands[nc++] = c;
  }

  const uint32_t srows = stripe_rows_for(img->width, img->height, effort);
  int best = 0;
  if (nc > 1) {
    size_t bestsz = SIZE_MAX;
    uint64_t px = (uint64_t)img->width * img->height;
    for (int i = 0; i < nc; i++) {
      size_t sz;
      int err;
      if (effort >= 7 || px <= (1u << 18)) {
        err = run_stripes(&cands[i], img, srows, NULL, 0, threads, NULL, &sz);
      } else {
        uint32_t ys[4], sr = (uint32_t)(((uint64_t)1 << 16) / img->width);
        if (sr < 4) sr = 4;
        if (sr > img->height) sr = img->height;
        for (int k = 0; k < 4; k++)
          ys[k] = (uint32_t)((uint64_t)(img->height - sr) * k / 3);
        err = run_stripes(&cands[i], img, sr, ys, 4, threads, NULL, &sz);
      }
      if (err) {
        free(maps);
        return err;
      }
      if (sz < bestsz) {
        bestsz = sz;
        best = i;
      }
    }
  }
  pcfg *c = &cands[best];
  pd_buf tbuf = {0};
  if (c->mix && !c->palette && effort >= 5) {
    train_tree(c, img, threads);
    if (c->ntree && tree_serialize(c, &tbuf)) {
      free(maps);
      pd_buf_free(&tbuf);
      return PD_ERR_NOMEM;
    }
  }
  stripe_job *jobs;
  size_t total;
  int err = run_stripes(c, img, srows, NULL, 0, threads, &jobs, &total);
  if (err) {
    free(maps);
    pd_buf_free(&tbuf);
    return err;
  }
  int ns = (int)((img->height + srows - 1) / srows);
  if (c->ntree && (uint64_t)img->width * img->height <= (4u << 20)) {
    pcfg plain = *c;
    plain.ntree = 0;
    stripe_job *pj;
    size_t ptotal;
    if (!run_stripes(&plain, img, srows, NULL, 0, threads, &pj, &ptotal)) {
      stripe_job *loser = pj;
      if (ptotal < total + tbuf.n) {
        loser = jobs;
        jobs = pj;
        c->ntree = 0;
      }
      for (int i = 0; i < ns; i++) pd_buf_free(&loser[i].out);
      free(loser);
    }
  }

  uint8_t hdr[16] = {'P', 'I', 'E', 'D', PIED_VERSION, (uint8_t)img->channels,
                     (uint8_t)img->depth, (uint8_t)c->nch,
                     (uint8_t)(c->maxv > 255 ? 16 : 8),
                     (uint8_t)(c->palette | c->run << 1 | (c->nsub > 1) << 2 |
                               c->mix << 3 | c->wide << 4 | c->lms << 5 |
                               (c->ntree > 0) << 6),
                     (uint8_t)c->transform, (uint8_t)c->flags,
                     (uint8_t)(c->alpha_ch + 1), (uint8_t)((c->maxv - 1) >> 8),
                     (uint8_t)(c->maxv - 1), 0};
  err = pd_buf_put(out, hdr, 16);
  if (!err) err = pd_buf_be32(out, img->width);
  if (!err) err = pd_buf_be32(out, img->height);
  if (!err) err = pd_buf_be32(out, srows);
  if (!err && c->palette) {
    err = pd_buf_be16(out, (uint32_t)c->npal);
    for (int i = 0; i < c->npal && !err; i++) err = pd_buf_be32(out, c->pal[i]);
  }
  if (!err && (c->flags & FL_ICC)) {
    pd_buf z = {0};
    err = pd_deflate(img->icc, img->icc_len, 9, 0, &z);
    if (!err) err = pd_buf_be32(out, (uint32_t)img->icc_len);
    if (!err) err = pd_buf_be32(out, (uint32_t)z.n);
    if (!err) err = pd_buf_put(out, z.p, z.n);
    pd_buf_free(&z);
  }
  if (!err && (c->flags & FL_CMAP))
    for (int k = 0; k < (int)img->channels && !err; k++) {
      err = pd_buf_be16(out, c->inv[k] ? (uint32_t)c->ninv[k] : 0);
      for (int i = 0; c->inv[k] && i < c->ninv[k] && !err; i++)
        err = pd_buf_be16(out, c->inv[k][i]);
    }
  if (!err && c->ntree) err = pd_buf_put(out, tbuf.p, tbuf.n);
  pd_buf_free(&tbuf);
  for (int i = 0; i < ns && !err; i++)
    err = pd_buf_be32(out, (uint32_t)jobs[i].out.n);
  for (int i = 0; i < ns && !err; i++)
    err = pd_buf_put(out, jobs[i].out.p, jobs[i].out.n);
  for (int i = 0; i < ns; i++) pd_buf_free(&jobs[i].out);
  free(jobs);
  free(maps);
  return err;
}

int pd_pied_decode(const uint8_t *d, size_t n, pd_image *out) {
  pthread_once(&sh_once, shifts_init);
  memset(out, 0, sizeof(*out));
  if (n < 28 || memcmp(d, "PIED", 4) || d[4] != PIED_VERSION)
    return PD_ERR_CORRUPT;
  pcfg c;
  memset(&c, 0, sizeof(c));
  uint32_t och = d[5], odep = d[6];
  c.nch = d[7];
  c.maxv = d[8] == 16 ? 65535 : 255;
  c.palette = d[9] & 1;
  c.run = (d[9] >> 1) & 1;
  c.nsub = (d[9] & 4) ? NSUB : 1;
  c.mix = (d[9] >> 3) & 1;
  c.wide = (d[9] >> 4) & 1;
  c.lms = (d[9] >> 5) & 1;
  c.lms_shift = 16;
  c.transform = d[10];
  c.flags = d[11];
  c.alpha_ch = (int)d[12] - 1;
  uint32_t w = pd_rd_be32(d + 16), h = pd_rd_be32(d + 20);
  uint32_t srows = pd_rd_be32(d + 24);
  /* every coded row or pixel costs at least ~0.0014 bits */
  if ((uint64_t)h > (uint64_t)n * 6000 + (1u << 16) ||
      (uint64_t)w > (uint64_t)n * 6000 + (1u << 16))
    return PD_ERR_CORRUPT;
  if (c.flags & FL_CMAP) c.maxv = (int)pd_rd_be16(d + 13) + 1;
  if (och < 1 || och > 4 || (odep != 8 && odep != 16) || c.nch < 1 ||
      c.nch > 4 || c.transform > 2 || c.alpha_ch >= c.nch || !srows ||
      (c.palette && c.nch != 1))
    return PD_ERR_CORRUPT;
  size_t p = 28;
  if (c.palette) {
    if (p + 2 > n) return PD_ERR_CORRUPT;
    c.npal = (int)pd_rd_be16(d + p);
    p += 2;
    if (c.npal < 1 || c.npal > 256 || p + 4 * (size_t)c.npal > n)
      return PD_ERR_CORRUPT;
    for (int i = 0; i < c.npal; i++) c.pal[i] = pd_rd_be32(d + p + 4 * i);
    p += 4 * (size_t)c.npal;
  }
  cfg_ranges(&c);
  int err = pd_image_alloc(out, w, h, och, odep);
  if (err) return err;
  if (c.flags & FL_ICC) {
    if (p + 8 > n) goto corrupt;
    uint32_t raw = pd_rd_be32(d + p), zl = pd_rd_be32(d + p + 4);
    p += 8;
    if (zl > n - p) goto corrupt;
    pd_buf icc = {0};
    if (!pd_inflate(d + p, zl, &icc, 0) && icc.n == raw)
      pd_image_set_icc(out, icc.p, icc.n);
    pd_buf_free(&icc);
    p += zl;
  }
  if (c.flags & FL_CMAP) {
    for (uint32_t k = 0; k < och; k++) {
      if (p + 2 > n) goto corrupt;
      uint32_t cnt = pd_rd_be16(d + p);
      p += 2;
      if (!cnt) continue;
      if (p + 2 * (size_t)cnt > n) goto corrupt;
      c.inv[k] = (uint16_t *)malloc(cnt * sizeof(uint16_t));
      if (!c.inv[k]) goto corrupt;
      for (uint32_t i = 0; i < cnt; i++) c.inv[k][i] = (uint16_t)pd_rd_be16(d + p + 2 * i);
      c.ninv[k] = (int)cnt;
      p += 2 * (size_t)cnt;
    }
  }
  if ((d[9] & 64) && tree_parse(&c, d, n, &p)) goto corrupt;
  uint32_t ns = (h + srows - 1) / srows;
  if ((n - p) / 4 < ns) goto corrupt;
  stripe_job *jobs = (stripe_job *)calloc(ns, sizeof(stripe_job));
  if (!jobs) {
    pd_image_free(out);
    return PD_ERR_NOMEM;
  }
  size_t q = p + 4 * (size_t)ns;
  for (uint32_t i = 0; i < ns; i++) {
    uint32_t len = pd_rd_be32(d + p + 4 * i);
    if (len > n - q) {
      free(jobs);
      goto corrupt;
    }
    jobs[i].c = &c;
    jobs[i].img = out;
    jobs[i].y0 = i * srows;
    jobs[i].y1 = jobs[i].y0 + srows > h ? h : jobs[i].y0 + srows;
    jobs[i].in = d + q;
    jobs[i].inlen = len;
    q += len;
  }
  pd_parallel_for((int)ns, 0, dec_job, jobs);
  for (uint32_t i = 0; i < ns; i++)
    if (jobs[i].err) err = jobs[i].err;
  free(jobs);
  for (int k = 0; k < 4; k++) free(c.inv[k]);
  if (err) {
    pd_image_free(out);
    return err;
  }
  return PD_OK;
corrupt:
  for (int k = 0; k < 4; k++) free(c.inv[k]);
  pd_image_free(out);
  return PD_ERR_CORRUPT;
}

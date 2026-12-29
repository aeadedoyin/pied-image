#include "internal.h"
#include <limits.h>
#include <math.h>
#include <stdatomic.h>

#if defined(__GNUC__) || defined(__clang__)
#define J_CLZ(x) __builtin_clz(x)
#else
static int J_CLZ(unsigned x) {
  int n = 0;
  while (!(x & 0x80000000u)) {
    x <<= 1;
    n++;
  }
  return n;
}
#endif

PD_INLINE int j_nbits(unsigned v) { return v ? 32 - J_CLZ(v) : 0; }

/* Arithmetic right shift without relying on implementation behavior. */
PD_INLINE int j_asr(int x, int n) {
  return x >= 0 ? x >> n : -((-x - 1) >> n) - 1;
}

static const uint8_t zz[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static const uint8_t std_dc_l_bits[16] = {0, 1, 5, 1, 1, 1, 1, 1,
                                          1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t std_dc_c_bits[16] = {0, 3, 1, 1, 1, 1, 1, 1,
                                          1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t std_dc_val[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t std_ac_l_bits[16] = {0, 2, 1, 3, 3, 2, 4, 3,
                                          5, 5, 4, 4, 0, 0, 1, 0x7d};
static const uint8_t std_ac_l_val[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
    0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
    0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
    0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9,
    0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4,
    0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
static const uint8_t std_ac_c_bits[16] = {0, 2, 1, 2, 4, 4, 3, 4,
                                          7, 5, 4, 4, 0, 1, 2, 0x77};
static const uint8_t std_ac_c_val[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
    0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
    0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
    0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44,
    0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
    0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4,
    0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

typedef struct {
  int id, h, v, tq;
  int cw, ch;   /* samples */
  int bwr, bhr; /* blocks covering the samples */
  int bw, bh;   /* blocks allocated, padded to whole MCUs */
  int16_t *coef;
  uint16_t q[64];
  int qlatched;
  int dct, act, pred;
} jcomp;

typedef struct {
  int w, h, nc, hmax, vmax, mcux, mcuy;
  jcomp c[4];
} jframe;

static void jf_free(jframe *f) {
  for (int i = 0; i < 4; i++) {
    free(f->c[i].coef);
    f->c[i].coef = NULL;
  }
}

/* rows > 0 allocates only that many MCU rows of coefficients */
static int jf_alloc(jframe *f, int rows) {
  for (int i = 0; i < f->nc; i++) {
    jcomp *c = &f->c[i];
    size_t nb = (size_t)c->bw * (size_t)(rows ? rows * c->v : c->bh);
    c->coef = (int16_t *)calloc(nb * 64, sizeof(int16_t));
    if (!c->coef) {
      jf_free(f);
      return PD_ERR_NOMEM;
    }
  }
  return PD_OK;
}

static void jf_layout(jframe *f) {
  f->hmax = f->vmax = 1;
  for (int i = 0; i < f->nc; i++) {
    if (f->c[i].h > f->hmax) f->hmax = f->c[i].h;
    if (f->c[i].v > f->vmax) f->vmax = f->c[i].v;
  }
  f->mcux = (int)(((int64_t)f->w + 8 * f->hmax - 1) / (8 * f->hmax));
  f->mcuy = (int)(((int64_t)f->h + 8 * f->vmax - 1) / (8 * f->vmax));
  for (int i = 0; i < f->nc; i++) {
    jcomp *c = &f->c[i];
    c->cw = (int)(((int64_t)f->w * c->h + f->hmax - 1) / f->hmax);
    c->ch = (int)(((int64_t)f->h * c->v + f->vmax - 1) / f->vmax);
    c->bwr = (c->cw + 7) / 8;
    c->bhr = (c->ch + 7) / 8;
    c->bw = f->mcux * c->h;
    c->bh = f->mcuy * c->v;
  }
}

static int jf_setup(jframe *f) {
  jf_layout(f);
  return jf_alloc(f, 0);
}

PD_INLINE int16_t *jblk(const jcomp *c, int bx, int by) {
  return c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
}

#define FAST_BITS 10

typedef struct {
  int16_t v;
  uint8_t run, len;
} jfac;

typedef struct {
  uint16_t fast[1 << FAST_BITS];
  jfac fac[1 << FAST_BITS];
  int32_t maxcode[18];
  int32_t valoff[18];
  uint8_t val[256];
  int nval;
  int present;
} jhuff;

PD_INLINE int j_extend(int v, int s) {
  return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

static int huff_build(jhuff *h, const uint8_t *bits, const uint8_t *val,
                      int is_ac) {
  memset(h, 0, sizeof(*h));
  int total = 0;
  for (int i = 0; i < 16; i++) total += bits[i];
  if (total > 256) return PD_ERR_CORRUPT;
  memcpy(h->val, val, (size_t)total);
  h->nval = total;
  int32_t code = 0;
  int k = 0;
  for (int l = 1; l <= 16; l++) {
    int cnt = bits[l - 1];
    h->valoff[l] = k - code;
    h->maxcode[l] = cnt ? code + cnt - 1 : -1;
    for (int i = 0; i < cnt; i++, k++, code++) {
      if (code >= (1 << l)) return PD_ERR_CORRUPT;
      if (l <= FAST_BITS) {
        int sh = FAST_BITS - l;
        int base = code << sh;
        for (int j = 0; j < (1 << sh); j++)
          h->fast[base + j] = (uint16_t)(l << 8 | val[k]);
      }
    }
    code <<= 1;
  }
  h->maxcode[17] = INT32_MAX;
  if (is_ac) {
    for (int i = 0; i < (1 << FAST_BITS); i++) {
      int e = h->fast[i];
      if (!e) continue;
      int l = e >> 8, rs = e & 255, s = rs & 15;
      if (!s || l + s > FAST_BITS) continue;
      int extra = (i >> (FAST_BITS - l - s)) & ((1 << s) - 1);
      h->fac[i].v = (int16_t)j_extend(extra, s);
      h->fac[i].run = (uint8_t)(rs >> 4);
      h->fac[i].len = (uint8_t)(l + s);
    }
  }
  h->present = 1;
  return PD_OK;
}

typedef struct {
  const uint8_t *p, *end;
  uint64_t acc;
  int n;
  int marker;
  int pad;
} jbr;

static void br_fill(jbr *b) {
  if (!b->marker && b->end - b->p >= 8) {
    const uint8_t *p = b->p;
    uint64_t w = (uint64_t)p[0] << 56 | (uint64_t)p[1] << 48 |
                 (uint64_t)p[2] << 40 | (uint64_t)p[3] << 32 |
                 (uint64_t)p[4] << 24 | (uint64_t)p[5] << 16 |
                 (uint64_t)p[6] << 8 | (uint64_t)p[7];
    uint64_t x = ~w;
    if (!((x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull)) {
      int nbytes = (64 - b->n) >> 3;
      w &= ~0ull << (64 - 8 * nbytes);
      b->acc |= w >> b->n;
      b->p += nbytes;
      b->n += 8 * nbytes;
      return;
    }
  }
  while (b->n <= 56) {
    uint32_t c = 0;
    if (!b->marker && b->p < b->end) {
      c = *b->p;
      if (c == 0xFF) {
        if (b->p + 1 < b->end && b->p[1] == 0) {
          b->p += 2;
        } else {
          if (b->p + 1 >= b->end) b->p = b->end;
          b->marker = 1;
          c = 0;
          b->pad++;
        }
      } else {
        b->p++;
      }
    } else {
      b->pad++;
    }
    b->acc |= (uint64_t)c << (56 - b->n);
    b->n += 8;
  }
}

#define BR_PEEK(b, k) ((uint32_t)((b)->acc >> (64 - (k))))

PD_INLINE void br_skip(jbr *b, int k) {
  b->acc <<= k;
  b->n -= k;
}

PD_INLINE int br_bits(jbr *b, int k) {
  if (b->n < k) br_fill(b);
  int v = (int)BR_PEEK(b, k);
  br_skip(b, k);
  return v;
}

PD_INLINE int huff_dec(jbr *b, const jhuff *h) {
  if (b->n < 16) br_fill(b);
  int e = h->fast[BR_PEEK(b, FAST_BITS)];
  if (e) {
    br_skip(b, e >> 8);
    return e & 255;
  }
  int32_t c16 = (int32_t)BR_PEEK(b, 16);
  for (int l = FAST_BITS + 1; l <= 16; l++) {
    int32_t code = c16 >> (16 - l);
    if (code <= h->maxcode[l]) {
      int idx = h->valoff[l] + code;
      if (idx < 0 || idx >= h->nval) return -1;
      br_skip(b, l);
      return h->val[idx];
    }
  }
  return -1;
}

typedef struct {
  const uint8_t *d;
  size_t n, pos;
  jframe f;
  int sof, prog, scans, warn;
  jhuff dc[4], ac[4];
  uint16_t qt[4][64];
  int ri;
  int jfif, adobe, adobe_t;
  const uint8_t *icc_p[256];
  uint16_t icc_n[256];
  int icc_total;
  int keep;
  pd_buf seg;
  jbr br;
  int eobrun;
  /* one-scan files go straight to samples, a band of MCU rows at a time */
  int stream, row0, bs;
  uint8_t *pl[4];
  size_t ps[4];
} jdec;

enum { STREAM_ROWS = 32 };

static int planes_alloc(jdec *J) {
  jframe *f = &J->f;
  for (int c = 0; c < f->nc; c++) {
    J->ps[c] = (size_t)(f->c[c].bwr * J->bs);
    size_t n = J->ps[c] * (size_t)(f->c[c].bhr * J->bs);
    J->pl[c] = (uint8_t *)malloc(n);
    if (!J->pl[c]) return PD_ERR_NOMEM;
    memset(J->pl[c], 128, n);
  }
  return PD_OK;
}

static void idct_row(const jdec *J, int c, int by, int src_row);

static void band_idct(void *ctx, int t) {
  const jdec *J = (const jdec *)ctx;
  int c = 0;
  while (t >= STREAM_ROWS * J->f.c[c].v) t -= STREAM_ROWS * J->f.c[c++].v;
  int by = J->row0 * J->f.c[c].v + t;
  if (by < J->f.c[c].bhr) idct_row(J, c, by, t);
}

static void stream_flush(jdec *J, int next) {
  int n = 0;
  jframe *f = &J->f;
  for (int c = 0; c < f->nc; c++) n += STREAM_ROWS * f->c[c].v;
  pd_parallel_for(n, 0, band_idct, J);
  for (int c = 0; c < f->nc; c++)
    memset(f->c[c].coef, 0, (size_t)f->c[c].bw * STREAM_ROWS *
                                (size_t)f->c[c].v * 64 * sizeof(int16_t));
  J->row0 = next;
}

static int dec_block_seq(jbr *b, int16_t *blk, const jhuff *dc,
                         const jhuff *ac, int *pred) {
  int t = huff_dec(b, dc);
  if (t < 0 || t > 15) return -1;
  int diff = t ? j_extend(br_bits(b, t), t) : 0;
  *pred = (int16_t)(*pred + diff);
  blk[0] = (int16_t)*pred;
  int k = 1;
  while (k < 64) {
    if (b->n < 16) br_fill(b);
    jfac f = ac->fac[BR_PEEK(b, FAST_BITS)];
    if (f.len) {
      br_skip(b, f.len);
      k += f.run;
      if (k > 63) return -1;
      blk[zz[k++]] = f.v;
      continue;
    }
    int rs = huff_dec(b, ac);
    if (rs < 0) return -1;
    int r = rs >> 4, s = rs & 15;
    if (s) {
      k += r;
      if (k > 63) return -1;
      blk[zz[k++]] = (int16_t)j_extend(br_bits(b, s), s);
    } else if (r == 15) {
      k += 16;
    } else {
      break;
    }
  }
  return 0;
}

static int dec_dc_first(jbr *b, int16_t *blk, const jhuff *dc, int *pred,
                        int al) {
  int t = huff_dec(b, dc);
  if (t < 0 || t > 15) return -1;
  int diff = t ? j_extend(br_bits(b, t), t) : 0;
  *pred = (int16_t)(*pred + diff);
  blk[0] = (int16_t)(*pred * (1 << al));
  return 0;
}

static int dec_ac_first(jbr *b, int16_t *blk, const jhuff *ac, int ss,
                        int se, int al, int *eobrun) {
  if (*eobrun) {
    (*eobrun)--;
    return 0;
  }
  for (int k = ss; k <= se; k++) {
    if (b->n < 16) br_fill(b);
    jfac f = ac->fac[BR_PEEK(b, FAST_BITS)];
    if (f.len) {
      br_skip(b, f.len);
      k += f.run;
      if (k > se) return -1;
      blk[zz[k]] = (int16_t)(f.v * (1 << al));
      continue;
    }
    int rs = huff_dec(b, ac);
    if (rs < 0) return -1;
    int r = rs >> 4, s = rs & 15;
    if (s) {
      k += r;
      if (k > se) return -1;
      blk[zz[k]] = (int16_t)(j_extend(br_bits(b, s), s) * (1 << al));
    } else if (r < 15) {
      *eobrun = (1 << r) - 1;
      if (r) *eobrun += br_bits(b, r);
      break;
    } else {
      k += 15;
    }
  }
  return 0;
}

static int dec_ac_refine(jbr *b, int16_t *blk, const jhuff *ac, int ss,
                         int se, int al, int *eobrun) {
  int p1 = 1 << al, m1 = -p1;
  int k = ss;
  if (*eobrun <= 0) {
    for (; k <= se; k++) {
      int rs = huff_dec(b, ac);
      if (rs < 0) return -1;
      int r = rs >> 4, s = rs & 15, val = 0;
      if (s) {
        if (s != 1) return -1;
        val = br_bits(b, 1) ? p1 : m1;
      } else if (r != 15) {
        *eobrun = 1 << r;
        if (r) *eobrun += br_bits(b, r);
        break;
      }
      while (k <= se) {
        int16_t *c = blk + zz[k];
        if (*c) {
          if (br_bits(b, 1) && (*c & p1) == 0)
            *c = (int16_t)(*c + (*c >= 0 ? p1 : m1));
        } else if (--r < 0) {
          break;
        }
        k++;
      }
      if (val) {
        if (k > se) return -1;
        blk[zz[k]] = (int16_t)val;
      }
    }
  }
  if (*eobrun > 0) {
    for (; k <= se; k++) {
      int16_t *c = blk + zz[k];
      if (*c && br_bits(b, 1) && (*c & p1) == 0)
        *c = (int16_t)(*c + (*c >= 0 ? p1 : m1));
    }
    (*eobrun)--;
  }
  return 0;
}

static void br_init(jbr *b, const uint8_t *p, const uint8_t *end) {
  memset(b, 0, sizeof(*b));
  b->p = p;
  b->end = end;
}

static void br_restart(jbr *b) {
  const uint8_t *p = b->p, *end = b->end;
  for (;;) {
    if (p + 1 >= end) {
      p = end;
      break;
    }
    if (p[0] == 0xFF && p[1] >= 0xD0 && p[1] <= 0xD7) {
      p += 2;
      break;
    }
    if (p[0] == 0xFF && p[1] != 0 && p[1] != 0xFF) break;
    p++;
  }
  br_init(b, p, end);
}

enum { M_SEQ, M_DC1, M_DC2, M_AC1, M_AC2 };

static int dec_scan(jdec *J, int ns, int *ci, int ss, int se, int ah,
                    int al) {
  jframe *f = &J->f;
  jbr *b = &J->br;
  br_init(b, J->d + J->pos, J->d + J->n);
  int mode = !J->prog ? M_SEQ
             : ss == 0 ? (ah ? M_DC2 : M_DC1)
                       : (ah ? M_AC2 : M_AC1);
  for (int i = 0; i < ns; i++) f->c[ci[i]].pred = 0;
  J->eobrun = 0;
  int mx, my;
  if (ns == 1) {
    mx = f->c[ci[0]].bwr;
    my = f->c[ci[0]].bhr;
  } else {
    mx = f->mcux;
    my = f->mcuy;
  }
  int left = J->ri;
  for (int y = 0; y < my; y++) {
    if (y - J->row0 == STREAM_ROWS && J->stream) stream_flush(J, y);
    for (int x = 0; x < mx; x++) {
      if (J->ri) {
        if (!left) {
          br_restart(b);
          for (int i = 0; i < ns; i++) f->c[ci[i]].pred = 0;
          J->eobrun = 0;
          left = J->ri;
        }
        left--;
      }
      for (int i = 0; i < ns; i++) {
        jcomp *c = &f->c[ci[i]];
        int nh = ns == 1 ? 1 : c->h, nv = ns == 1 ? 1 : c->v;
        for (int v = 0; v < nv; v++) {
          for (int h = 0; h < nh; h++) {
            int bx = ns == 1 ? x : x * c->h + h;
            int by = ns == 1 ? y : y * c->v + v;
            int16_t *blk = jblk(c, bx, by - J->row0 * c->v);
            int r;
            switch (mode) {
            case M_SEQ:
              r = dec_block_seq(b, blk, &J->dc[c->dct], &J->ac[c->act],
                                &c->pred);
              break;
            case M_DC1:
              r = dec_dc_first(b, blk, &J->dc[c->dct], &c->pred, al);
              break;
            case M_DC2:
              if (br_bits(b, 1)) blk[0] = (int16_t)(blk[0] | (1 << al));
              r = 0;
              break;
            case M_AC1:
              r = dec_ac_first(b, blk, &J->ac[c->act], ss, se, al,
                               &J->eobrun);
              break;
            default:
              r = dec_ac_refine(b, blk, &J->ac[c->act], ss, se, al,
                                &J->eobrun);
              break;
            }
            if (r) {
              J->warn = 1;
              return 0;
            }
          }
        }
      }
      if (b->pad > 16) {
        J->warn = 1;
        return 0;
      }
    }
  }
  return 0;
}

static void dec_default_huff(jdec *J) {
  if (!J->dc[0].present) huff_build(&J->dc[0], std_dc_l_bits, std_dc_val, 0);
  if (!J->dc[1].present) huff_build(&J->dc[1], std_dc_c_bits, std_dc_val, 0);
  if (!J->ac[0].present)
    huff_build(&J->ac[0], std_ac_l_bits, std_ac_l_val, 1);
  if (!J->ac[1].present)
    huff_build(&J->ac[1], std_ac_c_bits, std_ac_c_val, 1);
}

static int dec_sof(jdec *J, const uint8_t *p, size_t len, int m) {
  if (J->sof) return PD_ERR_CORRUPT;
  if (len < 6) return PD_ERR_CORRUPT;
  if (p[0] != 8) return PD_ERR_UNSUPPORTED;
  jframe *f = &J->f;
  f->h = (int)pd_rd_be16(p + 1);
  f->w = (int)pd_rd_be16(p + 3);
  f->nc = p[5];
  if (!f->h) return PD_ERR_UNSUPPORTED;
  if (!f->w) return PD_ERR_CORRUPT;
  if ((uint64_t)f->w * (uint64_t)f->h > PD_MAX_PIXELS) return PD_ERR_LIMIT;
  if (f->nc < 1 || f->nc > 4) return PD_ERR_UNSUPPORTED;
  if (len < 6 + 3 * (size_t)f->nc) return PD_ERR_CORRUPT;
  for (int i = 0; i < f->nc; i++) {
    jcomp *c = &f->c[i];
    const uint8_t *q = p + 6 + 3 * i;
    c->id = q[0];
    c->h = q[1] >> 4;
    c->v = q[1] & 15;
    c->tq = q[2];
    if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3)
      return PD_ERR_CORRUPT;
    for (int j = 0; j < i; j++)
      if (f->c[j].id == c->id) return PD_ERR_CORRUPT;
  }
  J->prog = m == 0xC2;
  jf_layout(f);
  if (J->prog) J->stream = 0;
  int err = J->stream ? PD_OK : jf_alloc(f, 0);
  if (err) return err;
  J->sof = 1;
  return PD_OK;
}

static int dec_dht(jdec *J, const uint8_t *p, size_t len) {
  while (len > 0) {
    if (len < 17) return PD_ERR_CORRUPT;
    int tc = p[0] >> 4, th = p[0] & 15;
    if (tc > 1 || th > 3) return PD_ERR_CORRUPT;
    int total = 0;
    for (int i = 0; i < 16; i++) total += p[1 + i];
    if (total > 256 || len < 17 + (size_t)total) return PD_ERR_CORRUPT;
    jhuff *h = tc ? &J->ac[th] : &J->dc[th];
    int err = huff_build(h, p + 1, p + 17, tc);
    if (err) return err;
    p += 17 + total;
    len -= 17 + (size_t)total;
  }
  return PD_OK;
}

static int dec_dqt(jdec *J, const uint8_t *p, size_t len) {
  while (len > 0) {
    int pq = p[0] >> 4, tq = p[0] & 15;
    if (pq > 1 || tq > 3) return PD_ERR_CORRUPT;
    size_t need = 1 + 64 * (size_t)(pq + 1);
    if (len < need) return PD_ERR_CORRUPT;
    for (int i = 0; i < 64; i++)
      J->qt[tq][zz[i]] =
          (uint16_t)(pq ? pd_rd_be16(p + 1 + 2 * i) : p[1 + i]);
    p += need;
    len -= need;
  }
  return PD_OK;
}

static int dec_sos(jdec *J, const uint8_t *p, size_t len) {
  if (!J->sof) return PD_ERR_CORRUPT;
  jframe *f = &J->f;
  if (len < 1) return PD_ERR_CORRUPT;
  int ns = p[0];
  if (ns < 1 || ns > 4 || len < 4 + 2 * (size_t)ns) return PD_ERR_CORRUPT;
  int ci[4];
  int blocks = 0;
  for (int i = 0; i < ns; i++) {
    int id = p[1 + 2 * i], t = p[2 + 2 * i];
    int k = -1;
    for (int j = 0; j < f->nc; j++)
      if (f->c[j].id == id) k = j;
    if (k < 0) return PD_ERR_CORRUPT;
    for (int j = 0; j < i; j++)
      if (ci[j] == k) return PD_ERR_CORRUPT;
    ci[i] = k;
    f->c[k].dct = t >> 4;
    f->c[k].act = t & 15;
    if (f->c[k].dct > 3 || f->c[k].act > 3) return PD_ERR_CORRUPT;
    blocks += f->c[k].h * f->c[k].v;
  }
  if (ns > 1 && blocks > 10) return PD_ERR_CORRUPT;
  const uint8_t *q = p + 1 + 2 * ns;
  int ss = q[0], se = q[1], ah = q[2] >> 4, al = q[2] & 15;
  if (J->prog) {
    if (ss > 63 || se > 63 || ss > se || ah > 13 || al > 13)
      return PD_ERR_CORRUPT;
    if (ss == 0 && se != 0) return PD_ERR_CORRUPT;
    if (ss > 0 && ns != 1) return PD_ERR_CORRUPT;
    if (ah && al != ah - 1) return PD_ERR_CORRUPT;
  } else {
    ss = 0;
    se = 63;
    ah = al = 0;
  }
  int any_custom = 0;
  for (int i = 0; i < 4; i++)
    any_custom |= J->dc[i].present | J->ac[i].present;
  if (!any_custom) dec_default_huff(J);
  for (int i = 0; i < ns; i++) {
    jcomp *c = &f->c[ci[i]];
    int need_dc = ss == 0 && ah == 0;
    int need_ac = se > 0;
    if (need_dc && !J->dc[c->dct].present) return PD_ERR_CORRUPT;
    if (need_ac && !J->ac[c->act].present) return PD_ERR_CORRUPT;
    if (!c->qlatched) {
      memcpy(c->q, J->qt[c->tq], sizeof(c->q));
      c->qlatched = 1;
    }
  }
  if (J->stream && J->scans) return PD_ERR_CORRUPT;
  if (J->stream) {
    J->stream = ns == f->nc && (ns > 1 || f->c[0].v == 1);
    int err = jf_alloc(f, J->stream ? STREAM_ROWS : 0);
    if (!err && J->stream) err = planes_alloc(J);
    if (err) return err;
  }
  J->scans++;
  int err = dec_scan(J, ns, ci, ss, se, ah, al);
  if (!err && J->stream) stream_flush(J, 0);
  return err;
}

static void dec_app(jdec *J, int m, const uint8_t *p, size_t len) {
  if (m == 0xE0 && len >= 5 && !memcmp(p, "JFIF\0", 5)) J->jfif = 1;
  if (m == 0xEE && len >= 12 && !memcmp(p, "Adobe", 5)) {
    J->adobe = 1;
    J->adobe_t = p[11];
  }
  if (m == 0xE2 && len >= 14 && !memcmp(p, "ICC_PROFILE\0", 12)) {
    int seq = p[12], cnt = p[13];
    if (seq >= 1 && seq <= cnt && !J->icc_p[seq]) {
      if (!J->icc_total) J->icc_total = cnt;
      if (cnt == J->icc_total) {
        J->icc_p[seq] = p + 14;
        J->icc_n[seq] = (uint16_t)(len - 14);
      }
    }
  }
}

static int dec_run(jdec *J) {
  const uint8_t *d = J->d;
  size_t n = J->n;
  if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return PD_ERR_CORRUPT;
  J->pos = 2;
  for (;;) {
    size_t pos = J->pos;
    while (pos < n && d[pos] != 0xFF) pos++;
    while (pos < n && d[pos] == 0xFF) pos++;
    if (pos >= n) {
      J->warn |= J->prog;
      break;
    }
    int m = d[pos++];
    J->pos = pos;
    if (m == 0 || m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue;
    if (m == 0xD9) break;
    if (pos + 2 > n) break;
    size_t L = pd_rd_be16(d + pos);
    if (L < 2 || pos + L > n) break;
    const uint8_t *p = d + pos + 2;
    size_t len = L - 2;
    J->pos = pos + L;
    int err = PD_OK;
    switch (m) {
    case 0xC0:
    case 0xC1:
    case 0xC2:
      err = dec_sof(J, p, len, m);
      break;
    case 0xC4:
      err = dec_dht(J, p, len);
      break;
    case 0xCC:
      err = PD_ERR_UNSUPPORTED;
      break;
    case 0xDB:
      err = dec_dqt(J, p, len);
      break;
    case 0xDD:
      if (len < 2) err = PD_ERR_CORRUPT;
      else J->ri = (int)pd_rd_be16(p);
      break;
    case 0xDA:
      if (J->scans >= 1000) {
        J->warn = 1;
        return PD_OK;
      }
      err = dec_sos(J, p, len);
      if (!err) J->pos = (size_t)(J->br.p - d);
      break;
    case 0xDC:
      break;
    default:
      if ((m >= 0xC3 && m <= 0xCF)) {
        err = PD_ERR_UNSUPPORTED;
      } else if ((m >= 0xE0 && m <= 0xEF) || m == 0xFE) {
        dec_app(J, m, p, len);
        int keep = J->keep == 1 || (J->keep == 2 && m == 0xEE);
        if (keep) err = pd_buf_put(&J->seg, d + pos - 2, L + 2);
      }
      break;
    }
    if (err) {
      if (J->scans > 0 && err == PD_ERR_CORRUPT) {
        J->warn = 1;
        return PD_OK;
      }
      return err;
    }
  }
  if (!J->sof || !J->scans) return PD_ERR_CORRUPT;
  return PD_OK;
}

static void dec_free(jdec *J) {
  jf_free(&J->f);
  for (int c = 0; c < 4; c++) free(J->pl[c]);
  pd_buf_free(&J->seg);
}

#define CB 13
#define P1B 2
#define F0298 2446
#define F0390 3196
#define F0541 4433
#define F0765 6270
#define F0899 7373
#define F1175 9633
#define F1501 12299
#define F1847 15137
#define F1961 16069
#define F2053 16819
#define F2562 20995
#define F3072 25172

PD_INLINE uint8_t j_clamp(int64_t v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void idct_islow(const int16_t *in, const uint16_t *q, uint8_t *out,
                       size_t stride) {
  int64_t ws[64];
  for (int c = 0; c < 8; c++) {
    const int16_t *s = in + c;
    const uint16_t *qq = q + c;
    int64_t *w = ws + c;
    if (!(s[8] | s[16] | s[24] | s[32] | s[40] | s[48] | s[56])) {
      int64_t dc = (int64_t)s[0] * qq[0] * (1 << P1B);
      for (int r = 0; r < 8; r++) w[r * 8] = dc;
      continue;
    }
    int64_t z2 = (int64_t)s[16] * qq[16], z3 = (int64_t)s[48] * qq[48];
    int64_t z1 = (z2 + z3) * F0541;
    int64_t t2 = z1 - z3 * F1847, t3 = z1 + z2 * F0765;
    z2 = (int64_t)s[0] * qq[0];
    z3 = (int64_t)s[32] * qq[32];
    int64_t t0 = (z2 + z3) * (1 << CB), t1 = (z2 - z3) * (1 << CB);
    int64_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
    t0 = (int64_t)s[56] * qq[56];
    t1 = (int64_t)s[40] * qq[40];
    t2 = (int64_t)s[24] * qq[24];
    t3 = (int64_t)s[8] * qq[8];
    z1 = t0 + t3;
    z2 = t1 + t2;
    z3 = t0 + t2;
    int64_t z4 = t1 + t3;
    int64_t z5 = (z3 + z4) * F1175;
    t0 *= F0298;
    t1 *= F2053;
    t2 *= F3072;
    t3 *= F1501;
    z1 *= -F0899;
    z2 *= -F2562;
    z3 = z3 * -F1961 + z5;
    z4 = z4 * -F0390 + z5;
    t0 += z1 + z3;
    t1 += z2 + z4;
    t2 += z2 + z3;
    t3 += z1 + z4;
    const int sh = CB - P1B;
    const int64_t rnd = (int64_t)1 << (sh - 1);
    w[0] = (t10 + t3 + rnd) >> sh;
    w[56] = (t10 - t3 + rnd) >> sh;
    w[8] = (t11 + t2 + rnd) >> sh;
    w[48] = (t11 - t2 + rnd) >> sh;
    w[16] = (t12 + t1 + rnd) >> sh;
    w[40] = (t12 - t1 + rnd) >> sh;
    w[24] = (t13 + t0 + rnd) >> sh;
    w[32] = (t13 - t0 + rnd) >> sh;
  }
  for (int r = 0; r < 8; r++) {
    const int64_t *w = ws + r * 8;
    uint8_t *o = out + (size_t)r * stride;
    const int sh = CB + P1B + 3;
    const int64_t rnd = ((int64_t)1 << (sh - 1)) + ((int64_t)128 << sh);
    if (!(w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7])) {
      uint8_t v = j_clamp((w[0] + ((int64_t)1 << (P1B + 2)) +
                           ((int64_t)128 << (P1B + 3))) >>
                          (P1B + 3));
      memset(o, v, 8);
      continue;
    }
    int64_t z2 = w[2], z3 = w[6];
    int64_t z1 = (z2 + z3) * F0541;
    int64_t t2 = z1 - z3 * F1847, t3 = z1 + z2 * F0765;
    int64_t t0 = (w[0] + w[4]) * (1 << CB), t1 = (w[0] - w[4]) * (1 << CB);
    int64_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
    t0 = w[7];
    t1 = w[5];
    t2 = w[3];
    t3 = w[1];
    z1 = t0 + t3;
    z2 = t1 + t2;
    z3 = t0 + t2;
    int64_t z4 = t1 + t3;
    int64_t z5 = (z3 + z4) * F1175;
    t0 *= F0298;
    t1 *= F2053;
    t2 *= F3072;
    t3 *= F1501;
    z1 *= -F0899;
    z2 *= -F2562;
    z3 = z3 * -F1961 + z5;
    z4 = z4 * -F0390 + z5;
    t0 += z1 + z3;
    t1 += z2 + z4;
    t2 += z2 + z3;
    t3 += z1 + z4;
    o[0] = j_clamp((t10 + t3 + rnd) >> sh);
    o[7] = j_clamp((t10 - t3 + rnd) >> sh);
    o[1] = j_clamp((t11 + t2 + rnd) >> sh);
    o[6] = j_clamp((t11 - t2 + rnd) >> sh);
    o[2] = j_clamp((t12 + t1 + rnd) >> sh);
    o[5] = j_clamp((t12 - t1 + rnd) >> sh);
    o[3] = j_clamp((t13 + t0 + rnd) >> sh);
    o[4] = j_clamp((t13 - t0 + rnd) >> sh);
  }
}

enum { CS_GRAY, CS_YCC, CS_RGB, CS_CMYK, CS_YCCK };

typedef struct {
  const jframe *f;
  jdec *J;
  int toff[5];
  pd_image *img;
  int cs, inv, raw;
  atomic_int err;
} jout;

/* cos((2x + 1) u pi / 2n) with the DC and size scaling folded in, Q12 */
static const int32_t idct_small[3][16] = {
    {512},
    {512, 512, 512, -512},
    {512, 669, 512, 277, 512, 277, -512, -669, 512, -277, -512, 669, 512, -669,
     512, -277}};

/* n x n block from the lowest n x n frequencies */
static void idct_scaled(const int16_t *in, const uint16_t *q, uint8_t *out,
                        size_t stride, int n) {
  const int32_t *t = idct_small[n >> 1];
  int64_t ws[16];
  for (int v = 0; v < n; v++)
    for (int x = 0; x < n; x++) {
      int64_t a = 0;
      for (int u = 0; u < n; u++)
        a += (int64_t)in[v * 8 + u] * q[v * 8 + u] * t[x * n + u];
      ws[v * n + x] = a;
    }
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      int64_t a = (int64_t)1 << 20;
      for (int v = 0; v < n; v++) a += ws[v * n + x] * t[y * n + v];
      out[(size_t)y * stride + (size_t)x] = j_clamp((a >> 21) + 128);
    }
}

/* one row of blocks into the sample plane; src_row counts from coef */
static void idct_row(const jdec *J, int c, int by, int src_row) {
  const jcomp *cp = &J->f.c[c];
  int n = J->bs;
  uint8_t *row = J->pl[c] + (size_t)by * (size_t)n * J->ps[c];
  for (int bx = 0; bx < cp->bwr; bx++) {
    const int16_t *b = jblk(cp, bx, src_row);
    if (n == 8) idct_islow(b, cp->q, row + bx * 8, J->ps[c]);
    else idct_scaled(b, cp->q, row + bx * n, J->ps[c], n);
  }
}

static void out_idct_task(void *ctx, int t) {
  jout *o = (jout *)ctx;
  int c = 0;
  while (t >= o->toff[c + 1]) c++;
  idct_row(o->J, c, t - o->toff[c], t - o->toff[c]);
}

static void up_h2_fancy(const uint8_t *r, int cw, uint8_t *dst) {
  dst[0] = r[0];
  dst[1] = (uint8_t)((r[0] * 3 + r[1] + 2) >> 2);
  for (int i = 1; i < cw - 1; i++) {
    int t = r[i] * 3;
    dst[2 * i] = (uint8_t)((t + r[i - 1] + 1) >> 2);
    dst[2 * i + 1] = (uint8_t)((t + r[i + 1] + 2) >> 2);
  }
  int i = cw - 1;
  dst[2 * i] = (uint8_t)((r[i] * 3 + r[i - 1] + 1) >> 2);
  dst[2 * i + 1] = r[i];
}

static void up_row(const jcomp *c, const uint8_t *pl, size_t ps, int hmax,
                   int vmax, int W, int y, uint8_t *dst, int *tmp) {
  int cw = c->cw, ch = c->ch;
  int hx = hmax % c->h ? 0 : hmax / c->h;
  int vy = vmax % c->v ? 0 : vmax / c->v;
  if (!hx || !vy) {
    int cy = (int)((int64_t)y * c->v / vmax);
    if (cy >= ch) cy = ch - 1;
    const uint8_t *r = pl + (size_t)cy * ps;
    for (int x = 0; x < W; x++) {
      int cx = (int)((int64_t)x * c->h / hmax);
      dst[x] = r[cx < cw ? cx : cw - 1];
    }
    return;
  }
  if (vy == 2 && (hx == 1 || (hx == 2 && cw > 2))) {
    int cy = y >> 1;
    if (cy >= ch) cy = ch - 1;
    int ny = (y & 1) ? cy + 1 : cy - 1;
    if (ny < 0) ny = 0;
    if (ny >= ch) ny = ch - 1;
    const uint8_t *r0 = pl + (size_t)cy * ps, *r1 = pl + (size_t)ny * ps;
    if (hx == 1) {
      int bias = (y & 1) ? 2 : 1;
      for (int x = 0; x < W; x++)
        dst[x] = (uint8_t)((r0[x] * 3 + r1[x] + bias) >> 2);
      return;
    }
    for (int x = 0; x < cw; x++) tmp[x] = r0[x] * 3 + r1[x];
    dst[0] = (uint8_t)((tmp[0] * 4 + 8) >> 4);
    dst[1] = (uint8_t)((tmp[0] * 3 + tmp[1] + 7) >> 4);
    for (int i = 1; i < cw - 1; i++) {
      int t = tmp[i] * 3;
      dst[2 * i] = (uint8_t)((t + tmp[i - 1] + 8) >> 4);
      dst[2 * i + 1] = (uint8_t)((t + tmp[i + 1] + 7) >> 4);
    }
    int i = cw - 1;
    dst[2 * i] = (uint8_t)((tmp[i] * 3 + tmp[i - 1] + 8) >> 4);
    dst[2 * i + 1] = (uint8_t)((tmp[i] * 4 + 7) >> 4);
    return;
  }
  int cy = y / vy;
  if (cy >= ch) cy = ch - 1;
  const uint8_t *r = pl + (size_t)cy * ps;
  if (hx == 1) {
    memcpy(dst, r, (size_t)W);
  } else if (hx == 2 && vy == 1 && cw > 2) {
    up_h2_fancy(r, cw, dst);
  } else {
    for (int x = 0; x < W; x++) dst[x] = r[x / hx];
  }
}

#define OUT_BAND 16

static void out_color_task(void *ctx, int t) {
  jout *o = (jout *)ctx;
  const jframe *f = o->f;
  int W = f->w;
  size_t rowlen = (size_t)W + 16;
  uint8_t *buf = (uint8_t *)malloc(rowlen * 4 + sizeof(int) * rowlen);
  if (!buf) {
    atomic_store(&o->err, PD_ERR_NOMEM);
    return;
  }
  int *tmp = (int *)(void *)(buf + rowlen * 4);
  int y0 = t * OUT_BAND, y1 = y0 + OUT_BAND;
  if (y1 > f->h) y1 = f->h;
  int nc = f->nc;
  for (int y = y0; y < y1; y++) {
    uint8_t *row[4];
    for (int c = 0; c < nc; c++) {
      row[c] = buf + rowlen * c;
      up_row(&f->c[c], o->J->pl[c], o->J->ps[c], f->hmax, f->vmax, W, y, row[c],
             tmp);
    }
    uint8_t *dst = o->img->pixels + (size_t)y * W * o->img->channels;
    switch (o->cs) {
    case CS_GRAY:
      memcpy(dst, row[0], (size_t)W);
      break;
    case CS_RGB:
      for (int x = 0; x < W; x++) {
        dst[3 * x] = row[0][x];
        dst[3 * x + 1] = row[1][x];
        dst[3 * x + 2] = row[2][x];
      }
      break;
    case CS_YCC:
      for (int x = 0; x < W; x++) {
        int Y = row[0][x], cb = row[1][x] - 128, cr = row[2][x] - 128;
        int r = Y + ((91881 * cr + 32768) >> 16);
        int g = Y + ((-22554 * cb - 46802 * cr + 32768) >> 16);
        int b = Y + ((116130 * cb + 32768) >> 16);
        dst[3 * x] = j_clamp(r);
        dst[3 * x + 1] = j_clamp(g);
        dst[3 * x + 2] = j_clamp(b);
      }
      break;
    default:
      for (int x = 0; x < W; x++) {
        int cc = row[0][x], m = row[1][x], yy = row[2][x], k = row[3][x];
        if (o->cs == CS_YCCK) {
          int cb = m - 128, cr = yy - 128, Y = cc;
          cc = 255 - j_clamp(Y + ((91881 * cr + 32768) >> 16));
          m = 255 - j_clamp(Y + ((-22554 * cb - 46802 * cr + 32768) >> 16));
          yy = 255 - j_clamp(Y + ((116130 * cb + 32768) >> 16));
        }
        if (!o->inv) {
          cc = 255 - cc;
          m = 255 - m;
          yy = 255 - yy;
          k = 255 - k;
        }
        if (o->raw) {
          uint8_t *p = dst + 4 * x;
          p[0] = (uint8_t)cc;
          p[1] = (uint8_t)m;
          p[2] = (uint8_t)yy;
          p[3] = (uint8_t)k;
          continue;
        }
        dst[3 * x] = (uint8_t)((cc * k + 127) / 255);
        dst[3 * x + 1] = (uint8_t)((m * k + 127) / 255);
        dst[3 * x + 2] = (uint8_t)((yy * k + 127) / 255);
      }
      break;
    }
  }
  free(buf);
}

static int dec_icc(const jdec *J, pd_image *img) {
  int n = J->icc_total;
  if (!n) return PD_OK;
  size_t total = 0;
  for (int i = 1; i <= n; i++) {
    if (!J->icc_p[i]) return PD_OK;
    total += J->icc_n[i];
  }
  if (!total) return PD_OK;
  uint8_t *p = (uint8_t *)malloc(total);
  if (!p) return PD_ERR_NOMEM;
  size_t o = 0;
  for (int i = 1; i <= n; i++) {
    memcpy(p + o, J->icc_p[i], J->icc_n[i]);
    o += J->icc_n[i];
  }
  img->icc = p;
  img->icc_len = total;
  return PD_OK;
}

int pd_jpeg_decode(const uint8_t *d, size_t n, pd_image *out) {
  pd_jpeg_params p = {1, 0, 0, 0};
  return pd_jpeg_decode_ex(d, n, &p, out);
}

int pd_jpeg_decode_ex(const uint8_t *d, size_t n, pd_jpeg_params *pr,
                      pd_image *out) {
  if (!d || !out) return PD_ERR_ARG;
  memset(out, 0, sizeof(*out));
  jdec *J = (jdec *)calloc(1, sizeof(jdec));
  if (!J) return PD_ERR_NOMEM;
  J->d = d;
  J->n = n;
  J->stream = 1;
  J->bs = 8 / pr->scale;
  int err = dec_run(J);
  jframe *f = &J->f;
  jout o;
  memset(&o, 0, sizeof(o));
  if (err) goto done;
  o.f = f;
  o.J = J;
  if (f->nc == 1) {
    o.cs = CS_GRAY;
  } else if (f->nc == 3) {
    if (J->adobe)
      o.cs = J->adobe_t ? CS_YCC : CS_RGB;
    else if (!J->jfif && f->c[0].id == 'R' && f->c[1].id == 'G' &&
             f->c[2].id == 'B')
      o.cs = CS_RGB;
    else
      o.cs = CS_YCC;
  } else if (f->nc == 4) {
    o.cs = J->adobe && J->adobe_t == 2 ? CS_YCCK : CS_CMYK;
    o.inv = J->adobe;
  } else {
    err = PD_ERR_UNSUPPORTED;
    goto done;
  }
  for (int c = 0; c < f->nc; c++) {
    jcomp *cp = &f->c[c];
    if (!cp->qlatched) memcpy(cp->q, J->qt[cp->tq], sizeof(cp->q));
    o.toff[c + 1] = o.toff[c] + cp->bhr;
  }
  if (!J->stream) {
    if ((err = planes_alloc(J))) goto done;
    pd_parallel_for(o.toff[f->nc], 0, out_idct_task, &o);
  }
  jf_free(f);
  pr->truncated = J->warn;
  pr->cmyk = f->nc == 4;
  o.raw = pr->raw_cmyk && pr->cmyk;
  if (pr->scale > 1) {
    int sc = pr->scale;
    f->w = (f->w + sc - 1) / sc;
    f->h = (f->h + sc - 1) / sc;
    for (int c = 0; c < f->nc; c++) {
      f->c[c].cw = (f->w * f->c[c].h + f->hmax - 1) / f->hmax;
      f->c[c].ch = (f->h * f->c[c].v + f->vmax - 1) / f->vmax;
    }
  }
  err = pd_image_alloc(out, (uint32_t)f->w, (uint32_t)f->h,
                       o.cs == CS_GRAY ? 1 : o.raw ? 4 : 3, 8);
  if (err) goto done;
  o.img = out;
  atomic_init(&o.err, 0);
  pd_parallel_for((f->h + OUT_BAND - 1) / OUT_BAND, 0, out_color_task, &o);
  err = atomic_load(&o.err);
  if (!err) err = dec_icc(J, out);
done:
  if (err) pd_image_free(out);
  dec_free(J);
  free(J);
  return err;
}

typedef struct {
  uint8_t bits[16];
  uint8_t val[256];
  int nv;
  uint8_t len[256];
  uint16_t code[256];
} jtab;

typedef struct {
  uint64_t w;
  int s;
} jleaf;

static int leaf_cmp(const void *a, const void *b) {
  const jleaf *x = (const jleaf *)a, *y = (const jleaf *)b;
  if (x->w != y->w) return x->w < y->w ? -1 : 1;
  return y->s - x->s;
}

typedef struct {
  int d, s;
} jdepth;

static int depth_cmp(const void *a, const void *b) {
  const jdepth *x = (const jdepth *)a, *y = (const jdepth *)b;
  if (x->d != y->d) return x->d - y->d;
  return x->s - y->s;
}

static void tab_codes(jtab *t) {
  memset(t->len, 0, sizeof(t->len));
  int code = 0, k = 0;
  for (int l = 1; l <= 16; l++) {
    for (int i = 0; i < t->bits[l - 1]; i++, k++) {
      t->code[t->val[k]] = (uint16_t)code++;
      t->len[t->val[k]] = (uint8_t)l;
    }
    code <<= 1;
  }
}

/* A zero-weight dummy leaf reserves the all-ones code. */
static void huff_opt(const uint64_t *freq, jtab *t) {
  jleaf lv[257];
  uint64_t w[514];
  int par[514], dep[514];
  int nl = 1;
  lv[0].w = 0;
  lv[0].s = 256;
  for (int s = 0; s < 256; s++)
    if (freq[s]) {
      lv[nl].w = freq[s];
      lv[nl++].s = s;
    }
  if (nl == 1) {
    lv[1].w = 1;
    lv[nl++].s = 0;
  }
  qsort(lv + 1, (size_t)(nl - 1), sizeof(jleaf), leaf_cmp);
  for (int i = 0; i < nl; i++) w[i] = lv[i].w;
  int q1 = 0, q2 = nl, next = nl;
  for (int m = 0; m < nl - 1; m++) {
    int a = (q1 < nl && (q2 >= next || w[q1] <= w[q2])) ? q1++ : q2++;
    int b = (q1 < nl && (q2 >= next || w[q1] <= w[q2])) ? q1++ : q2++;
    w[next] = w[a] + w[b];
    par[a] = par[b] = next;
    next++;
  }
  dep[next - 1] = 0;
  for (int i = next - 2; i >= 0; i--) dep[i] = dep[par[i]] + 1;
  int cnt[300];
  memset(cnt, 0, sizeof(cnt));
  int maxd = 0;
  for (int i = 0; i < nl; i++) {
    cnt[dep[i]]++;
    if (dep[i] > maxd) maxd = dep[i];
  }
  for (int i = maxd; i > 16; i--) {
    while (cnt[i] > 0) {
      int j = i - 2;
      while (j > 0 && cnt[j] == 0) j--;
      cnt[i] -= 2;
      cnt[i - 1]++;
      cnt[j + 1] += 2;
      cnt[j]--;
    }
  }
  int i = 16;
  while (i > 0 && !cnt[i]) i--;
  cnt[i]--;
  jdepth ds[256];
  int n = 0;
  for (int k = 0; k < nl; k++)
    if (lv[k].s != 256) {
      ds[n].d = dep[k];
      ds[n++].s = lv[k].s;
    }
  qsort(ds, (size_t)n, sizeof(jdepth), depth_cmp);
  t->nv = n;
  for (int l = 1; l <= 16; l++) t->bits[l - 1] = (uint8_t)cnt[l];
  for (int k = 0; k < n; k++) t->val[k] = (uint8_t)ds[k].s;
  tab_codes(t);
}

static uint64_t tab_cost(const uint64_t *freq, const jtab *t) {
  uint64_t c = 0;
  for (int s = 0; s < 256; s++) c += freq[s] * t->len[s];
  return c;
}

#define JE_CBMAX (1 << 20)

typedef struct {
  uint8_t nc, ci[4], ss, se, ah, al;
} jscan;

typedef struct {
  int stats;
  uint64_t *hd[4], *ha[4];
  uint64_t extra;
  const jtab *td[4], *ta[4];
  pd_buf *o;
  uint64_t acc;
  int nb, err;
  int eobrun;
  uint8_t *cb;
  size_t cbn;
} jenc;

PD_INLINE void je_bits(jenc *e, uint32_t v, int n) {
  e->acc = (e->acc << n) | v;
  e->nb += n;
  if (e->nb >= 32) {
    uint8_t *p = e->o->p + e->o->n;
    for (int i = 0; i < 4; i++) {
      e->nb -= 8;
      uint8_t c = (uint8_t)(e->acc >> e->nb);
      *p++ = c;
      if (c == 0xFF) *p++ = 0;
    }
    e->o->n = (size_t)(p - e->o->p);
  }
}

PD_INLINE int je_room(jenc *e, size_t need) {
  if (e->err) return -1;
  if (e->stats) return 0;
  if (e->o->n + need > e->o->cap && pd_buf_grow(e->o, need)) {
    e->err = PD_ERR_NOMEM;
    return -1;
  }
  return 0;
}

PD_INLINE void je_sym(jenc *e, uint64_t *h, const jtab *t, int s) {
  if (e->stats) {
    h[s]++;
  } else if (t->len[s]) {
    je_bits(e, t->code[s], t->len[s]);
  } else {
    e->err = PD_ERR_CORRUPT;
  }
}

PD_INLINE void je_raw(jenc *e, uint32_t v, int n) {
  if (e->stats)
    e->extra += (uint64_t)n;
  else if (n)
    je_bits(e, v & ((1u << n) - 1), n);
}

static void je_cbflush(jenc *e) {
  if (e->stats) {
    e->extra += e->cbn;
  } else {
    for (size_t i = 0; i < e->cbn; i++) {
      if (!(i & 1023) && je_room(e, 512)) return;
      je_bits(e, e->cb[i], 1);
    }
  }
  e->cbn = 0;
}

static void je_eob(jenc *e) {
  if (!e->eobrun) return;
  int nb = j_nbits((unsigned)e->eobrun) - 1;
  je_sym(e, e->ha[0], e->ta[0], nb << 4);
  if (nb) je_raw(e, (uint32_t)e->eobrun, nb);
  e->eobrun = 0;
  je_cbflush(e);
}

PD_INLINE void je_dc(jenc *e, int ci, int diff) {
  unsigned a = (unsigned)(diff < 0 ? -diff : diff);
  int nb = j_nbits(a);
  if (nb > 11) e->err = PD_ERR_UNSUPPORTED;
  je_sym(e, e->hd[ci], e->td[ci], nb);
  je_raw(e, (uint32_t)(diff < 0 ? diff - 1 : diff), nb);
}

static void je_seq(jenc *e, const int16_t *b, int ci, int *pred) {
  je_dc(e, ci, b[0] - *pred);
  *pred = b[0];
  uint64_t *h = e->ha[ci];
  const jtab *t = e->ta[ci];
  int r = 0;
  for (int k = 1; k < 64; k++) {
    int v = b[zz[k]];
    if (!v) {
      r++;
      continue;
    }
    while (r > 15) {
      je_sym(e, h, t, 0xF0);
      r -= 16;
    }
    int nb = j_nbits((unsigned)(v < 0 ? -v : v));
    if (nb > 10) e->err = PD_ERR_UNSUPPORTED;
    je_sym(e, h, t, r << 4 | nb);
    je_raw(e, (uint32_t)(v < 0 ? v - 1 : v), nb);
    r = 0;
  }
  if (r) je_sym(e, h, t, 0);
}

static void je_ac_first(jenc *e, const int16_t *b, int ss, int se, int al) {
  uint64_t *h = e->ha[0];
  const jtab *t = e->ta[0];
  int r = 0;
  for (int k = ss; k <= se; k++) {
    int v = b[zz[k]];
    int a = (v < 0 ? -v : v) >> al;
    if (!a) {
      r++;
      continue;
    }
    if (e->eobrun) je_eob(e);
    while (r > 15) {
      je_sym(e, h, t, 0xF0);
      r -= 16;
    }
    int nb = j_nbits((unsigned)a);
    if (nb > 10) e->err = PD_ERR_UNSUPPORTED;
    je_sym(e, h, t, r << 4 | nb);
    je_raw(e, (uint32_t)(v < 0 ? ~a : a), nb);
    r = 0;
  }
  if (r > 0 && ++e->eobrun == 0x7FFF) je_eob(e);
}

static void je_ac_refine(jenc *e, const int16_t *b, int ss, int se,
                         int al) {
  uint64_t *h = e->ha[0];
  const jtab *t = e->ta[0];
  int absv[64], eob = 0;
  for (int k = ss; k <= se; k++) {
    int v = b[zz[k]];
    absv[k] = (v < 0 ? -v : v) >> al;
    if (absv[k] == 1) eob = k;
  }
  uint8_t br[64];
  int nbr = 0, r = 0;
  for (int k = ss; k <= se; k++) {
    int a = absv[k];
    if (!a) {
      r++;
      continue;
    }
    while (r > 15 && k <= eob) {
      je_eob(e);
      je_sym(e, h, t, 0xF0);
      r -= 16;
      for (int i = 0; i < nbr; i++) je_raw(e, br[i], 1);
      nbr = 0;
    }
    if (a > 1) {
      br[nbr++] = (uint8_t)(a & 1);
      continue;
    }
    je_eob(e);
    je_sym(e, h, t, r << 4 | 1);
    je_raw(e, b[zz[k]] < 0 ? 0 : 1, 1);
    for (int i = 0; i < nbr; i++) je_raw(e, br[i], 1);
    nbr = 0;
    r = 0;
  }
  if (r > 0 || nbr > 0) {
    e->eobrun++;
    if (!e->stats) memcpy(e->cb + e->cbn, br, (size_t)nbr);
    e->cbn += (size_t)nbr;
    if (e->eobrun == 0x7FFF || e->cbn > JE_CBMAX - 64) je_eob(e);
  }
}

static void je_block(jenc *e, int mode, const jscan *s, const int16_t *b,
                     int i, int *pred) {
  switch (mode) {
  case M_SEQ:
    je_seq(e, b, i, pred);
    break;
  case M_DC1: {
    int v = j_asr(b[0], s->al);
    je_dc(e, i, v - *pred);
    *pred = v;
    break;
  }
  case M_DC2:
    je_raw(e, (uint32_t)j_asr(b[0], s->al) & 1, 1);
    break;
  case M_AC1:
    je_ac_first(e, b, s->ss, s->se, s->al);
    break;
  default:
    je_ac_refine(e, b, s->ss, s->se, s->al);
    break;
  }
}

static int scan_mode(const jscan *s, int prog) {
  if (!prog) return M_SEQ;
  if (s->ss == 0) return s->ah ? M_DC2 : M_DC1;
  return s->ah ? M_AC2 : M_AC1;
}

static int scan_rows(const jframe *f, const jscan *s) {
  return s->nc == 1 ? f->c[s->ci[0]].bhr : f->mcuy;
}

/* Rows [r0, r1) of a scan; DC predictors resume from the preceding block. */
static void je_scan(jenc *e, const jframe *f, const jscan *s, int prog,
                    int r0, int r1) {
  int mode = scan_mode(s, prog);
  int pred[4] = {0, 0, 0, 0};
  e->eobrun = 0;
  e->cbn = 0;
  if (r0 > 0) {
    for (int i = 0; i < s->nc; i++) {
      const jcomp *c = &f->c[s->ci[i]];
      int dc = s->nc == 1 ? jblk(c, c->bwr - 1, r0 - 1)[0]
                          : jblk(c, f->mcux * c->h - 1, r0 * c->v - 1)[0];
      pred[i] = mode == M_DC1 ? j_asr(dc, s->al) : dc;
    }
  }
  if (s->nc == 1) {
    const jcomp *c = &f->c[s->ci[0]];
    for (int by = r0; by < r1; by++) {
      for (int bx = 0; bx < c->bwr; bx++) {
        if (je_room(e, 1024)) return;
        je_block(e, mode, s, jblk(c, bx, by), 0, &pred[0]);
      }
    }
  } else {
    for (int my = r0; my < r1; my++) {
      for (int mx = 0; mx < f->mcux; mx++) {
        if (je_room(e, 2048)) return;
        for (int i = 0; i < s->nc; i++) {
          const jcomp *c = &f->c[s->ci[i]];
          for (int v = 0; v < c->v; v++)
            for (int h = 0; h < c->h; h++)
              je_block(e, mode, s, jblk(c, mx * c->h + h, my * c->v + v),
                       i, &pred[i]);
        }
      }
    }
  }
  if ((mode == M_AC1 || mode == M_AC2) && !je_room(e, 1024)) je_eob(e);
}

typedef struct {
  jtab t[8];
  int used[8];
  int sd[4], sa[4];
  uint64_t bits;
  size_t bytes;
} jplan;

typedef struct {
  uint64_t hd[4][256], ha[4][256];
} jhist;

static uint64_t plan_class(const uint64_t (*h)[256], int ns, const int *slot,
                           jtab *t, int *used, size_t *tbytes) {
  uint64_t m[4][256];
  int u[4] = {0, 0, 0, 0};
  memset(m, 0, sizeof(m));
  for (int i = 0; i < ns; i++) {
    u[slot[i]] = 1;
    for (int s = 0; s < 256; s++) m[slot[i]][s] += h[i][s];
  }
  uint64_t bits = 0;
  for (int k = 0; k < 4; k++) {
    used[k] = u[k];
    if (!u[k]) continue;
    huff_opt(m[k], &t[k]);
    bits += tab_cost(m[k], &t[k]);
    *tbytes += 17 + (size_t)t[k].nv;
  }
  return bits;
}

static void plan_make(const jscan *s, int prog, const jhist *H,
                      uint64_t extra, jplan *pl) {
  int ns = s->nc;
  int need_dc = !prog || (s->ss == 0 && s->ah == 0);
  int need_ac = !prog || s->ss > 0;
  int lc[4] = {0, 0, 0, 0};
  for (int i = 0; i < ns; i++) lc[i] = s->ci[i] == 0 || ns == 1 ? 0 : 1;
  memset(pl->used, 0, sizeof(pl->used));
  memset(pl->sd, 0, sizeof(pl->sd));
  memset(pl->sa, 0, sizeof(pl->sa));
  uint64_t bits = extra;
  size_t tb = 0;
  if (need_dc) {
    size_t tb1 = 0;
    uint64_t b1 = plan_class(H->hd, ns, lc, pl->t, pl->used, &tb1);
    memcpy(pl->sd, lc, sizeof(int) * (size_t)ns);
    if (prog && ns > 1) {
      int sep[4] = {0, 1, 2, 3}, u2[4];
      jtab t2[4];
      size_t tb2 = 0;
      uint64_t b2 = plan_class(H->hd, ns, sep, t2, u2, &tb2);
      if (b2 + tb2 * 8 < b1 + tb1 * 8) {
        memcpy(pl->t, t2, sizeof(t2));
        memcpy(pl->used, u2, sizeof(u2));
        memcpy(pl->sd, sep, sizeof(int) * (size_t)ns);
        b1 = b2;
        tb1 = tb2;
      }
    }
    bits += b1;
    tb += tb1;
  }
  if (need_ac) {
    bits += plan_class(H->ha, ns, lc, pl->t + 4, pl->used + 4, &tb);
    memcpy(pl->sa, lc, sizeof(int) * (size_t)ns);
  }
  pl->bits = bits;
  pl->bytes = (tb ? 4 + tb : 0) + 8 + 2 * (size_t)ns + (size_t)((bits + 7) / 8);
}

typedef struct {
  const jframe *f;
  const jscan *s;
  int prog, rows, per;
  jhist *H;
  uint64_t *extra;
  int *err;
} jstatctx;

static void stats_task(void *ctx, int i) {
  jstatctx *S = (jstatctx *)ctx;
  jenc e;
  memset(&e, 0, sizeof(e));
  e.stats = 1;
  for (int k = 0; k < 4; k++) {
    e.hd[k] = S->H[i].hd[k];
    e.ha[k] = S->H[i].ha[k];
  }
  int r0 = i * S->per, r1 = r0 + S->per;
  je_scan(&e, S->f, S->s, S->prog, r0, r1 < S->rows ? r1 : S->rows);
  S->extra[i] = e.extra;
  S->err[i] = e.err;
}

#define STAT_CHUNK 16

static int scan_stats(const jframe *f, const jscan *s, int prog, jhist *H,
                      jplan *pl, int threads) {
  int rows = scan_rows(f, s), mode = scan_mode(s, prog);
  int nch = (rows + STAT_CHUNK - 1) / STAT_CHUNK;
  if (threads == 1 || nch < 2 || mode == M_AC1 || mode == M_AC2) nch = 1;
  jhist *Hs = nch > 1 ? (jhist *)calloc((size_t)nch, sizeof(jhist)) : H;
  uint64_t ex[1024];
  int er[1024];
  if (!Hs) return PD_ERR_NOMEM;
  if (nch > 1024) nch = 1024;
  if (nch == 1) memset(H, 0, sizeof(*H));
  jstatctx S = {f, s, prog, rows, (rows + nch - 1) / nch, Hs, ex, er};
  pd_parallel_for(nch, threads, stats_task, &S);
  uint64_t extra = 0;
  int err = PD_OK;
  for (int i = 0; i < nch; i++) {
    extra += ex[i];
    if (er[i]) err = er[i];
  }
  if (nch > 1) {
    memset(H, 0, sizeof(*H));
    for (int i = 0; i < nch; i++)
      for (int k = 0; k < 4; k++)
        for (int v = 0; v < 256; v++) {
          H->hd[k][v] += Hs[i].hd[k][v];
          H->ha[k][v] += Hs[i].ha[k][v];
        }
    free(Hs);
  }
  if (err) return err;
  plan_make(s, prog, H, extra, pl);
  return PD_OK;
}

static int jw_scan(pd_buf *o, const jframe *f, const jscan *s, int prog,
                   int threads) {
  jhist *H = (jhist *)malloc(sizeof(jhist));
  jplan *pl = (jplan *)malloc(sizeof(jplan));
  uint8_t *cb = NULL;
  int err = PD_ERR_NOMEM;
  if (!H || !pl) goto out;
  if (scan_mode(s, prog) == M_AC2) {
    cb = (uint8_t *)malloc(JE_CBMAX);
    if (!cb) goto out;
  }
  err = scan_stats(f, s, prog, H, pl, threads);
  if (err) goto out;
  size_t tl = 0;
  for (int k = 0; k < 8; k++)
    if (pl->used[k]) tl += 17 + (size_t)pl->t[k].nv;
  if (tl) {
    if ((err = pd_buf_be16(o, 0xFFC4)) || (err = pd_buf_be16(o, 2 + tl)))
      goto out;
    for (int k = 0; k < 8; k++) {
      if (!pl->used[k]) continue;
      if ((err = pd_buf_u8(o, (uint8_t)((k >= 4) << 4 | (k & 3)))) ||
          (err = pd_buf_put(o, pl->t[k].bits, 16)) ||
          (err = pd_buf_put(o, pl->t[k].val, (size_t)pl->t[k].nv)))
        goto out;
    }
  }
  if ((err = pd_buf_be16(o, 0xFFDA)) ||
      (err = pd_buf_be16(o, 6 + 2 * (uint32_t)s->nc)) ||
      (err = pd_buf_u8(o, s->nc)))
    goto out;
  for (int i = 0; i < s->nc; i++) {
    if ((err = pd_buf_u8(o, (uint8_t)f->c[s->ci[i]].id)) ||
        (err = pd_buf_u8(o, (uint8_t)(pl->sd[i] << 4 | pl->sa[i]))))
      goto out;
  }
  if ((err = pd_buf_u8(o, s->ss)) || (err = pd_buf_u8(o, s->se)) ||
      (err = pd_buf_u8(o, (uint8_t)(s->ah << 4 | s->al))))
    goto out;
  jenc e;
  memset(&e, 0, sizeof(e));
  e.o = o;
  e.cb = cb;
  for (int i = 0; i < s->nc; i++) {
    e.td[i] = &pl->t[pl->sd[i]];
    e.ta[i] = &pl->t[4 + pl->sa[i]];
  }
  je_scan(&e, f, s, prog, 0, scan_rows(f, s));
  if (!e.err && !je_room(&e, 16)) {
    if (e.nb & 7) je_bits(&e, (1u << (8 - (e.nb & 7))) - 1, 8 - (e.nb & 7));
    while (e.nb >= 8) {
      e.nb -= 8;
      uint8_t c = (uint8_t)(e.acc >> e.nb);
      o->p[o->n++] = c;
      if (c == 0xFF) o->p[o->n++] = 0;
    }
  }
  err = e.err;
out:
  free(H);
  free(pl);
  free(cb);
  return err;
}

static int jw_headers(pd_buf *o, const jframe *f, int prog) {
  const uint16_t *tabs[4];
  int nt = 0, slot[4], wide = 0;
  for (int c = 0; c < f->nc; c++) {
    int k = 0;
    while (k < nt && memcmp(tabs[k], f->c[c].q, 128)) k++;
    if (k == nt) tabs[nt++] = f->c[c].q;
    slot[c] = k;
    for (int i = 0; i < 64; i++)
      if (f->c[c].q[i] > 255) wide = 1;
  }
  int err;
  uint32_t len = 2 + (uint32_t)nt * (1 + 64 * (wide ? 2 : 1));
  if ((err = pd_buf_be16(o, 0xFFDB)) || (err = pd_buf_be16(o, len)))
    return err;
  for (int k = 0; k < nt; k++) {
    if ((err = pd_buf_u8(o, (uint8_t)(wide << 4 | k)))) return err;
    for (int i = 0; i < 64; i++) {
      uint16_t v = tabs[k][zz[i]];
      err = wide ? pd_buf_be16(o, v) : pd_buf_u8(o, (uint8_t)v);
      if (err) return err;
    }
  }
  int m = prog ? 0xFFC2 : wide ? 0xFFC1 : 0xFFC0;
  if ((err = pd_buf_be16(o, (uint32_t)m)) ||
      (err = pd_buf_be16(o, 8 + 3 * (uint32_t)f->nc)) ||
      (err = pd_buf_u8(o, 8)) || (err = pd_buf_be16(o, (uint32_t)f->h)) ||
      (err = pd_buf_be16(o, (uint32_t)f->w)) ||
      (err = pd_buf_u8(o, (uint8_t)f->nc)))
    return err;
  for (int c = 0; c < f->nc; c++) {
    uint8_t t[3] = {(uint8_t)f->c[c].id,
                    (uint8_t)(f->c[c].h << 4 | f->c[c].v), (uint8_t)slot[c]};
    if ((err = pd_buf_put(o, t, 3))) return err;
  }
  return PD_OK;
}

typedef struct {
  const jframe *f;
  const jscan *sc;
  int prog;
  pd_buf *bufs;
  int *err;
} jscanctx;

static void scan_task(void *ctx, int i) {
  jscanctx *S = (jscanctx *)ctx;
  S->err[i] = jw_scan(&S->bufs[i], S->f, &S->sc[i], S->prog, 1);
}

static int jw_file(const jframe *f, const uint8_t *seg, size_t segn,
                   const jscan *sc, int nsc, int prog, int threads,
                   pd_buf *o) {
  int err;
  if ((err = pd_buf_be16(o, 0xFFD8)) || (err = pd_buf_put(o, seg, segn)) ||
      (err = jw_headers(o, f, prog)))
    return err;
  if (nsc == 1) {
    if ((err = jw_scan(o, f, &sc[0], prog, threads))) return err;
    return pd_buf_be16(o, 0xFFD9);
  }
  pd_buf *bufs = (pd_buf *)calloc((size_t)nsc, sizeof(pd_buf));
  int *errs = (int *)calloc((size_t)nsc, sizeof(int));
  err = PD_ERR_NOMEM;
  if (bufs && errs) {
    jscanctx S = {f, sc, prog, bufs, errs};
    pd_parallel_for(nsc, threads, scan_task, &S);
    err = PD_OK;
    for (int i = 0; i < nsc && !err; i++)
      if (!(err = errs[i])) err = pd_buf_put(o, bufs[i].p, bufs[i].n);
    if (!err) err = pd_buf_be16(o, 0xFFD9);
  }
  for (int i = 0; bufs && i < nsc; i++) pd_buf_free(&bufs[i]);
  free(bufs);
  free(errs);
  return err;
}

#define MAX_SCANS 64

static void add_scan(jscan *sc, int *n, int nc, const uint8_t *ci, int ss,
                     int se, int ah, int al) {
  jscan *s = &sc[(*n)++];
  memset(s, 0, sizeof(*s));
  s->nc = (uint8_t)nc;
  for (int i = 0; i < nc; i++) s->ci[i] = ci[i];
  s->ss = (uint8_t)ss;
  s->se = (uint8_t)se;
  s->ah = (uint8_t)ah;
  s->al = (uint8_t)al;
}

static int can_interleave(const jframe *f) {
  int b = 0;
  for (int c = 0; c < f->nc; c++) b += f->c[c].h * f->c[c].v;
  return f->nc > 1 && b <= 10;
}

static void add_dc(const jframe *f, jscan *sc, int *n, int ah, int al) {
  static const uint8_t all[4] = {0, 1, 2, 3};
  if (f->nc == 1 || can_interleave(f)) {
    add_scan(sc, n, f->nc, all, 0, 0, ah, al);
  } else {
    for (int c = 0; c < f->nc; c++) add_scan(sc, n, 1, &all[c], 0, 0, ah, al);
  }
}

static int script_seq(const jframe *f, jscan *sc) {
  static const uint8_t all[4] = {0, 1, 2, 3};
  int n = 0;
  if (f->nc == 1 || can_interleave(f)) {
    add_scan(sc, &n, f->nc, all, 0, 63, 0, 0);
  } else {
    for (int c = 0; c < f->nc; c++) add_scan(sc, &n, 1, &all[c], 0, 63, 0, 0);
  }
  return n;
}

static int script_simple(const jframe *f, jscan *sc) {
  int n = 0;
  uint8_t c0 = 0, c1 = 1, c2 = 2;
  add_dc(f, sc, &n, 0, 1);
  if (f->nc == 3) {
    add_scan(sc, &n, 1, &c0, 1, 5, 0, 2);
    add_scan(sc, &n, 1, &c2, 1, 63, 0, 1);
    add_scan(sc, &n, 1, &c1, 1, 63, 0, 1);
    add_scan(sc, &n, 1, &c0, 6, 63, 0, 2);
    add_scan(sc, &n, 1, &c0, 1, 63, 2, 1);
    add_dc(f, sc, &n, 1, 0);
    add_scan(sc, &n, 1, &c2, 1, 63, 1, 0);
    add_scan(sc, &n, 1, &c1, 1, 63, 1, 0);
    add_scan(sc, &n, 1, &c0, 1, 63, 1, 0);
    return n;
  }
  for (int pass = 0; pass < 4; pass++) {
    if (pass == 3) add_dc(f, sc, &n, 1, 0);
    for (uint8_t c = 0; c < f->nc; c++) {
      if (pass == 0) add_scan(sc, &n, 1, &c, 1, 5, 0, 2);
      if (pass == 1) add_scan(sc, &n, 1, &c, 6, 63, 0, 2);
      if (pass == 2) add_scan(sc, &n, 1, &c, 1, 63, 2, 1);
      if (pass == 3) add_scan(sc, &n, 1, &c, 1, 63, 1, 0);
    }
  }
  return n;
}

#define NSPLIT 6
#define MAXAL 3
static const int splits[NSPLIT] = {2, 5, 8, 12, 18, 26};

typedef struct {
  const jframe *f;
  jscan *s;
  size_t *cost;
  int n;
} jsearch;

PD_INLINE int is_ac_first(const jscan *s) { return s->ss > 0 && !s->ah; }

PD_INLINE void grp_eob(uint64_t *h, uint64_t *extra, int *eob) {
  int nb = j_nbits((unsigned)*eob) - 1;
  h[nb << 4]++;
  *extra += (uint64_t)nb;
  *eob = 0;
}

/* Every AC first scan of one component and Al, from sparse nonzero lists. */
static void ac_first_group(const jframe *f, const jscan *s, size_t *cost,
                           int n, int lead) {
  int c = s[lead].ci[0], al = s[lead].al;
  int idx[64], ng = 0;
  for (int j = lead; j < n && ng < 64; j++)
    if (is_ac_first(&s[j]) && s[j].ci[0] == c && s[j].al == al) idx[ng++] = j;
  uint64_t(*h)[256] = (uint64_t(*)[256])calloc((size_t)ng, sizeof(*h));
  if (!h) return;
  uint64_t extra[64];
  int eob[64], bad = 0;
  memset(extra, 0, sizeof(extra));
  memset(eob, 0, sizeof(eob));
  const jcomp *cp = &f->c[c];
  for (int by = 0; by < cp->bhr; by++) {
    for (int bx = 0; bx < cp->bwr; bx++) {
      const int16_t *b = jblk(cp, bx, by);
      uint8_t nzk[64];
      int nza[64], nn = 0;
      for (int k = 1; k < 64; k++) {
        int v = b[zz[k]];
        int a = (v < 0 ? -v : v) >> al;
        if (a) {
          nzk[nn] = (uint8_t)k;
          nza[nn++] = a;
        }
      }
      for (int g = 0; g < ng; g++) {
        int ss = s[idx[g]].ss, se = s[idx[g]].se, last = ss - 1;
        uint64_t *hg = h[g];
        for (int t = 0; t < nn; t++) {
          int k = nzk[t];
          if (k < ss) continue;
          if (k > se) break;
          int run = k - last - 1;
          last = k;
          if (eob[g]) grp_eob(hg, &extra[g], &eob[g]);
          while (run > 15) {
            hg[0xF0]++;
            run -= 16;
          }
          int nb = j_nbits((unsigned)nza[t]);
          if (nb > 10) bad = 1;
          hg[run << 4 | nb]++;
          extra[g] += (uint64_t)nb;
        }
        if (last < se && ++eob[g] == 0x7FFF) grp_eob(hg, &extra[g], &eob[g]);
      }
    }
  }
  for (int g = 0; g < ng; g++) {
    if (eob[g]) grp_eob(h[g], &extra[g], &eob[g]);
    jtab t;
    huff_opt(h[g], &t);
    uint64_t bits = tab_cost(h[g], &t) + extra[g];
    cost[idx[g]] =
        bad ? SIZE_MAX : 31 + (size_t)t.nv + (size_t)((bits + 7) / 8);
  }
  free(h);
}

static void search_task(void *ctx, int i) {
  jsearch *J = (jsearch *)ctx;
  if (is_ac_first(&J->s[i])) {
    for (int j = 0; j < i; j++)
      if (is_ac_first(&J->s[j]) && J->s[j].ci[0] == J->s[i].ci[0] &&
          J->s[j].al == J->s[i].al)
        return;
    ac_first_group(J->f, J->s, J->cost, J->n, i);
    return;
  }
  jhist *H = (jhist *)malloc(sizeof(jhist));
  jplan *pl = (jplan *)malloc(sizeof(jplan));
  J->cost[i] = SIZE_MAX;
  if (H && pl && !scan_stats(J->f, &J->s[i], 1, H, pl, 1))
    J->cost[i] = pl->bytes;
  free(H);
  free(pl);
}

static int cand_add(jscan *s, int *n, int c, int ss, int se, int ah,
                    int al) {
  for (int i = 0; i < *n; i++)
    if (s[i].nc == 1 && s[i].ci[0] == c && s[i].ss == ss && s[i].se == se &&
        s[i].ah == ah && s[i].al == al)
      return i;
  uint8_t cc = (uint8_t)c;
  add_scan(s, n, 1, &cc, ss, se, ah, al);
  return *n - 1;
}

static size_t sum_cost(const size_t *a, const size_t *b) {
  if (*a == SIZE_MAX || *b == SIZE_MAX) return SIZE_MAX;
  return *a + *b;
}

static const size_t no_cost = SIZE_MAX;

PD_INLINE const size_t *cost_at(const size_t *cost, int i) {
  return i < 0 ? &no_cost : &cost[i];
}

/* Exhaustive per-component choice of precision split and band split. */
static int script_search(const jframe *f, int threads, int lite, jscan *out) {
  enum { BANDS = 1 + 2 * NSPLIT, PER = (MAXAL + 1) * BANDS + MAXAL * BANDS };
  int cap = f->nc * PER + 3 * 4;
  jscan *s = (jscan *)malloc(sizeof(jscan) * (size_t)cap);
  size_t *cost = (size_t *)malloc(sizeof(size_t) * (size_t)cap);
  if (!s || !cost) {
    free(s);
    free(cost);
    return script_simple(f, out);
  }
  int n = 0;
  int dc0 = n;
  add_dc(f, s, &n, 0, 0);
  int dc1 = n;
  add_dc(f, s, &n, 0, 1);
  int dcr = n;
  add_dc(f, s, &n, 1, 0);
  int ndc = dc1 - dc0;
  int bss[BANDS], bse[BANDS];
  bss[0] = 1;
  bse[0] = 63;
  for (int k = 0; k < NSPLIT; k++) {
    bss[1 + 2 * k] = 1;
    bse[1 + 2 * k] = splits[k];
    bss[2 + 2 * k] = splits[k] + 1;
    bse[2 + 2 * k] = 63;
  }
  int first[4][BANDS][MAXAL + 1], ref[4][BANDS][MAXAL + 1];
  /* fresh encodes gain ~0.25% from successive approximation at 2x the cost */
  int maxal = lite ? 0 : MAXAL;
  for (int c = 0; c < f->nc; c++)
    for (int b = 0; b < BANDS; b++)
      for (int a = 0; a <= MAXAL; a++) {
        first[c][b][a] = ref[c][b][a] = -1;
        if (a > maxal) continue;
        first[c][b][a] = cand_add(s, &n, c, bss[b], bse[b], 0, a);
        if (a) ref[c][b][a] = cand_add(s, &n, c, bss[b], bse[b], a, a - 1);
      }
  for (int i = 0; i < n; i++) cost[i] = SIZE_MAX;
  jsearch js = {f, s, cost, n};
  pd_parallel_for(n, threads, search_task, &js);
  size_t c0 = 0, c1 = 0;
  for (int i = 0; i < ndc; i++) {
    c0 = sum_cost(&c0, &cost[dc0 + i]);
    c1 = sum_cost(&c1, &cost[dc1 + i]);
    c1 = sum_cost(&c1, &cost[dcr + i]);
  }
  int dcal = c1 < c0;
  int bandA[4][BANDS], bestK[4], shareA[4];
  for (int c = 0; c < f->nc; c++) {
    size_t bc[BANDS];
    for (int b = 0; b < BANDS; b++) {
      bc[b] = SIZE_MAX;
      bandA[c][b] = 0;
      for (int a = 0; a <= MAXAL; a++) {
        size_t t = *cost_at(cost, first[c][b][a]);
        for (int r = a; r >= 1; r--) t = sum_cost(&t, cost_at(cost, ref[c][b][r]));
        if (t < bc[b]) {
          bc[b] = t;
          bandA[c][b] = a;
        }
      }
    }
    size_t best = bc[0];
    bestK[c] = -1;
    shareA[c] = -1;
    for (int k = 0; k < NSPLIT; k++) {
      size_t t = sum_cost(&bc[1 + 2 * k], &bc[2 + 2 * k]);
      if (t < best) {
        best = t;
        bestK[c] = k;
        shareA[c] = -1;
      }
      for (int a = 1; a <= MAXAL; a++) {
        t = sum_cost(cost_at(cost, first[c][1 + 2 * k][a]),
                     cost_at(cost, first[c][2 + 2 * k][a]));
        for (int r = a; r >= 1; r--)
          t = sum_cost(&t, cost_at(cost, ref[c][0][r]));
        if (t < best) {
          best = t;
          bestK[c] = k;
          shareA[c] = a;
        }
      }
    }
  }
  int m = 0, used[4][2], A[4][2];
  add_dc(f, out, &m, 0, dcal);
  for (int c = 0; c < f->nc; c++) {
    int k = bestK[c];
    used[c][0] = k < 0 ? 0 : 1 + 2 * k;
    used[c][1] = k < 0 ? -1 : 2 + 2 * k;
    A[c][0] = bandA[c][used[c][0]];
    A[c][1] = k < 0 ? 0 : bandA[c][used[c][1]];
    if (shareA[c] > 0) A[c][0] = A[c][1] = shareA[c];
  }
  for (int part = 0; part < 2; part++)
    for (int c = 0; c < f->nc; c++) {
      int b = used[c][part];
      uint8_t cc = (uint8_t)c;
      if (b >= 0) add_scan(out, &m, 1, &cc, bss[b], bse[b], 0, A[c][part]);
    }
  for (int a = MAXAL; a >= 1; a--) {
    if (a == 1 && dcal) add_dc(f, out, &m, 1, 0);
    for (int part = 0; part < 2; part++)
      for (int c = 0; c < f->nc; c++) {
        int b = shareA[c] > 0 ? (part ? -1 : 0) : used[c][part];
        uint8_t cc = (uint8_t)c;
        if (b >= 0 && A[c][part] >= a)
          add_scan(out, &m, 1, &cc, bss[b], bse[b], a, a - 1);
      }
  }
  free(s);
  free(cost);
  return m;
}

typedef struct {
  const jframe *f;
  const uint8_t *seg;
  size_t segn;
  jscan sc[2][MAX_SCANS];
  int nsc[2], prog[2];
  pd_buf out[2];
  int err[2];
  int threads;
} jcands;

static void cand_task(void *ctx, int i) {
  jcands *C = (jcands *)ctx;
  C->err[i] = jw_file(C->f, C->seg, C->segn, C->sc[i], C->nsc[i], C->prog[i],
                      C->threads, &C->out[i]);
}

/* N. Robidoux table, the mozjpeg default for luma and chroma. */
static const uint16_t q_robi[64] = {
    16, 16, 16,  18,  25,  37,  56,  85,  16, 17, 20,  27,  34,  40,  53,  75,
    16, 20, 24,  31,  43,  62,  91,  135, 18, 27, 31,  40,  53,  74,  106, 156,
    25, 34, 43,  53,  69,  94,  131, 189, 37, 40, 62,  74,  94,  124, 169, 238,
    56, 53, 91,  106, 131, 169, 226, 311, 85, 75, 135, 156, 189, 238, 311, 418};

static void fdct_1d(float *d, int st) {
  float t0 = d[0] + d[7 * st], t7 = d[0] - d[7 * st];
  float t1 = d[st] + d[6 * st], t6 = d[st] - d[6 * st];
  float t2 = d[2 * st] + d[5 * st], t5 = d[2 * st] - d[5 * st];
  float t3 = d[3 * st] + d[4 * st], t4 = d[3 * st] - d[4 * st];
  float t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
  d[0] = t10 + t11;
  d[4 * st] = t10 - t11;
  float z1 = (t12 + t13) * 0.707106781f;
  d[2 * st] = t13 + z1;
  d[6 * st] = t13 - z1;
  t10 = t4 + t5;
  t11 = t5 + t6;
  t12 = t6 + t7;
  float z5 = (t10 - t12) * 0.382683433f;
  float z2 = 0.541196100f * t10 + z5;
  float z4 = 1.306562965f * t12 + z5;
  float z3 = t11 * 0.707106781f;
  float z11 = t7 + z3, z13 = t7 - z3;
  d[5 * st] = z13 + z2;
  d[3 * st] = z13 - z2;
  d[st] = z11 + z4;
  d[7 * st] = z11 - z4;
}

typedef struct {
  const pd_image *img;
  jframe *f;
  int gray;
  float qmul[4][64];
  int trellis;
  uint8_t rate[2][256]; /* AC symbol code lengths from the first pass */
  float lambda[4];
  atomic_int err;
} jencctx;

/* trellis: accept small errors where they save more bits than PSNR */
static void trellis_block(const float *d, const float *qm, const uint16_t *q,
                          const uint8_t *rate, float lambda, int16_t *dst) {
  float x[64], w[64], zc[64], best[64];
  int prev[64], val[64];
  zc[0] = 0;
  for (int i = 1; i < 64; i++) {
    int k = zz[i];
    x[i] = d[k] * qm[k];
    w[i] = (float)q[k] * (float)q[k];
    zc[i] = zc[i - 1] + w[i] * x[i] * x[i];
  }
  best[0] = 0;
  float rzrl = rate[0xF0], reob = rate[0x00];
  for (int i = 1; i < 64; i++) {
    best[i] = -1;
    float a = x[i] < 0 ? -x[i] : x[i];
    int v0 = (int)(a + 0.5f);
    for (int v = v0; v >= 1 && v >= v0 - 1; v--) {
      int sz = j_nbits((unsigned)v);
      float dist = w[i] * (a - (float)v) * (a - (float)v);
      for (int j = i - 1; j >= 0; j--) {
        if (best[j] < 0) continue;
        int run = i - j - 1;
        float r = (float)(run >> 4) * rzrl + rate[(run & 15) << 4 | sz] + sz;
        float c = best[j] + (zc[i - 1] - zc[j]) + dist + lambda * r;
        if (best[i] < 0 || c < best[i]) {
          best[i] = c;
          prev[i] = j;
          val[i] = x[i] < 0 ? -v : v;
        }
      }
    }
  }
  int last = 0;
  float bc = zc[63] + lambda * reob;
  for (int i = 1; i < 64; i++) {
    if (best[i] < 0) continue;
    float c = best[i] + (zc[63] - zc[i]) + (i < 63 ? lambda * reob : 0);
    if (c < bc) {
      bc = c;
      last = i;
    }
  }
  for (int i = 1; i < 64; i++) dst[zz[i]] = 0;
  for (int i = last; i > 0; i = prev[i]) dst[zz[i]] = (int16_t)val[i];
}

static void ac_rates(const jframe *f, jencctx *E) {
  uint64_t h[2][256];
  memset(h, 0, sizeof(h));
  for (int ci = 0; ci < f->nc; ci++) {
    const jcomp *c = &f->c[ci];
    uint64_t *hc = h[ci ? 1 : 0];
    size_t nb = (size_t)c->bw * c->bh;
    for (size_t b = 0; b < nb; b++) {
      const int16_t *blk = c->coef + b * 64;
      int run = 0;
      for (int i = 1; i < 64; i++) {
        int v = blk[zz[i]];
        if (!v) {
          run++;
          continue;
        }
        for (; run > 15; run -= 16) hc[0xF0]++;
        hc[run << 4 | j_nbits((unsigned)(v < 0 ? -v : v))]++;
        run = 0;
      }
      if (run) hc[0x00]++;
    }
  }
  for (int t = 0; t < 2; t++) {
    jtab tab;
    memset(&tab, 0, sizeof(tab));
    huff_opt(h[t], &tab);
    for (int s = 0; s < 256; s++) E->rate[t][s] = tab.len[s] ? tab.len[s] : 20;
  }
}

static void enc_row_task(void *ctx, int r) {
  jencctx *E = (jencctx *)ctx;
  jframe *f = E->f;
  const pd_image *img = E->img;
  int W = (int)img->width, H = (int)img->height, ch = (int)img->channels;
  int rows = 8 * f->vmax, PW = f->mcux * 8 * f->hmax;
  size_t plane = (size_t)rows * PW;
  float *buf = (float *)malloc(sizeof(float) * plane * (size_t)f->nc);
  if (!buf) {
    atomic_store(&E->err, PD_ERR_NOMEM);
    return;
  }
  float *py = buf, *pb = buf + plane, *pr = buf + 2 * plane;
  for (int yy = 0; yy < rows; yy++) {
    int sy = r * rows + yy;
    if (sy >= H) sy = H - 1;
    const uint8_t *s = img->pixels + (size_t)sy * W * ch;
    float *oy = py + (size_t)yy * PW;
    if (E->gray) {
      for (int x = 0; x < PW; x++) oy[x] = s[(x < W ? x : W - 1) * ch] - 128.f;
      continue;
    }
    float *ob = pb + (size_t)yy * PW, *or_ = pr + (size_t)yy * PW;
    for (int x = 0; x < PW; x++) {
      const uint8_t *p = s + (x < W ? x : W - 1) * 3;
      float R = p[0], G = p[1], B = p[2];
      oy[x] = 0.299f * R + 0.587f * G + 0.114f * B - 128.f;
      ob[x] = -0.168735892f * R - 0.331264108f * G + 0.5f * B;
      or_[x] = 0.5f * R - 0.418687589f * G - 0.081312411f * B;
    }
  }
  for (int ci = 0; ci < f->nc; ci++) {
    jcomp *c = &f->c[ci];
    const float *pl = buf + plane * ci;
    int fx = f->hmax / c->h, fy = f->vmax / c->v;
    float inv = 1.f / (float)(fx * fy);
    const float *qm = E->qmul[ci];
    for (int bv = 0; bv < c->v; bv++) {
      int by = r * c->v + bv;
      for (int bx = 0; bx < c->bw; bx++) {
        int16_t *dst = jblk(c, bx, by);
        if (bx >= c->bwr || by >= c->bhr) {
          int16_t dc = bx >= c->bwr ? (bx ? jblk(c, bx - 1, by)[0] : 0)
                                    : jblk(c, bx, by - 1)[0];
          memset(dst, 0, 128);
          dst[0] = dc;
          continue;
        }
        float d[64];
        for (int i = 0; i < 8; i++) {
          for (int j = 0; j < 8; j++) {
            const float *p =
                pl + (size_t)((bv * 8 + i) * fy) * PW + (bx * 8 + j) * fx;
            float sum = 0;
            for (int dy = 0; dy < fy; dy++)
              for (int dx = 0; dx < fx; dx++) sum += p[(size_t)dy * PW + dx];
            d[i * 8 + j] = sum * inv;
          }
        }
        for (int i = 0; i < 8; i++) fdct_1d(d + i * 8, 1);
        for (int i = 0; i < 8; i++) fdct_1d(d + i, 8);
        if (E->trellis) {
          trellis_block(d, qm, c->q, E->rate[ci ? 1 : 0], E->lambda[ci], dst);
          dst[0] = (int16_t)((int)(d[0] * qm[0] + 16384.5f) - 16384);
        } else {
          for (int k = 0; k < 64; k++)
            dst[k] = (int16_t)((int)(d[k] * qm[k] + 16384.5f) - 16384);
        }
      }
    }
  }
  free(buf);
}

static int rgb_is_gray(const pd_image *img) {
  size_t n = (size_t)img->width * img->height;
  const uint8_t *p = img->pixels;
  for (size_t i = 0; i < n; i++, p += 3)
    if (p[0] != p[1] || p[1] != p[2]) return 0;
  return 1;
}

static int seg_icc(pd_buf *b, const uint8_t *icc, size_t n) {
  const size_t chunk = 65519;
  size_t cnt = (n + chunk - 1) / chunk;
  if (!n || cnt > 255) return PD_OK;
  for (size_t i = 0; i < cnt; i++) {
    size_t len = n - i * chunk < chunk ? n - i * chunk : chunk;
    int err;
    if ((err = pd_buf_be16(b, 0xFFE2)) ||
        (err = pd_buf_be16(b, (uint32_t)(len + 16))) ||
        (err = pd_buf_put(b, "ICC_PROFILE", 12)) ||
        (err = pd_buf_u8(b, (uint8_t)(i + 1))) ||
        (err = pd_buf_u8(b, (uint8_t)cnt)) ||
        (err = pd_buf_put(b, icc + i * chunk, len)))
      return err;
  }
  return PD_OK;
}

static void quant_scale(const uint16_t *base, int q, uint16_t *out) {
  int scale = q < 50 ? 5000 / q : 200 - 2 * q;
  for (int i = 0; i < 64; i++) {
    long v = ((long)base[i] * scale + 50) / 100;
    out[i] = (uint16_t)(v < 1 ? 1 : v > 255 ? 255 : v);
  }
}

static const float aan[8] = {1.0f,         1.387039845f, 1.306562965f,
                             1.175875602f, 1.0f,         0.785694958f,
                             0.541196100f, 0.275899379f};

int pd_jpeg_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  if (!img || !img->pixels || !out || !img->width || !img->height ||
      img->channels < 1 ||
      img->channels > 4 || (img->depth != 8 && img->depth != 16))
    return PD_ERR_ARG;
  if (img->width > 65535 || img->height > 65535) return PD_ERR_LIMIT;
  pd_options def;
  if (!o) {
    memset(&def, 0, sizeof(def));
    def.quality = 90;
    def.effort = 6;
    o = &def;
  }
  int q = o->quality <= 0 ? 90 : o->quality > 100 ? 100 : o->quality;
  pd_image conv;
  memset(&conv, 0, sizeof(conv));
  const pd_image *src = img;
  int err;
  if (img->depth != 8 || img->channels == 2 || img->channels == 4) {
    err = pd_image_convert(img, img->channels <= 2 ? 1 : 3, 8, &conv);
    if (err) return err;
    src = &conv;
  }
  jencctx *E = (jencctx *)calloc(1, sizeof(jencctx));
  jframe *f = (jframe *)calloc(1, sizeof(jframe));
  jscan *sc = (jscan *)malloc(sizeof(jscan) * MAX_SCANS);
  pd_buf seg = {0};
  err = PD_ERR_NOMEM;
  if (!E || !f || !sc) goto done;
  E->img = src;
  E->f = f;
  E->gray = src->channels == 1 || rgb_is_gray(src);
  f->w = (int)src->width;
  f->h = (int)src->height;
  f->nc = E->gray ? 1 : 3;
  int sub = o->subsample ? o->subsample : q < 90 ? 420 : 444;
  for (int c = 0; c < f->nc; c++) {
    f->c[c].id = c + 1;
    f->c[c].h = f->c[c].v = 1;
    f->c[c].tq = c ? 1 : 0;
  }
  if (f->nc == 3 && sub != 444) {
    f->c[0].h = 2;
    f->c[0].v = sub == 422 ? 1 : 2;
  }
  if ((err = jf_setup(f))) goto done;
  for (int c = 0; c < f->nc; c++) {
    quant_scale(q_robi, q, f->c[c].q);
    for (int k = 0; k < 64; k++)
      E->qmul[c][k] =
          1.0f / ((float)f->c[c].q[k] * aan[k >> 3] * aan[k & 7] * 8.0f);
  }
  atomic_init(&E->err, 0);
  pd_parallel_for(f->mcuy, o->threads, enc_row_task, E);
  if ((err = atomic_load(&E->err))) goto done;
  if (o->effort >= 4) {
    ac_rates(f, E);
    /* scale tuned for PSNR at equal size on a photo corpus */
    const float lc = 0.007f;
    for (int c = 0; c < f->nc; c++) {
      float m = 0;
      for (int k = 1; k < 64; k++) m += f->c[c].q[k];
      m /= 63;
      E->lambda[c] = lc * m * m;
    }
    E->trellis = 1;
    pd_parallel_for(f->mcuy, o->threads, enc_row_task, E);
    if ((err = atomic_load(&E->err))) goto done;
  }
  if (!o->strip) {
    static const uint8_t jfif[18] = {0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0,
                                     1,    1,    0, 0,  1,   0,   1,   0,   0};
    if ((err = pd_buf_put(&seg, jfif, 18)) ||
        (err = seg_icc(&seg, img->icc, img->icc_len)))
      goto done;
  }
  int prog = o->progressive >= 0, nsc;
  if (!prog)
    nsc = script_seq(f, sc);
  else if (o->effort >= 5)
    nsc = script_search(f, o->threads, o->effort < 8, sc);
  else
    nsc = script_simple(f, sc);
  err = jw_file(f, seg.p, seg.n, sc, nsc, prog, o->threads, out);
done:
  if (f) jf_free(f);
  free(f);
  free(E);
  free(sc);
  pd_buf_free(&seg);
  pd_image_free(&conv);
  return err;
}

int pd_jpeg_optimize(const uint8_t *d, size_t n, const pd_options *o,
                     pd_buf *out) {
  if (!d || !out) return PD_ERR_ARG;
  int strip = o ? o->strip : 0, threads = o ? o->threads : 0;
  int effort = o ? o->effort : 6;
  jdec *J = (jdec *)calloc(1, sizeof(jdec));
  jcands *C = (jcands *)calloc(1, sizeof(jcands));
  int err = PD_ERR_NOMEM;
  if (!J || !C) goto done;
  J->d = d;
  J->n = n;
  J->keep = strip ? 2 : 1;
  if ((err = dec_run(J))) goto done;
  if (J->warn) {
    err = PD_ERR_CORRUPT;
    goto done;
  }
  jframe *f = &J->f;
  for (int c = 0; c < f->nc; c++)
    if (!f->c[c].qlatched) memcpy(f->c[c].q, J->qt[f->c[c].tq], 128);
  C->f = f;
  C->threads = threads;
  C->seg = J->seg.p;
  C->segn = J->seg.n;
  C->nsc[0] = script_seq(f, C->sc[0]);
  C->prog[1] = 1;
  C->nsc[1] = effort >= 5 ? script_search(f, threads, 0, C->sc[1])
                          : script_simple(f, C->sc[1]);
  pd_parallel_for(2, threads, cand_task, C);
  int best = -1;
  for (int i = 0; i < 2; i++)
    if (!C->err[i] && (best < 0 || C->out[i].n < C->out[best].n)) best = i;
  if (best < 0) {
    err = C->err[0];
    goto done;
  }
  if (!strip && C->out[best].n >= n) {
    err = pd_buf_put(out, d, n);
  } else {
    err = pd_buf_put(out, C->out[best].p, C->out[best].n);
  }
done:
  if (C) {
    pd_buf_free(&C->out[0]);
    pd_buf_free(&C->out[1]);
  }
  if (J) dec_free(J);
  free(J);
  free(C);
  return err;
}

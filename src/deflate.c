#include "internal.h"
#include <math.h>
#include <pthread.h>

#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

#if !defined(__ARM_FEATURE_CRC32)
static uint32_t crc_tab[8][256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;

static void crc_init(void) {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    crc_tab[0][i] = c;
  }
  for (uint32_t i = 0; i < 256; i++)
    for (int t = 1; t < 8; t++)
      crc_tab[t][i] = (crc_tab[t - 1][i] >> 8) ^ crc_tab[0][crc_tab[t - 1][i] & 255];
}
#endif

uint32_t pd_crc32(uint32_t crc, const uint8_t *p, size_t n) {
  crc = ~crc;
#if defined(__ARM_FEATURE_CRC32)
  while (n >= 8) {
    uint64_t v;
    memcpy(&v, p, 8);
    crc = __crc32d(crc, v);
    p += 8;
    n -= 8;
  }
  while (n--) crc = __crc32b(crc, *p++);
#else
  pthread_once(&crc_once, crc_init);
  while (n >= 8) {
    uint32_t a = crc ^ ((uint32_t)p[0] | (uint32_t)p[1] << 8 |
                        (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    crc = crc_tab[7][a & 255] ^ crc_tab[6][(a >> 8) & 255] ^
          crc_tab[5][(a >> 16) & 255] ^ crc_tab[4][a >> 24] ^
          crc_tab[3][p[4]] ^ crc_tab[2][p[5]] ^ crc_tab[1][p[6]] ^
          crc_tab[0][p[7]];
    p += 8;
    n -= 8;
  }
  while (n--) crc = (crc >> 8) ^ crc_tab[0][(crc ^ *p++) & 255];
#endif
  return ~crc;
}

uint32_t pd_adler32(uint32_t adler, const uint8_t *p, size_t n) {
  uint32_t a = adler & 0xffff, b = adler >> 16;
  while (n) {
    size_t k = n < 5552 ? n : 5552;
    n -= k;
    while (k >= 8) {
      a += p[0]; b += a; a += p[1]; b += a; a += p[2]; b += a;
      a += p[3]; b += a; a += p[4]; b += a; a += p[5]; b += a;
      a += p[6]; b += a; a += p[7]; b += a;
      p += 8;
      k -= 8;
    }
    while (k--) {
      a += *p++;
      b += a;
    }
    a %= 65521;
    b %= 65521;
  }
  return b << 16 | a;
}

static const uint16_t len_base[29] = {3,  4,  5,  6,   7,   8,   9,   10,
                                      11, 13, 15, 17,  19,  23,  27,  31,
                                      35, 43, 51, 59,  67,  83,  99,  115,
                                      131, 163, 195, 227, 258};
static const uint8_t len_xbits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
                                      1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                      4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {
    1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
    33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dist_xbits[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,
                                       4, 4, 5, 5, 6, 6, 7, 7,  8,  8,
                                       9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t clc_order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                      11, 4,  12, 3, 13, 2, 14, 1, 15};

static uint8_t len_sym_tab[259];
static uint8_t dist_sym_tab[512];
static pthread_once_t tab_once = PTHREAD_ONCE_INIT;

static void tab_init(void) {
  for (int s = 0; s < 29; s++) {
    int top = s == 28 ? 258 : len_base[s + 1] - 1;
    if (s == 27) top = 257;
    for (int l = len_base[s]; l <= top; l++) len_sym_tab[l] = (uint8_t)s;
  }
  len_sym_tab[258] = 28;
  for (int s = 0; s < 30; s++) {
    int hi = s == 29 ? 32768 : dist_base[s + 1] - 1;
    for (int d = dist_base[s]; d <= hi; d++) {
      int i = d - 1;
      if (i < 256)
        dist_sym_tab[i] = (uint8_t)s;
      else
        dist_sym_tab[256 + (i >> 7)] = (uint8_t)s;
    }
  }
}

PD_INLINE int dist_sym(int d) {
  int i = d - 1;
  return i < 256 ? dist_sym_tab[i] : dist_sym_tab[256 + (i >> 7)];
}

PD_INLINE uint32_t bitrev(uint32_t v, int n) {
  uint32_t r = 0;
  for (int i = 0; i < n; i++) {
    r = (r << 1) | (v & 1);
    v >>= 1;
  }
  return r;
}

#define FAST_BITS 10
#define FAST_MASK ((1u << FAST_BITS) - 1)

typedef struct {
  uint16_t fast[1 << FAST_BITS];
  uint32_t maxcode[18];
  uint16_t firstcode[17];
  uint16_t firstsym[17];
  uint8_t size[320];
  uint16_t value[320];
} huff_dec;

static int huff_build(huff_dec *h, const uint8_t *lens, int n) {
  int count[17] = {0}, next[17];
  memset(h->fast, 0, sizeof(h->fast));
  for (int i = 0; i < n; i++) count[lens[i]]++;
  count[0] = 0;
  int code = 0, k = 0;
  for (int i = 1; i < 16; i++) {
    next[i] = code;
    h->firstcode[i] = (uint16_t)code;
    h->firstsym[i] = (uint16_t)k;
    code += count[i];
    if (count[i] && code - 1 >= (1 << i)) return PD_ERR_CORRUPT;
    h->maxcode[i] = (uint32_t)code << (16 - i);
    code <<= 1;
    k += count[i];
  }
  h->maxcode[16] = 0x10000;
  h->maxcode[17] = 0xffffffffu;
  for (int i = 0; i < n; i++) {
    int s = lens[i];
    if (!s) continue;
    int c = next[s] - h->firstcode[s] + h->firstsym[s];
    h->size[c] = (uint8_t)s;
    h->value[c] = (uint16_t)i;
    if (s <= FAST_BITS) {
      uint32_t j = bitrev((uint32_t)next[s], s);
      while (j < (1u << FAST_BITS)) {
        h->fast[j] = (uint16_t)(s << 9 | i);
        j += 1u << s;
      }
    }
    next[s]++;
  }
  return PD_OK;
}

typedef struct {
  const uint8_t *p, *end;
  uint64_t acc;
  int nb;
  int pad;
} bitr;

PD_INLINE void br_refill(bitr *z) {
  if (PD_LIKELY(z->end - z->p >= 8)) {
    uint64_t v;
    memcpy(&v, z->p, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    v = __builtin_bswap64(v);
#endif
    z->acc |= v << z->nb;
    z->p += (63 - z->nb) >> 3;
    z->nb |= 56;
  } else {
    while (z->nb <= 56) {
      if (z->p < z->end)
        z->acc |= (uint64_t)*z->p++ << z->nb;
      else
        z->pad++;
      z->nb += 8;
    }
  }
}

PD_INLINE uint32_t br_bits(bitr *z, int n) {
  if (z->nb < n) br_refill(z);
  uint32_t v = (uint32_t)(z->acc & ((1ull << n) - 1));
  z->acc >>= n;
  z->nb -= n;
  return v;
}

static void br_rewind(bitr *z) {
  int drop = z->nb & 7;
  z->acc >>= drop;
  z->nb -= drop;
  int real = (z->nb >> 3) - z->pad;
  if (real > 0) z->p -= real;
  z->acc = 0;
  z->nb = 0;
  z->pad = 0;
}

PD_INLINE int huff_decode(bitr *z, const huff_dec *h) {
  if (z->nb < 16) br_refill(z);
  uint32_t b = h->fast[z->acc & FAST_MASK];
  if (PD_LIKELY(b)) {
    int s = (int)(b >> 9);
    z->acc >>= s;
    z->nb -= s;
    return (int)(b & 511);
  }
  uint32_t k = bitrev((uint32_t)(z->acc & 0xffff), 16);
  int s;
  for (s = FAST_BITS + 1;; s++)
    if (k < h->maxcode[s]) break;
  if (s >= 16) return -1;
  int c = (int)(k >> (16 - s)) - h->firstcode[s] + h->firstsym[s];
  if (c < 0 || c >= 320 || h->size[c] != s) return -1;
  z->acc >>= s;
  z->nb -= s;
  return h->value[c];
}

static int inflate_block(bitr *z, pd_buf *out, const huff_dec *hl,
                         const huff_dec *hd) {
  for (;;) {
    if (z->pad > 16) return PD_ERR_CORRUPT;
    int sym = huff_decode(z, hl);
    if (PD_UNLIKELY(sym < 0)) return PD_ERR_CORRUPT;
    if (sym < 256) {
      if (PD_UNLIKELY(out->n + 1 > out->cap) && pd_buf_grow(out, 1))
        return PD_ERR_NOMEM;
      out->p[out->n++] = (uint8_t)sym;
      continue;
    }
    if (sym == 256) return PD_OK;
    sym -= 257;
    if (sym >= 29) return PD_ERR_CORRUPT;
    int len = len_base[sym] + (int)br_bits(z, len_xbits[sym]);
    int ds = huff_decode(z, hd);
    if (ds < 0 || ds >= 30) return PD_ERR_CORRUPT;
    size_t dist = dist_base[ds] + br_bits(z, dist_xbits[ds]);
    if (dist > out->n) return PD_ERR_CORRUPT;
    if (PD_UNLIKELY(out->n + (size_t)len + 16 > out->cap) &&
        pd_buf_grow(out, (size_t)len + 16))
      return PD_ERR_NOMEM;
    uint8_t *d = out->p + out->n;
    const uint8_t *s = d - dist;
    if (dist >= 8) {
      uint8_t *e = d + len;
      do {
        uint64_t t;
        memcpy(&t, s, 8);
        memcpy(d, &t, 8);
        d += 8;
        s += 8;
      } while (d < e);
    } else if (dist == 1) {
      memset(d, s[0], (size_t)len);
    } else {
      for (int i = 0; i < len; i++) d[i] = s[i];
    }
    out->n += (size_t)len;
  }
}

static int read_dynamic(bitr *z, huff_dec *hl, huff_dec *hd) {
  int hlit = (int)br_bits(z, 5) + 257;
  int hdist = (int)br_bits(z, 5) + 1;
  int hclen = (int)br_bits(z, 4) + 4;
  if (hlit > 286 || hdist > 30) return PD_ERR_CORRUPT;
  uint8_t cl[19] = {0};
  for (int i = 0; i < hclen; i++) cl[clc_order[i]] = (uint8_t)br_bits(z, 3);
  huff_dec hc;
  if (huff_build(&hc, cl, 19)) return PD_ERR_CORRUPT;
  uint8_t lens[286 + 30];
  int n = 0, total = hlit + hdist;
  while (n < total) {
    if (z->pad > 16) return PD_ERR_CORRUPT;
    int c = huff_decode(z, &hc);
    if (c < 0) return PD_ERR_CORRUPT;
    if (c < 16) {
      lens[n++] = (uint8_t)c;
    } else {
      int rep, val = 0;
      if (c == 16) {
        if (!n) return PD_ERR_CORRUPT;
        rep = 3 + (int)br_bits(z, 2);
        val = lens[n - 1];
      } else if (c == 17) {
        rep = 3 + (int)br_bits(z, 3);
      } else {
        rep = 11 + (int)br_bits(z, 7);
      }
      if (n + rep > total) return PD_ERR_CORRUPT;
      memset(lens + n, val, (size_t)rep);
      n += rep;
    }
  }
  if (!lens[256]) return PD_ERR_CORRUPT;
  if (huff_build(hl, lens, hlit) || huff_build(hd, lens + hlit, hdist))
    return PD_ERR_CORRUPT;
  return PD_OK;
}

static huff_dec fixed_lit, fixed_dist;
static pthread_once_t fixed_once = PTHREAD_ONCE_INIT;

static void fixed_init(void) {
  uint8_t l[288];
  int i = 0;
  for (; i < 144; i++) l[i] = 8;
  for (; i < 256; i++) l[i] = 9;
  for (; i < 280; i++) l[i] = 7;
  for (; i < 288; i++) l[i] = 8;
  huff_build(&fixed_lit, l, 288);
  for (i = 0; i < 30; i++) l[i] = 5;
  huff_build(&fixed_dist, l, 30);
}

int pd_inflate(const uint8_t *src, size_t n, pd_buf *out, int zlib) {
  pthread_once(&fixed_once, fixed_init);
  size_t base = out->n;
  if (zlib) {
    if (n < 2) return PD_ERR_CORRUPT;
    if ((src[0] & 15) != 8 || (src[0] >> 4) > 7 ||
        ((unsigned)src[0] << 8 | src[1]) % 31 || (src[1] & 0x20))
      return PD_ERR_CORRUPT;
    src += 2;
    n -= 2;
  }
  bitr z = {src, src + n, 0, 0, 0};
  huff_dec *hl = (huff_dec *)malloc(sizeof(huff_dec) * 2);
  if (!hl) return PD_ERR_NOMEM;
  huff_dec *hd = hl + 1;
  int err = PD_OK, final = 0;
  while (!final && !err) {
    final = (int)br_bits(&z, 1);
    int type = (int)br_bits(&z, 2);
    if (type == 0) {
      br_rewind(&z);
      if (z.end - z.p < 4) {
        err = PD_ERR_CORRUPT;
        break;
      }
      unsigned len = z.p[0] | z.p[1] << 8, nlen = z.p[2] | z.p[3] << 8;
      z.p += 4;
      if ((len ^ 0xffff) != nlen || (size_t)(z.end - z.p) < len) {
        err = PD_ERR_CORRUPT;
        break;
      }
      if ((err = pd_buf_put(out, z.p, len))) break;
      z.p += len;
    } else if (type == 1) {
      err = inflate_block(&z, out, &fixed_lit, &fixed_dist);
    } else if (type == 2) {
      err = read_dynamic(&z, hl, hd);
      if (!err) err = inflate_block(&z, out, hl, hd);
    } else {
      err = PD_ERR_CORRUPT;
    }
    if (!err && z.pad > 8) err = PD_ERR_CORRUPT;
  }
  free(hl);
  if (err) return err;
  if (zlib) {
    br_rewind(&z);
    if (z.end - z.p >= 4 &&
        pd_rd_be32(z.p) != pd_adler32(1, out->p + base, out->n - base))
      return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

typedef struct {
  uint32_t w;
  uint16_t sym;
} pm_leaf;

static int leaf_cmp(const void *a, const void *b) {
  const pm_leaf *x = (const pm_leaf *)a, *y = (const pm_leaf *)b;
  if (x->w != y->w) return x->w < y->w ? -1 : 1;
  return (int)x->sym - (int)y->sym;
}

static void huff_lengths(const uint32_t *freq, int n, int limit,
                         uint8_t *lens) {
  pm_leaf leaves[320];
  int m = 0;
  memset(lens, 0, (size_t)n);
  for (int i = 0; i < n; i++)
    if (freq[i]) {
      leaves[m].w = freq[i];
      leaves[m].sym = (uint16_t)i;
      m++;
    }
  if (m == 0) return;
  if (m == 1) {
    lens[leaves[0].sym] = 1;
    return;
  }
  qsort(leaves, (size_t)m, sizeof(pm_leaf), leaf_cmp);
  if (m == 2) {
    lens[leaves[0].sym] = lens[leaves[1].sym] = 1;
    return;
  }
  int cap = 2 * m;
  uint64_t *w = (uint64_t *)malloc(sizeof(uint64_t) * (size_t)cap * 2);
  uint8_t *isleaf = (uint8_t *)malloc((size_t)cap * (size_t)limit);
  int *cnt = (int *)malloc(sizeof(int) * (size_t)limit);
  if (!w || !isleaf || !cnt) {
    free(w);
    free(isleaf);
    free(cnt);
    for (int i = 0; i < m; i++) lens[leaves[i].sym] = 9;
    return;
  }
  uint64_t *cur = w, *nxt = w + cap;
  int ncur = m;
  for (int i = 0; i < m; i++) {
    cur[i] = leaves[i].w;
    isleaf[i] = 1;
  }
  cnt[0] = m;
  for (int lev = 1; lev < limit; lev++) {
    int np = ncur / 2, a = 0, b = 0, k = 0;
    uint8_t *fl = isleaf + (size_t)lev * cap;
    while (a < m || b < np) {
      uint64_t pw = b < np ? cur[2 * b] + cur[2 * b + 1] : UINT64_MAX;
      if (a < m && leaves[a].w <= pw) {
        nxt[k] = leaves[a++].w;
        fl[k++] = 1;
      } else {
        nxt[k] = pw;
        fl[k++] = 0;
        b++;
      }
      if (k >= cap) break;
    }
    cnt[lev] = k;
    uint64_t *t = cur;
    cur = nxt;
    nxt = t;
    ncur = k;
  }
  int take = 2 * m - 2;
  for (int lev = limit - 1; lev >= 0 && take > 0; lev--) {
    uint8_t *fl = isleaf + (size_t)lev * cap;
    int a = 0, p = 0;
    if (take > cnt[lev]) take = cnt[lev];
    for (int i = 0; i < take; i++) {
      if (fl[i])
        a++;
      else
        p++;
    }
    for (int i = 0; i < a; i++) lens[leaves[i].sym]++;
    take = 2 * p;
  }
  free(w);
  free(isleaf);
  free(cnt);
}

static void huff_codes(const uint8_t *lens, int n, uint16_t *codes) {
  int count[16] = {0}, next[16];
  for (int i = 0; i < n; i++) count[lens[i]]++;
  count[0] = 0;
  int code = 0;
  for (int i = 1; i < 16; i++) {
    code = (code + count[i - 1]) << 1;
    next[i] = code;
  }
  for (int i = 0; i < n; i++)
    if (lens[i]) codes[i] = (uint16_t)bitrev((uint32_t)next[lens[i]]++, lens[i]);
}

typedef struct {
  pd_buf *b;
  uint64_t acc;
  int nb;
  int err;
} bitw;

PD_INLINE void bw_put(bitw *w, uint32_t v, int n) {
  w->acc |= (uint64_t)v << w->nb;
  w->nb += n;
  if (w->nb >= 32) {
    uint8_t t[4] = {(uint8_t)w->acc, (uint8_t)(w->acc >> 8),
                    (uint8_t)(w->acc >> 16), (uint8_t)(w->acc >> 24)};
    if (pd_buf_put(w->b, t, 4)) w->err = PD_ERR_NOMEM;
    w->acc >>= 32;
    w->nb -= 32;
  }
}

static void bw_align(bitw *w) {
  while (w->nb > 0) {
    if (pd_buf_u8(w->b, (uint8_t)w->acc)) w->err = PD_ERR_NOMEM;
    w->acc >>= 8;
    w->nb -= 8;
  }
  w->nb = 0;
  w->acc = 0;
}

typedef struct {
  uint16_t v;    /* literal byte, or match length when d != 0 */
  uint16_t d;    /* distance, 0 for literal */
} lzsym;

typedef struct {
  uint32_t lit[288];
  uint32_t dist[32];
} histo;

static void histo_add(histo *h, const lzsym *s, size_t a, size_t b) {
  for (size_t i = a; i < b; i++) {
    if (!s[i].d) {
      h->lit[s[i].v]++;
    } else {
      h->lit[257 + len_sym_tab[s[i].v]]++;
      h->dist[dist_sym(s[i].d)]++;
    }
  }
}

typedef struct {
  uint8_t syms[320];
  uint8_t xbits[320];
  int n;
} rle_out;

static void rle_lengths(const uint8_t *lens, int n, int u16, int u17, int u18,
                        rle_out *o) {
  o->n = 0;
  int i = 0;
  while (i < n) {
    int v = lens[i], run = 1;
    while (i + run < n && lens[i + run] == v) run++;
    int left = run;
    if (v == 0 && left >= 3) {
      if (u18)
        while (left >= 11) {
          int c = left > 138 ? 138 : left;
          o->syms[o->n] = 18;
          o->xbits[o->n++] = (uint8_t)(c - 11);
          left -= c;
        }
      if (u17)
        while (left >= 3) {
          int c = left > 10 ? 10 : left;
          o->syms[o->n] = 17;
          o->xbits[o->n++] = (uint8_t)(c - 3);
          left -= c;
        }
    }
    if (u16 && left >= 4) {
      o->syms[o->n] = (uint8_t)v;
      o->xbits[o->n++] = 0;
      left--;
      while (left >= 3) {
        int c = left > 6 ? 6 : left;
        o->syms[o->n] = 16;
        o->xbits[o->n++] = (uint8_t)(c - 3);
        left -= c;
      }
    }
    while (left-- > 0) {
      o->syms[o->n] = (uint8_t)v;
      o->xbits[o->n++] = 0;
    }
    i += run;
  }
}

typedef struct {
  uint8_t ll[288], dl[32];
  int hlit, hdist, hclen;
  uint8_t cll[19];
  rle_out rle;
  size_t header_bits;
} dyn_header;

static size_t build_header(const uint8_t *ll, const uint8_t *dl,
                           dyn_header *hd) {
  int hlit = 286, hdist = 30;
  while (hlit > 257 && !ll[hlit - 1]) hlit--;
  while (hdist > 1 && !dl[hdist - 1]) hdist--;
  uint8_t all[320];
  memcpy(all, ll, (size_t)hlit);
  memcpy(all + hlit, dl, (size_t)hdist);
  size_t best = SIZE_MAX;
  for (int v = 0; v < 8; v++) {
    rle_out r;
    rle_lengths(all, hlit + hdist, v & 1, (v >> 1) & 1, (v >> 2) & 1, &r);
    uint32_t f[19] = {0};
    int nused = 0;
    for (int i = 0; i < r.n; i++) f[r.syms[i]]++;
    for (int i = 0; i < 19; i++) nused += f[i] != 0;
    /* zlib rejects an incomplete code-length code */
    uint32_t fx[19];
    memcpy(fx, f, sizeof(f));
    if (nused < 2) fx[f[0] ? 1 : 0] = 1;
    uint8_t cl[19];
    huff_lengths(fx, 19, 7, cl);
    int hclen = 19;
    while (hclen > 4 && !cl[clc_order[hclen - 1]]) hclen--;
    size_t bits = 14 + 3 * (size_t)hclen;
    for (int i = 0; i < 19; i++) bits += (size_t)f[i] * cl[i];
    bits += (size_t)f[16] * 2 + (size_t)f[17] * 3 + (size_t)f[18] * 7;
    if (bits < best) {
      best = bits;
      hd->hlit = hlit;
      hd->hdist = hdist;
      hd->hclen = hclen;
      memcpy(hd->cll, cl, 19);
      hd->rle = r;
    }
  }
  memcpy(hd->ll, ll, 288);
  memcpy(hd->dl, dl, 32);
  hd->header_bits = best;
  return best;
}

static void dyn_lengths(const histo *h, uint8_t *ll, uint8_t *dl) {
  uint32_t lf[288], df[32];
  memcpy(lf, h->lit, sizeof(lf));
  memcpy(df, h->dist, sizeof(df));
  lf[256] = 1;
  lf[286] = lf[287] = 0;
  df[30] = df[31] = 0;
  huff_lengths(lf, 288, 15, ll);
  int used = 0;
  for (int i = 0; i < 30; i++) used += df[i] != 0;
  /* old zlib inflaters reject a distance tree with fewer than two codes */
  if (used < 2) {
    if (!df[0]) df[0] = 1;
    else df[1] = 1;
  }
  huff_lengths(df, 32, 15, dl);
}

static size_t data_bits(const histo *h, const uint8_t *ll, const uint8_t *dl) {
  size_t bits = ll[256];
  for (int i = 0; i < 286; i++) {
    size_t x = i >= 257 ? len_xbits[i - 257] : 0;
    bits += (size_t)h->lit[i] * (ll[i] + x);
  }
  for (int i = 0; i < 30; i++)
    bits += (size_t)h->dist[i] * (dl[i] + dist_xbits[i]);
  return bits;
}

static void fixed_lengths(uint8_t *ll, uint8_t *dl) {
  int i = 0;
  for (; i < 144; i++) ll[i] = 8;
  for (; i < 256; i++) ll[i] = 9;
  for (; i < 280; i++) ll[i] = 7;
  for (; i < 288; i++) ll[i] = 8;
  for (i = 0; i < 32; i++) dl[i] = 5;
}

static size_t dyn_block_bits(const histo *h) {
  uint8_t ll[288], dl[32];
  dyn_header hd;
  dyn_lengths(h, ll, dl);
  return 3 + build_header(ll, dl, &hd) + data_bits(h, ll, dl);
}

static size_t block_bits(const lzsym *s, size_t a, size_t b, size_t nbytes) {
  histo h;
  memset(&h, 0, sizeof(h));
  histo_add(&h, s, a, b);
  size_t dyn = dyn_block_bits(&h);
  uint8_t ll[288], dl[32];
  fixed_lengths(ll, dl);
  size_t fix = 3 + data_bits(&h, ll, dl);
  size_t stored = (nbytes + 5 * (nbytes / 65535 + 1)) * 8 + 7;
  size_t m = dyn < fix ? dyn : fix;
  return m < stored ? m : stored;
}

/* entropy estimate used only to choose split points */
static double est_bits(const uint32_t *lit, const uint32_t *dist) {
  double bits = 0;
  uint32_t tl = 1, td = 0;
  int used = 0;
  for (int i = 0; i < 286; i++) tl += lit[i];
  for (int i = 0; i < 30; i++) td += dist[i];
  for (int i = 0; i < 286; i++)
    if (lit[i]) {
      bits -= lit[i] * pd_log2((double)lit[i] / tl);
      used++;
    }
  for (int i = 0; i < 30; i++)
    if (dist[i]) {
      bits -= dist[i] * pd_log2((double)dist[i] / td);
      used++;
    }
  return bits + used * 4.0 + 60;
}

typedef struct {
  size_t sa, sb; /* symbol range */
  size_t ba, bb; /* byte range */
} lzblock;

typedef struct {
  uint32_t (*pre)[318]; /* prefix histograms at segment boundaries */
  size_t nseg, seg;
  size_t nsym;
  size_t *cuts;
  size_t ncuts, capcuts;
} splitter;

static double seg_cost(splitter *sp, size_t a, size_t b) {
  uint32_t lit[286], dist[30];
  for (int i = 0; i < 286; i++) lit[i] = sp->pre[b][i] - sp->pre[a][i];
  for (int i = 0; i < 30; i++)
    dist[i] = sp->pre[b][286 + i] - sp->pre[a][286 + i];
  return est_bits(lit, dist);
}

static void split_rec(splitter *sp, size_t a, size_t b, int depth) {
  if (b - a < 2 || depth > 24) return;
  double whole = seg_cost(sp, a, b);
  double best = whole;
  size_t bk = 0;
  size_t step = (b - a) > 64 ? (b - a) / 64 : 1;
  for (size_t k = a + 1; k < b; k += step) {
    double c = seg_cost(sp, a, k) + seg_cost(sp, k, b);
    if (c < best) {
      best = c;
      bk = k;
    }
  }
  if (step > 1 && bk) {
    size_t lo = bk > a + step ? bk - step : a + 1;
    size_t hi = bk + step < b ? bk + step : b - 1;
    for (size_t k = lo; k <= hi; k++) {
      double c = seg_cost(sp, a, k) + seg_cost(sp, k, b);
      if (c < best) {
        best = c;
        bk = k;
      }
    }
  }
  if (!bk || best + 16 >= whole) return;
  if (sp->ncuts == sp->capcuts) {
    size_t nc = sp->capcuts ? sp->capcuts * 2 : 64;
    size_t *t = (size_t *)realloc(sp->cuts, nc * sizeof(size_t));
    if (!t) return;
    sp->cuts = t;
    sp->capcuts = nc;
  }
  sp->cuts[sp->ncuts++] = bk;
  split_rec(sp, a, bk, depth + 1);
  split_rec(sp, bk, b, depth + 1);
}

static int cmp_size(const void *a, const void *b) {
  size_t x = *(const size_t *)a, y = *(const size_t *)b;
  return x < y ? -1 : x > y;
}

static int split_blocks(const lzsym *s, size_t n, size_t byte0, size_t seg,
                        lzblock **out, size_t *nout) {
  splitter sp;
  memset(&sp, 0, sizeof(sp));
  sp.seg = seg;
  sp.nseg = (n + seg - 1) / seg;
  if (!sp.nseg) sp.nseg = 1;
  sp.pre = (uint32_t(*)[318])calloc(sp.nseg + 1, sizeof(*sp.pre));
  if (!sp.pre) return PD_ERR_NOMEM;
  for (size_t g = 0; g < sp.nseg; g++) {
    memcpy(sp.pre[g + 1], sp.pre[g], sizeof(*sp.pre));
    size_t e = (g + 1) * seg < n ? (g + 1) * seg : n;
    for (size_t i = g * seg; i < e; i++) {
      if (!s[i].d) {
        sp.pre[g + 1][s[i].v]++;
      } else {
        sp.pre[g + 1][257 + len_sym_tab[s[i].v]]++;
        sp.pre[g + 1][286 + dist_sym(s[i].d)]++;
      }
    }
  }
  split_rec(&sp, 0, sp.nseg, 0);
  free(sp.pre);
  qsort(sp.cuts, sp.ncuts, sizeof(size_t), cmp_size);

  size_t nb = sp.ncuts + 1;
  lzblock *bl = (lzblock *)malloc(nb * sizeof(lzblock));
  if (!bl) {
    free(sp.cuts);
    return PD_ERR_NOMEM;
  }
  size_t pos = byte0, si = 0;
  for (size_t k = 0; k < nb; k++) {
    size_t end = k < sp.ncuts ? sp.cuts[k] * seg : n;
    if (end > n) end = n;
    bl[k].sa = si;
    bl[k].ba = pos;
    for (; si < end; si++) pos += s[si].d ? s[si].v : 1;
    bl[k].sb = si;
    bl[k].bb = pos;
  }
  free(sp.cuts);

  /* merge neighbours when the exact cost says one block is cheaper */
  size_t w = 0;
  for (size_t k = 0; k < nb; k++) {
    if (bl[k].sa == bl[k].sb && k + 1 < nb) {
      bl[k + 1].sa = bl[k].sa;
      bl[k + 1].ba = bl[k].ba;
      continue;
    }
    if (w > 0) {
      lzblock *p = &bl[w - 1];
      size_t sep = block_bits(s, p->sa, p->sb, p->bb - p->ba) +
                   block_bits(s, bl[k].sa, bl[k].sb, bl[k].bb - bl[k].ba);
      size_t mer = block_bits(s, p->sa, bl[k].sb, bl[k].bb - p->ba);
      if (mer <= sep) {
        p->sb = bl[k].sb;
        p->bb = bl[k].bb;
        continue;
      }
    }
    bl[w++] = bl[k];
  }
  *out = bl;
  *nout = w;
  return PD_OK;
}

#define WSIZE 32768
#define WMASK (WSIZE - 1)
#define HBITS 16
#define MAXM 258
#define MINM 3

typedef struct {
  const uint8_t *buf;
  int32_t *head;
  int32_t *prev;
  int chain, nice;
} mfind;

PD_INLINE uint32_t hash3(const uint8_t *p) {
  uint32_t v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
  return (v * 0x9E3779B1u) >> (32 - HBITS);
}

static int mf_init(mfind *m, const uint8_t *buf, int chain, int nice) {
  m->buf = buf;
  m->chain = chain;
  m->nice = nice;
  m->head = (int32_t *)malloc(sizeof(int32_t) * ((1u << HBITS) + WSIZE));
  if (!m->head) return PD_ERR_NOMEM;
  m->prev = m->head + (1u << HBITS);
  memset(m->head, 0xff, sizeof(int32_t) * (1u << HBITS));
  return PD_OK;
}

PD_INLINE void mf_insert(mfind *m, int32_t pos) {
  uint32_t h = hash3(m->buf + pos);
  m->prev[pos & WMASK] = m->head[h];
  m->head[h] = pos;
}

PD_INLINE int match_len(const uint8_t *a, const uint8_t *b, int max) {
  int l = 0;
  while (l + 8 <= max) {
    uint64_t x, y;
    memcpy(&x, a + l, 8);
    memcpy(&y, b + l, 8);
    if (x != y) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
      return l + (__builtin_clzll(x ^ y) >> 3);
#else
      return l + (__builtin_ctzll(x ^ y) >> 3);
#endif
    }
    l += 8;
  }
  while (l < max && a[l] == b[l]) l++;
  return l;
}

/* longest match at pos before pos is inserted */
static int mf_longest(const mfind *m, int32_t pos, int maxlen, int *dist) {
  const uint8_t *cur = m->buf + pos;
  int32_t lim = pos - WSIZE;
  int32_t c = m->head[hash3(cur)];
  int best = MINM - 1, chain = m->chain;
  while (c >= 0 && c >= lim && c < pos && chain--) {
    const uint8_t *cand = m->buf + c;
    if (cand[best] == cur[best] && cand[0] == cur[0]) {
      int l = match_len(cand, cur, maxlen);
      if (l > best) {
        best = l;
        *dist = pos - c;
        if (l >= m->nice || l >= maxlen) break;
      }
    }
    int32_t nx = m->prev[c & WMASK];
    if (nx >= c) break;
    c = nx;
  }
  return best >= MINM ? best : 0;
}

/* every length improvement along the chain, as (len << 16 | dist) */
static int mf_all(const mfind *m, int32_t pos, int maxlen, uint32_t *out,
                  int maxout) {
  const uint8_t *cur = m->buf + pos;
  int32_t lim = pos - WSIZE;
  int32_t c = m->head[hash3(cur)];
  int best = MINM - 1, chain = m->chain, k = 0;
  while (c >= 0 && c >= lim && c < pos && chain--) {
    const uint8_t *cand = m->buf + c;
    if (cand[best] == cur[best] && cand[0] == cur[0]) {
      int l = match_len(cand, cur, maxlen);
      if (l > best) {
        best = l;
        if (k == maxout) k--;
        out[k++] = (uint32_t)l << 16 | (uint32_t)(pos - c);
        if (l >= m->nice || l >= maxlen) break;
      }
    }
    int32_t nx = m->prev[c & WMASK];
    if (nx >= c) break;
    c = nx;
  }
  return k;
}

typedef struct {
  lzsym *s;
  size_t n, cap;
} symvec;

PD_INLINE int sv_push(symvec *v, uint16_t val, uint16_t d) {
  if (v->n == v->cap) {
    size_t nc = v->cap ? v->cap * 2 : 4096;
    lzsym *t = (lzsym *)realloc(v->s, nc * sizeof(lzsym));
    if (!t) return PD_ERR_NOMEM;
    v->s = t;
    v->cap = nc;
  }
  v->s[v->n].v = val;
  v->s[v->n].d = d;
  v->n++;
  return PD_OK;
}

static int parse_lazy(mfind *m, int32_t start, int32_t end, int lazy,
                      symvec *out) {
  const uint8_t *b = m->buf;
  int32_t i = start;
  int pl = 0, pd = 0, avail = 0;
  while (i < end) {
    int cl = 0, cd = 0;
    if (i + MINM <= end) {
      if (!(avail && pl >= m->nice)) {
        int maxl = end - i < MAXM ? end - i : MAXM;
        cl = mf_longest(m, i, maxl, &cd);
      }
      mf_insert(m, i);
      if (cl == 3 && cd > 4096) cl = 0;
    }
    if (!lazy) {
      if (cl >= MINM) {
        if (sv_push(out, (uint16_t)cl, (uint16_t)cd)) return PD_ERR_NOMEM;
        int32_t stop = i + cl;
        for (int32_t k = i + 1; k < stop; k++)
          if (k + MINM <= end) mf_insert(m, k);
        i = stop;
      } else {
        if (sv_push(out, b[i], 0)) return PD_ERR_NOMEM;
        i++;
      }
      continue;
    }
    if (avail && pl >= MINM && cl <= pl) {
      if (sv_push(out, (uint16_t)pl, (uint16_t)pd)) return PD_ERR_NOMEM;
      int32_t stop = i - 1 + pl;
      for (int32_t k = i + 1; k < stop; k++)
        if (k + MINM <= end) mf_insert(m, k);
      i = stop;
      avail = 0;
      pl = 0;
      continue;
    }
    if (avail && sv_push(out, b[i - 1], 0)) return PD_ERR_NOMEM;
    avail = 1;
    pl = cl;
    pd = cd;
    i++;
  }
  if (avail && sv_push(out, b[end - 1], 0)) return PD_ERR_NOMEM;
  return PD_OK;
}

typedef struct {
  float lit[256];
  float len[MAXM + 1];
  float dist[30];
} costmodel;

static void costs_fixed(costmodel *c) {
  for (int i = 0; i < 256; i++) c->lit[i] = i < 144 ? 8 : 9;
  for (int l = MINM; l <= MAXM; l++) {
    int s = len_sym_tab[l];
    c->len[l] = (s + 257 < 280 ? 7 : 8) + len_xbits[s];
  }
  for (int i = 0; i < 30; i++) c->dist[i] = 5 + dist_xbits[i];
}

static void costs_from(costmodel *c, const histo *h) {
  double tl = 0, td = 0;
  for (int i = 0; i < 286; i++) tl += h->lit[i];
  for (int i = 0; i < 30; i++) td += h->dist[i];
  tl += 1;
  if (td < 1) td = 1;
  double ltl = pd_log2(tl), ltd = pd_log2(td);
  float sym[286];
  for (int i = 0; i < 286; i++)
    sym[i] = (float)(h->lit[i] ? ltl - pd_log2((double)h->lit[i]) : ltl + 1);
  for (int i = 0; i < 256; i++) c->lit[i] = sym[i];
  for (int l = MINM; l <= MAXM; l++) {
    int s = len_sym_tab[l];
    c->len[l] = sym[257 + s] + len_xbits[s];
  }
  for (int i = 0; i < 30; i++)
    c->dist[i] = (float)(h->dist[i] ? ltd - pd_log2((double)h->dist[i]) : ltd + 1) +
                 dist_xbits[i];
}

typedef struct {
  uint32_t *off;   /* per position start index into m */
  uint32_t *m;     /* len << 16 | dist */
  size_t nm, cap;
} matchcache;

static int cache_build(mfind *mf, int32_t start, int32_t end, matchcache *mc) {
  size_t n = (size_t)(end - start);
  mc->off = (uint32_t *)malloc((n + 1) * sizeof(uint32_t));
  mc->cap = n * 2 + 64;
  mc->m = (uint32_t *)malloc(mc->cap * sizeof(uint32_t));
  mc->nm = 0;
  if (!mc->off || !mc->m) return PD_ERR_NOMEM;
  uint32_t tmp[32];
  for (int32_t i = start; i < end; i++) {
    mc->off[i - start] = (uint32_t)mc->nm;
    if (i + MINM > end) continue;
    int maxl = end - i < MAXM ? end - i : MAXM;
    int k = mf_all(mf, i, maxl, tmp, 32);
    mf_insert(mf, i);
    if (mc->nm + (size_t)k > mc->cap) {
      size_t nc = mc->cap * 2;
      uint32_t *t = (uint32_t *)realloc(mc->m, nc * sizeof(uint32_t));
      if (!t) return PD_ERR_NOMEM;
      mc->m = t;
      mc->cap = nc;
    }
    memcpy(mc->m + mc->nm, tmp, (size_t)k * sizeof(uint32_t));
    mc->nm += (size_t)k;
    /* inside a long run the next positions add nothing: skip ahead */
    if (k && (tmp[k - 1] >> 16) == MAXM && (tmp[k - 1] & 0xffff) == 1) {
      int32_t stop = i + MAXM / 2;
      if (stop > end - MINM) stop = end - MINM;
      for (int32_t j = i + 1; j < stop; j++) {
        mc->off[j - start] = (uint32_t)mc->nm;
        if (mc->nm + 1 > mc->cap) {
          size_t nc = mc->cap * 2;
          uint32_t *t = (uint32_t *)realloc(mc->m, nc * sizeof(uint32_t));
          if (!t) return PD_ERR_NOMEM;
          mc->m = t;
          mc->cap = nc;
        }
        int ml = end - j < MAXM ? end - j : MAXM;
        ml = match_len(mf->buf + j - 1, mf->buf + j, ml);
        if (ml >= MINM) mc->m[mc->nm++] = (uint32_t)ml << 16 | 1u;
        mf_insert(mf, j);
      }
      if (stop > i + 1) i = stop - 1;
    }
  }
  mc->off[n] = (uint32_t)mc->nm;
  return PD_OK;
}

/* shortest path over [a, b) relative to the cache origin */
static int parse_optimal(const uint8_t *buf, int32_t origin,
                         const matchcache *mc, int32_t a, int32_t b,
                         const costmodel *cm, float *cost, uint32_t *from,
                         symvec *out) {
  size_t n = (size_t)(b - a);
  cost[0] = 0;
  for (size_t j = 1; j <= n; j++) cost[j] = 1e30f;
  for (size_t j = 0; j < n; j++) {
    float c = cost[j];
    int32_t p = a + (int32_t)j;
    float lc = c + cm->lit[buf[p]];
    if (lc < cost[j + 1]) {
      cost[j + 1] = lc;
      from[j + 1] = 1u << 16;
    }
    size_t mi = mc->off[p - origin], me = mc->off[p - origin + 1];
    if (mi == me) continue;
    int room = (int)(n - j);
    int prev = MINM - 1;
    uint32_t last = mc->m[me - 1];
    if ((int)(last >> 16) == MAXM && room >= MAXM) {
      int d = (int)(last & 0xffff);
      float v = c + cm->len[MAXM] + cm->dist[dist_sym(d)];
      if (v < cost[j + MAXM]) {
        cost[j + MAXM] = v;
        from[j + MAXM] = (uint32_t)MAXM << 16 | (uint32_t)d;
      }
      continue;
    }
    for (size_t k = mi; k < me && prev < room; k++) {
      int L = (int)(mc->m[k] >> 16), d = (int)(mc->m[k] & 0xffff);
      if (L > room) L = room;
      float dc = c + cm->dist[dist_sym(d)];
      for (int l = prev + 1; l <= L; l++) {
        float v = dc + cm->len[l];
        if (v < cost[j + l]) {
          cost[j + l] = v;
          from[j + l] = (uint32_t)l << 16 | (uint32_t)d;
        }
      }
      prev = L;
    }
  }
  size_t cnt = 0;
  for (size_t j = n; j > 0;) {
    j -= from[j] >> 16;
    cnt++;
  }
  size_t base = out->n;
  for (size_t i = 0; i < cnt; i++)
    if (sv_push(out, 0, 0)) return PD_ERR_NOMEM;
  size_t w = base + cnt;
  for (size_t j = n; j > 0;) {
    uint32_t f = from[j];
    int l = (int)(f >> 16);
    j -= (size_t)l;
    w--;
    if (l == 1) {
      out->s[w].v = buf[a + (int32_t)j];
      out->s[w].d = 0;
    } else {
      out->s[w].v = (uint16_t)l;
      out->s[w].d = (uint16_t)(f & 0xffff);
    }
  }
  return PD_OK;
}

typedef struct {
  const uint8_t *buf;
  size_t start, end;
  int effort;
  symvec syms;
  lzblock *blocks;
  size_t nblocks;
  int err;
} chunk;

typedef struct {
  int chain, nice, lazy, iters, block_iters;
} effort_cfg;

static effort_cfg cfg_for(int e) {
  static const effort_cfg t[10] = {
      {0, 0, 0, 0, 0},       {4, 16, 0, 0, 0},     {8, 32, 0, 0, 0},
      {12, 64, 1, 0, 0},     {32, 128, 1, 0, 0},   {64, 258, 1, 0, 0},
      {192, 258, 1, 0, 0},   {128, 258, 1, 4, 2},  {256, 258, 1, 6, 3},
      {1024, 258, 1, 12, 6}};
  if (e < 0) e = 0;
  if (e > 9) e = 9;
  return t[e];
}

static size_t syms_bits(const lzsym *s, size_t n) {
  histo h;
  memset(&h, 0, sizeof(h));
  histo_add(&h, s, 0, n);
  return dyn_block_bits(&h);
}

static int optimize_range(const uint8_t *buf, int32_t origin,
                          const matchcache *mc, int32_t a, int32_t b,
                          int iters, const lzsym *seed, size_t nseed,
                          float *cost, uint32_t *from, symvec *best) {
  costmodel cm;
  histo h;
  if (seed) {
    memset(&h, 0, sizeof(h));
    histo_add(&h, seed, 0, nseed);
    costs_from(&cm, &h);
  } else {
    costs_fixed(&cm);
  }
  size_t bestbits = seed ? syms_bits(seed, nseed) : SIZE_MAX;
  if (seed) {
    best->n = 0;
    for (size_t i = 0; i < nseed; i++)
      if (sv_push(best, seed[i].v, seed[i].d)) return PD_ERR_NOMEM;
  }
  symvec cur = {0};
  size_t lastbits = SIZE_MAX;
  for (int it = 0; it < iters; it++) {
    cur.n = 0;
    if (parse_optimal(buf, origin, mc, a, b, &cm, cost, from, &cur)) {
      free(cur.s);
      return PD_ERR_NOMEM;
    }
    size_t bits = syms_bits(cur.s, cur.n);
    if (bits < bestbits) {
      bestbits = bits;
      lzsym *t = best->s;
      size_t tc = best->cap;
      *best = cur;
      cur.s = t;
      cur.cap = tc;
      cur.n = 0;
      memset(&h, 0, sizeof(h));
      histo_add(&h, best->s, 0, best->n);
    } else {
      memset(&h, 0, sizeof(h));
      histo_add(&h, cur.s, 0, cur.n);
    }
    if (bits >= lastbits && it > 1) break;
    lastbits = bits;
    costs_from(&cm, &h);
  }
  free(cur.s);
  return PD_OK;
}

/* filtered photo rows often code smaller as plain literals than as matches */
static int literal_fallback(chunk *ck) {
  const lzsym *s = ck->syms.s;
  symvec out = {0};
  for (size_t k = 0; k < ck->nblocks; k++) {
    lzblock *b = &ck->blocks[k];
    histo h;
    memset(&h, 0, sizeof(h));
    for (size_t p = b->ba; p < b->bb; p++) h.lit[ck->buf[p]]++;
    int lit = dyn_block_bits(&h) < block_bits(s, b->sa, b->sb, b->bb - b->ba);
    size_t sa = out.n;
    if (lit) {
      for (size_t p = b->ba; p < b->bb; p++)
        if (sv_push(&out, ck->buf[p], 0)) goto nomem;
    } else {
      for (size_t i = b->sa; i < b->sb; i++)
        if (sv_push(&out, s[i].v, s[i].d)) goto nomem;
    }
    b->sa = sa;
    b->sb = out.n;
  }
  free(ck->syms.s);
  ck->syms = out;
  return PD_OK;
nomem:
  free(out.s);
  return PD_ERR_NOMEM;
}

static int seed_lazy(const chunk *ck, size_t hist, symvec *out) {
  mfind lz;
  int err = mf_init(&lz, ck->buf, 64, 258);
  if (err) return err;
  for (size_t p = hist; p < ck->start; p++)
    if (p + MINM <= ck->end) mf_insert(&lz, (int32_t)p);
  err = parse_lazy(&lz, (int32_t)ck->start, (int32_t)ck->end, 1, out);
  free(lz.head);
  return err;
}

static void chunk_job(void *ctx, int idx) {
  chunk *ck = (chunk *)ctx + idx;
  effort_cfg cfg = cfg_for(ck->effort);
  size_t hist = ck->start > WSIZE ? ck->start - WSIZE : 0;
  mfind mf;
  if ((ck->err = mf_init(&mf, ck->buf, cfg.chain, cfg.nice))) return;
  for (size_t p = hist; p < ck->start; p++)
    if (p + MINM <= ck->end) mf_insert(&mf, (int32_t)p);
  int32_t s = (int32_t)ck->start, e = (int32_t)ck->end;

  int quick = !cfg.iters;
  if (!ck->err && ck->effort == 7) {
    ck->err = seed_lazy(ck, hist, &ck->syms);
    if (!ck->err) {
      histo h;
      memset(&h, 0, sizeof(h));
      for (int32_t p = s; p < e; p++) h.lit[ck->buf[p]]++;
      double lit = (double)dyn_block_bits(&h);
      quick = lit < (double)syms_bits(ck->syms.s, ck->syms.n);
    }
  } else if (quick) {
    ck->err = parse_lazy(&mf, s, e, cfg.lazy, &ck->syms);
  }
  if (ck->err || quick) {
    free(mf.head);
    if (ck->err) return;
    size_t seg = ck->effort <= 3 ? 4096 : 1024;
    ck->err = split_blocks(ck->syms.s, ck->syms.n, ck->start, seg,
                           &ck->blocks, &ck->nblocks);
    if (!ck->err) ck->err = literal_fallback(ck);
    return;
  }

  matchcache mc = {0};
  size_t n = ck->end - ck->start;
  float *cost = (float *)malloc((n + 1) * sizeof(float));
  uint32_t *from = (uint32_t *)malloc((n + 1) * sizeof(uint32_t));
  symvec seed = {0}, best = {0}, out = {0};
  if (!cost || !from) ck->err = PD_ERR_NOMEM;
  if (!ck->err) ck->err = cache_build(&mf, s, e, &mc);
  if (!ck->err && ck->effort == 7) {
    seed = ck->syms;
    ck->syms = (symvec){0};
  } else if (!ck->err) {
    ck->err = seed_lazy(ck, hist, &seed);
  }
  if (!ck->err)
    ck->err = optimize_range(ck->buf, s, &mc, s, e, cfg.iters, seed.s,
                             seed.n, cost, from, &best);
  if (!ck->err && ck->effort > 7) {
    /* a lazy seed traps photo data in match-heavy parses */
    symvec ls = {0}, lb = {0};
    for (int32_t p = s; p < e && !ck->err; p++)
      ck->err = sv_push(&ls, ck->buf[p], 0);
    if (!ck->err)
      ck->err = optimize_range(ck->buf, s, &mc, s, e, cfg.iters, ls.s, ls.n,
                               cost, from, &lb);
    if (!ck->err && syms_bits(lb.s, lb.n) < syms_bits(best.s, best.n)) {
      free(best.s);
      best = lb;
      lb.s = NULL;
    }
    free(lb.s);
    free(ls.s);
  }
  lzblock *bl = NULL;
  size_t nb = 0;
  if (!ck->err)
    ck->err = split_blocks(best.s, best.n, ck->start, 512, &bl, &nb);
  if (!ck->err && cfg.block_iters && nb > 1) {
    for (size_t k = 0; k < nb && !ck->err; k++) {
      symvec blk = {0};
      size_t ns = bl[k].sb - bl[k].sa;
      ck->err = optimize_range(ck->buf, s, &mc, (int32_t)bl[k].ba,
                               (int32_t)bl[k].bb, cfg.block_iters,
                               best.s + bl[k].sa, ns, cost, from, &blk);
      size_t sa = out.n;
      for (size_t i = 0; i < blk.n && !ck->err; i++)
        ck->err = sv_push(&out, blk.s[i].v, blk.s[i].d);
      bl[k].sa = sa;
      bl[k].sb = out.n;
      free(blk.s);
    }
    if (!ck->err) {
      free(best.s);
      best = out;
      out.s = NULL;
    }
  }
  free(out.s);
  free(seed.s);
  free(cost);
  free(from);
  free(mc.off);
  free(mc.m);
  free(mf.head);
  ck->syms = best;
  ck->blocks = bl;
  ck->nblocks = nb;
}

static void emit_syms(bitw *w, const lzsym *s, size_t a, size_t b,
                      const uint8_t *ll, const uint16_t *lc, const uint8_t *dl,
                      const uint16_t *dc) {
  for (size_t i = a; i < b; i++) {
    if (!s[i].d) {
      bw_put(w, lc[s[i].v], ll[s[i].v]);
    } else {
      int ls = len_sym_tab[s[i].v];
      bw_put(w, lc[257 + ls], ll[257 + ls]);
      if (len_xbits[ls]) bw_put(w, s[i].v - len_base[ls], len_xbits[ls]);
      int ds = dist_sym(s[i].d);
      bw_put(w, dc[ds], dl[ds]);
      if (dist_xbits[ds]) bw_put(w, s[i].d - dist_base[ds], dist_xbits[ds]);
    }
  }
  bw_put(w, lc[256], ll[256]);
}

static void emit_stored(bitw *w, const uint8_t *src, size_t a, size_t b,
                        int final) {
  do {
    size_t len = b - a > 65535 ? 65535 : b - a;
    int last = final && a + len == b;
    bw_put(w, (uint32_t)last, 1);
    bw_put(w, 0, 2);
    bw_align(w);
    uint8_t hdr[4] = {(uint8_t)len, (uint8_t)(len >> 8), (uint8_t)~len,
                      (uint8_t)(~len >> 8)};
    if (pd_buf_put(w->b, hdr, 4) || pd_buf_put(w->b, src + a, len))
      w->err = PD_ERR_NOMEM;
    a += len;
  } while (a < b);
}

static void emit_block(bitw *w, const uint8_t *src, const lzsym *s,
                       const lzblock *bk, int final) {
  histo h;
  memset(&h, 0, sizeof(h));
  histo_add(&h, s, bk->sa, bk->sb);
  uint8_t ll[288], dl[32], fll[288], fdl[32];
  dyn_header hd;
  dyn_lengths(&h, ll, dl);
  size_t dyn = 3 + build_header(ll, dl, &hd) + data_bits(&h, ll, dl);
  fixed_lengths(fll, fdl);
  size_t fix = 3 + data_bits(&h, fll, fdl);
  size_t nbytes = bk->bb - bk->ba;
  size_t stored = (nbytes + 5 * (nbytes / 65535 + 1)) * 8 + 7;
  uint16_t lc[288], dc[32];
  if (stored < dyn && stored < fix) {
    emit_stored(w, src, bk->ba, bk->bb, final);
  } else if (fix <= dyn) {
    bw_put(w, (uint32_t)final, 1);
    bw_put(w, 1, 2);
    huff_codes(fll, 288, lc);
    huff_codes(fdl, 32, dc);
    emit_syms(w, s, bk->sa, bk->sb, fll, lc, fdl, dc);
  } else {
    bw_put(w, (uint32_t)final, 1);
    bw_put(w, 2, 2);
    bw_put(w, (uint32_t)(hd.hlit - 257), 5);
    bw_put(w, (uint32_t)(hd.hdist - 1), 5);
    bw_put(w, (uint32_t)(hd.hclen - 4), 4);
    for (int i = 0; i < hd.hclen; i++) bw_put(w, hd.cll[clc_order[i]], 3);
    uint16_t cc[19];
    huff_codes(hd.cll, 19, cc);
    for (int i = 0; i < hd.rle.n; i++) {
      int c = hd.rle.syms[i];
      bw_put(w, cc[c], hd.cll[c]);
      if (c == 16) bw_put(w, hd.rle.xbits[i], 2);
      else if (c == 17) bw_put(w, hd.rle.xbits[i], 3);
      else if (c == 18) bw_put(w, hd.rle.xbits[i], 7);
    }
    huff_codes(ll, 288, lc);
    huff_codes(dl, 32, dc);
    emit_syms(w, s, bk->sa, bk->sb, ll, lc, dl, dc);
  }
}

int pd_deflate_mt(const uint8_t *src, size_t n, int effort, int zlib,
                  int threads, pd_buf *out) {
  pthread_once(&tab_once, tab_init);
  if (n > 0x7fff0000u) return PD_ERR_LIMIT;
  bitw w = {out, 0, 0, 0};
  if (zlib) {
    uint8_t h[2] = {0x78, 0xDA};
    if (pd_buf_put(out, h, 2)) return PD_ERR_NOMEM;
  }
  if (effort <= 0 || n == 0) {
    emit_stored(&w, src, 0, n, 1);
  } else {
    size_t csz = effort >= 7 ? ((size_t)1 << 19) : ((size_t)1 << 20);
    size_t nck = (n + csz - 1) / csz;
    chunk *ck = (chunk *)calloc(nck, sizeof(chunk));
    if (!ck) return PD_ERR_NOMEM;
    for (size_t i = 0; i < nck; i++) {
      ck[i].buf = src;
      ck[i].start = i * csz;
      ck[i].end = (i + 1) * csz < n ? (i + 1) * csz : n;
      ck[i].effort = effort;
    }
    pd_parallel_for((int)nck, threads, chunk_job, ck);
    int err = PD_OK;
    for (size_t i = 0; i < nck; i++)
      if (ck[i].err) err = ck[i].err;
    for (size_t i = 0; i < nck && !err; i++)
      for (size_t k = 0; k < ck[i].nblocks; k++)
        emit_block(&w, src, ck[i].syms.s, &ck[i].blocks[k],
                   i + 1 == nck && k + 1 == ck[i].nblocks);
    for (size_t i = 0; i < nck; i++) {
      free(ck[i].syms.s);
      free(ck[i].blocks);
    }
    free(ck);
    if (err) return err;
  }
  bw_align(&w);
  if (w.err) return w.err;
  if (zlib && pd_buf_be32(out, pd_adler32(1, src, n))) return PD_ERR_NOMEM;
  return PD_OK;
}

int pd_deflate(const uint8_t *src, size_t n, int effort, int zlib,
               pd_buf *out) {
  return pd_deflate_mt(src, n, effort, zlib, 1, out);
}

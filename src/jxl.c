#include "jxl.h"

void jx_br_init(jx_br *br, const uint8_t *d, size_t n) {
  br->start = br->p = d;
  br->end = d + n;
  br->buf = 0;
  br->nb = 0;
  br->over = 0;
}

void jx_refill(jx_br *br) {
  if (br->end - br->p >= 8) {
    uint64_t v;
    memcpy(&v, br->p, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    v = __builtin_bswap64(v);
#endif
    br->buf |= v << br->nb;
    br->p += (63 - br->nb) >> 3;
    br->nb |= 56;
    return;
  }
  while (br->nb <= 56) {
    if (br->p < br->end) {
      br->buf |= (uint64_t)*br->p++ << br->nb;
    } else {
      br->over++;
    }
    br->nb += 8;
  }
}

size_t jx_br_pos(const jx_br *br) {
  return ((size_t)(br->p - br->start) + br->over) * 8 - (size_t)br->nb;
}

int jx_br_bad(const jx_br *br) {
  return jx_br_pos(br) > (size_t)(br->end - br->start) * 8;
}

uint32_t jx_u32(jx_br *br, const uint32_t *d) {
  uint32_t s = jx_bits(br, 2);
  uint32_t v = d[s];
  if (v >> 31) {
    int n = (int)((v >> 24) & 63);
    return (v & 0xFFFFFF) + jx_bits(br, n);
  }
  return v;
}

uint64_t jx_u64(jx_br *br) {
  uint32_t s = jx_bits(br, 2);
  if (s == 0) return 0;
  if (s == 1) return 1 + jx_bits(br, 4);
  if (s == 2) return 17 + jx_bits(br, 8);
  uint64_t v = jx_bits(br, 12);
  int shift = 12;
  while (jx_bits(br, 1)) {
    if (shift == 60) {
      v |= (uint64_t)jx_bits(br, 4) << shift;
      break;
    }
    v |= (uint64_t)jx_bits(br, 8) << shift;
    shift += 8;
  }
  return v;
}

float jx_f16(jx_br *br, int *err) {
  uint32_t v = jx_bits(br, 16);
  uint32_t e = (v >> 10) & 31, m = v & 1023;
  if (e == 31) {
    *err = 1;
    return 0;
  }
  float f;
  if (e == 0) {
    f = (float)m * (1.0f / 16777216.0f);
  } else {
    f = (float)(m + 1024);
    int s = (int)e - 25;
    while (s > 0) f *= 2, s--;
    while (s < 0) f *= 0.5f, s++;
  }
  return (v >> 15) ? -f : f;
}

uint32_t jx_enum(jx_br *br) {
  static const uint32_t d[4] = {0, 1, JX_BO(4, 2), JX_BO(6, 18)};
  return jx_u32(br, d);
}

void jx_zpad(jx_br *br) {
  int r = (int)(jx_br_pos(br) & 7);
  if (r) jx_bits(br, 8 - r);
}

/* ---- entropy coding ---- */

static int read_hcfg(jx_br *br, int log_alpha, jx_hcfg *c) {
  c->split = (uint8_t)jx_bits(br, jx_ceillog2((uint32_t)log_alpha + 1));
  c->msb = c->lsb = 0;
  if (c->split > log_alpha) return PD_ERR_CORRUPT;
  if (c->split != log_alpha) {
    c->msb = (uint8_t)jx_bits(br, jx_ceillog2(c->split + 1u));
    if (c->msb > c->split) return PD_ERR_CORRUPT;
    c->lsb = (uint8_t)jx_bits(br, jx_ceillog2(c->split - c->msb + 1u));
    if (c->msb + c->lsb > c->split) return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

static uint32_t read_u8(jx_br *br) {
  if (!jx_bits(br, 1)) return 0;
  int n = (int)jx_bits(br, 3);
  return (1u << n) + jx_bits(br, n);
}

static int read_ans_dist(jx_br *br, int log_alpha, uint16_t *D) {
  uint32_t asz = 1u << log_alpha;
  memset(D, 0, asz * sizeof(*D));
  if (jx_bits(br, 1)) {
    if (jx_bits(br, 1)) {
      uint32_t a = read_u8(br), b = read_u8(br);
      if (a >= asz || b >= asz || a == b) return PD_ERR_CORRUPT;
      uint32_t p = jx_bits(br, 12);
      D[a] = (uint16_t)p;
      D[b] = (uint16_t)(4096 - p);
    } else {
      uint32_t a = read_u8(br);
      if (a >= asz) return PD_ERR_CORRUPT;
      D[a] = 4096;
    }
    return PD_OK;
  }
  if (jx_bits(br, 1)) {
    uint32_t n = read_u8(br) + 1;
    if (n > asz) return PD_ERR_CORRUPT;
    for (uint32_t i = 0; i < n; i++)
      D[i] = (uint16_t)(4096 / n + (i < 4096 % n));
    return PD_OK;
  }
  int len = 0;
  while (len < 3 && jx_bits(br, 1)) len++;
  int shift = (int)jx_bits(br, len) + (1 << len) - 1;
  if (shift > 13) return PD_ERR_CORRUPT;
  uint32_t n = read_u8(br) + 3;
  if (n > asz) return PD_ERR_CORRUPT;
  /* spec table: codes are stored bit-reversed, as read LSB first */
  static const uint8_t lc_len[14] = {5, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 6, 7, 7};
  static const uint8_t lc_code[14] = {17, 11, 15, 3,  9, 7, 4,
                                      2,  5,  6,  0, 33, 1, 65};
  int logc[256], rep[256];
  int omit_log = -1, omit = -1;
  memset(rep, 0, sizeof(rep));
  for (uint32_t i = 0; i < n; i++) {
    uint32_t pk = jx_peek(br, 7);
    int s = 0;
    while (s < 13 && (pk & ((1u << lc_len[s]) - 1)) != lc_code[s]) s++;
    jx_skip(br, lc_len[s]);
    logc[i] = s;
    if (s == 13) {
      uint32_t r = read_u8(br) + 4;
      if (i + r > n) return PD_ERR_CORRUPT;
      rep[i] = (int)r;
      for (uint32_t k = 1; k < r; k++) logc[i + k] = -1;
      i += r - 1;
      continue;
    }
    if (s > omit_log) {
      omit_log = s;
      omit = (int)i;
    }
  }
  if (omit < 0 || ((uint32_t)omit + 1 < n && logc[omit + 1] == 13))
    return PD_ERR_CORRUPT;
  int total = 0;
  for (uint32_t i = 0; i < n; i++) {
    if (rep[i]) {
      int prev = i ? D[i - 1] : 0;
      for (int k = 0; k < rep[i]; k++) D[i + k] = (uint16_t)prev;
      total += prev * rep[i];
      i += (uint32_t)rep[i] - 1;
      continue;
    }
    int c = logc[i];
    if ((int)i == omit || c == 0) continue;
    int v;
    if (c == 1) {
      v = 1;
    } else {
      int lc = c - 1;
      int bc = shift - ((12 - lc) >> 1);
      if (bc > lc) bc = lc;
      if (bc < 0) bc = 0;
      v = (1 << lc) + ((int)jx_bits(br, bc) << (lc - bc));
    }
    if (v > 4096) return PD_ERR_CORRUPT;
    D[i] = (uint16_t)v;
    total += v;
  }
  if (total >= 4096) return PD_ERR_CORRUPT;
  D[omit] = (uint16_t)(4096 - total);
  return PD_OK;
}

static void build_alias(const uint16_t *D, int log_alpha, jx_alias *a) {
  uint32_t tsz = 1u << log_alpha, esz = 4096u >> log_alpha;
  for (uint32_t s = 0; s < tsz; s++) {
    if (D[s] == 4096) {
      for (uint32_t i = 0; i < tsz; i++) {
        a[i].cut = 0;
        a[i].right = (uint16_t)s;
        a[i].off = (uint16_t)(esz * i);
      }
      return;
    }
  }
  uint32_t cut[256], under[256], over[256];
  uint32_t nu = 0, no = 0;
  for (uint32_t i = 0; i < tsz; i++) {
    cut[i] = D[i];
    a[i].right = (uint16_t)i;
    a[i].off = 0;
    if (cut[i] > esz) over[no++] = i;
    else if (cut[i] < esz) under[nu++] = i;
  }
  while (no && nu) {
    uint32_t o = over[--no], u = under[--nu];
    uint32_t by = esz - cut[u];
    cut[o] -= by;
    a[u].right = (uint16_t)o;
    a[u].off = (uint16_t)cut[o];
    if (cut[o] < esz) under[nu++] = o;
    else if (cut[o] > esz) over[no++] = o;
  }
  for (uint32_t i = 0; i < tsz; i++) {
    a[i].cut = (uint16_t)(cut[i] >= esz ? esz : cut[i]);
    if (cut[i] >= esz) a[i].right = (uint16_t)i;
  }
}

#define HROOT 10

static int huff_build(jx_huff *h, const uint8_t *len, uint32_t n) {
  uint32_t cnt[16] = {0}, nz = 0, last = 0;
  for (uint32_t i = 0; i < n; i++)
    if (len[i]) {
      cnt[len[i]]++;
      nz++;
      last = i;
    }
  memset(h, 0, sizeof(*h));
  if (nz == 0) return PD_ERR_CORRUPT;
  if (nz == 1) {
    h->single = (int)last + 1;
    return PD_OK;
  }
  uint32_t code = 0, off = 0;
  for (int l = 1; l < 16; l++) {
    code = (code + (l > 1 ? cnt[l - 1] : 0)) << (l > 1);
    h->first[l] = (uint16_t)code;
    h->count[l] = (uint16_t)cnt[l];
    h->offs[l] = (uint16_t)off;
    off += cnt[l];
  }
  /* Kraft check: codes must exactly fill the space */
  uint64_t space = 0;
  for (int l = 1; l < 16; l++) space += (uint64_t)cnt[l] << (15 - l);
  if (space != 32768) return PD_ERR_CORRUPT;
  h->syms = (uint16_t *)malloc(nz * sizeof(uint16_t));
  h->tab = (uint16_t *)calloc(1u << HROOT, sizeof(uint16_t));
  if (!h->syms || !h->tab) return PD_ERR_NOMEM;
  uint32_t next[16];
  for (int l = 1; l < 16; l++) next[l] = h->offs[l];
  for (uint32_t i = 0; i < n; i++)
    if (len[i]) h->syms[next[len[i]]++] = (uint16_t)i;
  for (int l = 1; l <= HROOT; l++) {
    for (uint32_t k = 0; k < cnt[l]; k++) {
      uint32_t c = h->first[l] + k, r = 0;
      for (int b = 0; b < l; b++) r |= ((c >> b) & 1) << (l - 1 - b);
      uint16_t e = (uint16_t)(h->syms[h->offs[l] + k] << 4 | l);
      for (uint32_t j = r; j < (1u << HROOT); j += 1u << l) h->tab[j] = e;
    }
  }
  h->root = 1;
  return PD_OK;
}

static uint32_t huff_sym(const jx_huff *h, jx_br *br) {
  if (h->single) return (uint32_t)h->single - 1;
  uint32_t pk = jx_peek(br, 15);
  uint16_t e = h->tab[pk & ((1u << HROOT) - 1)];
  if (e & 15) {
    jx_skip(br, e & 15);
    return e >> 4;
  }
  uint32_t code = 0;
  for (int l = 1; l < 16; l++) {
    code = code << 1 | ((pk >> (l - 1)) & 1);
    if (code - h->first[l] < h->count[l]) {
      jx_skip(br, l);
      return h->syms[h->offs[l] + code - h->first[l]];
    }
  }
  jx_skip(br, 15);
  return 0;
}

static void huff_free(jx_huff *h) {
  free(h->tab);
  free(h->syms);
}

static int read_prefix(jx_br *br, uint32_t asz, jx_huff *h) {
  memset(h, 0, sizeof(*h));
  if (asz == 1) {
    h->single = 1;
    return PD_OK;
  }
  uint8_t *len = (uint8_t *)calloc(asz, 1);
  if (!len) return PD_ERR_NOMEM;
  int err = PD_OK;
  uint32_t hskip = jx_bits(br, 2);
  if (hskip == 1) {
    int abits = jx_ceillog2(asz);
    uint32_t ns = jx_bits(br, 2) + 1, s[4];
    for (uint32_t i = 0; i < ns; i++) {
      s[i] = jx_bits(br, abits);
      if (s[i] >= asz) err = PD_ERR_CORRUPT;
    }
    for (uint32_t i = 0; i < ns; i++)
      for (uint32_t j = i + 1; j < ns; j++)
        if (s[i] == s[j]) err = PD_ERR_CORRUPT;
    if (err) goto done;
    if (ns == 1) {
      h->single = (int)s[0] + 1;
      goto done;
    }
    if (ns == 2) {
      len[s[0]] = len[s[1]] = 1;
    } else if (ns == 3) {
      len[s[0]] = 1;
      len[s[1]] = len[s[2]] = 2;
    } else if (jx_bits(br, 1)) {
      len[s[0]] = 1;
      len[s[1]] = 2;
      len[s[2]] = len[s[3]] = 3;
    } else {
      len[s[0]] = len[s[1]] = len[s[2]] = len[s[3]] = 2;
    }
    err = huff_build(h, len, asz);
    goto done;
  }
  static const uint8_t order[18] = {1, 2, 3, 4,  0,  5,  17, 6,  16,
                                    7, 8, 9, 10, 11, 12, 13, 14, 15};
  static const uint8_t plen[16] = {2, 2, 2, 3, 2, 2, 2, 4,
                                   2, 2, 2, 3, 2, 2, 2, 4};
  static const uint8_t pval[16] = {0, 4, 3, 2, 0, 4, 3, 1,
                                   0, 4, 3, 2, 0, 4, 3, 5};
  uint8_t cl[18] = {0};
  int space = 32, nc = 0;
  for (uint32_t i = hskip; i < 18 && space > 0; i++) {
    uint32_t pk = jx_peek(br, 4);
    jx_skip(br, plen[pk]);
    uint8_t v = pval[pk];
    cl[order[i]] = v;
    if (v) {
      space -= 32 >> v;
      nc++;
    }
  }
  if (nc != 1 && space != 0) {
    err = PD_ERR_CORRUPT;
    goto done;
  }
  jx_huff ch;
  err = huff_build(&ch, cl, 18);
  if (err) {
    huff_free(&ch);
    goto done;
  }
  uint32_t sym = 0, prev = 8, rep = 0, rep_len = 0;
  int sp = 32768;
  while (sym < asz && sp > 0) {
    if (jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      break;
    }
    uint32_t p = huff_sym(&ch, br);
    if (p < 16) {
      len[sym++] = (uint8_t)p;
      if (p) {
        prev = p;
        sp -= 32768 >> p;
      }
      rep = 0;
      continue;
    }
    uint32_t eb = p == 16 ? 2 : 3, nl = p == 16 ? prev : 0;
    if (rep_len != nl) {
      rep = 0;
      rep_len = nl;
    }
    uint32_t old = rep;
    if (rep > 0) rep = (rep - 2) << eb;
    rep += jx_bits(br, (int)eb) + 3;
    uint32_t delta = rep - old;
    if (sym + delta > asz) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (uint32_t k = 0; k < delta; k++) len[sym++] = (uint8_t)rep_len;
    if (rep_len) sp -= (int)delta * (32768 >> rep_len);
  }
  huff_free(&ch);
  if (!err && sp != 0) err = PD_ERR_CORRUPT;
  if (!err) err = huff_build(h, len, asz);
done:
  free(len);
  return err;
}

int jx_ctx_map_read(jx_br *br, uint32_t n, uint8_t *map, uint32_t *ncl,
                    int nested) {
  int err = PD_OK;
  if (jx_bits(br, 1)) {
    int b = (int)jx_bits(br, 2);
    for (uint32_t i = 0; i < n; i++) map[i] = (uint8_t)jx_bits(br, b);
  } else {
    int mtf = (int)jx_bits(br, 1);
    jx_code c;
    jx_dec d;
    err = jx_code_read(br, 1, &c, nested + 1);
    if (err) return err;
    err = jx_dec_init(&d, &c, br);
    for (uint32_t i = 0; i < n && !err; i++) {
      uint32_t v = jx_dec_uint(&d, br, 0);
      if (v > 255 || d.err) err = PD_ERR_CORRUPT;
      map[i] = (uint8_t)v;
    }
    if (!err) err = jx_dec_end(&d);
    jx_dec_free(&d);
    jx_code_free(&c);
    if (err) return err;
    if (mtf) {
      uint8_t m[256];
      for (int i = 0; i < 256; i++) m[i] = (uint8_t)i;
      for (uint32_t i = 0; i < n; i++) {
        uint8_t idx = map[i], v = m[idx];
        map[i] = v;
        memmove(m + 1, m, idx);
        m[0] = v;
      }
    }
  }
  uint32_t mx = 0;
  for (uint32_t i = 0; i < n; i++)
    if (map[i] > mx) mx = map[i];
  *ncl = mx + 1;
  if (*ncl > n) return PD_ERR_CORRUPT;
  return err;
}

void jx_code_free(jx_code *c) {
  free(c->map);
  free(c->cfg);
  free(c->freq);
  free(c->alias);
  if (c->huff)
    for (uint32_t i = 0; i < c->nclust; i++) huff_free(&c->huff[i]);
  free(c->huff);
  memset(c, 0, sizeof(*c));
}

int jx_code_read(jx_br *br, uint32_t nctx, jx_code *c, int nested) {
  memset(c, 0, sizeof(*c));
  static const uint32_t dms[4] = {224, 512, 4096, JX_BO(15, 8)};
  static const uint32_t dml[4] = {3, 4, JX_BO(2, 5), JX_BO(8, 9)};
  int err;
  c->lz = (int)jx_bits(br, 1);
  if (c->lz) {
    if (nested > 2) return PD_ERR_CORRUPT;
    c->lz_min_sym = jx_u32(br, dms);
    c->lz_min_len = jx_u32(br, dml);
    if ((err = read_hcfg(br, 8, &c->lz_cfg))) return err;
    nctx++;
  }
  c->nctx = nctx;
  c->map = (uint8_t *)calloc(nctx, 1);
  if (!c->map) return PD_ERR_NOMEM;
  c->nclust = 1;
  if (nctx > 1 &&
      (err = jx_ctx_map_read(br, nctx, c->map, &c->nclust, nested)))
    goto fail;
  c->prefix = (int)jx_bits(br, 1);
  c->log_alpha = c->prefix ? 15 : 5 + (int)jx_bits(br, 2);
  c->cfg = (jx_hcfg *)calloc(c->nclust, sizeof(jx_hcfg));
  if (!c->cfg) goto nomem;
  for (uint32_t i = 0; i < c->nclust; i++)
    if ((err = read_hcfg(br, c->log_alpha, &c->cfg[i]))) goto fail;
  if (c->prefix) {
    uint32_t cnt[256];
    for (uint32_t i = 0; i < c->nclust; i++) {
      cnt[i] = 1;
      if (jx_bits(br, 1)) {
        int n = (int)jx_bits(br, 4);
        cnt[i] = 1 + (1u << n) + jx_bits(br, n);
        if (cnt[i] > (1u << 15)) {
          err = PD_ERR_CORRUPT;
          goto fail;
        }
      }
    }
    c->huff = (jx_huff *)calloc(c->nclust, sizeof(jx_huff));
    if (!c->huff) goto nomem;
    for (uint32_t i = 0; i < c->nclust; i++) {
      if ((err = read_prefix(br, cnt[i], &c->huff[i]))) goto fail;
      if (jx_br_bad(br)) {
        err = PD_ERR_CORRUPT;
        goto fail;
      }
    }
  } else {
    uint32_t tsz = 1u << c->log_alpha;
    c->freq = (uint16_t *)malloc(c->nclust * tsz * sizeof(uint16_t));
    c->alias = (jx_alias *)malloc(c->nclust * tsz * sizeof(jx_alias));
    if (!c->freq || !c->alias) goto nomem;
    for (uint32_t i = 0; i < c->nclust; i++) {
      if ((err = read_ans_dist(br, c->log_alpha, c->freq + i * tsz)))
        goto fail;
      if (jx_br_bad(br)) {
        err = PD_ERR_CORRUPT;
        goto fail;
      }
      build_alias(c->freq + i * tsz, c->log_alpha, c->alias + i * tsz);
    }
  }
  return PD_OK;
nomem:
  err = PD_ERR_NOMEM;
fail:
  jx_code_free(c);
  return err;
}

int jx_dec_init(jx_dec *d, const jx_code *c, jx_br *br) {
  memset(d, 0, sizeof(*d));
  d->c = c;
  if (!c->prefix) d->state = jx_bits(br, 32);
  if (c->lz) {
    d->win = (uint32_t *)calloc(1u << 20, sizeof(uint32_t));
    if (!d->win) return PD_ERR_NOMEM;
  }
  return PD_OK;
}

void jx_dec_free(jx_dec *d) {
  free(d->win);
  d->win = NULL;
}

int jx_dec_end(jx_dec *d) {
  if (d->err) return PD_ERR_CORRUPT;
  if (!d->c->prefix && d->state != 0x130000) return PD_ERR_CORRUPT;
  return PD_OK;
}

PD_INLINE uint32_t dec_sym(jx_dec *d, jx_br *br, uint32_t cl) {
  const jx_code *c = d->c;
  if (c->prefix) return huff_sym(&c->huff[cl], br);
  uint32_t st = d->state, x = st & 0xFFF;
  int le = 12 - c->log_alpha;
  const jx_alias *a = c->alias + (cl << c->log_alpha) + (x >> le);
  uint32_t pos = x & ((1u << le) - 1), sym, off;
  if (pos < a->cut) {
    sym = x >> le;
    off = pos;
  } else {
    sym = a->right;
    off = a->off + pos - a->cut;
  }
  st = c->freq[(cl << c->log_alpha) + sym] * (st >> 12) + off;
  if (st < (1u << 16)) st = st << 16 | jx_bits(br, 16);
  d->state = st;
  return sym;
}

PD_INLINE uint32_t hybrid(jx_dec *d, jx_br *br, const jx_hcfg *h,
                          uint32_t t) {
  uint32_t sp = 1u << h->split;
  if (t < sp) return t;
  uint32_t ml = (uint32_t)h->msb + h->lsb;
  uint32_t nb = h->split - ml + ((t - sp) >> ml);
  if (nb + h->msb + h->lsb > 31) {
    d->err = 1;
    return 0;
  }
  uint32_t low = t & ((1u << h->lsb) - 1);
  t >>= h->lsb;
  uint32_t high = (t & ((1u << h->msb) - 1)) | (1u << h->msb);
  return (((high << nb) | jx_bits(br, (int)nb)) << h->lsb) | low;
}

static const uint8_t special_dist[120] = {
    0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a, 0x26, 0x2a,
    0x38, 0x05, 0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a, 0x25, 0x2b, 0x48, 0x04,
    0x47, 0x49, 0x14, 0x1c, 0x35, 0x3b, 0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45,
    0x4b, 0x34, 0x3c, 0x03, 0x57, 0x59, 0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d,
    0x44, 0x4c, 0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02, 0x67, 0x69, 0x12, 0x1e,
    0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b, 0x32, 0x3e,
    0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f, 0x64, 0x6c, 0x42, 0x4e,
    0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b, 0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e,
    0x00, 0x74, 0x7c, 0x41, 0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d,
    0x51, 0x5f, 0x40, 0x72, 0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70};

PD_INLINE uint32_t dec_plain(jx_dec *d, jx_br *br, uint32_t ctx) {
  uint32_t cl = d->c->map[ctx];
  return hybrid(d, br, &d->c->cfg[cl], dec_sym(d, br, cl));
}

uint32_t jx_dec_uint(jx_dec *d, jx_br *br, uint32_t ctx) {
  const jx_code *c = d->c;
  if (!c->lz) return dec_plain(d, br, ctx);
  if (d->ncopy) {
    uint32_t r = d->win[d->copy_pos++ & 0xFFFFF];
    d->ncopy--;
    d->win[d->ndec++ & 0xFFFFF] = r;
    return r;
  }
  uint32_t cl = c->map[ctx];
  uint32_t t = dec_sym(d, br, cl);
  if (t >= c->lz_min_sym) {
    uint32_t n = hybrid(d, br, &c->lz_cfg, t - c->lz_min_sym) + c->lz_min_len;
    uint32_t dcl = c->map[c->nctx - 1];
    uint32_t dist = hybrid(d, br, &c->cfg[dcl], dec_sym(d, br, dcl));
    if (d->dist_mult == 0) {
      dist++;
    } else if (dist < 120) {
      int v = special_dist[dist];
      int64_t dd = (8 - (v & 15)) + (int64_t)d->dist_mult * (v >> 4);
      dist = dd < 1 ? 1 : (uint32_t)(dd > (1 << 20) ? (1 << 20) : dd);
    } else {
      dist -= 119;
    }
    if (dist > (1u << 20)) dist = 1u << 20;
    if (dist > d->ndec) dist = d->ndec;
    if (n > (1u << 28)) {
      d->err = 1;
      return 0;
    }
    d->copy_pos = d->ndec - dist;
    d->ncopy = n;
    return jx_dec_uint(d, br, ctx);
  }
  uint32_t r = hybrid(d, br, &c->cfg[cl], t);
  d->win[d->ndec++ & 0xFFFFF] = r;
  return r;
}

static uint32_t perm_ctx(uint32_t x) {
  uint32_t c = (uint32_t)jx_ceillog2(x + 1);
  return c < 7 ? c : 7;
}

int jx_perm_dec(jx_dec *d, jx_br *br, uint32_t size, uint32_t skip,
                uint32_t *perm) {
  int err = PD_OK;
  uint32_t end = jx_dec_uint(d, br, perm_ctx(size));
  if (end > size - skip) return PD_ERR_CORRUPT;
  uint32_t *lehmer = (uint32_t *)calloc(size ? size : 1, sizeof(uint32_t));
  uint32_t *tmp = (uint32_t *)malloc((size ? size : 1) * sizeof(uint32_t));
  if (!lehmer || !tmp) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  uint32_t prev = 0;
  for (uint32_t i = skip; i < skip + end; i++) {
    lehmer[i] = jx_dec_uint(d, br, perm_ctx(prev));
    prev = lehmer[i];
    if (lehmer[i] >= size - i || d->err || jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      goto out;
    }
  }
  for (uint32_t i = 0; i < size; i++) tmp[i] = i;
  for (uint32_t i = 0, left = size; i < size; i++, left--) {
    uint32_t k = lehmer[i];
    perm[i] = tmp[k];
    memmove(tmp + k, tmp + k + 1, (left - k - 1) * sizeof(uint32_t));
  }
out:
  free(lehmer);
  free(tmp);
  return err;
}

int jx_read_perm(jx_br *br, uint32_t size, uint32_t skip, uint32_t *perm) {
  jx_code c;
  jx_dec d;
  int err = jx_code_read(br, 8, &c, 0);
  if (err) return err;
  if (!(err = jx_dec_init(&d, &c, br))) {
    err = jx_perm_dec(&d, br, size, skip, perm);
    if (!err) err = jx_dec_end(&d);
  }
  jx_dec_free(&d);
  jx_code_free(&c);
  return err;
}

/* ---- modular ---- */

void jx_tree_free(jx_tree *t) {
  free(t->n);
  memset(t, 0, sizeof(*t));
}

int jx_tree_read(jx_br *br, jx_tree *t, jx_code *c, size_t limit) {
  jx_code tc;
  jx_dec d;
  memset(t, 0, sizeof(*t));
  memset(c, 0, sizeof(*c));
  int err = jx_code_read(br, 6, &tc, 0);
  if (err) return err;
  if ((err = jx_dec_init(&d, &tc, br))) goto out;
  size_t cap = 64, todo = 1;
  t->n = (jx_node *)malloc(cap * sizeof(jx_node));
  if (!t->n) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  while (todo > 0) {
    if (t->nn >= limit || jx_br_bad(br) || d.err) {
      err = PD_ERR_CORRUPT;
      goto out;
    }
    if (t->nn == cap) {
      cap *= 2;
      jx_node *nn = (jx_node *)realloc(t->n, cap * sizeof(jx_node));
      if (!nn) {
        err = PD_ERR_NOMEM;
        goto out;
      }
      t->n = nn;
    }
    todo--;
    jx_node *n = &t->n[t->nn];
    uint32_t p = jx_dec_uint(&d, br, 1);
    if (p > 256) {
      err = PD_ERR_CORRUPT;
      goto out;
    }
    if (p == 0) {
      uint32_t pred = jx_dec_uint(&d, br, 2);
      int32_t off = jx_unpack_signed(jx_dec_uint(&d, br, 3));
      uint32_t ml = jx_dec_uint(&d, br, 4);
      if (pred > 13 || ml >= 31) {
        err = PD_ERR_CORRUPT;
        goto out;
      }
      uint32_t mb = jx_dec_uint(&d, br, 5);
      if (mb >= (1u << (31 - ml)) - 1) {
        err = PD_ERR_CORRUPT;
        goto out;
      }
      n->prop = -1;
      n->val = 0;
      n->a = t->nleaf++;
      n->b = pred;
      n->off = off;
      n->mul = (int32_t)((mb + 1) << ml);
    } else {
      n->prop = (int32_t)p - 1;
      n->val = jx_unpack_signed(jx_dec_uint(&d, br, 0));
      n->a = (uint32_t)(t->nn + todo + 1);
      n->b = n->a + 1;
      n->off = 0;
      n->mul = 1;
      todo += 2;
    }
    t->nn++;
  }
  if ((err = jx_dec_end(&d))) goto out;
  err = jx_code_read(br, t->nleaf, c, 0);
out:
  jx_dec_free(&d);
  jx_code_free(&tc);
  if (err) jx_tree_free(t);
  return err;
}

void jx_mimg_free(jx_mimg *m) {
  if (m->ch)
    for (uint32_t i = 0; i < m->nch; i++) free(m->ch[i].p);
  free(m->ch);
  if (m->xf)
    for (uint32_t i = 0; i < m->nxf; i++) free(m->xf[i].sq);
  free(m->xf);
  memset(m, 0, sizeof(*m));
}

static int ch_insert(jx_mimg *m, uint32_t at, jx_chan c) {
  if (m->nch >= 65536) return PD_ERR_LIMIT;
  jx_chan *n = (jx_chan *)realloc(m->ch, (m->nch + 1) * sizeof(jx_chan));
  if (!n) return PD_ERR_NOMEM;
  m->ch = n;
  memmove(n + at + 1, n + at, (m->nch - at) * sizeof(jx_chan));
  n[at] = c;
  m->nch++;
  return PD_OK;
}

static void ch_erase(jx_mimg *m, uint32_t at, uint32_t cnt) {
  for (uint32_t i = 0; i < cnt; i++) free(m->ch[at + i].p);
  memmove(m->ch + at, m->ch + at + cnt,
          (m->nch - at - cnt) * sizeof(jx_chan));
  m->nch -= cnt;
}

static void default_squeeze(jx_mimg *m, jx_xf *x) {
  struct jx_sq buf[128];
  uint32_t n = 0, nm = m->nmeta;
  uint32_t nc = m->nch - nm;
  uint32_t w = m->ch[nm].w, h = m->ch[nm].h;
  if (nc > 2 && m->ch[nm + 1].w == w && m->ch[nm + 1].h == h) {
    buf[n++] = (struct jx_sq){1, 0, nm + 1, 2};
    buf[n++] = (struct jx_sq){0, 0, nm + 1, 2};
  }
  if (w <= h && h > 8) {
    buf[n++] = (struct jx_sq){0, 1, nm, nc};
    h = (h + 1) / 2;
  }
  while (w > 8 || h > 8) {
    if (w > 8) {
      buf[n++] = (struct jx_sq){1, 1, nm, nc};
      w = (w + 1) / 2;
    }
    if (h > 8) {
      buf[n++] = (struct jx_sq){0, 1, nm, nc};
      h = (h + 1) / 2;
    }
  }
  x->sq = (struct jx_sq *)malloc((n ? n : 1) * sizeof(struct jx_sq));
  if (x->sq) {
    memcpy(x->sq, buf, n * sizeof(struct jx_sq));
    x->nsq = n;
  }
}

static int meta_apply(jx_mimg *m, jx_xf *x) {
  int err;
  if (x->id == 0) {
    if (x->begin + 3 > m->nch || x->begin + 3 < x->begin)
      return PD_ERR_CORRUPT;
    for (int k = 1; k < 3; k++) {
      const jx_chan *a = &m->ch[x->begin], *b = &m->ch[x->begin + k];
      if (a->w != b->w || a->h != b->h || a->hs != b->hs || a->vs != b->vs)
        return PD_ERR_CORRUPT;
    }
    return PD_OK;
  }
  if (x->id == 1) {
    uint32_t b = x->begin, e = b + x->num;
    if (e > m->nch || e < b || !x->num) return PD_ERR_CORRUPT;
    for (uint32_t k = b + 1; k < e; k++) {
      const jx_chan *a = &m->ch[b], *c = &m->ch[k];
      if (a->w != c->w || a->h != c->h || a->hs != c->hs || a->vs != c->vs)
        return PD_ERR_CORRUPT;
    }
    if (b < m->nmeta) {
      if (e > m->nmeta) return PD_ERR_CORRUPT;
      m->nmeta -= x->num - 1;
    }
    ch_erase(m, b + 1, x->num - 1);
    jx_chan pc = {x->ncol, x->num, -1, -1, NULL};
    if ((err = ch_insert(m, 0, pc))) return err;
    m->nmeta++;
    return PD_OK;
  }
  if (x->nsq == 0) {
    if (m->nmeta >= m->nch) return PD_ERR_CORRUPT;
    default_squeeze(m, x);
    if (!x->sq) return PD_ERR_NOMEM;
  }
  for (uint32_t s = 0; s < x->nsq; s++) {
    struct jx_sq *q = &x->sq[s];
    uint32_t b = q->begin, e = b + q->num - 1;
    if (e >= m->nch || e < b) return PD_ERR_CORRUPT;
    if (b < m->nmeta) {
      if (e >= m->nmeta || !q->inplace) return PD_ERR_CORRUPT;
      m->nmeta += q->num;
    }
    uint32_t r = q->inplace ? e + 1 : m->nch;
    for (uint32_t c = b; c <= e; c++) {
      jx_chan *ch = &m->ch[c];
      uint32_t w = ch->w, h = ch->h;
      if (!w || !h || ch->hs > 30 || ch->vs > 30) return PD_ERR_CORRUPT;
      if (q->hor) {
        ch->w = (w + 1) / 2;
        if (ch->hs >= 0) ch->hs++;
        w -= ch->w;
      } else {
        ch->h = (h + 1) / 2;
        if (ch->vs >= 0) ch->vs++;
        h -= ch->h;
      }
      jx_chan rc = {w, h, ch->hs, ch->vs, NULL};
      if ((err = ch_insert(m, r + (c - b), rc))) return err;
    }
  }
  return PD_OK;
}

static int read_header(jx_br *br, jx_mimg *m, int *use_global) {
  static const uint32_t dnt[4] = {0, 1, JX_BO(4, 2), JX_BO(8, 18)};
  static const uint32_t dbc[4] = {JX_BO(3, 0), JX_BO(6, 8), JX_BO(10, 72),
                                  JX_BO(13, 1096)};
  static const uint32_t drct[4] = {6, JX_BO(2, 0), JX_BO(4, 2),
                                   JX_BO(6, 10)};
  static const uint32_t dnc[4] = {1, 3, 4, JX_BO(13, 1)};
  static const uint32_t dcol[4] = {JX_BO(8, 0), JX_BO(10, 256),
                                   JX_BO(12, 1280), JX_BO(16, 5376)};
  static const uint32_t ddel[4] = {0, JX_BO(8, 1), JX_BO(10, 257),
                                   JX_BO(16, 1281)};
  static const uint32_t dns[4] = {0, JX_BO(4, 1), JX_BO(6, 9), JX_BO(8, 41)};
  static const uint32_t dsn[4] = {1, 2, 3, JX_BO(4, 4)};
  *use_global = (int)jx_bits(br, 1);
  jx_wph *wp = &m->wp;
  if (jx_bits(br, 1)) {
    *wp = (jx_wph){16, 10, {7, 7, 7, 0, 0}, {13, 12, 12, 12}};
  } else {
    wp->p1 = jx_bits(br, 5);
    wp->p2 = jx_bits(br, 5);
    for (int i = 0; i < 5; i++) wp->p3[i] = jx_bits(br, 5);
    for (int i = 0; i < 4; i++) wp->w[i] = jx_bits(br, 4);
  }
  uint32_t nxf = jx_u32(br, dnt);
  if (nxf > 512) return PD_ERR_CORRUPT;
  m->xf = (jx_xf *)calloc(nxf ? nxf : 1, sizeof(jx_xf));
  if (!m->xf) return PD_ERR_NOMEM;
  for (uint32_t i = 0; i < nxf; i++) {
    jx_xf *x = &m->xf[i];
    m->nxf = i + 1;
    x->id = (uint8_t)jx_bits(br, 2);
    if (x->id == 3) return PD_ERR_CORRUPT;
    if (x->id < 2) x->begin = jx_u32(br, dbc);
    if (x->id == 0) {
      x->rct = jx_u32(br, drct);
      if (x->rct >= 42) return PD_ERR_CORRUPT;
    } else if (x->id == 1) {
      x->num = jx_u32(br, dnc);
      x->ncol = jx_u32(br, dcol);
      x->ndelta = jx_u32(br, ddel);
      x->pred = jx_bits(br, 4);
      if (x->pred > 13) return PD_ERR_CORRUPT;
    } else {
      x->nsq = jx_u32(br, dns);
      if (x->nsq) {
        x->sq = (struct jx_sq *)calloc(x->nsq, sizeof(struct jx_sq));
        if (!x->sq) return PD_ERR_NOMEM;
      }
      for (uint32_t s = 0; s < x->nsq; s++) {
        x->sq[s].hor = (uint8_t)jx_bits(br, 1);
        x->sq[s].inplace = (uint8_t)jx_bits(br, 1);
        x->sq[s].begin = jx_u32(br, dbc);
        x->sq[s].num = jx_u32(br, dsn);
      }
    }
    if (jx_br_bad(br)) return PD_ERR_CORRUPT;
    int err = meta_apply(m, x);
    if (err) return err;
  }
  return PD_OK;
}

typedef struct {
  const jx_wph *h;
  uint32_t w;
  int64_t pr[4], pred;
  uint32_t (*er)[4];
  int32_t *e;
  uint32_t div[64];
} wp_state;

static int wp_init(wp_state *s, const jx_wph *h, uint32_t w) {
  s->h = h;
  s->w = w;
  size_t n = ((size_t)w + 2) * 2;
  s->e = (int32_t *)calloc(n, sizeof(int32_t));
  s->er = (uint32_t(*)[4])calloc(n, sizeof(*s->er));
  if (!s->e || !s->er) {
    free(s->e);
    free(s->er);
    s->e = NULL;
    s->er = NULL;
    return PD_ERR_NOMEM;
  }
  for (int i = 0; i < 64; i++) s->div[i] = (1u << 24) / (uint32_t)(i + 1);
  return PD_OK;
}

static void wp_free(wp_state *s) {
  free(s->e);
  free(s->er);
  s->e = NULL;
  s->er = NULL;
}

PD_INLINE int64_t iabs64(int64_t v) { return v < 0 ? -v : v; }

PD_INLINE int64_t wp_predict(wp_state *s, uint32_t x, uint32_t y, int64_t N,
                             int64_t W, int64_t NE, int64_t NW, int64_t NN,
                             int32_t *maxerr) {
  const jx_wph *h = s->h;
  size_t cur = (y & 1) ? 0 : s->w + 2, prev = (y & 1) ? s->w + 2 : 0;
  size_t pn = prev + x;
  size_t pne = x + 1 < s->w ? pn + 1 : pn, pnw = x > 0 ? pn - 1 : pn;
  uint32_t wt[4];
  const uint32_t *e0 = s->er[pn], *e1 = s->er[pne], *e2 = s->er[pnw];
  for (int i = 0; i < 4; i++) {
    uint32_t v = e0[i] + e1[i] + e2[i];
    int sh = 58 - __builtin_clzll(((uint64_t)v + 1) | 32);
    wt[i] = 4 + ((h->w[i] * s->div[v >> sh]) >> sh);
  }
  N *= 8;
  W *= 8;
  NE *= 8;
  NW *= 8;
  NN *= 8;
  int64_t teW = x == 0 ? 0 : s->e[cur + x - 1];
  int64_t teN = s->e[pn], teNW = s->e[pnw], teNE = s->e[pne];
  int64_t sumWN = teN + teW;
  if (maxerr) {
    int64_t p = teW;
    if (iabs64(teN) > iabs64(p)) p = teN;
    if (iabs64(teNW) > iabs64(p)) p = teNW;
    if (iabs64(teNE) > iabs64(p)) p = teNE;
    *maxerr = (int32_t)p;
  }
  s->pr[0] = W + NE - N;
  s->pr[1] = N - (((sumWN + teNE) * h->p1) >> 5);
  s->pr[2] = W - (((sumWN + teNW) * h->p2) >> 5);
  s->pr[3] = N - ((teNW * h->p3[0] + teN * h->p3[1] + teNE * h->p3[2] +
                   (NN - N) * h->p3[3] + (NW - W) * h->p3[4]) >>
                  5);
  uint32_t ws = wt[0] + wt[1] + wt[2] + wt[3];
  int lw = 31 - __builtin_clz(ws);
  ws = 0;
  for (int i = 0; i < 4; i++) {
    wt[i] >>= lw - 4;
    ws += wt[i];
  }
  int64_t sum = (int64_t)(ws >> 1) - 1;
  for (int i = 0; i < 4; i++) sum += s->pr[i] * wt[i];
  int64_t pred = (sum * s->div[ws - 1]) >> 24;
  if (((teN ^ teW) | (teN ^ teNW)) <= 0) {
    int64_t mx = W > NE ? W : NE, mn = W < NE ? W : NE;
    if (N > mx) mx = N;
    if (N < mn) mn = N;
    if (pred > mx) pred = mx;
    if (pred < mn) pred = mn;
  }
  s->pred = pred;
  return (pred + 3) >> 3;
}

PD_INLINE void wp_update(wp_state *s, uint32_t x, uint32_t y, int64_t val) {
  size_t cur = (y & 1) ? 0 : s->w + 2, prev = (y & 1) ? s->w + 2 : 0;
  val *= 8;
  s->e[cur + x] = (int32_t)(s->pred - val);
  for (int i = 0; i < 4; i++) {
    uint32_t e = (uint32_t)((iabs64(s->pr[i] - val) + 3) >> 3);
    s->er[cur + x][i] = e;
    s->er[prev + x + 1][i] += e;
  }
}

PD_INLINE int64_t clamped_grad(int64_t N, int64_t W, int64_t NW) {
  int64_t mn = W < N ? W : N, mx = W < N ? N : W;
  int64_t g = N + W - NW;
  return NW < mn ? mx : NW > mx ? mn : g;
}

typedef struct {
  int64_t W, N, NW, NE, WW, NN, NEE;
} nbrs;

PD_INLINE void get_nbrs(nbrs *n, const int32_t *row, const int32_t *up,
                        const int32_t *up2, uint32_t x, uint32_t y,
                        uint32_t w) {
  if (y > 1 && x > 1 && x + 2 < w) {
    n->W = row[x - 1];
    n->N = up[x];
    n->NW = up[x - 1];
    n->NE = up[x + 1];
    n->WW = row[x - 2];
    n->NN = up2[x];
    n->NEE = up[x + 2];
    return;
  }
  n->W = x ? row[x - 1] : (y ? up[x] : 0);
  n->N = y ? up[x] : n->W;
  n->NW = (x && y) ? up[x - 1] : n->W;
  n->NE = (x + 1 < w && y) ? up[x + 1] : n->N;
  n->WW = x > 1 ? row[x - 2] : n->W;
  n->NN = y > 1 ? up2[x] : n->N;
  n->NEE = (x + 2 < w && y) ? up[x + 2] : n->NE;
}

PD_INLINE int64_t predict(int p, const nbrs *n, int64_t wp) {
  switch (p) {
  case 0: return 0;
  case 1: return n->W;
  case 2: return n->N;
  case 3: return (n->W + n->N) / 2;
  case 4: {
    int64_t pa = iabs64(n->W - n->NW), pb = iabs64(n->N - n->NW);
    return pa < pb ? n->N : n->W;
  }
  case 5: return clamped_grad(n->N, n->W, n->NW);
  case 6: return wp;
  case 7: return n->NE;
  case 8: return n->NW;
  case 9: return n->WW;
  case 10: return (n->W + n->NW) / 2;
  case 11: return (n->N + n->NW) / 2;
  case 12: return (n->N + n->NE) / 2;
  default:
    return (6 * n->N - 2 * n->NN + 7 * n->W + n->WW + n->NEE + 3 * n->NE +
            8) /
           16;
  }
}

/* context lookup for trees that test one property with small thresholds */
enum { LUT_MIN = -512, LUT_MAX = 511 };

/* fills leaf[v - LUT_MIN]; 0 if the subtree is not a single-property tree */
static int leaf_lut(const jx_tree *t, uint32_t root, int prop,
                    uint32_t *leaf) {
  uint32_t stack[64], sp = 0;
  stack[sp++] = root;
  while (sp) {
    const jx_node *n = &t->n[stack[--sp]];
    if (n->prop < 0) continue;
    if (n->prop != prop || n->val < LUT_MIN || n->val >= LUT_MAX) return 0;
    if (sp + 2 > 64) return 0;
    stack[sp++] = n->a;
    stack[sp++] = n->b;
  }
  for (int v = LUT_MIN; v <= LUT_MAX; v++) {
    uint32_t k = root;
    while (t->n[k].prop >= 0) k = v > t->n[k].val ? t->n[k].a : t->n[k].b;
    leaf[v - LUT_MIN] = k;
  }
  return 1;
}

/* rows of a channel whose tree tests only property 9 or 15; ws may be NULL */
PD_INLINE int lut_rows(jx_br *br, jx_dec *d, const jx_tree *t,
                       const uint32_t *leaf, wp_state *ws, int prop,
                       int32_t *px, uint32_t w, uint32_t h) {
  int lz = d->c->lz;
  for (uint32_t y = 0; y < h; y++) {
    int32_t *row = px + (size_t)y * w;
    const int32_t *up = y ? row - w : row, *up2 = y > 1 ? up - w : up;
    if (jx_br_bad(br)) return PD_ERR_CORRUPT;
    for (uint32_t x = 0; x < w; x++) {
      nbrs nb;
      get_nbrs(&nb, row, up, up2, x, y, w);
      int32_t me = 0;
      int64_t wpv = 0;
      if (ws)
        wpv = wp_predict(ws, x, y, nb.N, nb.W, nb.NE, nb.NW, nb.NN, &me);
      int32_t v = prop == 15 ? me : (int32_t)(nb.W + nb.N - nb.NW);
      v = v < LUT_MIN ? LUT_MIN : v > LUT_MAX ? LUT_MAX : v;
      const jx_node *n = &t->n[leaf[v - LUT_MIN]];
      uint32_t u = lz ? jx_dec_uint(d, br, n->a) : dec_plain(d, br, n->a);
      int64_t g = predict((int)n->b, &nb, wpv);
      row[x] = (int32_t)((int64_t)jx_unpack_signed(u) * n->mul + n->off + g);
      if (ws) wp_update(ws, x, y, row[x]);
    }
  }
  return d->err ? PD_ERR_CORRUPT : PD_OK;
}

static int decode_channel(jx_br *br, jx_dec *d, const jx_tree *t,
                          jx_mimg *m, uint32_t ci, uint32_t sid) {
  jx_chan *c = &m->ch[ci];
  uint32_t w = c->w, h = c->h;
  int32_t *px = c->p;
  /* resolve splits on channel and stream id once per channel */
  uint32_t root = 0;
  while (t->n[root].prop == 0 || t->n[root].prop == 1) {
    const jx_node *n = &t->n[root];
    int32_t v = n->prop == 0 ? (int32_t)ci : (int32_t)sid;
    root = v > n->val ? n->a : n->b;
  }
  int maxp = -1, use_wp = 0;
  uint32_t stack[64], sp = 0, nleaf_sub = 0;
  stack[sp++] = root;
  while (sp) {
    const jx_node *n = &t->n[stack[--sp]];
    if (n->prop < 0) {
      nleaf_sub++;
      if (n->b == 6) use_wp = 1;
      continue;
    }
    if (n->prop > maxp) maxp = n->prop;
    if (n->prop == 15) use_wp = 1;
    if (sp + 2 > 64) {
      maxp = 1000;
      use_wp = 1;
      break;
    }
    stack[sp++] = n->a;
    stack[sp++] = n->b;
  }
  if (maxp == 1000) {
    for (uint32_t i = 0; i < t->nn; i++) {
      if (t->n[i].prop > maxp) maxp = t->n[i].prop;
    }
  }
  if (maxp > 1000) maxp = 1000;
  if (nleaf_sub == 1 && !use_wp && !d->c->lz) {
    const jx_node *n = &t->n[root];
    uint32_t ctx = n->a;
    int p = (int)n->b;
    int64_t off = n->off, mul = n->mul;
    for (uint32_t y = 0; y < h; y++) {
      int32_t *row = px + (size_t)y * w;
      const int32_t *up = y ? row - w : row;
      const int32_t *up2 = y > 1 ? up - w : up;
      if (jx_br_bad(br)) return PD_ERR_CORRUPT;
      for (uint32_t x = 0; x < w; x++) {
        int64_t g = 0;
        if (p) {
          nbrs nb;
          get_nbrs(&nb, row, up, up2, x, y, w);
          g = predict(p, &nb, 0);
        }
        int64_t v = jx_unpack_signed(dec_plain(d, br, ctx));
        row[x] = (int32_t)(v * mul + off + g);
      }
    }
    return d->err ? PD_ERR_CORRUPT : PD_OK;
  }
  if (maxp == 9 || maxp == 15) {
    uint32_t leaf[LUT_MAX - LUT_MIN + 1];
    if (leaf_lut(t, root, maxp, leaf)) {
      if (!use_wp) return lut_rows(br, d, t, leaf, NULL, maxp, px, w, h);
      wp_state ws = {0};
      if (wp_init(&ws, &m->wp, w)) return PD_ERR_NOMEM;
      int err = maxp == 15 ? lut_rows(br, d, t, leaf, &ws, 15, px, w, h)
                           : lut_rows(br, d, t, leaf, &ws, 9, px, w, h);
      wp_free(&ws);
      return err;
    }
  }
  uint32_t nref = maxp >= 16 ? (uint32_t)(maxp - 16) / 4 + 1 : 0;
  uint32_t refs[256], nr = 0;
  for (int32_t j = (int32_t)ci - 1; j >= 0 && nr < nref; j--) {
    const jx_chan *r = &m->ch[j];
    if (r->w == w && r->h == h && r->hs == c->hs && r->vs == c->vs)
      refs[nr++] = (uint32_t)j;
  }
  int32_t props[16 + 4 * 256];
  memset(props, 0, sizeof(props));
  props[0] = (int32_t)ci;
  props[1] = (int32_t)sid;
  wp_state ws = {0};
  if (use_wp && wp_init(&ws, &m->wp, w)) return PD_ERR_NOMEM;
  int err = PD_OK;
  for (uint32_t y = 0; y < h && !err; y++) {
    int32_t *row = px + (size_t)y * w;
    const int32_t *up = y ? row - w : row;
    const int32_t *up2 = y > 1 ? up - w : up;
    props[2] = (int32_t)y;
    props[9] = 0;
    if (jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (uint32_t x = 0; x < w; x++) {
      nbrs nb;
      get_nbrs(&nb, row, up, up2, x, y, w);
      props[3] = (int32_t)x;
      props[4] = (int32_t)iabs64(nb.N);
      props[5] = (int32_t)iabs64(nb.W);
      props[6] = (int32_t)nb.N;
      props[7] = (int32_t)nb.W;
      props[8] = (int32_t)(nb.W - props[9]);
      props[9] = (int32_t)(nb.W + nb.N - nb.NW);
      props[10] = (int32_t)(nb.W - nb.NW);
      props[11] = (int32_t)(nb.NW - nb.N);
      props[12] = (int32_t)(nb.N - nb.NE);
      props[13] = (int32_t)(nb.N - nb.NN);
      props[14] = (int32_t)(nb.W - nb.WW);
      int64_t wpv = 0;
      if (use_wp)
        wpv = wp_predict(&ws, x, y, nb.N, nb.W, nb.NE, nb.NW, nb.NN,
                         &props[15]);
      for (uint32_t k = 0; k < nr; k++) {
        const int32_t *rp = m->ch[refs[k]].p + (size_t)y * w;
        int64_t v = rp[x];
        int64_t vl = x ? rp[x - 1] : 0;
        int64_t vt = y ? rp[x - (int64_t)w] : vl;
        int64_t vtl = (x && y) ? rp[x - 1 - (int64_t)w] : vl;
        int64_t vp = clamped_grad(vt, vl, vtl);
        props[16 + 4 * k] = (int32_t)iabs64(v);
        props[17 + 4 * k] = (int32_t)v;
        props[18 + 4 * k] = (int32_t)iabs64(v - vp);
        props[19 + 4 * k] = (int32_t)(v - vp);
      }
      const jx_node *n = &t->n[root];
      while (n->prop >= 0)
        n = &t->n[props[n->prop] > n->val ? n->a : n->b];
      int64_t g = predict((int)n->b, &nb, wpv);
      int64_t v = jx_unpack_signed(jx_dec_uint(d, br, n->a));
      int64_t val = v * n->mul + n->off + g;
      row[x] = (int32_t)val;
      if (use_wp) wp_update(&ws, x, y, row[x]);
    }
  }
  if (use_wp) wp_free(&ws);
  if (!err && d->err) err = PD_ERR_CORRUPT;
  return err;
}

static int ch_alloc(jx_chan *c) {
  if (c->p || !c->w || !c->h) return PD_OK;
  if ((uint64_t)c->w * c->h > PD_MAX_PIXELS) return PD_ERR_LIMIT;
  c->p = (int32_t *)calloc((size_t)c->w * c->h, sizeof(int32_t));
  return c->p ? PD_OK : PD_ERR_NOMEM;
}

int jx_mod_stream(jx_br *br, jx_mimg *m, uint32_t sid, const jx_tree *gt,
                  const jx_code *gc, uint32_t maxdim, uint32_t *stop) {
  if (stop) *stop = m->nch;
  if (m->nch == 0) return PD_OK;
  int ug, err;
  if ((err = read_header(br, m, &ug))) return err;
  uint64_t area = 0;
  for (uint32_t i = 0; i < m->nch; i++) {
    area += (uint64_t)m->ch[i].w * m->ch[i].h;
    if (area > 4 * PD_MAX_PIXELS) return PD_ERR_LIMIT;
  }
  jx_tree lt;
  jx_code lc;
  const jx_tree *t = gt;
  const jx_code *c = gc;
  memset(&lt, 0, sizeof(lt));
  memset(&lc, 0, sizeof(lc));
  if (!ug) {
    size_t lim = 1024 + (size_t)(area / 16);
    if (lim > (1u << 22)) lim = 1u << 22;
    if ((err = jx_tree_read(br, &lt, &lc, lim))) return err;
    t = &lt;
    c = &lc;
  } else if (!gt || !gt->nn) {
    return PD_ERR_CORRUPT;
  }
  uint32_t end = 0, dm = 0;
  for (; end < m->nch; end++) {
    jx_chan *ch = &m->ch[end];
    if (!ch->w || !ch->h) continue;
    if (end >= m->nmeta && maxdim && (ch->w > maxdim || ch->h > maxdim))
      break;
    if (ch->w > dm) dm = ch->w;
  }
  if (stop) *stop = end;
  for (uint32_t i = 0; i < m->nch && !err; i++) err = ch_alloc(&m->ch[i]);
  jx_dec d;
  if (!err) err = jx_dec_init(&d, c, br);
  if (!err) {
    d.dist_mult = dm;
    for (uint32_t i = 0; i < end && !err; i++) {
      if (!m->ch[i].w || !m->ch[i].h) continue;
      err = decode_channel(br, &d, t, m, i, sid);
    }
    if (!err) err = jx_dec_end(&d);
    if (!err && jx_br_bad(br)) err = PD_ERR_CORRUPT;
    jx_dec_free(&d);
  }
  jx_tree_free(&lt);
  jx_code_free(&lc);
  return err;
}

static void inv_rct(jx_mimg *m, const jx_xf *x) {
  jx_chan *c = &m->ch[x->begin];
  size_t n = (size_t)c[0].w * c[0].h;
  int type = (int)(x->rct % 7), perm = (int)(x->rct / 7);
  int32_t *a = c[0].p, *b = c[1].p, *cc = c[2].p;
  if (!a || !b || !cc) return;
  for (size_t i = 0; i < n; i++) {
    int64_t A = a[i], B = b[i], C = cc[i];
    if (type == 6) {
      int64_t tmp = A - (C >> 1);
      int64_t G = C + tmp;
      int64_t Bl = tmp - (B >> 1);
      A = Bl + B;
      B = G;
      C = Bl;
    } else {
      if (type & 1) C += A;
      if ((type >> 1) == 1) B += A;
      else if ((type >> 1) == 2) B += (A + C) >> 1;
    }
    a[i] = (int32_t)A;
    b[i] = (int32_t)B;
    cc[i] = (int32_t)C;
  }
  if (perm) {
    int32_t *p[3] = {a, b, cc};
    c[perm % 3].p = p[0];
    c[(perm + 1 + perm / 3) % 3].p = p[1];
    c[(perm + 2 - perm / 3) % 3].p = p[2];
  }
}

static const int16_t delta_pal[72][3] = {
    {0, 0, 0},       {4, 4, 4},       {11, 0, 0},      {0, 0, -13},
    {0, -12, 0},     {-10, -10, -10}, {-18, -18, -18}, {-27, -27, -27},
    {-18, -18, 0},   {0, 0, -32},     {-32, 0, 0},     {-37, -37, -37},
    {0, -32, -32},   {24, 24, 45},    {50, 50, 50},    {-45, -24, -24},
    {-24, -45, -45}, {0, -24, -24},   {-34, -34, 0},   {-24, 0, -24},
    {-45, -45, -24}, {64, 64, 64},    {-32, 0, -32},   {0, -32, 0},
    {-32, 0, 32},    {-24, -45, -24}, {45, 24, 45},    {24, -24, -45},
    {-45, -24, 24},  {80, 80, 80},    {64, 0, 0},      {0, 0, -64},
    {0, -64, -64},   {-24, -24, 45},  {96, 96, 96},    {64, 64, 0},
    {45, -24, -24},  {34, -34, 0},    {112, 112, 112}, {24, -45, -45},
    {45, 45, -24},   {0, -32, 32},    {24, -24, 45},   {0, 96, 96},
    {45, -24, 24},   {24, -45, -24},  {-24, -45, 24},  {0, -64, 0},
    {96, 0, 0},      {128, 128, 128}, {64, 0, 64},     {144, 144, 144},
    {96, 96, 0},     {-36, -36, 36},  {45, -24, -45},  {45, -45, -24},
    {0, 0, -96},     {0, 128, 128},   {0, 96, 0},      {45, 24, -45},
    {-128, 0, 0},    {24, -45, 24},   {-45, 24, -45},  {64, 0, -64},
    {64, -64, -64},  {96, 0, 96},     {45, -45, 24},   {24, 45, -45},
    {64, 64, -64},   {128, 128, 0},   {0, 0, -128},    {-24, 45, -45}};

static int64_t pal_value(const jx_chan *pal, int64_t idx, uint32_t c,
                         int bd) {
  uint32_t ps = pal->w;
  if (idx < 0) {
    if (c >= 3) return 0;
    idx = -(idx + 1);
    idx %= 143;
    int64_t r = delta_pal[(idx + 1) >> 1][c];
    if (idx & 1) r = -r;
    if (bd > 8) r *= (int64_t)1 << (bd - 8);
    return r;
  }
  if (idx >= ps) {
    if (c >= 3) return 0;
    idx -= ps;
    uint64_t mx = ((uint64_t)1 << bd) - 1;
    if (idx < 64) {
      idx >>= c * 2;
      int64_t v = (int64_t)(((uint64_t)(idx % 4) * mx) / 4);
      return v + ((int64_t)1 << (bd - 3 > 0 ? bd - 3 : 0));
    }
    idx -= 64;
    for (uint32_t i = 0; i < c; i++) idx /= 5;
    return (int64_t)(((uint64_t)(idx % 5) * mx) / 4);
  }
  return pal->p[(size_t)c * ps + (size_t)idx];
}

static int inv_palette(jx_mimg *m, const jx_xf *x) {
  uint32_t c0 = x->begin + 1, num = x->num;
  if (c0 >= m->nch || m->nmeta < 1) return PD_ERR_CORRUPT;
  const jx_chan *pal = &m->ch[0];
  jx_chan idx = m->ch[c0];
  uint32_t w = idx.w, h = idx.h;
  int bd = m->bitdepth < 24 ? m->bitdepth : 24;
  int err = PD_OK;
  jx_chan *outs = (jx_chan *)calloc(num, sizeof(jx_chan));
  if (!outs) return PD_ERR_NOMEM;
  for (uint32_t c = 0; c < num && !err; c++) {
    outs[c] = idx;
    outs[c].p = NULL;
    if ((err = ch_alloc(&outs[c]))) break;
    if (!idx.p) continue;
    int32_t *o = outs[c].p;
    wp_state ws = {0};
    int use_wp = x->ndelta && x->pred == 6;
    if (use_wp && (err = wp_init(&ws, &m->wp, w))) break;
    for (uint32_t y = 0; y < h; y++) {
      int32_t *row = o + (size_t)y * w;
      const int32_t *up = y ? row - w : row;
      const int32_t *up2 = y > 1 ? up - w : up;
      const int32_t *ir = idx.p + (size_t)y * w;
      for (uint32_t xx = 0; xx < w; xx++) {
        int64_t ix = ir[xx];
        int64_t v = pal_value(pal, ix, c, bd);
        if (ix < (int64_t)x->ndelta) {
          nbrs nb;
          get_nbrs(&nb, row, up, up2, xx, y, w);
          int64_t wpv = 0;
          if (use_wp)
            wpv = wp_predict(&ws, xx, y, nb.N, nb.W, nb.NE, nb.NW, nb.NN,
                             NULL);
          v += predict((int)x->pred, &nb, wpv);
        } else if (use_wp) {
          nbrs nb;
          get_nbrs(&nb, row, up, up2, xx, y, w);
          wp_predict(&ws, xx, y, nb.N, nb.W, nb.NE, nb.NW, nb.NN, NULL);
        }
        row[xx] = (int32_t)v;
        if (use_wp) wp_update(&ws, xx, y, row[xx]);
      }
    }
    if (use_wp) wp_free(&ws);
  }
  if (err) {
    for (uint32_t c = 0; c < num; c++) free(outs[c].p);
    free(outs);
    return err;
  }
  free(m->ch[c0].p);
  m->ch[c0] = outs[0];
  for (uint32_t c = 1; c < num && !err; c++) {
    err = ch_insert(m, c0 + c, outs[c]);
    if (err) free(outs[c].p);
  }
  free(outs);
  if (err) return err;
  ch_erase(m, 0, 1);
  m->nmeta--;
  return PD_OK;
}

PD_INLINE int64_t tendency(int64_t B, int64_t a, int64_t n) {
  int64_t d = 0;
  if (B >= a && a >= n) {
    d = (4 * B - 3 * n - a + 6) / 12;
    if (d - (d & 1) > 2 * (B - a)) d = 2 * (B - a) + 1;
    if (d + (d & 1) > 2 * (a - n)) d = 2 * (a - n);
  } else if (B <= a && a <= n) {
    d = (4 * B - 3 * n - a - 6) / 12;
    if (d + (d & 1) < 2 * (B - a)) d = 2 * (B - a) - 1;
    if (d - (d & 1) < 2 * (a - n)) d = 2 * (a - n);
  }
  return d;
}

static int inv_squeeze_one(jx_chan *c, const jx_chan *r, int hor) {
  if (hor) {
    if (c->h != r->h || c->w < r->w || c->w > r->w + 1)
      return PD_ERR_CORRUPT;
  } else if (c->w != r->w || c->h < r->h || c->h > r->h + 1) {
    return PD_ERR_CORRUPT;
  }
  if ((hor ? r->w : r->h) == 0) {
    if (hor) c->hs--;
    else c->vs--;
    return PD_OK;
  }
  uint32_t ow = hor ? c->w + r->w : c->w, oh = hor ? c->h : c->h + r->h;
  if (!ow || !oh) {
    c->w = ow;
    c->h = oh;
    if (hor) c->hs--;
    else c->vs--;
    return PD_OK;
  }
  int32_t *o = (int32_t *)malloc((size_t)ow * oh * sizeof(int32_t));
  if (!o) return PD_ERR_NOMEM;
  if (hor) {
    for (uint32_t y = 0; y < oh; y++) {
      const int32_t *av = c->p + (size_t)y * c->w;
      const int32_t *rs = r->p + (size_t)y * r->w;
      int32_t *op = o + (size_t)y * ow;
      for (uint32_t x = 0; x < r->w; x++) {
        int64_t avg = av[x];
        int64_t nx = x + 1 < c->w ? av[x + 1] : avg;
        int64_t left = x ? op[2 * x - 1] : avg;
        int64_t diff = rs[x] + tendency(left, avg, nx);
        int64_t A = avg + diff / 2;
        op[2 * x] = (int32_t)A;
        op[2 * x + 1] = (int32_t)(A - diff);
      }
      if (ow & 1) op[ow - 1] = av[c->w - 1];
    }
    c->hs--;
  } else {
    for (uint32_t y = 0; y < r->h; y++) {
      const int32_t *av = c->p + (size_t)y * ow;
      const int32_t *nxr = y + 1 < c->h ? av + ow : av;
      const int32_t *rs = r->p + (size_t)y * ow;
      int32_t *o0 = o + (size_t)2 * y * ow, *o1 = o0 + ow;
      for (uint32_t x = 0; x < ow; x++) {
        int64_t avg = av[x], nx = nxr[x];
        int64_t top = y ? o0[x - (int64_t)ow] : avg;
        int64_t diff = rs[x] + tendency(top, avg, nx);
        int64_t A = avg + diff / 2;
        o0[x] = (int32_t)A;
        o1[x] = (int32_t)(A - diff);
      }
    }
    if (oh & 1)
      memcpy(o + (size_t)(oh - 1) * ow, c->p + (size_t)(c->h - 1) * ow,
             ow * sizeof(int32_t));
    c->vs--;
  }
  free(c->p);
  c->p = o;
  c->w = ow;
  c->h = oh;
  return PD_OK;
}

static int inv_squeeze(jx_mimg *m, const jx_xf *x) {
  for (uint32_t s = x->nsq; s-- > 0;) {
    const struct jx_sq *q = &x->sq[s];
    uint32_t b = q->begin, e = b + q->num - 1;
    uint32_t off = q->inplace ? e + 1 : m->nch + b - e - 1;
    if (off + q->num > m->nch || e >= m->nch) return PD_ERR_CORRUPT;
    if (b < m->nmeta) m->nmeta -= q->num;
    for (uint32_t c = b; c <= e; c++) {
      jx_chan *ch = &m->ch[c], *r = &m->ch[off + c - b];
      if (!ch->p && ch->w && ch->h) return PD_ERR_CORRUPT;
      if (!r->p && r->w && r->h) return PD_ERR_CORRUPT;
      int err = inv_squeeze_one(ch, r, q->hor);
      if (err) return err;
    }
    ch_erase(m, off, q->num);
  }
  return PD_OK;
}

int jx_mod_undo(jx_mimg *m, uint32_t upto) {
  for (uint32_t i = m->nxf; i-- > upto;) {
    const jx_xf *x = &m->xf[i];
    int err = PD_OK;
    if (x->id == 0) inv_rct(m, x);
    else if (x->id == 1) err = inv_palette(m, x);
    else err = inv_squeeze(m, x);
    if (err) return err;
  }
  return PD_OK;
}

/* ---- headers ---- */

static int read_size(jx_br *br, uint32_t *w, uint32_t *h) {
  static const uint32_t ds[4] = {JX_BO(9, 1), JX_BO(13, 1), JX_BO(18, 1),
                                 JX_BO(30, 1)};
  int small = (int)jx_bits(br, 1);
  *h = small ? (jx_bits(br, 5) + 1) * 8 : jx_u32(br, ds);
  uint32_t ratio = jx_bits(br, 3);
  if (ratio == 0) {
    *w = small ? (jx_bits(br, 5) + 1) * 8 : jx_u32(br, ds);
  } else {
    static const uint32_t num[8] = {0, 1, 12, 4, 3, 16, 5, 2};
    static const uint32_t den[8] = {0, 1, 10, 3, 2, 9, 4, 1};
    *w = (uint32_t)((uint64_t)*h * num[ratio] / den[ratio]);
  }
  return PD_OK;
}

static int read_bitdepth(jx_br *br, uint32_t *bits, uint32_t *exp) {
  static const uint32_t di[4] = {8, 10, 12, JX_BO(6, 1)};
  static const uint32_t df[4] = {32, 16, 24, JX_BO(6, 1)};
  if (jx_bits(br, 1)) {
    *bits = jx_u32(br, df);
    *exp = jx_bits(br, 4) + 1;
    if (*exp > 8 || *bits > 32 || *bits < *exp + 2 + 3) return PD_ERR_CORRUPT;
  } else {
    *bits = jx_u32(br, di);
    *exp = 0;
    if (*bits > 31) return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

static int skip_extensions(jx_br *br) {
  uint64_t ext = jx_u64(br);
  uint64_t total = 0;
  for (int i = 0; i < 64; i++)
    if (ext >> i & 1) {
      uint64_t n = jx_u64(br);
      if (n > (1ull << 40) || total + n > (1ull << 40)) return PD_ERR_CORRUPT;
      total += n;
    }
  while (total > 0 && !jx_br_bad(br)) {
    int k = total > 24 ? 24 : (int)total;
    jx_bits(br, k);
    total -= (uint64_t)k;
  }
  return jx_br_bad(br) ? PD_ERR_CORRUPT : PD_OK;
}

static int32_t read_cxy(jx_br *br) {
  static const uint32_t d[4] = {JX_BO(19, 0), JX_BO(19, 524288),
                                JX_BO(20, 1048576), JX_BO(21, 2097152)};
  return jx_unpack_signed(jx_u32(br, d));
}

static int read_colour(jx_br *br, jx_meta *m) {
  m->want_icc = 0;
  m->cspace = 0;
  m->white = 1;
  m->prim = 1;
  m->tf = 13;
  m->gamma = 0;
  m->intent = 1;
  if (jx_bits(br, 1)) return PD_OK;
  m->want_icc = (int)jx_bits(br, 1);
  m->cspace = (int)jx_enum(br);
  if (m->cspace > 3) return PD_ERR_CORRUPT;
  if (!m->want_icc) {
    if (m->cspace != 2) {
      m->white = (int)jx_enum(br);
      if (m->white == 2) {
        m->wxy[0] = read_cxy(br);
        m->wxy[1] = read_cxy(br);
      } else if (m->white != 1 && m->white != 10 && m->white != 11) {
        return PD_ERR_CORRUPT;
      }
    }
    if (m->cspace != 2 && m->cspace != 1) {
      m->prim = (int)jx_enum(br);
      if (m->prim == 2) {
        for (int i = 0; i < 6; i++) m->pxy[i] = read_cxy(br);
      } else if (m->prim != 1 && m->prim != 9 && m->prim != 11) {
        return PD_ERR_CORRUPT;
      }
    }
    if (jx_bits(br, 1)) {
      m->gamma = jx_bits(br, 24);
      m->tf = -1;
      if (!m->gamma || m->gamma > 10000000) return PD_ERR_CORRUPT;
    } else {
      m->tf = (int)jx_enum(br);
      if (m->tf != 1 && m->tf != 2 && m->tf != 8 && m->tf != 13 &&
          m->tf != 16 && m->tf != 17 && m->tf != 18)
        return PD_ERR_CORRUPT;
    }
    m->intent = (int)jx_enum(br);
    if (m->intent > 3) return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

static int read_ec(jx_br *br, jx_ec *e) {
  static const uint32_t dsh[4] = {0, 3, 4, JX_BO(3, 1)};
  static const uint32_t dnl[4] = {0, JX_BO(4, 0), JX_BO(5, 16),
                                  JX_BO(10, 48)};
  static const uint32_t dcfa[4] = {1, JX_BO(2, 0), JX_BO(4, 3),
                                   JX_BO(8, 19)};
  memset(e, 0, sizeof(*e));
  e->bits = 8;
  if (jx_bits(br, 1)) return PD_OK;
  e->type = jx_enum(br);
  int err = read_bitdepth(br, &e->bits, &e->exp_bits);
  if (err) return err;
  e->shift = jx_u32(br, dsh);
  if (e->shift > 8) return PD_ERR_CORRUPT;
  uint32_t nl = jx_u32(br, dnl);
  for (uint32_t i = 0; i < nl; i++) jx_bits(br, 8);
  if (e->type == 0) e->assoc = jx_bits(br, 1);
  int fe = 0;
  if (e->type == 2)
    for (int i = 0; i < 4; i++) e->spot[i] = jx_f16(br, &fe);
  if (e->type == 5) e->cfa = jx_u32(br, dcfa);
  if (fe || (e->type > 17)) return PD_ERR_CORRUPT;
  return PD_OK;
}

static void default_transform(jx_meta *m) {
  static const float op[9] = {11.031566901960783f,  -9.866943921568629f,
                              -0.16462299647058826f, -3.254147380392157f,
                              4.418770392156863f,   -0.16462299647058826f,
                              -3.6588512862745097f, 2.7129230470588235f,
                              1.9459282392156863f};
  memcpy(m->opsin, op, sizeof(op));
  for (int i = 0; i < 3; i++) m->obias[i] = -0.0037930732552754493f;
  m->qbias[0] = 1.0f - 0.05465007330715401f;
  m->qbias[1] = 1.0f - 0.07005449891748593f;
  m->qbias[2] = 1.0f - 0.049935103337343655f;
  m->qbias[3] = 0.145f;
}

static void default_upweights(jx_meta *m) {
  static const float u2[15] = {
      -0.01716200f, -0.03452303f, -0.04022174f, -0.02921014f, -0.00624645f,
      0.14111091f,  0.28896755f,  0.00278718f,  -0.01610267f, 0.56661550f,
      0.03777607f,  -0.01986694f, -0.03144731f, -0.01185068f, -0.00213539f};
  memcpy(m->up2, u2, sizeof(u2));
  static const float u4[55] = {
      -0.02419067f, -0.03491987f, -0.03693351f, -0.03094285f, -0.00529785f,
      -0.01663432f, -0.03556863f, -0.03888905f, -0.03516850f, -0.00989469f,
      0.23651958f,  0.33392945f,  -0.01073543f, -0.01313181f, -0.03556694f,
      0.13048175f,  0.40103025f,  0.03951150f,  -0.02077584f, 0.46914198f,
      -0.00209270f, -0.01484589f, -0.04064806f, 0.18942530f,  0.56279892f,
      0.06674400f,  -0.02335494f, -0.03551682f, -0.00754830f, -0.02267919f,
      -0.02363578f, 0.00315804f,  -0.03399098f, -0.01359519f, -0.00091653f,
      -0.00335467f, -0.01163294f, -0.01610294f, -0.00974088f, -0.00191622f,
      -0.01095446f, -0.03198464f, -0.04455121f, -0.02799790f, -0.00645912f,
      0.06390599f,  0.22963888f,  0.00630981f,  -0.01897349f, 0.67537268f,
      0.08483369f,  -0.02534994f, -0.02205197f, -0.01667999f, -0.00384443f};
  memcpy(m->up4, u4, sizeof(u4));
}

static int read_meta(jx_br *br, jx_meta *m) {
  static const uint32_t dnec[4] = {0, 1, JX_BO(4, 2), JX_BO(12, 1)};
  static const uint32_t dtn[4] = {100, 1000, JX_BO(10, 1), JX_BO(30, 1)};
  static const uint32_t dtd[4] = {1, 1001, JX_BO(8, 1), JX_BO(10, 1)};
  static const uint32_t dlp[4] = {0, JX_BO(3, 0), JX_BO(16, 0),
                                  JX_BO(32, 0)};
  static const uint32_t dp8[4] = {16, 32, JX_BO(5, 1), JX_BO(9, 33)};
  static const uint32_t dp1[4] = {JX_BO(6, 1), JX_BO(8, 65), JX_BO(10, 321),
                                  JX_BO(12, 1345)};
  int err, fe = 0;
  m->orientation = 1;
  m->bits = 8;
  m->xyb = 1;
  m->intensity = 255;
  m->want_icc = 0;
  m->cspace = 0;
  m->white = 1;
  m->prim = 1;
  m->tf = 13;
  m->intent = 1;
  default_transform(m);
  default_upweights(m);
  if (!jx_bits(br, 1)) {
    int extra = (int)jx_bits(br, 1);
    if (extra) {
      m->orientation = 1 + (int)jx_bits(br, 3);
      if (jx_bits(br, 1)) {
        uint32_t a, b;
        read_size(br, &a, &b);
      }
      if ((m->have_preview = (int)jx_bits(br, 1))) {
        int div8 = (int)jx_bits(br, 1);
        m->prev_h = div8 ? jx_u32(br, dp8) * 8 : jx_u32(br, dp1);
        uint32_t ratio = jx_bits(br, 3);
        if (ratio == 0) {
          m->prev_w = div8 ? jx_u32(br, dp8) * 8 : jx_u32(br, dp1);
        } else {
          static const uint32_t num[8] = {0, 1, 12, 4, 3, 16, 5, 2};
          static const uint32_t den[8] = {0, 1, 10, 3, 2, 9, 4, 1};
          m->prev_w = (uint32_t)((uint64_t)m->prev_h * num[ratio] /
                                 den[ratio]);
        }
        if (m->prev_w > 4096 || m->prev_h > 4096) return PD_ERR_CORRUPT;
      }
      if ((m->have_anim = (int)jx_bits(br, 1))) {
        m->tps_num = jx_u32(br, dtn);
        m->tps_den = jx_u32(br, dtd);
        m->loops = jx_u32(br, dlp);
        m->timecodes = (int)jx_bits(br, 1);
      }
    }
    if ((err = read_bitdepth(br, &m->bits, &m->exp_bits))) return err;
    jx_bits(br, 1);
    m->nec = jx_u32(br, dnec);
    if (m->nec > 256) return PD_ERR_UNSUPPORTED;
    if (m->nec) {
      m->ec = (jx_ec *)calloc(m->nec, sizeof(jx_ec));
      if (!m->ec) return PD_ERR_NOMEM;
    }
    for (uint32_t i = 0; i < m->nec; i++)
      if ((err = read_ec(br, &m->ec[i]))) return err;
    m->xyb = (int)jx_bits(br, 1);
    if ((err = read_colour(br, m))) return err;
    if (extra && !jx_bits(br, 1)) {
      m->intensity = jx_f16(br, &fe);
      m->min_nits = jx_f16(br, &fe);
      m->rel_to_max = (int)jx_bits(br, 1);
      m->linear_below = jx_f16(br, &fe);
    }
    if ((err = skip_extensions(br))) return err;
  }
  if (!jx_bits(br, 1)) {
    if (m->xyb && !jx_bits(br, 1)) {
      for (int i = 0; i < 9; i++) m->opsin[i] = jx_f16(br, &fe);
      for (int i = 0; i < 3; i++) m->obias[i] = jx_f16(br, &fe);
      for (int i = 0; i < 4; i++) m->qbias[i] = jx_f16(br, &fe);
    }
    uint32_t mask = jx_bits(br, 3);
    if (mask & 1)
      for (int i = 0; i < 15; i++) m->up2[i] = jx_f16(br, &fe);
    if (mask & 2)
      for (int i = 0; i < 55; i++) m->up4[i] = jx_f16(br, &fe);
    m->has_up8 = mask >> 2 & 1;
    if (mask & 4)
      for (int i = 0; i < 210; i++) m->up8[i] = jx_f16(br, &fe);
  }
  if (fe || jx_br_bad(br)) return PD_ERR_CORRUPT;
  return PD_OK;
}

static int read_blend(jx_br *br, jx_blend *b, uint32_t nec, int full) {
  static const uint32_t dm[4] = {0, 1, 2, JX_BO(2, 3)};
  static const uint32_t da[4] = {0, 1, 2, JX_BO(3, 3)};
  b->mode = jx_u32(br, dm);
  if (b->mode > 4) return PD_ERR_CORRUPT;
  b->alpha = b->clamp = b->source = 0;
  if (nec > 0 && (b->mode == 2 || b->mode == 3)) {
    b->alpha = jx_u32(br, da);
    b->clamp = jx_bits(br, 1);
    if (b->alpha >= nec) return PD_ERR_CORRUPT;
  }
  if (b->mode != 0 || !full) b->source = jx_bits(br, 2);
  return PD_OK;
}

static int read_frame_header(jx_br *br, const jx_meta *m, jx_frame *f) {
  static const uint32_t dup[4] = {1, 2, 4, 8};
  static const uint32_t dnp[4] = {1, 2, 3, JX_BO(3, 4)};
  static const uint32_t dnd[4] = {0, 1, 2, JX_BO(1, 3)};
  static const uint32_t dlp[4] = {0, 1, 2, JX_BO(3, 0)};
  static const uint32_t dll[4] = {1, 2, 3, 4};
  static const uint32_t dxy[4] = {JX_BO(8, 0), JX_BO(11, 256),
                                  JX_BO(14, 2304), JX_BO(30, 18688)};
  static const uint32_t ddur[4] = {0, 1, JX_BO(8, 0), JX_BO(32, 0)};
  static const uint32_t dnl[4] = {0, JX_BO(4, 0), JX_BO(5, 16),
                                  JX_BO(10, 48)};
  int err, fe = 0;
  memset(f, 0, sizeof(*f));
  f->ups = 1;
  for (uint32_t i = 0; i < m->nec; i++) f->ec_ups[i] = 1;
  f->gshift = 1;
  f->xqm = 3;
  f->bqm = 2;
  f->npass = 1;
  f->is_last = 1;
  f->gab = 1;
  f->epf_iters = 2;
  f->epf_mod_sigma = 1.0f;
  f->epf_sharp[0] = f->epf_chan[0] = f->epf_s0 = -1;
  f->w = m->xsize;
  f->h = m->ysize;
  if (!jx_bits(br, 1)) {
    f->type = (int)jx_bits(br, 2);
    f->modular = (int)jx_bits(br, 1);
    f->flags = jx_u64(br);
    if (!m->xyb) f->ycbcr = (int)jx_bits(br, 1);
    if (!(f->flags & JX_LFFRAME)) {
      if (f->ycbcr)
        for (int i = 0; i < 3; i++) f->jup[i] = jx_bits(br, 2);
      f->ups = jx_u32(br, dup);
      for (uint32_t i = 0; i < m->nec; i++) f->ec_ups[i] = jx_u32(br, dup);
    }
    if (f->modular) f->gshift = jx_bits(br, 2);
    if (m->xyb && !f->modular) {
      f->xqm = jx_bits(br, 3);
      f->bqm = jx_bits(br, 3);
    }
    if (f->type != 2) {
      f->npass = jx_u32(br, dnp);
      if (f->npass > 11) return PD_ERR_CORRUPT;
      if (f->npass != 1) {
        f->nds = jx_u32(br, dnd);
        if (f->nds >= f->npass) return PD_ERR_CORRUPT;
        for (uint32_t i = 0; i + 1 < f->npass; i++)
          f->shift[i] = jx_bits(br, 2);
        for (uint32_t i = 0; i < f->nds; i++) f->ds[i] = jx_u32(br, dup);
        for (uint32_t i = 0; i < f->nds; i++) {
          f->lastp[i] = jx_u32(br, dlp);
          if (f->lastp[i] >= f->npass) return PD_ERR_CORRUPT;
        }
      }
    }
    if (f->type == 1) f->lf_level = jx_u32(br, dll);
    if (f->type != 1) f->crop = (int)jx_bits(br, 1);
    if (f->crop) {
      if (f->type != 2) {
        f->x0 = jx_unpack_signed(jx_u32(br, dxy));
        f->y0 = jx_unpack_signed(jx_u32(br, dxy));
      }
      f->w = jx_u32(br, dxy);
      f->h = jx_u32(br, dxy);
    }
    int full = !f->crop ||
               (f->x0 <= 0 && f->y0 <= 0 &&
                (int64_t)f->x0 + f->w >= (int64_t)m->xsize &&
                (int64_t)f->y0 + f->h >= (int64_t)m->ysize);
    if (f->type == 0 || f->type == 3) {
      if ((err = read_blend(br, &f->bl, m->nec, full))) return err;
      for (uint32_t i = 0; i < m->nec; i++)
        if ((err = read_blend(br, &f->ecbl[i], m->nec, full))) return err;
      if (m->have_anim) {
        f->duration = jx_u32(br, ddur);
        if (m->timecodes) f->timecode = jx_bits(br, 32);
      }
      f->is_last = (int)jx_bits(br, 1);
    } else {
      f->is_last = 0;
    }
    if (f->type != 1 && !f->is_last) f->save_ref = jx_bits(br, 2);
    if (f->type == 2 ||
        (full && f->bl.mode == 0 && !f->is_last && f->type != 1 &&
         (f->duration == 0 || f->save_ref != 0)))
      f->save_before_ct = (int)jx_bits(br, 1);
    else
      f->save_before_ct = f->type == 1;
    uint32_t nl = jx_u32(br, dnl);
    for (uint32_t i = 0; i < nl; i++) jx_bits(br, 8);
    if (!jx_bits(br, 1)) {
      f->gab = (int)jx_bits(br, 1);
      if (f->gab && (f->gab_custom = (int)jx_bits(br, 1)))
        for (int i = 0; i < 6; i++) f->gab_w[i] = jx_f16(br, &fe);
      f->epf_iters = jx_bits(br, 2);
      if (f->epf_iters) {
        if (!f->modular && jx_bits(br, 1))
          for (int i = 0; i < 8; i++) f->epf_sharp[i] = jx_f16(br, &fe);
        if (jx_bits(br, 1)) {
          for (int i = 0; i < 3; i++) f->epf_chan[i] = jx_f16(br, &fe);
          jx_bits(br, 32);
        }
        if (jx_bits(br, 1)) {
          if (!f->modular) f->epf_qmul = jx_f16(br, &fe);
          f->epf_s0 = jx_f16(br, &fe);
          f->epf_s2 = jx_f16(br, &fe);
          f->epf_border = jx_f16(br, &fe);
        }
        if (f->modular) f->epf_mod_sigma = jx_f16(br, &fe);
      }
      if ((err = skip_extensions(br))) return err;
    }
    if ((err = skip_extensions(br))) return err;
  }
  if (fe || jx_br_bad(br)) return PD_ERR_CORRUPT;
  if (f->type == 1) f->ups = 1;
  if (!m->xyb || f->modular) f->xqm = f->bqm = 2;
  if (!f->w || !f->h || f->w > PD_MAX_DIM || f->h > PD_MAX_DIM)
    return PD_ERR_LIMIT;
  uint32_t lfs = f->type == 1 ? 1u << (3 * f->lf_level) : 1;
  uint64_t div = (uint64_t)f->ups * lfs;
  f->cw = (uint32_t)((f->w + div - 1) / div);
  f->ch = (uint32_t)((f->h + div - 1) / div);
  f->gdim = 128u << f->gshift;
  f->gx = (f->cw + f->gdim - 1) / f->gdim;
  f->gy = (f->ch + f->gdim - 1) / f->gdim;
  f->ngroups = f->gx * f->gy;
  f->lgx = (f->cw + f->gdim * 8 - 1) / (f->gdim * 8);
  f->lgy = (f->ch + f->gdim * 8 - 1) / (f->gdim * 8);
  f->nlf = f->lgx * f->lgy;
  return PD_OK;
}

/* ---- frames ---- */

typedef struct {
  float *p;
  uint32_t w, h, np;
} jx_plane_set;

typedef struct {
  jx_meta m;
  uint32_t ncolor; /* 1 or 3 */
  uint32_t nplanes;
  jx_plane_set raw[4]; /* reference frames kept before color conversion */
  jx_plane_set lf[4];
  int threads;
} jx_ctx;

static void get_bracket(const jx_frame *f, uint32_t pass, int *mins,
                        int *maxs) {
  int mx = 2, mn = 3;
  for (uint32_t i = 0;; i++) {
    for (uint32_t j = 0; j < f->nds; j++) {
      if (i == f->lastp[j]) {
        if (f->ds[j] == 8) mn = 3;
        if (f->ds[j] == 4) mn = 2;
        if (f->ds[j] == 2) mn = 1;
        if (f->ds[j] == 1) mn = 0;
      }
    }
    if (i == f->npass - 1) mn = 0;
    if (i == pass) break;
    mx = mn - 1;
  }
  *mins = mn;
  *maxs = mx;
}

/* decodes the part of the global modular image that falls in a rect */
static int mod_group(jx_br *br, jx_mimg *full, uint32_t stop, uint32_t sid,
                     const jx_tree *gt, const jx_code *gc, uint32_t rx,
                     uint32_t ry, uint32_t rs, int mins, int maxs) {
  jx_mimg gi;
  memset(&gi, 0, sizeof(gi));
  gi.bitdepth = full->bitdepth;
  uint32_t idx[1024], n = 0;
  int err = PD_OK;
  for (uint32_t c = stop; c < full->nch; c++) {
    const jx_chan *fc = &full->ch[c];
    int sh = fc->hs < fc->vs ? fc->hs : fc->vs;
    if (sh < mins || sh > maxs || fc->hs < 0 || fc->vs < 0) continue;
    uint32_t x0 = rx >> fc->hs, y0 = ry >> fc->vs;
    if (x0 >= fc->w || y0 >= fc->h) continue;
    uint32_t w = rs >> fc->hs, h = rs >> fc->vs;
    if (w > fc->w - x0) w = fc->w - x0;
    if (h > fc->h - y0) h = fc->h - y0;
    if (!w || !h) continue;
    if (n == 1024) return PD_ERR_UNSUPPORTED;
    jx_chan gc2 = {w, h, fc->hs, fc->vs, NULL};
    if ((err = ch_insert(&gi, gi.nch, gc2))) goto out;
    idx[n++] = c;
  }
  if (!n) return PD_OK;
  if ((err = jx_mod_stream(br, &gi, sid, gt, gc, 0, NULL))) goto out;
  if ((err = jx_mod_undo(&gi, 0))) goto out;
  if (gi.nch != n) {
    err = PD_ERR_CORRUPT;
    goto out;
  }
  for (uint32_t k = 0; k < n; k++) {
    jx_chan *fc = &full->ch[idx[k]], *g = &gi.ch[k];
    uint32_t x0 = rx >> fc->hs, y0 = ry >> fc->vs;
    if (!g->p || !fc->p) continue;
    if (g->w > fc->w - x0 || g->h > fc->h - y0) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (uint32_t y = 0; y < g->h; y++)
      memcpy(fc->p + (size_t)(y0 + y) * fc->w + x0, g->p + (size_t)y * g->w,
             g->w * sizeof(int32_t));
  }
out:
  jx_mimg_free(&gi);
  return err;
}

typedef struct {
  jx_ctx *x;
  jx_frame *f;
  const uint8_t *base;
  uint64_t *off, *len;
  jx_br *sbr; /* non-NULL when the frame is a single section */
  jx_mimg gm;
  uint32_t stop;
  jx_tree gt;
  jx_code gc;
  jx_vd *vd;
  float lfq[3];
  uint32_t pass;
  struct patch *patches;
  uint32_t npatch;
  jx_blend *pblend; /* 1 + nec entries per patch */
  int err;
} fstate;

static void sec_br(fstate *s, uint32_t idx, jx_br *br) {
  if (s->sbr) *br = *s->sbr;
  else jx_br_init(br, s->base + s->off[idx], (size_t)s->len[idx]);
}

static int do_lfgroup(fstate *s, uint32_t lg, jx_br *br) {
  jx_frame *f = s->f;
  int err;
  if (s->vd && (err = jx_vd_lfgroup(s->vd, br, lg, 0, &s->gt, &s->gc)))
    return err;
  uint32_t rs = f->gdim * 8;
  err = mod_group(br, &s->gm, s->stop, 1 + f->nlf + lg, &s->gt, &s->gc,
                  (lg % f->lgx) * rs, (lg / f->lgx) * rs, rs, 3, 1000);
  if (err) return err;
  if (s->vd && (err = jx_vd_lfgroup(s->vd, br, lg, 1, &s->gt, &s->gc)))
    return err;
  return jx_br_bad(br) ? PD_ERR_CORRUPT : PD_OK;
}

static int do_group(fstate *s, uint32_t g, jx_br *br) {
  jx_frame *f = s->f;
  int err, mins, maxs;
  if (s->vd && (err = jx_vd_group(s->vd, br, s->pass, g))) return err;
  get_bracket(f, s->pass, &mins, &maxs);
  uint32_t sid = 1 + 3 * f->nlf + 17 + f->ngroups * s->pass + g;
  err = mod_group(br, &s->gm, s->stop, sid, &s->gt, &s->gc,
                  (g % f->gx) * f->gdim, (g / f->gx) * f->gdim, f->gdim,
                  mins, maxs);
  if (err) return err;
  return jx_br_bad(br) ? PD_ERR_CORRUPT : PD_OK;
}

static void lf_task(void *ctx, int i) {
  fstate *s = (fstate *)ctx;
  jx_br br;
  sec_br(s, 1 + (uint32_t)i, &br);
  int err = do_lfgroup(s, (uint32_t)i, &br);
  if (err) s->err = err;
}

static void group_task(void *ctx, int i) {
  fstate *s = (fstate *)ctx;
  jx_br br;
  sec_br(s, 2 + s->f->nlf + s->pass * s->f->ngroups + (uint32_t)i, &br);
  int err = do_group(s, (uint32_t)i, &br);
  if (err) s->err = err;
}

struct patch {
  uint32_t ref, sx, sy, w, h;
  int64_t x, y;
};

static int read_patches(fstate *s, jx_br *br) {
  jx_ctx *x = s->x;
  uint32_t nb = 1 + x->m.nec, cap = 0;
  uint64_t area = (uint64_t)s->f->cw * s->f->ch, lim = 1024 + area / 4;
  jx_code c;
  jx_dec d;
  memset(&d, 0, sizeof(d));
  int err = jx_code_read(br, 10, &c, 0);
  if (err) return err;
  if ((err = jx_dec_init(&d, &c, br))) goto out;
  uint32_t nref = jx_dec_uint(&d, br, 0);
  if (nref > lim) err = PD_ERR_CORRUPT;
  for (uint32_t r = 0; r < nref && !err; r++) {
    struct patch t;
    t.ref = jx_dec_uint(&d, br, 1);
    t.sx = jx_dec_uint(&d, br, 3);
    t.sy = jx_dec_uint(&d, br, 3);
    t.w = jx_dec_uint(&d, br, 2) + 1;
    t.h = jx_dec_uint(&d, br, 2) + 1;
    uint32_t cnt = jx_dec_uint(&d, br, 7);
    if (t.ref > 3 || cnt > lim || d.err || jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      break;
    }
    const jx_plane_set *rp = &x->raw[t.ref];
    if (!rp->p || !t.w || !t.h || (uint64_t)t.sx + t.w > rp->w ||
        (uint64_t)t.sy + t.h > rp->h) {
      err = PD_ERR_CORRUPT;
      break;
    }
    for (uint32_t i = 0; i <= cnt && !err; i++) {
      if (s->npatch == cap) {
        if (cap > lim) {
          err = PD_ERR_CORRUPT;
          break;
        }
        cap = cap ? cap * 2 : 64;
        void *np = realloc(s->patches, cap * sizeof(struct patch));
        if (np) s->patches = (struct patch *)np;
        void *nq = realloc(s->pblend, (size_t)cap * nb * sizeof(jx_blend));
        if (nq) s->pblend = (jx_blend *)nq;
        if (!np || !nq) {
          err = PD_ERR_NOMEM;
          break;
        }
      }
      uint32_t px = jx_dec_uint(&d, br, i ? 6 : 4);
      uint32_t py = jx_dec_uint(&d, br, i ? 6 : 4);
      t.x = i ? t.x + jx_unpack_signed(px) : (int64_t)px;
      t.y = i ? t.y + jx_unpack_signed(py) : (int64_t)py;
      if (t.x < 0 || t.y < 0 || t.x + t.w > s->f->cw ||
          t.y + t.h > s->f->ch)
        err = PD_ERR_CORRUPT;
      jx_blend *b = s->pblend + (size_t)s->npatch * nb;
      for (uint32_t k = 0; k < nb && !err; k++) {
        b[k] = (jx_blend){jx_dec_uint(&d, br, 5), 0, 0, 0};
        if (b[k].mode > 7) err = PD_ERR_CORRUPT;
        if (b[k].mode >= 4 && x->m.nec > 1)
          b[k].alpha = jx_dec_uint(&d, br, 8);
        if (b[k].mode >= 3) b[k].clamp = jx_dec_uint(&d, br, 9);
        if (b[k].mode >= 4 && b[k].alpha >= x->m.nec) err = PD_ERR_CORRUPT;
      }
      if (d.err || jx_br_bad(br)) err = PD_ERR_CORRUPT;
      if (!err) s->patches[s->npatch++] = t;
    }
  }
  if (!err) err = jx_dec_end(&d);
out:
  jx_dec_free(&d);
  jx_code_free(&c);
  return err;
}

PD_INLINE float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* pl holds np planes of cw * ch, nc of them color; NULL planes are skipped */
static int draw_patches(fstate *s, float **pl, uint32_t nc) {
  jx_ctx *x = s->x;
  uint32_t np = nc + x->m.nec, nb = 1 + x->m.nec, cw = s->f->cw;
  float *bg = (float *)malloc(2 * np * sizeof(float));
  if (!bg) return PD_ERR_NOMEM;
  float *fg = bg + np;
  for (uint32_t i = 0; i < s->npatch; i++) {
    const struct patch *t = &s->patches[i];
    const jx_blend *bl = s->pblend + (size_t)i * nb;
    const jx_plane_set *r = &x->raw[t->ref];
    if (r->np != np) {
      free(bg);
      return PD_ERR_CORRUPT;
    }
    size_t rn = (size_t)r->w * r->h;
    for (uint32_t y = 0; y < t->h; y++)
      for (uint32_t xx = 0; xx < t->w; xx++) {
        size_t o = (size_t)(t->y + y) * cw + (size_t)t->x + xx;
        size_t q = (size_t)(t->sy + y) * r->w + t->sx + xx;
        for (uint32_t c = 0; c < np; c++) {
          bg[c] = pl[c] ? pl[c][o] : 0;
          fg[c] = r->p[rn * c + q];
        }
        for (uint32_t c = 0; c < np; c++) {
          const jx_blend *b = &bl[c < nc ? 0 : c - nc + 1];
          if (!pl[c] || !b->mode) continue;
          float v = fg[c], u = bg[c];
          if (b->mode == 1) u = v;
          if (b->mode == 2) u += v;
          if (b->mode == 3) u *= b->clamp ? clamp01(v) : v;
          if (b->mode >= 4) {
            /* odd modes swap which layer is on top */
            uint32_t ai = nc + b->alpha;
            int below = b->mode & 1, pre = x->m.ec[b->alpha].assoc != 0;
            float top = below ? u : v, bot = below ? v : u;
            float ta = below ? bg[ai] : fg[ai], ba = below ? fg[ai] : bg[ai];
            if (b->clamp) ta = clamp01(ta);
            if (b->mode >= 6) {
              u = c == ai ? bot : bot + top * ta;
            } else {
              float na = ta + ba * (1 - ta);
              if (c == ai) u = na;
              else if (pre) u = top + bot * (1 - ta);
              else u = na > 0 ? (top * ta + bot * ba * (1 - ta)) / na : 0;
            }
          }
          pl[c][o] = u;
        }
      }
  }
  free(bg);
  return PD_OK;
}

static int lf_global(fstate *s, jx_br *br) {
  jx_ctx *x = s->x;
  jx_frame *f = s->f;
  int err, fe = 0;
  if (f->flags & JX_SPLINES) return PD_ERR_UNSUPPORTED;
  if ((f->flags & JX_PATCHES) && (err = read_patches(s, br))) return err;
  /* film grain strengths; the grain itself is not synthesized */
  if (f->flags & JX_NOISE)
    for (int i = 0; i < 8; i++) jx_bits(br, 10);
  s->lfq[0] = 1.0f / 32;
  s->lfq[1] = 1.0f / 4;
  s->lfq[2] = 1.0f / 2;
  if (!jx_bits(br, 1))
    for (int i = 0; i < 3; i++) s->lfq[i] = jx_f16(br, &fe);
  if (fe) return PD_ERR_CORRUPT;
  for (int i = 0; i < 3; i++) s->lfq[i] *= 1.0f / 128;
  if (!f->modular) {
    if ((err = jx_vd_new(&s->vd, &x->m, f, s->lfq))) return err;
    if ((err = jx_vd_lfglobal(s->vd, br))) return err;
    if (f->flags & JX_LFFRAME) {
      const jx_plane_set *lf = &x->lf[f->lf_level & 3];
      if ((err = jx_vd_set_lf(s->vd, lf->p, lf->w, lf->h))) return err;
    }
  }
  if (jx_bits(br, 1)) {
    size_t lim = 1024 + (size_t)f->cw * f->ch * (x->ncolor + x->m.nec) / 16;
    if (lim > (1u << 22)) lim = 1u << 22;
    if ((err = jx_tree_read(br, &s->gt, &s->gc, lim))) return err;
  }
  jx_mimg *gm = &s->gm;
  gm->bitdepth = (int)x->m.bits;
  uint32_t nc = f->modular ? (x->m.xyb ? 3 : x->ncolor) : 0;
  if (f->ycbcr && f->modular &&
      (f->jup[0] | f->jup[1] | f->jup[2]))
    return PD_ERR_UNSUPPORTED;
  for (uint32_t i = 0; i < nc; i++) {
    jx_chan c = {f->cw, f->ch, 0, 0, NULL};
    if ((err = ch_insert(gm, gm->nch, c))) return err;
  }
  for (uint32_t i = 0; i < x->m.nec; i++) {
    uint32_t e = f->ec_ups[i] << x->m.ec[i].shift;
    if (e > 64 || e < f->ups) return PD_ERR_CORRUPT;
    int sh = jx_ceillog2(e) - jx_ceillog2(f->ups);
    uint32_t w = (uint32_t)(((uint64_t)f->cw * f->ups + e - 1) / e);
    uint32_t h = (uint32_t)(((uint64_t)f->ch * f->ups + e - 1) / e);
    if (f->type == 1) w = f->cw, h = f->ch, sh = 0;
    jx_chan c = {w, h, sh, sh, NULL};
    if ((err = ch_insert(gm, gm->nch, c))) return err;
  }
  err = jx_mod_stream(br, gm, 0, &s->gt, &s->gc, f->gdim, &s->stop);
  if (err) return err;
  return jx_br_bad(br) ? PD_ERR_CORRUPT : PD_OK;
}

static float half_to_float(uint32_t v) {
  uint32_t e = (v >> 10) & 31, m = v & 1023;
  float f;
  if (e == 0) {
    f = (float)m * (1.0f / 16777216.0f);
  } else if (e == 31) {
    f = m ? 0.0f : 65504.0f;
  } else {
    f = (float)(m + 1024);
    int sh = (int)e - 25;
    while (sh > 0) f *= 2, sh--;
    while (sh < 0) f *= 0.5f, sh++;
  }
  return (v >> 15) ? -f : f;
}

static int chan_to_float(const jx_chan *c, uint32_t bits, uint32_t exp,
                         float *out, uint32_t w, uint32_t h) {
  if (!c->p || c->w != w || c->h != h) return PD_ERR_CORRUPT;
  size_t n = (size_t)w * h;
  if (exp == 0) {
    float s = 1.0f / (float)((1ull << bits) - 1);
    for (size_t i = 0; i < n; i++) out[i] = (float)c->p[i] * s;
  } else if (bits == 32 && exp == 8) {
    for (size_t i = 0; i < n; i++) memcpy(&out[i], &c->p[i], 4);
  } else if (bits == 16 && exp == 5) {
    for (size_t i = 0; i < n; i++)
      out[i] = half_to_float((uint32_t)c->p[i] & 0xFFFF);
  } else {
    return PD_ERR_UNSUPPORTED;
  }
  return PD_OK;
}

typedef struct {
  const float *in;
  float *out, k[8][8][25];
  uint32_t w, h, ow, oh, n;
} up_ctx;

static void up_task(void *ctx, int i) {
  const up_ctx *t = (const up_ctx *)ctx;
  uint32_t n = t->n, w = t->w;
  const float *r[5];
  for (int k = 0; k < 5; k++) {
    int64_t y = (int64_t)i + k - 2;
    while (y < 0 || y >= t->h) y = y < 0 ? -y - 1 : 2 * (int64_t)t->h - 1 - y;
    r[k] = t->in + (size_t)y * w;
  }
  for (uint32_t x = 0; x < w; x++) {
    float v[25], lo, hi;
    for (int j = 0; j < 5; j++) {
      int64_t q = (int64_t)x + j - 2;
      while (q < 0 || q >= w) q = q < 0 ? -q - 1 : 2 * (int64_t)w - 1 - q;
      for (int k = 0; k < 5; k++) v[k * 5 + j] = r[k][q];
    }
    lo = hi = v[0];
    for (int k = 1; k < 25; k++) {
      if (v[k] < lo) lo = v[k];
      if (v[k] > hi) hi = v[k];
    }
    for (uint32_t sy = 0; sy < n && (uint32_t)i * n + sy < t->oh; sy++)
      for (uint32_t sx = 0; sx < n && x * n + sx < t->ow; sx++) {
        float a = 0;
        for (int k = 0; k < 25; k++) a += v[k] * t->k[sy][sx][k];
        t->out[(size_t)((uint32_t)i * n + sy) * t->ow + x * n + sx] =
            a < lo ? lo : a > hi ? hi : a;
      }
  }
}

/* edge-aware 5x5 upsampling by n = 2, 4 or 8, clamped to the source range */
static int upsample(const jx_meta *m, const float *in, uint32_t w, uint32_t h,
                    uint32_t n, float *out, uint32_t ow, uint32_t oh,
                    int threads) {
  if (n != 2 && n != 4 && !(n == 8 && m->has_up8)) return PD_ERR_UNSUPPORTED;
  if ((ow + n - 1) / n != w || (oh + n - 1) / n != h) return PD_ERR_CORRUPT;
  const float *wt = n == 2 ? m->up2 : n == 4 ? m->up4 : m->up8;
  up_ctx *t = (up_ctx *)malloc(sizeof(up_ctx));
  if (!t) return PD_ERR_NOMEM;
  t->in = in, t->out = out, t->n = n;
  t->w = w, t->h = h, t->ow = ow, t->oh = oh;
  uint32_t half = n / 2, dim = 5 * half;
  for (uint32_t sy = 0; sy < n; sy++)
    for (uint32_t sx = 0; sx < n; sx++)
      for (uint32_t k = 0; k < 25; k++) {
        /* one quadrant is stored, as a symmetric matrix */
        uint32_t fy = sy < half ? sy : n - 1 - sy;
        uint32_t fx = sx < half ? sx : n - 1 - sx;
        uint32_t ky = sy < half ? k / 5 : 4 - k / 5;
        uint32_t kx = sx < half ? k % 5 : 4 - k % 5;
        uint32_t a = fy * 5 + ky, b = fx * 5 + kx;
        uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
        t->k[sy][sx][k] = wt[dim * lo - lo * (lo + 1) / 2 + hi];
      }
  pd_parallel_for((int)h, threads, up_task, t);
  free(t);
  return PD_OK;
}

static int keep_planes(jx_plane_set *r, const float *p, uint32_t w, uint32_t h,
                       uint32_t np) {
  size_t sz = (size_t)w * h * np * sizeof(float);
  free(r->p);
  r->p = (float *)malloc(sz);
  if (!r->p) return PD_ERR_NOMEM;
  memcpy(r->p, p, sz);
  r->w = w, r->h = h, r->np = np;
  return PD_OK;
}

/* frame output: planes of fw * fh, color first, then extra channels */
static int frame_planes(fstate *s, float **out) {
  jx_ctx *x = s->x;
  jx_frame *f = s->f;
  uint32_t w = f->cw, h = f->ch, nec = x->m.nec;
  uint32_t fw = f->type == 1 ? w : f->w, fh = f->type == 1 ? h : f->h;
  uint32_t nc = f->modular && !x->m.xyb ? x->ncolor : 3, np = nc + nec;
  size_t n = (size_t)w * h, fn = (size_t)fw * fh;
  jx_mimg *gm = &s->gm;
  uint32_t mc = f->modular ? nc : 0;
  if (gm->nch != mc + nec) return PD_ERR_CORRUPT;
  int err = PD_OK;
  float *pl = (float *)malloc(fn * np * sizeof(float));
  float **p = (float **)calloc(np, sizeof(float *)); /* before upsampling */
  float **q = (float **)calloc(np, sizeof(float *)); /* frame-size subset */
  if (!pl || !p || !q) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  for (uint32_t c = 0; c < np; c++) {
    const jx_chan *g = c < nc ? NULL : &gm->ch[mc + c - nc];
    uint32_t cw = g ? g->w : w, ch = g ? g->h : h;
    p[c] = cw == fw && ch == fh
               ? pl + fn * c
               : (float *)malloc((size_t)cw * ch * sizeof(float));
    if (!p[c]) {
      err = PD_ERR_NOMEM;
      goto out;
    }
    if (cw == w && ch == h) q[c] = p[c];
    if (g && (err = chan_to_float(g, x->m.ec[c - nc].bits,
                                  x->m.ec[c - nc].exp_bits, p[c], cw, ch)))
      goto out;
  }
  if (!f->modular) {
    jx_vd_finish(s->vd, p, x->threads);
  } else if (x->m.xyb) {
    for (int c = 0; c < 3; c++)
      if (!gm->ch[c].p || gm->ch[c].w != w || gm->ch[c].h != h) {
        err = PD_ERR_CORRUPT;
        goto out;
      }
    for (size_t i = 0; i < n; i++) {
      float Y = (float)gm->ch[0].p[i], X = (float)gm->ch[1].p[i];
      float B = (float)gm->ch[2].p[i] + Y;
      p[0][i] = X * s->lfq[0];
      p[1][i] = Y * s->lfq[1];
      p[2][i] = B * s->lfq[2];
    }
  } else {
    for (uint32_t c = 0; c < nc && !err; c++)
      err = chan_to_float(&gm->ch[c], x->m.bits, x->m.exp_bits, p[c], w, h);
  }
  if (err) goto out;
  if (nc == 3) err = jx_filters(s->vd, f, p, x->threads);
  else if (f->gab || f->epf_iters) err = PD_ERR_UNSUPPORTED;
  if (!err && s->npatch) err = draw_patches(s, q, nc);
  if (err) goto out;
  for (uint32_t c = 0; c < np; c++) {
    if (p[c] == pl + fn * c) continue;
    uint32_t cw = c < nc ? w : gm->ch[mc + c - nc].w;
    uint32_t ch = c < nc ? h : gm->ch[mc + c - nc].h;
    uint32_t e =
        c < nc ? f->ups : f->ec_ups[c - nc] << x->m.ec[c - nc].shift;
    if ((err = upsample(&x->m, p[c], cw, ch, e, pl + fn * c, fw, fh,
                        x->threads)))
      goto out;
  }
  if (f->type == 1) {
    err = keep_planes(&x->lf[(f->lf_level - 1) & 3], pl, fw, fh, np);
    goto out;
  }
  if (f->save_before_ct &&
      (err = keep_planes(&x->raw[f->save_ref], pl, fw, fh, np)))
    goto out;
  if (f->type == 2) goto out;
  if (nc == 3) {
    float *rgb[3] = {pl, pl + fn, pl + 2 * fn};
    err = jx_to_rgb(&x->m, f, rgb, fn, x->threads);
  }
  if (nc > x->ncolor) {
    memcpy(pl, pl + fn, fn * sizeof(float));
    memmove(pl + fn, pl + 3 * fn, fn * nec * sizeof(float));
  }
out:
  if (p && pl)
    for (uint32_t c = 0; c < np; c++)
      if (p[c] != pl + fn * c) free(p[c]);
  free(p);
  free(q);
  if (err) {
    free(pl);
    return err;
  }
  *out = pl;
  return PD_OK;
}

static int read_toc(jx_br *br, const jx_frame *f, uint64_t **off,
                    uint64_t **len, uint32_t *nsec) {
  static const uint32_t ds[4] = {JX_BO(10, 0), JX_BO(14, 1024),
                                 JX_BO(22, 17408), JX_BO(30, 4211712)};
  uint64_t ns = (f->ngroups == 1 && f->npass == 1)
                    ? 1
                    : 2 + (uint64_t)f->nlf + (uint64_t)f->ngroups * f->npass;
  if (ns > (1u << 22)) return PD_ERR_LIMIT;
  uint32_t n = (uint32_t)ns;
  uint32_t *perm = (uint32_t *)malloc(n * sizeof(uint32_t));
  uint64_t *sz = (uint64_t *)malloc(n * sizeof(uint64_t));
  uint64_t *o = (uint64_t *)malloc(n * sizeof(uint64_t));
  uint64_t *l = (uint64_t *)malloc(n * sizeof(uint64_t));
  int err = PD_OK;
  if (!perm || !sz || !o || !l) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  int permuted = (int)jx_bits(br, 1);
  if (permuted) {
    if ((err = jx_read_perm(br, n, 0, perm))) goto out;
  } else {
    for (uint32_t i = 0; i < n; i++) perm[i] = i;
  }
  jx_zpad(br);
  for (uint32_t i = 0; i < n; i++) {
    sz[i] = jx_u32(br, ds);
    if (jx_br_bad(br)) {
      err = PD_ERR_CORRUPT;
      goto out;
    }
  }
  jx_zpad(br);
  uint64_t acc = 0;
  uint64_t *po = (uint64_t *)malloc(n * sizeof(uint64_t));
  if (!po) {
    err = PD_ERR_NOMEM;
    goto out;
  }
  for (uint32_t i = 0; i < n; i++) {
    po[i] = acc;
    acc += sz[i];
  }
  for (uint32_t i = 0; i < n; i++) {
    o[i] = po[perm[i]];
    l[i] = sz[perm[i]];
  }
  free(po);
  *nsec = n;
out:
  free(perm);
  free(sz);
  if (err) {
    free(o);
    free(l);
    return err;
  }
  *off = o;
  *len = l;
  return PD_OK;
}

/* decodes one frame; *pos is the byte offset of its header */
static int decode_frame(jx_ctx *x, const uint8_t *cs, size_t n, size_t *pos,
                        jx_frame *f, float **planes) {
  jx_br br;
  jx_br_init(&br, cs + *pos, n - *pos);
  int err = read_frame_header(&br, &x->m, f);
  if (err) return err;
  fstate s;
  memset(&s, 0, sizeof(s));
  s.x = x;
  s.f = f;
  uint32_t nsec;
  if ((err = read_toc(&br, f, &s.off, &s.len, &nsec))) return err;
  size_t hdr = jx_br_pos(&br) / 8;
  if (jx_br_bad(&br)) {
    err = PD_ERR_CORRUPT;
    goto out;
  }
  uint64_t total = 0;
  for (uint32_t i = 0; i < nsec; i++) {
    total += s.len[i];
    if (s.off[i] + s.len[i] > n - *pos - hdr) {
      err = PD_ERR_CORRUPT;
      goto out;
    }
  }
  s.base = cs + *pos + hdr;
  jx_br sbr;
  if (nsec == 1) {
    jx_br_init(&sbr, s.base, (size_t)s.len[0]);
    s.sbr = &sbr;
  }
  jx_br b0;
  sec_br(&s, 0, &b0);
  if ((err = lf_global(&s, &b0))) goto out;
  if (s.sbr) sbr = b0;
  if (s.sbr || x->threads == 1) {
    for (uint32_t i = 0; i < f->nlf && !err; i++) {
      jx_br b;
      sec_br(&s, 1 + i, &b);
      err = do_lfgroup(&s, i, &b);
      if (s.sbr) sbr = b;
    }
  } else {
    pd_parallel_for((int)f->nlf, x->threads, lf_task, &s);
    err = s.err;
  }
  if (err) goto out;
  if (s.vd) {
    jx_br b;
    sec_br(&s, 1 + f->nlf, &b);
    if ((err = jx_vd_hfglobal(s.vd, &b, &s.gt, &s.gc))) goto out;
    if (s.sbr) sbr = b;
  }
  for (uint32_t p = 0; p < f->npass && !err; p++) {
    s.pass = p;
    if (s.sbr || x->threads == 1) {
      for (uint32_t g = 0; g < f->ngroups && !err; g++) {
        jx_br b;
        sec_br(&s, 2 + f->nlf + p * f->ngroups + g, &b);
        err = do_group(&s, g, &b);
        if (s.sbr) sbr = b;
      }
    } else {
      pd_parallel_for((int)f->ngroups, x->threads, group_task, &s);
      err = s.err;
    }
  }
  if (err) goto out;
  if ((err = jx_mod_undo(&s.gm, 0))) goto out;
  err = frame_planes(&s, planes);
  *pos += hdr + (size_t)total;
out:
  jx_vd_free(s.vd);
  free(s.patches);
  free(s.pblend);
  jx_mimg_free(&s.gm);
  jx_tree_free(&s.gt);
  jx_code_free(&s.gc);
  free(s.off);
  free(s.len);
  return err;
}

static int byte_kind1(uint8_t b) {
  if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z')) return 0;
  if ((b >= '0' && b <= '9') || b == '.' || b == ',') return 1;
  if (b == 0) return 2;
  if (b == 1) return 3;
  if (b < 16) return 4;
  if (b == 255) return 6;
  if (b > 240) return 5;
  return 7;
}

static int byte_kind2(uint8_t b) {
  if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z')) return 0;
  if ((b >= '0' && b <= '9') || b == '.' || b == ',') return 1;
  if (b < 16) return 2;
  if (b > 240) return 3;
  return 4;
}

static int read_icc(jx_br *br, jx_meta *m) {
  uint64_t sz = jx_u64(br);
  if (sz > (1u << 24)) return PD_ERR_LIMIT;
  jx_code c;
  jx_dec d;
  int err = jx_code_read(br, 41, &c, 0);
  if (err) return err;
  uint8_t *b = (uint8_t *)malloc(sz ? (size_t)sz : 1);
  if (!b) {
    jx_code_free(&c);
    return PD_ERR_NOMEM;
  }
  if (!(err = jx_dec_init(&d, &c, br))) {
    for (size_t i = 0; i < sz; i++) {
      uint8_t b1 = i > 0 ? b[i - 1] : 0, b2 = i > 1 ? b[i - 2] : 0;
      uint32_t ctx =
          i <= 128 ? 0 : 1 + (uint32_t)byte_kind1(b1) + 8u * byte_kind2(b2);
      uint32_t v = jx_dec_uint(&d, br, ctx);
      if (v > 255 || d.err || jx_br_bad(br)) {
        err = PD_ERR_CORRUPT;
        break;
      }
      b[i] = (uint8_t)v;
    }
    if (!err) err = jx_dec_end(&d);
  }
  jx_dec_free(&d);
  jx_code_free(&c);
  if (!err) {
    pd_buf o = {0};
    if (jx_icc_unpack(b, (size_t)sz, &o) == PD_OK) {
      m->icc = o.p;
      m->icc_len = o.n;
    } else {
      pd_buf_free(&o);
    }
  }
  free(b);
  return err;
}

/* collects the codestream from a bare stream or an ISOBMFF container */
static int get_codestream(const uint8_t *d, size_t n, pd_buf *cs,
                          const uint8_t **p, size_t *len) {
  if (n >= 2 && d[0] == 0xFF && d[1] == 0x0A) {
    *p = d;
    *len = n;
    return PD_OK;
  }
  static const uint8_t sig[12] = {0, 0, 0, 0x0C, 'J',  'X',
                                  'L', ' ', 0x0D, 0x0A, 0x87, 0x0A};
  if (n < 12 || memcmp(d, sig, 12)) return PD_ERR_CORRUPT;
  size_t pos = 12;
  int got = 0;
  while (pos + 8 <= n) {
    uint64_t sz = pd_rd_be32(d + pos);
    size_t hl = 8;
    if (sz == 1) {
      if (pos + 16 > n) return PD_ERR_CORRUPT;
      sz = (uint64_t)pd_rd_be32(d + pos + 8) << 32 | pd_rd_be32(d + pos + 12);
      hl = 16;
    } else if (sz == 0) {
      sz = n - pos;
    }
    if (sz < hl || sz > n - pos) return PD_ERR_CORRUPT;
    const uint8_t *t = d + pos + 4;
    const uint8_t *body = d + pos + hl;
    size_t bl = (size_t)sz - hl;
    if (!memcmp(t, "jxlc", 4)) {
      if (got) return PD_ERR_CORRUPT;
      *p = body;
      *len = bl;
      return PD_OK;
    }
    if (!memcmp(t, "jxlp", 4)) {
      if (bl < 4) return PD_ERR_CORRUPT;
      if (pd_buf_put(cs, body + 4, bl - 4)) return PD_ERR_NOMEM;
      got = 1;
      if (pd_rd_be32(body) & 0x80000000u) break;
    }
    pos += (size_t)sz;
  }
  if (!got) return PD_ERR_CORRUPT;
  *p = cs->p;
  *len = cs->n;
  return PD_OK;
}

static int alpha_index(const jx_meta *m) {
  for (uint32_t i = 0; i < m->nec; i++)
    if (m->ec[i].type == 0) return (int)i;
  return -1;
}

/* the frame replaces every pixel of every channel */
static int is_whole(const jx_ctx *x, const jx_frame *f) {
  if (f->bl.mode || f->x0 || f->y0 || f->w != x->m.xsize ||
      f->h != x->m.ysize)
    return 0;
  for (uint32_t i = 0; i < x->m.nec; i++)
    if (f->ecbl[i].mode) return 0;
  return 1;
}

/* canvas = blend(ref[source], frame), channel by channel */
static int blend_frame(jx_ctx *x, const jx_frame *f, const float *fp,
                       float *canvas, const jx_plane_set *refs) {
  uint32_t W = x->m.xsize, H = x->m.ysize, np = x->nplanes;
  size_t cn = (size_t)W * H, fn = (size_t)f->w * f->h;
  for (uint32_t c = 0; c < np; c++) {
    const jx_blend *b = c < x->ncolor ? &f->bl : &f->ecbl[c - x->ncolor];
    const jx_plane_set *bg = &refs[b->source & 3];
    float *o = canvas + cn * c;
    if (bg->p && bg->w == W && bg->h == H)
      memcpy(o, bg->p + cn * c, cn * sizeof(float));
    else
      memset(o, 0, cn * sizeof(float));
  }
  for (uint32_t c = 0; c < np; c++) {
    const jx_blend *b = c < x->ncolor ? &f->bl : &f->ecbl[c - x->ncolor];
    uint32_t ai = x->ncolor + b->alpha;
    int premul = b->alpha < x->m.nec && x->m.ec[b->alpha].assoc;
    int is_alpha = c >= x->ncolor && c - x->ncolor == b->alpha;
    float *o = canvas + cn * c;
    const float *fg = fp + fn * c;
    const float *fa = ai < np ? fp + fn * ai : NULL;
    const float *ba = ai < np ? canvas + cn * ai : NULL;
    for (uint32_t y = 0; y < f->h; y++) {
      int64_t cy = (int64_t)y + f->y0;
      if (cy < 0 || cy >= H) continue;
      for (uint32_t xx = 0; xx < f->w; xx++) {
        int64_t cx = (int64_t)xx + f->x0;
        if (cx < 0 || cx >= W) continue;
        size_t ci = (size_t)cy * W + (size_t)cx, fi = (size_t)y * f->w + xx;
        float v = fg[fi], bv = o[ci];
        float a = fa ? fa[fi] : 1.0f, bA = ba ? ba[ci] : 1.0f;
        if (b->clamp) a = a < 0 ? 0 : a > 1 ? 1 : a;
        switch (b->mode) {
        case 0: o[ci] = v; break;
        case 1: o[ci] = bv + v; break;
        case 2:
          if (is_alpha) {
            o[ci] = a + bA * (1 - a);
          } else if (premul) {
            o[ci] = v + bv * (1 - a);
          } else {
            float na = a + bA * (1 - a);
            o[ci] = na > 0 ? (v * a + bv * bA * (1 - a)) / na : 0;
          }
          break;
        case 3: o[ci] = is_alpha ? bv : bv + v * a; break;
        default:
          if (b->clamp) v = v < 0 ? 0 : v > 1 ? 1 : v;
          o[ci] = bv * v;
          break;
        }
      }
    }
  }
  return PD_OK;
}

typedef struct {
  const jx_meta *m;
  const float *src[4];
  uint32_t ch;
  pd_image *out;
} img_ctx;

enum { IMG_BAND = 32 };

static void image_task(void *ctx, int i) {
  const img_ctx *t = (const img_ctx *)ctx;
  uint32_t W = t->m->xsize, H = t->m->ysize, ch = t->ch, ow = t->out->width;
  uint32_t y1 = (uint32_t)(i + 1) * IMG_BAND;
  int o = t->m->orientation, d8 = t->out->depth == 8;
  float mx = d8 ? 255.0f : 65535.0f;
  uint8_t *px = t->out->pixels;
  for (uint32_t y = (uint32_t)i * IMG_BAND; y < H && y < y1; y++) {
    int64_t tx = o == 2 || o == 3 ? W - 1 : 0;
    int64_t ty = o == 3 || o == 4 ? H - 1 - y : y;
    int64_t step = o == 2 || o == 3 ? -1 : 1;
    if (o > 4) {
      tx = o == 6 || o == 7 ? H - 1 - y : y;
      ty = o == 7 || o == 8 ? W - 1 : 0;
      step = o == 7 || o == 8 ? -(int64_t)ow : (int64_t)ow;
    }
    int64_t at = (ty * ow + tx) * ch;
    step *= ch;
    for (uint32_t c = 0; c < ch; c++) {
      const float *s = t->src[c] + (size_t)y * W;
      uint8_t *d1 = px + (d8 ? at + c : 0);
      for (uint32_t x = 0; x < W; x++) {
        float v = s[x] * mx + 0.5f;
        v = v > 0 ? v : 0;
        uint32_t q = (uint32_t)(v < mx ? v : mx);
        if (d8) {
          d1[(int64_t)x * step] = (uint8_t)q;
        } else {
          uint16_t u = (uint16_t)q;
          memcpy(px + (at + c + (int64_t)x * step) * 2, &u, 2);
        }
      }
    }
  }
}

static int to_image(const jx_ctx *x, const float *cv, pd_image *out) {
  const jx_meta *m = &x->m;
  uint32_t W = m->xsize, H = m->ysize;
  int ai = alpha_index(m), o = m->orientation;
  uint32_t ch = x->ncolor + (ai >= 0);
  int err = pd_image_alloc(out, o > 4 ? H : W, o > 4 ? W : H, ch,
                           m->bits > 8 || m->exp_bits ? 16 : 8);
  if (err) return err;
  size_t cn = (size_t)W * H;
  img_ctx t = {m, {NULL}, ch, out};
  for (uint32_t c = 0; c < x->ncolor; c++) t.src[c] = cv + cn * c;
  if (ai >= 0) t.src[x->ncolor] = cv + cn * (x->ncolor + (uint32_t)ai);
  pd_parallel_for((int)((H + IMG_BAND - 1) / IMG_BAND), x->threads, image_task,
                  &t);
  if (m->icc_len) return pd_image_set_icc(out, m->icc, m->icc_len);
  return PD_OK;
}

static int skip_frame(jx_ctx *x, const uint8_t *cs, size_t n, size_t *pos,
                      uint32_t w, uint32_t h) {
  jx_meta save = x->m;
  x->m.xsize = w;
  x->m.ysize = h;
  x->m.have_anim = 0;
  jx_br br;
  jx_br_init(&br, cs + *pos, n - *pos);
  jx_frame f;
  int err = read_frame_header(&br, &x->m, &f);
  x->m = save;
  if (err) return err;
  uint64_t *off, *len;
  uint32_t ns;
  if ((err = read_toc(&br, &f, &off, &len, &ns))) return err;
  uint64_t total = 0;
  for (uint32_t i = 0; i < ns; i++) total += len[i];
  free(off);
  free(len);
  size_t hdr = jx_br_pos(&br) / 8;
  if (jx_br_bad(&br) || total > n - *pos - hdr) return PD_ERR_CORRUPT;
  *pos += hdr + (size_t)total;
  return PD_OK;
}

int pd_jxl_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  pd_buf cb = {0};
  const uint8_t *cs;
  size_t cn;
  int err = get_codestream(d, n, &cb, &cs, &cn);
  if (err) return err;
  jx_ctx x;
  memset(&x, 0, sizeof(x));
  x.threads = pd_cpu_count();
  jx_plane_set refs[4];
  memset(refs, 0, sizeof(refs));
  float *canvas = NULL, *fp = NULL;
  jx_br br;
  jx_br_init(&br, cs, cn);
  if (cn < 2 || jx_bits(&br, 16) != 0x0AFF) {
    err = PD_ERR_CORRUPT;
    goto out;
  }
  read_size(&br, &x.m.xsize, &x.m.ysize);
  if ((err = read_meta(&br, &x.m))) goto out;
  if (!x.m.xsize || !x.m.ysize || x.m.xsize > PD_MAX_DIM ||
      x.m.ysize > PD_MAX_DIM ||
      (uint64_t)x.m.xsize * x.m.ysize > PD_MAX_PIXELS) {
    err = PD_ERR_LIMIT;
    goto out;
  }
  if (x.m.want_icc && (err = read_icc(&br, &x.m))) goto out;
  if ((err = jx_color_setup(&x.m))) goto out;
  jx_zpad(&br);
  if (jx_br_bad(&br)) {
    err = PD_ERR_CORRUPT;
    goto out;
  }
  x.ncolor = (!x.m.xyb && x.m.cspace == 1) ? 1 : 3;
  if (x.m.xyb && x.m.cspace == 1) x.ncolor = 1;
  x.nplanes = x.ncolor + x.m.nec;
  size_t pos = jx_br_pos(&br) / 8;
  if (x.m.have_preview &&
      (err = skip_frame(&x, cs, cn, &pos, x.m.prev_w, x.m.prev_h)))
    goto out;
  size_t csz = (size_t)x.m.xsize * x.m.ysize * x.nplanes;
  for (int nf = 0;; nf++) {
    if (pos >= cn || nf > 100000) {
      err = PD_ERR_CORRUPT;
      break;
    }
    jx_frame f;
    if ((err = decode_frame(&x, cs, cn, &pos, &f, &fp))) break;
    if (f.save_before_ct && f.type != 1) {
      free(refs[f.save_ref].p);
      refs[f.save_ref].p = NULL;
    }
    if (f.type == 1 || f.type == 2) {
      free(fp);
      fp = NULL;
      continue;
    }
    if (is_whole(&x, &f)) {
      free(canvas);
      canvas = fp;
      fp = NULL;
    } else {
      if (!canvas) canvas = (float *)malloc(csz * sizeof(float));
      if (!canvas) {
        err = PD_ERR_NOMEM;
        break;
      }
      if ((err = blend_frame(&x, &f, fp, canvas, refs))) break;
      free(fp);
      fp = NULL;
    }
    if (!f.is_last && !f.save_before_ct && (!f.duration || f.save_ref)) {
      free(x.raw[f.save_ref].p);
      x.raw[f.save_ref].p = NULL;
      jx_plane_set *r = &refs[f.save_ref & 3];
      if (!r->p) r->p = (float *)malloc(csz * sizeof(float));
      if (!r->p) {
        err = PD_ERR_NOMEM;
        break;
      }
      memcpy(r->p, canvas, csz * sizeof(float));
      r->w = x.m.xsize;
      r->h = x.m.ysize;
    }
    if (f.is_last || f.duration) break;
  }
  if (!err) err = to_image(&x, canvas, out);
out:
  if (err) pd_image_free(out);
  free(fp);
  free(canvas);
  for (int i = 0; i < 4; i++) {
    free(refs[i].p);
    free(x.raw[i].p);
    free(x.lf[i].p);
  }
  free(x.m.ec);
  free(x.m.icc);
  pd_buf_free(&cb);
  return err;
}

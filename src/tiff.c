#include "internal.h"
#include <stdatomic.h>

typedef struct {
  const uint8_t *d;
  size_t n;
  int be;
} tf;

static uint32_t t16(const tf *t, size_t o) {
  if (o + 2 > t->n) return 0;
  return t->be ? pd_rd_be16(t->d + o) : pd_rd_le16(t->d + o);
}

static uint32_t t32(const tf *t, size_t o) {
  if (o + 4 > t->n) return 0;
  return t->be ? pd_rd_be32(t->d + o) : pd_rd_le32(t->d + o);
}

static const uint8_t type_size[13] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8};

typedef struct {
  uint32_t type, count;
  size_t off; /* 0 when the tag is absent */
} tag;

static int tag_get(const tf *t, size_t e, tag *g) {
  g->type = t16(t, e + 2);
  g->count = t32(t, e + 4);
  if (g->type < 1 || g->type > 12) return -1;
  uint64_t sz = (uint64_t)type_size[g->type] * g->count;
  g->off = sz <= 4 ? e + 8 : t32(t, e + 8);
  if (g->off + sz > t->n) return -1;
  return 0;
}

static uint32_t tag_val(const tf *t, const tag *g, uint32_t i) {
  if (!g->off || i >= g->count) return 0;
  switch (g->type) {
  case 1:
  case 6:
  case 7:
    return t->d[g->off + i];
  case 3:
  case 8:
    return t16(t, g->off + (size_t)i * 2);
  case 4:
  case 9:
    return t32(t, g->off + (size_t)i * 4);
  default:
    return 0;
  }
}


static size_t unpackbits(const uint8_t *s, size_t n, uint8_t *dst,
                         size_t cap) {
  size_t i = 0, o = 0;
  while (i < n && o < cap) {
    int c = (int8_t)s[i++];
    if (c >= 0) {
      size_t k = (size_t)c + 1;
      if (k > n - i) k = n - i;
      if (k > cap - o) k = cap - o;
      memcpy(dst + o, s + i, k);
      o += k;
      i += (size_t)c + 1;
    } else if (c != -128) {
      if (i >= n) break;
      size_t k = (size_t)(1 - c);
      if (k > cap - o) k = cap - o;
      memset(dst + o, s[i++], k);
      o += k;
    }
  }
  return o;
}

typedef struct {
  uint16_t prefix[4096];
  uint8_t suffix[4096], first[4096];
  uint16_t len[4096];
} lzw_tab;

static size_t lzw_dec(const uint8_t *s, size_t n, uint8_t *dst, size_t cap,
                      lzw_tab *t) {
  int old = n >= 2 && s[0] == 0 && (s[1] & 1);
  uint32_t early = old ? 0 : 1;
  uint32_t next = 258, width = 9;
  int32_t prev = -1;
  for (uint32_t i = 0; i < 256; i++) {
    t->suffix[i] = t->first[i] = (uint8_t)i;
    t->len[i] = 1;
    t->prefix[i] = 0;
  }
  uint64_t acc = 0;
  uint32_t nb = 0;
  size_t sp = 0, o = 0;
  uint8_t tmp[4096];
  while (o < cap) {
    while (nb < width && sp < n) {
      if (old)
        acc |= (uint64_t)s[sp++] << nb;
      else
        acc = acc << 8 | s[sp++];
      nb += 8;
    }
    if (nb < width) break;
    uint32_t code;
    if (old) {
      code = (uint32_t)acc & ((1u << width) - 1);
      acc >>= width;
    } else {
      code = (uint32_t)(acc >> (nb - width)) & ((1u << width) - 1);
    }
    nb -= width;
    if (!old) acc &= ((uint64_t)1 << nb) - 1;
    if (code == 256) {
      next = 258;
      width = 9;
      prev = -1;
      continue;
    }
    if (code == 257) break;
    if (prev < 0) {
      if (code > 255) break;
      dst[o++] = (uint8_t)code;
      prev = (int32_t)code;
      continue;
    }
    if (code > next || (code == next && next >= 4096)) break;
    if (next < 4096) {
      t->prefix[next] = (uint16_t)prev;
      t->first[next] = t->first[prev];
      t->suffix[next] = code == next ? t->first[prev] : t->first[code];
      t->len[next] = (uint16_t)(t->len[prev] + 1);
      next++;
      if (next + early >= (1u << width) && width < 12) width++;
    }
    uint32_t l = t->len[code];
    uint8_t *w = o + l <= cap ? dst + o : tmp;
    uint32_t c = code;
    for (uint32_t k = l; k-- > 1;) {
      w[k] = t->suffix[c];
      c = t->prefix[c];
    }
    w[0] = (uint8_t)c;
    if (w == tmp) {
      memcpy(dst + o, tmp, cap - o);
      o = cap;
    } else {
      o += l;
    }
    prev = (int32_t)code;
  }
  return o;
}

static uint8_t bitrev(uint8_t b) {
  b = (uint8_t)((b & 0xf0) >> 4 | (b & 0x0f) << 4);
  b = (uint8_t)((b & 0xcc) >> 2 | (b & 0x33) << 2);
  return (uint8_t)((b & 0xaa) >> 1 | (b & 0x55) << 1);
}

typedef struct {
  tf t;
  const tag *go, *gb;
  uint64_t per_plane;
  uint32_t across, cw, chh, W, H, cs, spp, bps, comp, pred, fill;
  int tiled;
  size_t rb;
  uint8_t *s8;
  uint16_t *s16;
  atomic_int err;
} chunk_ctx;

static void chunk_task(void *vctx, int ci) {
  chunk_ctx *c = (chunk_ctx *)vctx;
  const tf *t = &c->t;
  const uint32_t cw = c->cw, cs = c->cs, spp = c->spp, bps = c->bps;
  const size_t rb = c->rb;
  uint32_t plane = (uint32_t)((uint64_t)ci / c->per_plane);
  uint32_t j = (uint32_t)((uint64_t)ci % c->per_plane);
  uint32_t x0 = (j % c->across) * cw, y0 = (j / c->across) * c->chh;
  uint32_t rows = c->tiled ? c->chh : (c->H - y0 < c->chh ? c->H - y0 : c->chh);
  size_t need = rb * rows;
  size_t off = tag_val(t, c->go, (uint32_t)ci);
  size_t cnt = c->gb->off ? tag_val(t, c->gb, (uint32_t)ci) : t->n;
  if (off >= t->n) cnt = 0;
  if (cnt > t->n - off) cnt = t->n - off;
  const uint8_t *src = t->d + off;
  uint8_t *rev = NULL, *cbuf = (uint8_t *)malloc(need ? need : 1);
  lzw_tab *lt = c->comp == 5 ? (lzw_tab *)malloc(sizeof(lzw_tab)) : NULL;
  if (c->fill == 2 && cnt) rev = (uint8_t *)malloc(cnt);
  if (!cbuf || (c->comp == 5 && !lt) || (c->fill == 2 && cnt && !rev)) {
    c->err = PD_ERR_NOMEM;
    goto out;
  }
  if (rev) {
    for (size_t k = 0; k < cnt; k++) rev[k] = bitrev(src[k]);
    src = rev;
  }
  size_t got = 0;
  if (c->comp == 1) {
    got = cnt < need ? cnt : need;
    memcpy(cbuf, src, got);
  } else if (c->comp == 32773) {
    got = unpackbits(src, cnt, cbuf, need);
  } else if (c->comp == 5) {
    got = lzw_dec(src, cnt, cbuf, need, lt);
  } else {
    pd_buf z = {0};
    pd_inflate(src, cnt, &z, 1);
    got = z.n < need ? z.n : need;
    if (got) memcpy(cbuf, z.p, got);
    pd_buf_free(&z);
  }
  if (got < need) memset(cbuf + got, 0, need - got);
  if (bps == 16) {
    for (size_t k = 0; k + 1 < need; k += 2) {
      uint16_t v = t->be ? (uint16_t)pd_rd_be16(cbuf + k)
                         : (uint16_t)pd_rd_le16(cbuf + k);
      memcpy(cbuf + k, &v, 2);
    }
  }
  if (c->pred == 2) {
    size_t ns = (size_t)cw * cs;
    for (uint32_t y = 0; y < rows; y++) {
      uint8_t *r = cbuf + (size_t)y * rb;
      if (bps == 8) {
        for (size_t k = cs; k < ns; k++) r[k] = (uint8_t)(r[k] + r[k - cs]);
      } else {
        for (size_t k = cs; k < ns; k++) {
          uint16_t a, b;
          memcpy(&a, r + 2 * k, 2);
          memcpy(&b, r + 2 * (k - cs), 2);
          a = (uint16_t)(a + b);
          memcpy(r + 2 * k, &a, 2);
        }
      }
    }
  }
  uint32_t xn = x0 + cw <= c->W ? cw : c->W - x0;
  for (uint32_t y = 0; y < rows && y0 + y < c->H; y++) {
    const uint8_t *r = cbuf + (size_t)y * rb;
    size_t base = ((size_t)(y0 + y) * c->W + x0) * spp;
    if (cs == spp && bps >= 8) {
      memcpy(bps == 16 ? (uint8_t *)(c->s16 + base) : c->s8 + base, r,
             (size_t)xn * spp * (bps / 8));
    } else if (bps == 16) {
      for (uint32_t x = 0; x < xn; x++)
        for (uint32_t k = 0; k < cs; k++) {
          uint16_t v;
          memcpy(&v, r + 2 * ((size_t)x * cs + k), 2);
          c->s16[base + (size_t)x * spp + plane + k] = v;
        }
    } else if (bps == 8) {
      for (uint32_t x = 0; x < xn; x++)
        for (uint32_t k = 0; k < cs; k++)
          c->s8[base + (size_t)x * spp + plane + k] = r[(size_t)x * cs + k];
    } else {
      uint32_t mask = (1u << bps) - 1;
      for (uint32_t x = 0; x < xn; x++)
        for (uint32_t k = 0; k < cs; k++) {
          size_t bit = ((size_t)x * cs + k) * bps;
          c->s8[base + (size_t)x * spp + plane + k] =
              (uint8_t)(r[bit >> 3] >> (8 - bps - (bit & 7)) & mask);
        }
    }
  }
out:
  free(cbuf);
  free(rev);
  free(lt);
}


#define T_COUNT 15
enum {
  I_W, I_H, I_BPS, I_COMP, I_PHOTO, I_FILL, I_SOFF, I_SPP, I_RPS, I_SBC,
  I_PLANAR, I_PRED, I_CMAP, I_TW, I_TL
};
static const uint16_t tag_ids[T_COUNT] = {256, 257, 258, 259, 262, 266, 273,
                                          277, 278, 279, 284, 317, 320, 322,
                                          323};

int pd_tiff_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 8) return PD_ERR_CORRUPT;
  tf t = {d, n, 0};
  if (d[0] == 'M' && d[1] == 'M')
    t.be = 1;
  else if (d[0] != 'I' || d[1] != 'I')
    return PD_ERR_CORRUPT;
  if (t16(&t, 2) != 42) return PD_ERR_UNSUPPORTED;
  size_t ifd = t32(&t, 4);
  if (ifd < 8 || ifd + 2 > n) return PD_ERR_CORRUPT;
  uint32_t ne = t16(&t, ifd);
  if (ifd + 2 + (size_t)ne * 12 > n) return PD_ERR_CORRUPT;

  tag tg[T_COUNT], toff = {0, 0, 0}, tbc = {0, 0, 0}, extra = {0, 0, 0};
  tag icc = {0, 0, 0}, sfmt = {0, 0, 0};
  memset(tg, 0, sizeof(tg));
  for (uint32_t i = 0; i < ne; i++) {
    size_t e = ifd + 2 + (size_t)i * 12;
    uint32_t id = t16(&t, e);
    tag g;
    if (tag_get(&t, e, &g)) continue;
    for (int k = 0; k < T_COUNT; k++)
      if (tag_ids[k] == id) tg[k] = g;
    if (id == 324) toff = g;
    if (id == 325) tbc = g;
    if (id == 338) extra = g;
    if (id == 339) sfmt = g;
    if (id == 34675) icc = g;
  }
  uint32_t W = tag_val(&t, &tg[I_W], 0), H = tag_val(&t, &tg[I_H], 0);
  uint32_t spp = tg[I_SPP].off ? tag_val(&t, &tg[I_SPP], 0) : 1;
  uint32_t bps = tg[I_BPS].off ? tag_val(&t, &tg[I_BPS], 0) : 1;
  uint32_t comp = tg[I_COMP].off ? tag_val(&t, &tg[I_COMP], 0) : 1;
  uint32_t photo = tag_val(&t, &tg[I_PHOTO], 0);
  uint32_t planar = tg[I_PLANAR].off ? tag_val(&t, &tg[I_PLANAR], 0) : 1;
  uint32_t pred = tg[I_PRED].off ? tag_val(&t, &tg[I_PRED], 0) : 1;
  uint32_t fill = tag_val(&t, &tg[I_FILL], 0);
  if (!W || !H || !spp || spp > 16) return PD_ERR_CORRUPT;
  if (!tg[I_PHOTO].off) photo = spp >= 3 ? 2 : 1;
  for (uint32_t i = 1; i < tg[I_BPS].count && i < spp; i++)
    if (tag_val(&t, &tg[I_BPS], i) != bps) return PD_ERR_UNSUPPORTED;
  if (sfmt.off && tag_val(&t, &sfmt, 0) != 1) return PD_ERR_UNSUPPORTED;
  if (bps != 1 && bps != 2 && bps != 4 && bps != 8 && bps != 16)
    return PD_ERR_UNSUPPORTED;
  if (comp != 1 && comp != 5 && comp != 8 && comp != 32946 && comp != 32773)
    return PD_ERR_UNSUPPORTED;
  if (pred != 1 && (pred != 2 || bps < 8)) return PD_ERR_UNSUPPORTED;
  if (planar != 1 && planar != 2) return PD_ERR_CORRUPT;
  uint32_t colors;
  if (photo <= 1)
    colors = 1;
  else if (photo == 2)
    colors = 3;
  else if (photo == 3)
    colors = 1;
  else
    return PD_ERR_UNSUPPORTED;
  if (spp < colors) return PD_ERR_CORRUPT;
  if (photo == 3 && (bps > 8 || tg[I_CMAP].count < 3u << bps))
    return PD_ERR_CORRUPT;
  uint32_t etype = extra.off ? tag_val(&t, &extra, 0) : 0;
  int alpha = spp > colors && (etype == 1 || etype == 2);
  int assoc = alpha && etype == 1;

  int tiled = toff.off && tg[I_TW].off && tg[I_TL].off;
  uint32_t cw, chh;
  if (tiled) {
    cw = tag_val(&t, &tg[I_TW], 0);
    chh = tag_val(&t, &tg[I_TL], 0);
    if (!cw || !chh || cw > 65536 || chh > 65536) return PD_ERR_CORRUPT;
  } else {
    cw = W;
    chh = tg[I_RPS].off ? tag_val(&t, &tg[I_RPS], 0) : H;
    if (!chh || chh > H) chh = H;
  }
  uint32_t across = (W + cw - 1) / cw, down = (H + chh - 1) / chh;
  uint64_t per_plane = (uint64_t)across * down;
  uint32_t planes = planar == 2 ? spp : 1;
  uint64_t nchunks = per_plane * planes;
  const tag *go = tiled ? &toff : &tg[I_SOFF];
  const tag *gb = tiled ? &tbc : &tg[I_SBC];
  if (!go->off || go->count < nchunks) return PD_ERR_CORRUPT;
  uint32_t cs = planar == 2 ? 1 : spp;
  size_t rb = ((size_t)cw * cs * bps + 7) / 8;
  uint32_t ratio = comp == 1 ? 1 : comp == 32773 ? 128 : 4096;
  uint64_t raw_total = (uint64_t)rb * chh * nchunks;
  if (raw_total > (uint64_t)n * ratio + ((uint64_t)1 << 24))
    return PD_ERR_CORRUPT;

  uint32_t odepth = bps == 16 ? 16 : 8;
  uint32_t och = (photo == 3 ? 3 : colors) + (alpha ? 1 : 0);
  int err = pd_image_alloc(out, W, H, och, odepth);
  if (err) return err;
  if (icc.off && icc.count && (icc.type == 7 || icc.type == 1) &&
      (err = pd_image_set_icc(out, d + icc.off, icc.count))) {
    pd_image_free(out);
    return err;
  }
  size_t nsamp = (size_t)W * H * spp;
  uint8_t *s8 = NULL;
  uint16_t *s16 = NULL;
  int direct = (photo == 1 || photo == 2) && !assoc && spp == och &&
               (bps == 8 || bps == 16);
  if (direct) {
    memset(out->pixels, 0, nsamp * (bps / 8));
    if (bps == 16)
      s16 = (uint16_t *)out->pixels;
    else
      s8 = out->pixels;
  } else if (bps == 16) {
    s16 = (uint16_t *)calloc(nsamp, 2);
  } else {
    s8 = (uint8_t *)calloc(nsamp, 1);
  }
  if (!s8 && !s16) {
    err = PD_ERR_NOMEM;
    goto fail;
  }
  if (nchunks > 0x7fffffff) {
    err = PD_ERR_CORRUPT;
    goto fail;
  }
  {
    chunk_ctx c;
    c.t = t;
    c.go = go;
    c.gb = gb;
    c.per_plane = per_plane;
    c.across = across;
    c.cw = cw;
    c.chh = chh;
    c.W = W;
    c.H = H;
    c.cs = cs;
    c.spp = spp;
    c.bps = bps;
    c.comp = comp;
    c.pred = pred;
    c.fill = fill;
    c.tiled = tiled;
    c.rb = rb;
    c.s8 = s8;
    c.s16 = s16;
    atomic_init(&c.err, 0);
    int threads = raw_total > ((uint64_t)1 << 22) ? 0 : 1;
    pd_parallel_for((int)nchunks, threads, chunk_task, &c);
    if ((err = atomic_load(&c.err))) goto fail;
  }
  if (direct) return PD_OK;
  size_t npix = (size_t)W * H;
  uint32_t smax = (1u << bps) - 1, omax = odepth == 16 ? 65535 : 255;
  uint8_t *o8 = out->pixels;
  uint16_t *o16 = (uint16_t *)out->pixels;
  uint8_t cmap[256][3];
  if (photo == 3) {
    uint32_t nc = 1u << bps;
    for (uint32_t ix = 0; ix < nc; ix++)
      for (uint32_t c = 0; c < 3; c++) {
        uint32_t m = tag_val(&t, &tg[I_CMAP], c * nc + ix);
        cmap[ix][c] = (uint8_t)((m * 255u + 32895u) >> 16);
      }
  }
  for (size_t i = 0; i < npix; i++) {
    uint32_t v[5];
    for (uint32_t c = 0; c < colors + (alpha ? 1u : 0u); c++)
      v[c] = bps == 16 ? s16[i * spp + c] : s8[i * spp + c];
    uint32_t px[4];
    if (photo == 3) {
      for (int c = 0; c < 3; c++) px[c] = cmap[v[0]][c];
    } else {
      for (uint32_t c = 0; c < colors; c++) {
        uint32_t x = photo == 0 ? smax - v[c] : v[c];
        px[c] = bps < 8 ? x * 255 / smax : x;
      }
    }
    uint32_t oc = photo == 3 ? 3 : colors;
    if (alpha) {
      uint32_t a = v[colors];
      if (bps < 8) a = a * 255 / smax;
      if (assoc && photo != 3) {
        for (uint32_t c = 0; c < oc; c++)
          px[c] = a ? (px[c] >= a ? omax : (px[c] * omax + a / 2) / a) : 0;
      }
      px[oc++] = a;
    }
    for (uint32_t c = 0; c < oc; c++) {
      if (odepth == 16)
        o16[i * och + c] = (uint16_t)px[c];
      else
        o8[i * och + c] = (uint8_t)px[c];
    }
  }
  free(s8);
  free(s16);
  return PD_OK;
fail:
  if (!direct) {
    free(s8);
    free(s16);
  }
  pd_image_free(out);
  return err;
}


typedef struct {
  uint32_t key[8192], stamp[8192];
  uint16_t code[8192];
  uint32_t gen;
} lzw_hash;

static uint32_t bitlen(uint32_t v) {
  uint32_t b = 0;
  while (v) {
    b++;
    v >>= 1;
  }
  return b;
}

static int lzw_enc(const uint8_t *s, size_t n, pd_buf *out) {
  lzw_hash *h = (lzw_hash *)calloc(1, sizeof(lzw_hash));
  if (!h) return PD_ERR_NOMEM;
  uint64_t acc = 0;
  uint32_t nb = 0, next = 258, dnext = 258, ncodes = 0;
  int err = 0;
#define EMIT(cd)                                                              \
  do {                                                                        \
    uint32_t wd_ = bitlen(dnext + 1);                                         \
    if (wd_ > 12) wd_ = 12;                                                   \
    acc = acc << wd_ | (cd);                                                  \
    nb += wd_;                                                                \
    while (nb >= 8) {                                                         \
      nb -= 8;                                                                \
      err |= pd_buf_u8(out, (uint8_t)(acc >> nb));                            \
    }                                                                         \
    if (ncodes++ && dnext < 4096) dnext++;                                    \
  } while (0)
  EMIT(256u);
  next = dnext = 258;
  ncodes = 0;
  h->gen = 1;
  if (n) {
    uint32_t ent = s[0];
    for (size_t i = 1; i < n; i++) {
      uint32_t c = s[i], key = ent << 8 | c;
      uint32_t hi = (key * 2654435761u) >> 19;
      int found = 0;
      while (h->stamp[hi] == h->gen) {
        if (h->key[hi] == key) {
          ent = h->code[hi];
          found = 1;
          break;
        }
        hi = (hi + 1) & 8191;
      }
      if (found) continue;
      EMIT(ent);
      h->stamp[hi] = h->gen;
      h->key[hi] = key;
      h->code[hi] = (uint16_t)next++;
      if (next == 4094) {
        EMIT(256u);
        next = dnext = 258;
        ncodes = 0;
        h->gen++;
      }
      ent = c;
    }
    EMIT(ent);
  }
  EMIT(257u);
  if (nb) err |= pd_buf_u8(out, (uint8_t)(acc << (8 - nb)));
#undef EMIT
  free(h);
  return err ? PD_ERR_NOMEM : PD_OK;
}

typedef struct {
  const pd_image *img;
  uint32_t rps, nstrips;
  int effort;
  int ncand;
  pd_buf *bufs; /* [cand * nstrips + strip] */
  int *errs;
} enc_ctx;

/* candidate c: bit 0 = deflate (else LZW), bit 1 = no predictor */
static void enc_task(void *vctx, int task) {
  enc_ctx *e = (enc_ctx *)vctx;
  uint32_t strip = (uint32_t)task % e->nstrips;
  int cand = task / (int)e->nstrips;
  const pd_image *img = e->img;
  uint32_t y0 = strip * e->rps;
  uint32_t rows = img->height - y0 < e->rps ? img->height - y0 : e->rps;
  size_t ns = (size_t)img->width * img->channels;
  size_t rb = ns * (img->depth / 8);
  uint8_t *raw = (uint8_t *)malloc(rb * rows);
  if (!raw) {
    e->errs[task] = PD_ERR_NOMEM;
    return;
  }
  int pred = !(cand & 2);
  uint32_t ch = img->channels;
  for (uint32_t y = 0; y < rows; y++) {
    uint8_t *q = raw + (size_t)y * rb;
    if (img->depth == 8) {
      const uint8_t *s = img->pixels + (size_t)(y0 + y) * ns;
      if (!pred) {
        memcpy(q, s, ns);
        continue;
      }
      for (size_t k = 0; k < ch && k < ns; k++) q[k] = s[k];
      for (size_t k = ch; k < ns; k++) q[k] = (uint8_t)(s[k] - s[k - ch]);
    } else {
      const uint16_t *s = (const uint16_t *)img->pixels + (size_t)(y0 + y) * ns;
      for (size_t k = 0; k < ns; k++) {
        uint16_t v = pred && k >= ch ? (uint16_t)(s[k] - s[k - ch]) : s[k];
        q[2 * k] = (uint8_t)v;
        q[2 * k + 1] = (uint8_t)(v >> 8);
      }
    }
  }
  pd_buf *b = &e->bufs[task];
  int err;
  if (cand & 1)
    err = pd_deflate(raw, rb * rows, e->effort, 1, b);
  else
    err = lzw_enc(raw, rb * rows, b);
  free(raw);
  e->errs[task] = err;
}

typedef struct {
  uint16_t id, type;
  uint32_t count, value;
  const uint8_t *ext; /* out-of-line payload when not NULL */
  size_t ext_len;
} ent;

int pd_tiff_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  pd_options dflt = {90, 6, 0, 0, 0, 0, 0, 0};
  if (!o) o = &dflt;
  uint32_t ch = img->channels, W = img->width, H = img->height;
  size_t rb = (size_t)W * ch * (img->depth / 8);
  uint32_t rps = (uint32_t)(262144 / (rb ? rb : 1));
  if (rps < 1) rps = 1;
  if (rps > H) rps = H;
  uint32_t nstrips = (H + rps - 1) / rps;
  int ncand = o->effort >= 7 ? 4 : 2;
  int ntask = ncand * (int)nstrips;
  enc_ctx e = {img, rps, nstrips, o->effort, ncand, NULL, NULL};
  e.bufs = (pd_buf *)calloc((size_t)ntask, sizeof(pd_buf));
  e.errs = (int *)calloc((size_t)ntask, sizeof(int));
  uint8_t *ext = NULL;
  int err = PD_OK;
  if (!e.bufs || !e.errs) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  pd_parallel_for(ntask, o->threads, enc_task, &e);
  int best = -1;
  uint64_t best_sz = 0;
  for (int c = 0; c < ncand; c++) {
    uint64_t sz = 0;
    for (uint32_t s = 0; s < nstrips; s++) {
      int k = c * (int)nstrips + (int)s;
      if (e.errs[k]) err = e.errs[k];
      sz += e.bufs[k].n;
    }
    if (best < 0 || sz < best_sz) {
      best = c;
      best_sz = sz;
    }
  }
  if (err) goto done;
  pd_buf *bs = e.bufs + (size_t)best * nstrips;
  int use_icc = img->icc && img->icc_len && !o->strip;
  uint64_t total = 8 + best_sz + nstrips + 512 + (uint64_t)nstrips * 8 +
                   (use_icc ? img->icc_len : 0);
  if (total > 0xffffffffu) {
    err = PD_ERR_LIMIT;
    goto done;
  }
  size_t base = out->n;
  if ((err = pd_buf_grow(out, (size_t)total))) goto done;
  pd_buf_put(out, "II*\0", 4);
  pd_buf_le32(out, 0);
  ext = (uint8_t *)malloc((size_t)nstrips * 8 + 8);
  if (!ext) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  uint8_t *offs = ext, *cnts = ext + (size_t)nstrips * 4;
  for (uint32_t s = 0; s < nstrips; s++) {
    uint32_t pos = (uint32_t)(out->n - base);
    uint32_t len = (uint32_t)bs[s].n;
    memcpy(offs + s * 4, (uint8_t[4]){(uint8_t)pos, (uint8_t)(pos >> 8),
                                      (uint8_t)(pos >> 16),
                                      (uint8_t)(pos >> 24)},
           4);
    memcpy(cnts + s * 4, (uint8_t[4]){(uint8_t)len, (uint8_t)(len >> 8),
                                      (uint8_t)(len >> 16),
                                      (uint8_t)(len >> 24)},
           4);
    pd_buf_put(out, bs[s].p, bs[s].n);
    if (out->n & 1) pd_buf_u8(out, 0);
  }
  uint8_t bpsv[8];
  for (uint32_t c = 0; c < ch; c++) {
    bpsv[c * 2] = (uint8_t)img->depth;
    bpsv[c * 2 + 1] = 0;
  }
  int alpha = ch == 2 || ch == 4;
  int pred = !(best & 2);
  ent es[16];
  int k = 0;
  es[k++] = (ent){256, 4, 1, W, NULL, 0};
  es[k++] = (ent){257, 4, 1, H, NULL, 0};
  es[k++] = (ent){258, 3, ch, img->depth | (ch == 2 ? img->depth << 16 : 0),
                  ch > 2 ? bpsv : NULL, ch > 2 ? ch * 2u : 0};
  es[k++] = (ent){259, 3, 1, (best & 1) ? 8u : 5u, NULL, 0};
  es[k++] = (ent){262, 3, 1, ch >= 3 ? 2u : 1u, NULL, 0};
  es[k++] = (ent){273, 4, nstrips, pd_rd_le32(offs),
                  nstrips > 1 ? offs : NULL, nstrips > 1 ? nstrips * 4u : 0};
  es[k++] = (ent){277, 3, 1, ch, NULL, 0};
  es[k++] = (ent){278, 4, 1, rps, NULL, 0};
  es[k++] = (ent){279, 4, nstrips, pd_rd_le32(cnts),
                  nstrips > 1 ? cnts : NULL, nstrips > 1 ? nstrips * 4u : 0};
  es[k++] = (ent){284, 3, 1, 1, NULL, 0};
  if (pred) es[k++] = (ent){317, 3, 1, 2, NULL, 0};
  if (alpha) es[k++] = (ent){338, 3, 1, 2, NULL, 0};
  if (use_icc)
    es[k++] = (ent){34675, 7, (uint32_t)img->icc_len, 0, img->icc,
                    img->icc_len};
  uint32_t ifd = (uint32_t)(out->n - base);
  out->p[base + 4] = (uint8_t)ifd;
  out->p[base + 5] = (uint8_t)(ifd >> 8);
  out->p[base + 6] = (uint8_t)(ifd >> 16);
  out->p[base + 7] = (uint8_t)(ifd >> 24);
  uint32_t extpos = ifd + 2 + (uint32_t)k * 12 + 4;
  pd_buf_le16(out, (uint32_t)k);
  for (int i = 0; i < k; i++) {
    pd_buf_le16(out, es[i].id);
    pd_buf_le16(out, es[i].type);
    pd_buf_le32(out, es[i].count);
    if (es[i].ext) {
      pd_buf_le32(out, extpos);
      extpos += (uint32_t)((es[i].ext_len + 1) & ~(size_t)1);
    } else if (es[i].type == 3) {
      pd_buf_le16(out, es[i].value & 0xffff);
      pd_buf_le16(out, es[i].value >> 16);
    } else {
      pd_buf_le32(out, es[i].value);
    }
  }
  pd_buf_le32(out, 0);
  for (int i = 0; i < k; i++) {
    if (!es[i].ext) continue;
    pd_buf_put(out, es[i].ext, es[i].ext_len);
    if (es[i].ext_len & 1) pd_buf_u8(out, 0);
  }
done:
  if (e.bufs)
    for (int i = 0; i < ntask; i++) pd_buf_free(&e.bufs[i]);
  free(e.bufs);
  free(e.errs);
  free(ext);
  return err;
}

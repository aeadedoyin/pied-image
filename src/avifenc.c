#include "av1.h"
#include <stdlib.h>
#include <string.h>

static size_t box_open(pd_buf *b, const char *type, int full, uint32_t vf) {
  size_t at = b->n;
  pd_buf_be32(b, 0);
  pd_buf_put(b, type, 4);
  if (full)
    pd_buf_be32(b, vf);
  return at;
}

static void box_close(pd_buf *b, size_t at) {
  uint32_t n = (uint32_t)(b->n - at);
  b->p[at] = (uint8_t)(n >> 24);
  b->p[at + 1] = (uint8_t)(n >> 16);
  b->p[at + 2] = (uint8_t)(n >> 8);
  b->p[at + 3] = (uint8_t)n;
}

static void put_be32_at(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void put_av1c(pd_buf *b, const pd_av1_enc_cfg *c,
                     const pd_av1_enc_out *o) {
  size_t at = box_open(b, "av1C", 0, 0);
  int bd = c->bit_depth;
  uint8_t h[4] = {0x81, (uint8_t)(o->profile << 5 | o->level),
                  (uint8_t)((bd > 8) << 6 | (bd == 12) << 5 |
                            (c->mono ? 1 : 0) << 4 | (c->mono || c->ssx) << 3 |
                            (c->mono || c->ssy) << 2),
                  0};
  pd_buf_put(b, h, 4);
  pd_buf_put(b, o->seq.p, o->seq.n);
  box_close(b, at);
}

static void put_pixi(pd_buf *b, int n, int bd) {
  size_t at = box_open(b, "pixi", 1, 0);
  pd_buf_u8(b, (uint8_t)n);
  for (int i = 0; i < n; i++)
    pd_buf_u8(b, (uint8_t)bd);
  box_close(b, at);
}

static void put_ispe(pd_buf *b, uint32_t w, uint32_t h) {
  size_t at = box_open(b, "ispe", 1, 0);
  pd_buf_be32(b, w);
  pd_buf_be32(b, h);
  box_close(b, at);
}

static void put_infe(pd_buf *b, int id, const char *type, int hidden) {
  size_t at = box_open(b, "infe", 1, 2u << 24 | (uint32_t)hidden);
  pd_buf_be16(b, (uint32_t)id);
  pd_buf_be16(b, 0);
  pd_buf_put(b, type, 4);
  pd_buf_u8(b, 0);
  box_close(b, at);
}

static void put_ref(pd_buf *b, const char *type, int from, int to0, int n) {
  size_t at = box_open(b, type, 0, 0);
  pd_buf_be16(b, (uint32_t)from);
  pd_buf_be16(b, (uint32_t)n);
  for (int i = 0; i < n; i++)
    pd_buf_be16(b, (uint32_t)(to0 + i));
  box_close(b, at);
}

/* the image as coded: one AV1 image, or a grid of equal tiles */
typedef struct {
  uint32_t w, h, tw, th;
  int cols, rows, n, alpha;
  pd_av1_enc_cfg cc, ac;
  pd_av1_enc_out *co, *ao;
} avif_t;

typedef struct {
  uint8_t ix[8];
  int n;
} plist_t;

static void padd(plist_t *l, int prop, int essential) {
  l->ix[l->n++] = (uint8_t)(prop | (essential ? 0x80 : 0));
}

/* av1C index per tile, sharing one box between equal sequence headers */
static int av1c_props(pd_buf *b, const pd_av1_enc_cfg *c,
                      const pd_av1_enc_out *o, int n, int *np, int *idx) {
  for (int i = 0; i < n; i++) {
    idx[i] = 0;
    for (int j = 0; j < i && !idx[i]; j++)
      if (o[j].seq.n == o[i].seq.n && o[j].profile == o[i].profile &&
          o[j].level == o[i].level &&
          !memcmp(o[j].seq.p, o[i].seq.p, o[i].seq.n))
        idx[i] = idx[j];
    if (!idx[i]) {
      put_av1c(b, c, &o[i]);
      idx[i] = ++*np;
    }
  }
  return *np > 127 ? PD_ERR_LIMIT : PD_OK;
}

static int write_avif(const avif_t *A, const uint8_t *icc, size_t icc_n,
                      pd_buf *out) {
  pd_buf *b = out;
  size_t base = b->n, need = 4096 + icc_n + (size_t)A->n * 64;
  int grid = A->n > 1, alpha = A->alpha, n = A->n;
  for (int i = 0; i < n; i++)
    need += A->co[i].data.n + A->co[i].seq.n +
            (alpha ? A->ao[i].data.n + A->ao[i].seq.n : 0);
  if (pd_buf_grow(b, need))
    return PD_ERR_NOMEM;
  int *cidx = (int *)calloc((size_t)n * 2, sizeof(int));
  if (!cidx)
    return PD_ERR_NOMEM;
  int *aidx = cidx + n;
  const pd_av1_enc_out *c0 = &A->co[0];
  int baseline = c0->profile == 0 && c0->level <= 13;
  int advanced = c0->profile <= 1 && c0->level <= 16;
  size_t at = box_open(b, "ftyp", 0, 0);
  pd_buf_put(b, "avif", 4);
  pd_buf_be32(b, 0);
  pd_buf_put(b, "avifmif1miaf", 12);
  if (baseline)
    pd_buf_put(b, "MA1B", 4);
  else if (advanced)
    pd_buf_put(b, "MA1A", 4);
  box_close(b, at);

  /* ids: color image 1, then color tiles, then alpha (grid, tiles) */
  int ctile0 = grid ? 2 : 1, aid = grid ? n + 2 : 2;
  int atile0 = grid ? aid + 1 : 2;
  int nitems = (grid ? n + 1 : 1) * (1 + alpha);
  size_t meta = box_open(b, "meta", 1, 0);
  at = box_open(b, "hdlr", 1, 0);
  pd_buf_be32(b, 0);
  pd_buf_put(b, "pict", 4);
  for (int i = 0; i < 3; i++)
    pd_buf_be32(b, 0);
  pd_buf_u8(b, 0);
  box_close(b, at);
  at = box_open(b, "pitm", 1, 0);
  pd_buf_be16(b, 1);
  box_close(b, at);

  /* iloc: coded items point into mdat, grid items into idat */
  int lv = grid;
  at = box_open(b, "iloc", 1, (uint32_t)lv << 24);
  pd_buf_u8(b, 0x44);
  pd_buf_u8(b, 0);
  pd_buf_be16(b, (uint32_t)nitems);
  size_t *offpos = (size_t *)malloc(sizeof(size_t) * (size_t)nitems);
  uint32_t *len = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)nitems);
  int *isgrid = (int *)calloc((size_t)nitems, sizeof(int));
  if (!offpos || !len || !isgrid) {
    free(cidx);
    free(offpos);
    free(len);
    free(isgrid);
    return PD_ERR_NOMEM;
  }
  int big = A->w > 65535 || A->h > 65535;
  uint32_t glen = big ? 12 : 8;
  for (int k = 0; k < nitems; k++) {
    int id = k + 1, a = id >= aid && alpha;
    int g = grid && (id == 1 || id == aid);
    int t = a ? id - atile0 : id - ctile0;
    isgrid[k] = g;
    len[k] = g ? glen : (uint32_t)(a ? A->ao[t].data.n : A->co[t].data.n);
    pd_buf_be16(b, (uint32_t)id);
    if (lv)
      pd_buf_be16(b, (uint32_t)g);
    pd_buf_be16(b, 0);
    pd_buf_be16(b, 1);
    offpos[k] = b->n;
    pd_buf_be32(b, 0);
    pd_buf_be32(b, len[k]);
  }
  box_close(b, at);

  at = box_open(b, "iinf", 1, 0);
  pd_buf_be16(b, (uint32_t)nitems);
  for (int k = 0; k < nitems; k++)
    put_infe(b, k + 1, isgrid[k] ? "grid" : "av01", grid && !isgrid[k]);
  box_close(b, at);

  if (alpha || grid) {
    at = box_open(b, "iref", 1, 0);
    if (grid)
      put_ref(b, "dimg", 1, ctile0, n);
    if (alpha)
      put_ref(b, "auxl", aid, 1, 1);
    if (grid && alpha)
      put_ref(b, "dimg", aid, atile0, n);
    box_close(b, at);
  }

  size_t iprp = box_open(b, "iprp", 0, 0);
  size_t ipco = box_open(b, "ipco", 0, 0);
  int np = 0, err = PD_OK;
  plist_t pc = {{0}, 0}, pt = {{0}, 0}, pa = {{0}, 0}, pat = {{0}, 0};
  put_ispe(b, A->w, A->h);
  padd(&pc, ++np, 0);
  padd(&pa, np, 0);
  put_pixi(b, A->cc.mono ? 1 : 3, A->cc.bit_depth);
  padd(&pc, ++np, 0);
  int pixi3 = np;
  if (!grid) {
    err = av1c_props(b, &A->cc, A->co, 1, &np, cidx);
    padd(&pc, cidx[0], 1);
  }
  if (icc_n) {
    at = box_open(b, "colr", 0, 0);
    pd_buf_put(b, "prof", 4);
    pd_buf_put(b, icc, icc_n);
    box_close(b, at);
    padd(&pc, ++np, 0);
  }
  at = box_open(b, "colr", 0, 0);
  pd_buf_put(b, "nclx", 4);
  pd_buf_be16(b, (uint32_t)A->cc.cp);
  pd_buf_be16(b, (uint32_t)A->cc.tc);
  pd_buf_be16(b, (uint32_t)A->cc.mc);
  pd_buf_u8(b, A->cc.full_range ? 0x80 : 0);
  box_close(b, at);
  padd(&pc, ++np, 0);
  if (grid) {
    put_ispe(b, A->tw, A->th);
    padd(&pt, ++np, 0);
    padd(&pat, np, 0);
    padd(&pt, pixi3, 0);
    if (!err)
      err = av1c_props(b, &A->cc, A->co, n, &np, cidx);
  }
  if (alpha) {
    put_pixi(b, 1, A->cc.bit_depth);
    padd(grid ? &pat : &pa, ++np, 0);
    if (grid)
      padd(&pa, np, 0);
    if (!err)
      err = av1c_props(b, &A->ac, A->ao, n, &np, aidx);
    if (!grid)
      padd(&pa, aidx[0], 1);
    at = box_open(b, "auxC", 1, 0);
    static const char urn[] = "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha";
    pd_buf_put(b, urn, sizeof(urn));
    box_close(b, at);
    padd(&pa, ++np, 0);
  }
  box_close(b, ipco);
  at = box_open(b, "ipma", 1, 0);
  pd_buf_be32(b, (uint32_t)nitems);
  for (int k = 0; k < nitems; k++) {
    int id = k + 1, a = alpha && id >= aid;
    int t = a ? id - atile0 : id - ctile0;
    const plist_t *l = isgrid[k] || !grid ? (a ? &pa : &pc) : (a ? &pat : &pt);
    pd_buf_be16(b, (uint32_t)id);
    pd_buf_u8(b, (uint8_t)(l->n + (grid && !isgrid[k])));
    pd_buf_put(b, l->ix, (size_t)l->n);
    if (grid && !isgrid[k])
      pd_buf_u8(b, (uint8_t)(0x80 | (a ? aidx[t] : cidx[t])));
  }
  box_close(b, at);
  box_close(b, iprp);
  if (grid) {
    at = box_open(b, "idat", 0, 0);
    size_t d0 = b->n;
    for (int k = 0; k < 1 + alpha; k++) {
      put_be32_at(b->p + offpos[k ? aid - 1 : 0], (uint32_t)(b->n - d0));
      pd_buf_u8(b, 0);
      pd_buf_u8(b, (uint8_t)big);
      pd_buf_u8(b, (uint8_t)(A->rows - 1));
      pd_buf_u8(b, (uint8_t)(A->cols - 1));
      if (big) {
        pd_buf_be32(b, A->w);
        pd_buf_be32(b, A->h);
      } else {
        pd_buf_be16(b, A->w);
        pd_buf_be16(b, A->h);
      }
    }
    box_close(b, at);
  }
  box_close(b, meta);

  uint64_t total = (uint64_t)(b->n - base) + 8;
  for (int k = 0; k < nitems; k++)
    if (!isgrid[k])
      total += len[k];
  if (total > 0xffffffffu && !err)
    err = PD_ERR_LIMIT;
  if (!err) {
    uint32_t off = (uint32_t)(b->n - base + 8);
    at = box_open(b, "mdat", 0, 0);
    for (int k = 0; k < nitems; k++) {
      if (isgrid[k])
        continue;
      int id = k + 1, a = alpha && id >= aid;
      int t = a ? id - atile0 : id - ctile0;
      const pd_buf *d = a ? &A->ao[t].data : &A->co[t].data;
      put_be32_at(b->p + offpos[k], off);
      pd_buf_put(b, d->p, d->n);
      off += (uint32_t)d->n;
    }
    box_close(b, at);
  }
  free(cidx);
  free(offpos);
  free(len);
  free(isgrid);
  return err;
}

static uint8_t clamp8(int v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* BT.601 full-range coefficients in Q16; rgba rows are rs pixels apart */
static void rgb_to_yuv(const uint8_t *rgba, size_t rs, uint32_t w, uint32_t h,
                       int ssx, int ssy, int ident, uint16_t *pl[3]) {
  size_t cw = (w + (uint32_t)ssx) >> ssx;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      const uint8_t *p = rgba + ((size_t)y * rs + x) * 4;
      int yv = (19595 * p[0] + 38470 * p[1] + 7471 * p[2] + 32768) >> 16;
      pl[0][(size_t)y * w + x] = (uint16_t)(ident ? p[1] : yv);
    }
  for (uint32_t y = 0; y < (h + (uint32_t)ssy) >> ssy; y++)
    for (uint32_t x = 0; x < cw; x++) {
      int r = 0, g = 0, b = 0, n = 0;
      for (int dy = 0; dy <= ssy; dy++)
        for (int dx = 0; dx <= ssx; dx++) {
          uint32_t yy = (y << ssy) + (uint32_t)dy;
          uint32_t xx = (x << ssx) + (uint32_t)dx;
          if (yy >= h)
            yy = h - 1;
          if (xx >= w)
            xx = w - 1;
          const uint8_t *p = rgba + ((size_t)yy * rs + xx) * 4;
          r += p[0];
          g += p[1];
          b += p[2];
          n++;
        }
      size_t o = (size_t)y * cw + x;
      if (ident) {
        pl[1][o] = (uint16_t)b;
        pl[2][o] = (uint16_t)r;
        continue;
      }
      int64_t u = -11059 * (int64_t)r - 21709 * (int64_t)g + 32768 * (int64_t)b;
      int64_t v = 32768 * (int64_t)r - 27439 * (int64_t)g - 5329 * (int64_t)b;
      int64_t den = (int64_t)n << 16, off = 128 * den + (den >> 1);
      pl[1][o] = clamp8((int)((u + off) / den));
      pl[2][o] = clamp8((int)((v + off) / den));
    }
}

/* 16-bit samples rescaled to bd bits; the decoder maps them back exactly */
static uint16_t to_bd(uint32_t v, int bd) {
  uint32_t mx = (1u << bd) - 1;
  return (uint16_t)((v * mx + 32767) / 65535);
}

/* rgb_to_yuv's arithmetic on 16-bit samples, scaled to bd bits */
static void rgb16_to_yuv(const uint16_t *rgba, size_t rs, uint32_t w,
                         uint32_t h, int ssx, int ssy, int ident, int bd,
                         uint16_t *pl[3]) {
  size_t cw = (w + (uint32_t)ssx) >> ssx;
  int64_t mx = (1 << bd) - 1;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      const uint16_t *p = rgba + ((size_t)y * rs + x) * 4;
      int64_t yv = 19595 * (int64_t)p[0] + 38470 * (int64_t)p[1] +
                   7471 * (int64_t)p[2];
      int64_t den = (int64_t)65535 << 16;
      pl[0][(size_t)y * w + x] = ident ? to_bd(p[1], bd)
                                       : (uint16_t)((yv * mx + den / 2) / den);
    }
  for (uint32_t y = 0; y < (h + (uint32_t)ssy) >> ssy; y++)
    for (uint32_t x = 0; x < cw; x++) {
      int64_t r = 0, g = 0, b = 0, n = 0;
      for (int dy = 0; dy <= ssy; dy++)
        for (int dx = 0; dx <= ssx; dx++) {
          uint32_t yy = (y << ssy) + (uint32_t)dy;
          uint32_t xx = (x << ssx) + (uint32_t)dx;
          if (yy >= h)
            yy = h - 1;
          if (xx >= w)
            xx = w - 1;
          const uint16_t *p = rgba + ((size_t)yy * rs + xx) * 4;
          r += p[0];
          g += p[1];
          b += p[2];
          n++;
        }
      size_t o = (size_t)y * cw + x;
      if (ident) {
        pl[1][o] = to_bd((uint32_t)b, bd);
        pl[2][o] = to_bd((uint32_t)r, bd);
        continue;
      }
      int64_t u = (-11059 * r - 21709 * g + 32768 * b) * mx;
      int64_t v = (32768 * r - 27439 * g - 5329 * b) * mx;
      int64_t den = 65535 * n << 16, off = (mx + 1) / 2 * den + (den >> 1);
      int64_t cu = (u + off) / den, cv = (v + off) / den;
      pl[1][o] = (uint16_t)(cu < 0 ? 0 : cu > mx ? mx : cu);
      pl[2][o] = (uint16_t)(cv < 0 ? 0 : cv > mx ? mx : cv);
    }
}

/* copies a tile out of the image, repeating the last row and column */
static void tile_copy(const pd_image *rgba, uint32_t x0, uint32_t y0,
                      uint32_t tw, uint32_t th, uint8_t *dst) {
  uint32_t w = rgba->width, h = rgba->height;
  uint32_t cw = w - x0 < tw ? w - x0 : tw;
  size_t px = rgba->depth / 2;
  for (uint32_t y = 0; y < th; y++) {
    uint32_t sy = y0 + y < h ? y0 + y : h - 1;
    const uint8_t *s = rgba->pixels + ((size_t)sy * w + x0) * px;
    uint8_t *o = dst + (size_t)y * tw * px;
    memcpy(o, s, (size_t)cw * px);
    for (uint32_t x = cw; x < tw; x++)
      memcpy(o + (size_t)x * px, s + (size_t)(cw - 1) * px, px);
  }
}

/* rgba holds 8-bit samples when cc.bit_depth is 8, else 16-bit */
static int encode_tile(const avif_t *A, const uint8_t *rgba, size_t rs,
                       uint32_t w, uint32_t h, pd_av1_enc_out *co,
                       pd_av1_enc_out *ao) {
  const pd_av1_enc_cfg *cc = &A->cc;
  int bd = cc->bit_depth;
  size_t n = (size_t)w * h;
  size_t cw = (w + (uint32_t)cc->ssx) >> cc->ssx;
  size_t ch = (h + (uint32_t)cc->ssy) >> cc->ssy;
  uint16_t *pl[4] = {NULL, NULL, NULL, NULL};
  pl[0] = (uint16_t *)malloc(n * 2);
  pl[1] = (uint16_t *)malloc(cw * ch * 2);
  pl[2] = (uint16_t *)malloc(cw * ch * 2);
  if (A->alpha)
    pl[3] = (uint16_t *)malloc(n * 2);
  int err = PD_ERR_NOMEM;
  if (!pl[0] || !pl[1] || !pl[2] || (A->alpha && !pl[3]))
    goto done;
  const uint16_t *r16 = (const uint16_t *)(const void *)rgba;
  if (bd == 8)
    rgb_to_yuv(rgba, rs, w, h, cc->ssx, cc->ssy, cc->mc == 0, pl);
  else
    rgb16_to_yuv(r16, rs, w, h, cc->ssx, cc->ssy, cc->mc == 0, bd, pl);
  if (A->alpha)
    for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++) {
        size_t i = ((size_t)y * rs + x) * 4 + 3;
        pl[3][(size_t)y * w + x] = bd == 8 ? rgba[i] : to_bd(r16[i], bd);
      }
  pd_av1_enc_cfg c = *cc;
  c.width = (int)w;
  c.height = (int)h;
  size_t st[3] = {w, cw, cw};
  if ((err = pd_av1_encode(&c, (const uint16_t *const *)pl, st, co)))
    goto done;
  if (A->alpha) {
    pd_av1_enc_cfg a = A->ac;
    a.width = (int)w;
    a.height = (int)h;
    const uint16_t *ap[3] = {pl[3], NULL, NULL};
    size_t ast[3] = {w, 0, 0};
    err = pd_av1_encode(&a, ap, ast, ao);
  }
done:
  for (int i = 0; i < 4; i++)
    free(pl[i]);
  return err;
}

/* within one 16-bit step of a bd-bit level, which covers decoders that
 * expand by rounding, by Q16 scaling or by bit replication */
static int fits_bd(uint32_t v, int bd) {
  int64_t mx = (1 << bd) - 1;
  int64_t e = (int64_t)v * mx - (int64_t)to_bd(v, bd) * 65535;
  return e > -mx && e < mx;
}

/* 16-bit input is coded at the fewest bits of 8, 10 and 12 that hold it;
 * otherwise at 12 bits when lossless and 10 when lossy */
static int content_bits(const pd_image *img, int lossless) {
  const uint16_t *p = (const uint16_t *)(const void *)img->pixels;
  size_t n = (size_t)img->width * img->height * img->channels;
  int ok8 = 1, ok10 = 1, ok12 = 1;
  for (size_t i = 0; i < n && (ok8 || ok10 || ok12); i++) {
    ok8 &= fits_bd(p[i], 8);
    ok10 &= fits_bd(p[i], 10);
    ok12 &= fits_bd(p[i], 12);
  }
  if (ok8)
    return 8;
  if (ok10)
    return 10;
  return ok12 || lossless ? 12 : 10;
}

/* tiles per side and tile size, so no tile exceeds lim samples */
static void grid_split(uint32_t n, uint32_t lim, int *cnt, uint32_t *ts) {
  uint32_t k = (n + lim - 1) / lim;
  if (k > 256)
    k = 256;
  uint32_t t = (n + k - 1) / k;
  uint32_t r = (t + 63) & ~63u;
  if (k > 1 && (uint64_t)r * (k - 1) < n)
    t = r;
  else
    t = (t + 1) & ~1u;
  *cnt = (int)k;
  *ts = k > 1 ? t : n;
}

int pd_avif_encode_tiled(const pd_image *img, const pd_options *o,
                         uint32_t max_tile, pd_buf *out) {
  if (!img || !img->pixels || !out || !img->width || !img->height ||
      img->channels < 1 || img->channels > 4 ||
      (img->depth != 8 && img->depth != 16) || max_tile < 2)
    return PD_ERR_ARG;
  if ((uint64_t)img->width * img->height > PD_MAX_PIXELS)
    return PD_ERR_LIMIT;
  pd_options def;
  if (!o) {
    pd_options_default(&def);
    o = &def;
  }
  avif_t A;
  memset(&A, 0, sizeof(A));
  A.w = img->width;
  A.h = img->height;
  grid_split(A.w, max_tile, &A.cols, &A.tw);
  grid_split(A.h, max_tile, &A.rows, &A.th);
  if (A.tw > 65536 || A.th > 65536)
    return PD_ERR_LIMIT;
  A.n = A.cols * A.rows;
  int bd = img->depth == 16 ? content_bits(img, o->lossless) : 8;
  pd_image rgba;
  memset(&rgba, 0, sizeof(rgba));
  int err = pd_image_convert(img, 4, bd == 8 ? 8 : 16, &rgba);
  if (err)
    return err;
  uint32_t w = img->width, h = img->height;
  size_t n = (size_t)w * h;
  const uint16_t *r16 = (const uint16_t *)(const void *)rgba.pixels;
  int gray = 1;
  for (size_t i = 0; i < n && (gray || !A.alpha); i++) {
    uint32_t p[4];
    for (size_t k = 0; k < 4; k++)
      p[k] = bd == 8 ? rgba.pixels[i * 4 + k] : r16[i * 4 + k];
    if (p[0] != p[1] || p[1] != p[2])
      gray = 0;
    if (p[3] != (bd == 8 ? 255u : 65535u))
      A.alpha = 1;
  }
  int q = o->quality <= 0 ? 90 : o->quality > 100 ? 100 : o->quality;
  int sub = o->subsample ? o->subsample : 444;
  if (o->lossless)
    sub = 444;
  pd_av1_enc_cfg *cc = &A.cc;
  cc->mono = gray;
  cc->ssx = gray || sub != 444;
  cc->ssy = gray || sub == 420;
  cc->cdesc = 1;
  cc->cp = 1;
  cc->tc = 13;
  cc->mc = o->lossless && !gray ? 0 : 6;
  cc->full_range = 1;
  cc->quality = q;
  cc->effort = o->effort;
  cc->threads = o->threads;
  cc->lossless = o->lossless;
  cc->bit_depth = bd;
  int icc = img->icc && img->icc_len && !o->strip;
  if (icc) {
    cc->cp = 2;
    cc->tc = 2;
  }
  A.ac = *cc;
  A.ac.mono = 1;
  A.ac.ssx = A.ac.ssy = 1;
  A.ac.cdesc = 0;
  A.ac.mc = 6;
  A.co = (pd_av1_enc_out *)calloc((size_t)A.n * 2, sizeof(pd_av1_enc_out));
  uint8_t *tile = NULL;
  if (!A.co) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  A.ao = A.co + A.n;
  size_t px = bd == 8 ? 4 : 8;
  if (A.n > 1 && !(tile = (uint8_t *)malloc((size_t)A.tw * A.th * px))) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (int i = 0; i < A.n && !err; i++) {
    if (A.n == 1) {
      err = encode_tile(&A, rgba.pixels, w, w, h, &A.co[0], &A.ao[0]);
      break;
    }
    uint32_t x0 = (uint32_t)(i % A.cols) * A.tw;
    uint32_t y0 = (uint32_t)(i / A.cols) * A.th;
    tile_copy(&rgba, x0, y0, A.tw, A.th, tile);
    err = encode_tile(&A, tile, A.tw, A.tw, A.th, &A.co[i], &A.ao[i]);
  }
  free(tile);
  tile = NULL;
  pd_image_free(&rgba);
  if (!err)
    err = write_avif(&A, icc ? img->icc : NULL, icc ? img->icc_len : 0, out);
done:
  free(tile);
  pd_image_free(&rgba);
  if (A.co)
    for (int i = 0; i < A.n * 2; i++)
      pd_av1_enc_out_free(&A.co[i]);
  free(A.co);
  return err;
}

int pd_avif_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  return pd_avif_encode_tiled(img, o, 16384, out);
}

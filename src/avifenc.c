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

static void put_av1c(pd_buf *b, const pd_av1_enc_cfg *c,
                     const pd_av1_enc_out *o) {
  size_t at = box_open(b, "av1C", 0, 0);
  uint8_t h[4] = {0x81, (uint8_t)(o->profile << 5 | o->level),
                  (uint8_t)((c->mono ? 1 : 0) << 4 | (c->mono || c->ssx) << 3 |
                            (c->mono || c->ssy) << 2),
                  0};
  pd_buf_put(b, h, 4);
  pd_buf_put(b, o->seq.p, o->seq.n);
  box_close(b, at);
}

static void put_pixi(pd_buf *b, int n) {
  size_t at = box_open(b, "pixi", 1, 0);
  pd_buf_u8(b, (uint8_t)n);
  for (int i = 0; i < n; i++)
    pd_buf_u8(b, 8);
  box_close(b, at);
}

static void put_infe(pd_buf *b, int id) {
  size_t at = box_open(b, "infe", 1, 2u << 24);
  pd_buf_be16(b, (uint32_t)id);
  pd_buf_be16(b, 0);
  pd_buf_put(b, "av01", 4);
  pd_buf_u8(b, 0);
  box_close(b, at);
}

static int write_avif(const pd_image *img, const pd_av1_enc_cfg *cc,
                      const pd_av1_enc_out *co, const pd_av1_enc_cfg *ac,
                      const pd_av1_enc_out *ao, const uint8_t *icc,
                      size_t icc_n, pd_buf *out) {
  pd_buf *b = out;
  size_t base = b->n;
  if (pd_buf_grow(b, 4096 + icc_n + co->data.n + (ao ? ao->data.n : 0)))
    return PD_ERR_NOMEM;
  int alpha = ao != NULL;
  int baseline = co->profile == 0 && co->level <= 13;
  int advanced = co->profile <= 1 && co->level <= 16;
  size_t at = box_open(b, "ftyp", 0, 0);
  pd_buf_put(b, "avif", 4);
  pd_buf_be32(b, 0);
  pd_buf_put(b, "avifmif1miaf", 12);
  if (baseline)
    pd_buf_put(b, "MA1B", 4);
  else if (advanced)
    pd_buf_put(b, "MA1A", 4);
  box_close(b, at);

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

  at = box_open(b, "iloc", 1, 0);
  pd_buf_u8(b, 0x44);
  pd_buf_u8(b, 0);
  pd_buf_be16(b, (uint32_t)(1 + alpha));
  size_t offpos[2];
  for (int i = 0; i < 1 + alpha; i++) {
    pd_buf_be16(b, (uint32_t)(i + 1));
    pd_buf_be16(b, 0);
    pd_buf_be16(b, 1);
    offpos[i] = b->n;
    pd_buf_be32(b, 0);
    pd_buf_be32(b, (uint32_t)(i ? ao->data.n : co->data.n));
  }
  box_close(b, at);

  at = box_open(b, "iinf", 1, 0);
  pd_buf_be16(b, (uint32_t)(1 + alpha));
  put_infe(b, 1);
  if (alpha)
    put_infe(b, 2);
  box_close(b, at);

  if (alpha) {
    at = box_open(b, "iref", 1, 0);
    size_t a2 = box_open(b, "auxl", 0, 0);
    pd_buf_be16(b, 2);
    pd_buf_be16(b, 1);
    pd_buf_be16(b, 1);
    box_close(b, a2);
    box_close(b, at);
  }

  size_t iprp = box_open(b, "iprp", 0, 0);
  size_t ipco = box_open(b, "ipco", 0, 0);
  int np = 0;
  uint8_t cprops[8], aprops[8];
  int nc = 0, na = 0;
  at = box_open(b, "ispe", 1, 0);
  pd_buf_be32(b, img->width);
  pd_buf_be32(b, img->height);
  box_close(b, at);
  cprops[nc++] = (uint8_t)++np;
  aprops[na++] = (uint8_t)np;
  put_pixi(b, cc->mono ? 1 : 3);
  cprops[nc++] = (uint8_t)++np;
  put_av1c(b, cc, co);
  cprops[nc++] = (uint8_t)(++np | 0x80);
  if (icc_n) {
    at = box_open(b, "colr", 0, 0);
    pd_buf_put(b, "prof", 4);
    pd_buf_put(b, icc, icc_n);
    box_close(b, at);
    cprops[nc++] = (uint8_t)++np;
  }
  at = box_open(b, "colr", 0, 0);
  pd_buf_put(b, "nclx", 4);
  pd_buf_be16(b, (uint32_t)cc->cp);
  pd_buf_be16(b, (uint32_t)cc->tc);
  pd_buf_be16(b, (uint32_t)cc->mc);
  pd_buf_u8(b, cc->full_range ? 0x80 : 0);
  box_close(b, at);
  cprops[nc++] = (uint8_t)++np;
  if (alpha) {
    put_pixi(b, 1);
    aprops[na++] = (uint8_t)++np;
    put_av1c(b, ac, ao);
    aprops[na++] = (uint8_t)(++np | 0x80);
    at = box_open(b, "auxC", 1, 0);
    static const char urn[] = "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha";
    pd_buf_put(b, urn, sizeof(urn));
    box_close(b, at);
    aprops[na++] = (uint8_t)++np;
  }
  box_close(b, ipco);
  at = box_open(b, "ipma", 1, 0);
  pd_buf_be32(b, (uint32_t)(1 + alpha));
  pd_buf_be16(b, 1);
  pd_buf_u8(b, (uint8_t)nc);
  pd_buf_put(b, cprops, (size_t)nc);
  if (alpha) {
    pd_buf_be16(b, 2);
    pd_buf_u8(b, (uint8_t)na);
    pd_buf_put(b, aprops, (size_t)na);
  }
  box_close(b, at);
  box_close(b, iprp);
  box_close(b, meta);

  uint64_t total = (uint64_t)(b->n - base) + 8 + co->data.n +
                   (alpha ? ao->data.n : 0);
  if (total > 0xffffffffu)
    return PD_ERR_LIMIT;
  uint32_t off = (uint32_t)(b->n - base + 8);
  at = box_open(b, "mdat", 0, 0);
  pd_buf_put(b, co->data.p, co->data.n);
  if (alpha)
    pd_buf_put(b, ao->data.p, ao->data.n);
  box_close(b, at);
  uint32_t offs[2] = {off, off + (uint32_t)co->data.n};
  for (int i = 0; i < 1 + alpha; i++) {
    uint8_t *p = b->p + offpos[i];
    p[0] = (uint8_t)(offs[i] >> 24);
    p[1] = (uint8_t)(offs[i] >> 16);
    p[2] = (uint8_t)(offs[i] >> 8);
    p[3] = (uint8_t)offs[i];
  }
  return PD_OK;
}

static uint8_t clamp8(int v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* BT.601 full-range coefficients in Q16 */
static void rgb_to_yuv(const uint8_t *rgba, uint32_t w, uint32_t h, int ssx,
                       int ssy, int ident, uint8_t *pl[3]) {
  size_t cw = (w + (uint32_t)ssx) >> ssx;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      const uint8_t *p = rgba + ((size_t)y * w + x) * 4;
      int yv = (19595 * p[0] + 38470 * p[1] + 7471 * p[2] + 32768) >> 16;
      pl[0][(size_t)y * w + x] = ident ? p[1] : (uint8_t)yv;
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
          const uint8_t *p = rgba + ((size_t)yy * w + xx) * 4;
          r += p[0];
          g += p[1];
          b += p[2];
          n++;
        }
      size_t o = (size_t)y * cw + x;
      if (ident) {
        pl[1][o] = (uint8_t)b;
        pl[2][o] = (uint8_t)r;
        continue;
      }
      int64_t u = -11059 * (int64_t)r - 21709 * (int64_t)g + 32768 * (int64_t)b;
      int64_t v = 32768 * (int64_t)r - 27439 * (int64_t)g - 5329 * (int64_t)b;
      int64_t den = (int64_t)n << 16, off = 128 * den + (den >> 1);
      pl[1][o] = clamp8((int)((u + off) / den));
      pl[2][o] = clamp8((int)((v + off) / den));
    }
}

int pd_avif_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  if (!img || !img->pixels || !out || !img->width || !img->height ||
      img->channels < 1 || img->channels > 4 ||
      (img->depth != 8 && img->depth != 16))
    return PD_ERR_ARG;
  if (img->width > 16384 || img->height > 16384)
    return PD_ERR_LIMIT;
  pd_options def;
  if (!o) {
    pd_options_default(&def);
    o = &def;
  }
  pd_image rgba;
  memset(&rgba, 0, sizeof(rgba));
  int err = pd_image_convert(img, 4, 8, &rgba);
  if (err)
    return err;
  uint32_t w = img->width, h = img->height;
  size_t n = (size_t)w * h;
  int gray = 1, alpha = 0;
  for (size_t i = 0; i < n && (gray || !alpha); i++) {
    const uint8_t *p = rgba.pixels + i * 4;
    if (p[0] != p[1] || p[1] != p[2])
      gray = 0;
    if (p[3] != 255)
      alpha = 1;
  }
  int q = o->quality <= 0 ? 90 : o->quality > 100 ? 100 : o->quality;
  int sub = o->subsample ? o->subsample : 444;
  if (o->lossless)
    sub = 444;
  pd_av1_enc_cfg cc;
  memset(&cc, 0, sizeof(cc));
  cc.width = (int)w;
  cc.height = (int)h;
  cc.mono = gray;
  cc.ssx = gray || sub != 444;
  cc.ssy = gray || sub == 420;
  cc.cdesc = 1;
  cc.cp = 1;
  cc.tc = 13;
  cc.mc = o->lossless && !gray ? 0 : 6;
  cc.full_range = 1;
  cc.quality = q;
  cc.effort = o->effort;
  cc.threads = o->threads;
  cc.lossless = o->lossless;
  int icc = img->icc && img->icc_len && !o->strip;
  if (icc) {
    cc.cp = 2;
    cc.tc = 2;
  }
  uint8_t *pl[4] = {NULL, NULL, NULL, NULL};
  size_t cw = (w + (uint32_t)cc.ssx) >> cc.ssx;
  size_t ch = (h + (uint32_t)cc.ssy) >> cc.ssy;
  pl[0] = (uint8_t *)malloc(n);
  pl[1] = (uint8_t *)malloc(cw * ch);
  pl[2] = (uint8_t *)malloc(cw * ch);
  if (alpha)
    pl[3] = (uint8_t *)malloc(n);
  pd_av1_enc_out co, ao;
  memset(&co, 0, sizeof(co));
  memset(&ao, 0, sizeof(ao));
  err = PD_ERR_NOMEM;
  if (!pl[0] || !pl[1] || !pl[2] || (alpha && !pl[3]))
    goto done;
  rgb_to_yuv(rgba.pixels, w, h, cc.ssx, cc.ssy, cc.mc == 0, pl);
  if (alpha)
    for (size_t i = 0; i < n; i++)
      pl[3][i] = rgba.pixels[i * 4 + 3];
  pd_image_free(&rgba);
  size_t st[3] = {w, cw, cw};
  if ((err = pd_av1_encode(&cc, (const uint8_t *const *)pl, st, &co)))
    goto done;
  pd_av1_enc_cfg ac = cc;
  if (alpha) {
    ac.mono = 1;
    ac.ssx = ac.ssy = 1;
    ac.cdesc = 0;
    ac.mc = 6;
    const uint8_t *ap[3] = {pl[3], NULL, NULL};
    size_t ast[3] = {w, 0, 0};
    if ((err = pd_av1_encode(&ac, ap, ast, &ao)))
      goto done;
  }
  err = write_avif(img, &cc, &co, &ac, alpha ? &ao : NULL,
                   icc ? img->icc : NULL, icc ? img->icc_len : 0, out);
done:
  pd_image_free(&rgba);
  for (int i = 0; i < 4; i++)
    free(pl[i]);
  pd_av1_enc_out_free(&co);
  pd_av1_enc_out_free(&ao);
  return err;
}

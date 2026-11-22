#include "internal.h"

#define FCC(a, b, c, d)                                                      \
  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 |          \
   (uint32_t)(d))

enum { K_PNG, K_ARGB, K_RGB };

typedef struct {
  uint32_t type;
  int size;
  int kind; /* K_PNG for entries that may hold PNG or JPEG 2000 */
  uint32_t mask;
} icns_type;

static const icns_type types[] = {
    {FCC('i', 'c', '1', '0'), 1024, K_PNG, 0},
    {FCC('i', 'c', '0', '9'), 512, K_PNG, 0},
    {FCC('i', 'c', '1', '4'), 512, K_PNG, 0},
    {FCC('i', 'c', '0', '8'), 256, K_PNG, 0},
    {FCC('i', 'c', '1', '3'), 256, K_PNG, 0},
    {FCC('i', 'c', '0', '7'), 128, K_PNG, 0},
    {FCC('i', 't', '3', '2'), 128, K_RGB, FCC('t', '8', 'm', 'k')},
    {FCC('i', 'c', 'p', '6'), 64, K_PNG, 0},
    {FCC('i', 'c', '1', '2'), 64, K_PNG, 0},
    {FCC('S', 'B', '2', '4'), 48, K_PNG, 0},
    {FCC('i', 'h', '3', '2'), 48, K_RGB, FCC('h', '8', 'm', 'k')},
    {FCC('i', 'c', 's', 'B'), 36, K_PNG, 0},
    {FCC('i', 'c', 'p', '5'), 32, K_PNG, 0},
    {FCC('i', 'c', '1', '1'), 32, K_PNG, 0},
    {FCC('i', 'c', '0', '5'), 32, K_ARGB, 0},
    {FCC('i', 'l', '3', '2'), 32, K_RGB, FCC('l', '8', 'm', 'k')},
    {FCC('s', 'b', '2', '4'), 24, K_PNG, 0},
    {FCC('i', 'c', 's', 'b'), 18, K_PNG, 0},
    {FCC('i', 'c', 'p', '4'), 16, K_PNG, 0},
    {FCC('i', 'c', '0', '4'), 16, K_ARGB, 0},
    {FCC('i', 's', '3', '2'), 16, K_RGB, FCC('s', '8', 'm', 'k')},
};

#define NTYPES (sizeof(types) / sizeof(types[0]))

static const uint8_t png_sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

typedef struct {
  const uint8_t *p;
  size_t n;
} span;

static int find_entry(const uint8_t *d, size_t n, uint32_t type, span *out) {
  size_t pos = 8;
  while (pos + 8 <= n) {
    uint32_t t = pd_rd_be32(d + pos), len = pd_rd_be32(d + pos + 4);
    if (len < 8 || len > n - pos) return 0;
    if (t == type) {
      out->p = d + pos + 8;
      out->n = len - 8;
      return 1;
    }
    pos += len;
  }
  return 0;
}

/* Apple's PackBits variant: high bit set means a run of (b - 125) */
static int unrle(const uint8_t *s, size_t n, uint8_t *dst, size_t total,
                 size_t *used) {
  size_t i = 0, o = 0;
  while (o < total) {
    if (i >= n) return PD_ERR_CORRUPT;
    uint8_t b = s[i++];
    if (b & 0x80) {
      size_t run = (size_t)b - 125;
      if (i >= n || run > total - o) return PD_ERR_CORRUPT;
      memset(dst + o, s[i++], run);
      o += run;
    } else {
      size_t cnt = (size_t)b + 1;
      if (cnt > n - i || cnt > total - o) return PD_ERR_CORRUPT;
      memcpy(dst + o, s + i, cnt);
      i += cnt;
      o += cnt;
    }
  }
  if (used) *used = i;
  return PD_OK;
}

static int decode_planar(const uint8_t *s, size_t n, int sz, int nplanes,
                         const uint8_t *mask, pd_image *out) {
  size_t np = (size_t)sz * sz;
  uint8_t *pl = (uint8_t *)malloc(np * 4);
  if (!pl) return PD_ERR_NOMEM;
  int e;
  if (nplanes == 3 && n == np * 4) {
    /* uncompressed entries store interleaved xRGB */
    for (size_t i = 0; i < np; i++) {
      pl[i] = s[i * 4 + 1];
      pl[np + i] = s[i * 4 + 2];
      pl[2 * np + i] = s[i * 4 + 3];
    }
    e = PD_OK;
  } else {
    e = unrle(s, n, pl, np * (size_t)nplanes, NULL);
  }
  if (!e) e = pd_image_alloc(out, (uint32_t)sz, (uint32_t)sz, 4, 8);
  if (!e) {
    const uint8_t *r, *g, *b, *a;
    if (nplanes == 4) {
      a = pl;
      r = pl + np;
      g = pl + 2 * np;
      b = pl + 3 * np;
    } else {
      r = pl;
      g = pl + np;
      b = pl + 2 * np;
      a = mask;
    }
    for (size_t i = 0; i < np; i++) {
      out->pixels[i * 4] = r[i];
      out->pixels[i * 4 + 1] = g[i];
      out->pixels[i * 4 + 2] = b[i];
      out->pixels[i * 4 + 3] = a ? a[i] : 255;
    }
  }
  free(pl);
  return e;
}

static int is_jp2(const span *s) {
  static const uint8_t box[8] = {0, 0, 0, 12, 'j', 'P', ' ', ' '};
  static const uint8_t cs[4] = {0xff, 0x4f, 0xff, 0x51};
  return (s->n >= 8 && !memcmp(s->p, box, 8)) ||
         (s->n >= 4 && !memcmp(s->p, cs, 4));
}

static int decode_entry(const uint8_t *d, size_t n, const icns_type *t,
                        const span *s, pd_image *out) {
  if (s->n >= 8 && !memcmp(s->p, png_sig, 8))
    return pd_png_decode(s->p, s->n, out);
  if (is_jp2(s)) return PD_ERR_UNSUPPORTED;
  if (s->n >= 4 && !memcmp(s->p, "ARGB", 4))
    return decode_planar(s->p + 4, s->n - 4, t->size, 4, NULL, out);
  if (t->kind == K_ARGB) return PD_ERR_CORRUPT;
  if (t->kind == K_RGB) {
    const uint8_t *p = s->p;
    size_t len = s->n;
    if (t->type == FCC('i', 't', '3', '2')) {
      if (len < 4) return PD_ERR_CORRUPT;
      p += 4;
      len -= 4;
    }
    span m;
    const uint8_t *mask = NULL;
    size_t np = (size_t)t->size * t->size;
    if (find_entry(d, n, t->mask, &m) && m.n >= np) mask = m.p;
    return decode_planar(p, len, t->size, 3, mask, out);
  }
  return PD_ERR_UNSUPPORTED;
}

int pd_icns_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 8 || memcmp(d, "icns", 4)) return PD_ERR_CORRUPT;
  uint32_t total = pd_rd_be32(d + 4);
  if (total >= 8 && total < n) n = total;
  int first_err = PD_ERR_CORRUPT, tried = 0;
  /* types[] is ordered largest first, so the first success wins */
  for (size_t i = 0; i < NTYPES; i++) {
    span s;
    if (!find_entry(d, n, types[i].type, &s)) continue;
    int e = decode_entry(d, n, &types[i], &s, out);
    if (e == PD_OK) return PD_OK;
    pd_image_free(out);
    if (!tried || (first_err == PD_ERR_UNSUPPORTED && e != PD_ERR_UNSUPPORTED))
      first_err = e;
    tried = 1;
  }
  return first_err;
}

int pd_icns_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  static const struct {
    uint32_t size, type;
  } enc[] = {{16, FCC('i', 'c', 'p', '4')},  {32, FCC('i', 'c', 'p', '5')},
             {64, FCC('i', 'c', 'p', '6')},  {128, FCC('i', 'c', '0', '7')},
             {256, FCC('i', 'c', '0', '8')}, {512, FCC('i', 'c', '0', '9')},
             {1024, FCC('i', 'c', '1', '0')}};
  if (!img || !img->pixels) return PD_ERR_ARG;
  uint32_t type = 0;
  for (size_t i = 0; i < sizeof(enc) / sizeof(enc[0]); i++)
    if (img->width == enc[i].size && img->height == enc[i].size)
      type = enc[i].type;
  if (!type) return PD_ERR_LIMIT;
  pd_buf png = {0, 0, 0};
  int e = pd_png_encode(img, o, &png);
  if (!e && png.n > 0xffffffffu - 16) e = PD_ERR_LIMIT;
  if (!e) {
    uint32_t len = (uint32_t)png.n + 8;
    if (pd_buf_put(out, "icns", 4) || pd_buf_be32(out, len + 8) ||
        pd_buf_be32(out, type) || pd_buf_be32(out, len) ||
        pd_buf_put(out, png.p, png.n))
      e = PD_ERR_NOMEM;
  }
  pd_buf_free(&png);
  return e;
}

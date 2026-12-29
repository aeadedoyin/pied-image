#include "internal.h"


typedef struct {
  uint16_t prefix[4096];
  uint8_t suffix[4096];
  uint8_t first[4096];
  uint16_t len[4096];
} lzw_table;

/* Returns the number of indices written (at most outn). */
static size_t lzw_decode(const uint8_t *src, size_t n, int mcs, uint8_t *out,
                         size_t outn, lzw_table *t) {
  if (mcs < 1 || mcs > 11) return 0;
  const uint32_t clear = 1u << mcs, eoi = clear + 1;
  uint32_t next = clear + 2, width = (uint32_t)mcs + 1;
  int32_t prev = -1;
  for (uint32_t i = 0; i < clear; i++) {
    t->prefix[i] = 0;
    t->suffix[i] = (uint8_t)i;
    t->first[i] = (uint8_t)i;
    t->len[i] = 1;
  }
  uint64_t acc = 0;
  uint32_t nb = 0;
  size_t sp = 0, pos = 0;
  uint8_t tmp[4096];
  while (pos < outn) {
    while (nb < width && sp < n) {
      acc |= (uint64_t)src[sp++] << nb;
      nb += 8;
    }
    if (nb < width) break;
    uint32_t code = (uint32_t)acc & ((1u << width) - 1);
    acc >>= width;
    nb -= width;
    if (code == clear) {
      next = clear + 2;
      width = (uint32_t)mcs + 1;
      prev = -1;
      continue;
    }
    if (code == eoi) break;
    if (prev < 0) {
      if (code > clear) break;
      out[pos++] = (uint8_t)code;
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
      if (next == (1u << width) && width < 12) width++;
    }
    uint32_t l = t->len[code];
    uint8_t *dst = pos + l <= outn ? out + pos : tmp;
    uint32_t c = code;
    for (uint32_t k = l; k-- > 1;) {
      dst[k] = t->suffix[c];
      c = t->prefix[c];
    }
    dst[0] = (uint8_t)c;
    if (dst == tmp) {
      memcpy(out + pos, tmp, outn - pos);
      pos = outn;
    } else {
      pos += l;
    }
    prev = (int32_t)code;
  }
  return pos;
}


#define HBITS 13
#define HSIZE (1u << HBITS)

typedef struct {
  uint32_t key[HSIZE];
  uint32_t stamp[HSIZE];
  uint16_t code[HSIZE];
  uint32_t gen;
} lzw_hash;

enum { LZW_RESET, LZW_FREEZE, LZW_ADAPTIVE };

typedef struct {
  pd_buf *out;
  uint64_t acc;
  uint32_t nb;
  uint64_t bits;
} bitw;

static int bw_put(bitw *w, uint32_t code, uint32_t width) {
  w->acc |= (uint64_t)code << w->nb;
  w->nb += width;
  w->bits += width;
  while (w->nb >= 8) {
    if (pd_buf_u8(w->out, (uint8_t)w->acc)) return PD_ERR_NOMEM;
    w->acc >>= 8;
    w->nb -= 8;
  }
  return PD_OK;
}

static uint32_t bitlen(uint32_t v) {
  uint32_t b = 0;
  while (v) {
    b++;
    v >>= 1;
  }
  return b;
}

static int lz_find(const lzw_hash *h, uint32_t key, uint32_t *slot) {
  uint32_t hi = (key * 2654435761u) >> (32 - HBITS);
  while (h->stamp[hi] == h->gen) {
    if (h->key[hi] == key) {
      *slot = hi;
      return h->code[hi];
    }
    hi = (hi + 1) & (HSIZE - 1);
  }
  *slot = hi;
  return -1;
}

/* Longest dictionary match at px[i]; codes[l - 1] gets the prefix codes. */
static size_t lz_match(const lzw_hash *h, const uint8_t *px, size_t n,
                       size_t i, uint16_t *codes) {
  uint32_t ent = px[i], slot;
  size_t l = 1;
  if (codes) codes[0] = (uint16_t)ent;
  while (i + l < n && l < 4096) {
    int c = lz_find(h, ent << 8 | px[i + l], &slot);
    if (c < 0) break;
    ent = (uint32_t)c;
    if (codes) codes[l] = (uint16_t)ent;
    l++;
  }
  return l;
}

/* Raw LZW code stream (no sub-blocks) for indices px[0..n). With flex,
 * each step may emit a shorter prefix when that lengthens the next match. */
static int lzw_encode(const uint8_t *px, size_t n, int mcs, int mode,
                      uint32_t gap, int flex, lzw_hash *h, pd_buf *out) {
  const uint32_t clear = 1u << mcs, eoi = clear + 1, first = clear + 2;
  bitw w = {out, 0, 0, 0};
  uint32_t next, dnext, ncodes;
  uint64_t since_bits = 0;
  size_t since_px = 0, checkpoint = 0;
  double last_ratio = 0;
  int err = 0;
  uint16_t codes[4096];
#define EMIT(cd)                                                              \
  do {                                                                        \
    uint32_t wd_ = bitlen(dnext);                                             \
    if (wd_ > 12) wd_ = 12;                                                   \
    err |= bw_put(&w, (cd), wd_);                                             \
    if (ncodes++ && dnext < 4096) dnext++;                                    \
  } while (0)
#define RESET()                                                               \
  do {                                                                        \
    next = first;                                                             \
    dnext = first;                                                            \
    ncodes = 0;                                                               \
    h->gen++;                                                                 \
    since_bits = w.bits;                                                      \
    since_px = 0;                                                             \
    last_ratio = 0;                                                           \
    checkpoint = gap;                                                         \
  } while (0)
  next = dnext = first;
  ncodes = 0;
  EMIT(clear);
  RESET();
  size_t i = 0;
  while (i < n) {
    size_t L = lz_match(h, px, n, i, codes), lc = L;
    if (flex && L > 1 && i + L < n) {
      size_t best = L + lz_match(h, px, n, i + L, NULL);
      size_t lo = L > 16 ? L - 16 : 1;
      for (size_t l = L - 1; l >= lo; l--) {
        size_t sc = l + lz_match(h, px, n, i + l, NULL);
        if (sc > best) {
          best = sc;
          lc = l;
        }
        if (l == 1) break;
      }
    }
    uint32_t code = codes[lc - 1];
    EMIT(code);
    i += lc;
    since_px += lc;
    if (i >= n) break;
    if (next < 4096) {
      uint32_t slot, key = code << 8 | px[i];
      if (lz_find(h, key, &slot) < 0) {
        h->stamp[slot] = h->gen;
        h->key[slot] = key;
        h->code[slot] = (uint16_t)next;
      }
      next++;
      if (next == 4096 && mode == LZW_RESET) {
        EMIT(clear);
        RESET();
      }
    } else if (mode == LZW_ADAPTIVE && since_px >= checkpoint) {
      double ratio = (double)since_px / (double)(w.bits - since_bits + 1);
      checkpoint = since_px + gap;
      if (ratio < last_ratio) {
        EMIT(clear);
        RESET();
      } else {
        last_ratio = ratio;
      }
    }
  }
  EMIT(eoi);
  if (w.nb) err |= pd_buf_u8(out, (uint8_t)w.acc);
#undef EMIT
#undef RESET
  return err ? PD_ERR_NOMEM : PD_OK;
}

static int put_subblocks(pd_buf *out, const uint8_t *p, size_t n) {
  if (pd_buf_grow(out, n + n / 255 + 2)) return PD_ERR_NOMEM;
  while (n) {
    size_t k = n > 255 ? 255 : n;
    out->p[out->n++] = (uint8_t)k;
    memcpy(out->p + out->n, p, k);
    out->n += k;
    p += k;
    n -= k;
  }
  out->p[out->n++] = 0;
  return PD_OK;
}

/* Skip or gather a sub-block chain. Returns 0, or -1 if truncated. */
static int read_subblocks(const uint8_t *d, size_t n, size_t *pos,
                          pd_buf *data) {
  size_t p = *pos;
  for (;;) {
    if (p >= n) {
      *pos = p;
      return -1;
    }
    size_t k = d[p++];
    if (!k) break;
    if (k > n - p) {
      if (data) pd_buf_put(data, d + p, n - p);
      *pos = n;
      return -1;
    }
    if (data && pd_buf_put(data, d + p, k)) return -2;
    p += k;
  }
  *pos = p;
  return 0;
}

static void interlace_rows(uint32_t h, uint32_t *rows) {
  static const uint32_t start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
  uint32_t k = 0;
  for (int pass = 0; pass < 4; pass++)
    for (uint32_t y = start[pass]; y < h; y += step[pass]) rows[k++] = y;
}


typedef struct {
  uint8_t *canvas, *saved, *idx;
  uint32_t *rows;
  lzw_table *tab;
  size_t idx_cap, rows_cap;
} gif_dec;

static void gif_dec_free(gif_dec *g) {
  free(g->canvas);
  free(g->saved);
  free(g->idx);
  free(g->rows);
  free(g->tab);
}

/* Paints one image block onto g->canvas. *pos points at the descriptor.
 * Returns 1 when the pixel data was cut short but painted anyway. */
static int gif_render(gif_dec *g, const uint8_t *d, size_t n, size_t *pos,
                      uint32_t sw, uint32_t sh, const uint8_t *gct,
                      uint32_t gsize, int transp, uint32_t *rect) {
  size_t p = *pos;
  if (p + 9 > n) return PD_ERR_CORRUPT;
  uint32_t fx = pd_rd_le16(d + p), fy = pd_rd_le16(d + p + 2);
  uint32_t fw = pd_rd_le16(d + p + 4), fh = pd_rd_le16(d + p + 6);
  uint32_t iflags = d[p + 8];
  p += 9;
  const uint8_t *pal = gct;
  uint32_t psize = gsize;
  if (iflags & 0x80) {
    psize = 2u << (iflags & 7);
    if (p + psize * 3 > n) return PD_ERR_CORRUPT;
    pal = d + p;
    p += psize * 3;
  }
  if (p >= n) return PD_ERR_CORRUPT;
  int mcs = d[p++];
  if (mcs < 1 || mcs > 11) return PD_ERR_CORRUPT;
  pd_buf data = {0};
  int rs = read_subblocks(d, n, &p, &data);
  *pos = p;
  if (rs == -2) {
    pd_buf_free(&data);
    return PD_ERR_NOMEM;
  }
  rect[0] = fx;
  rect[1] = fy;
  rect[2] = fw;
  rect[3] = fh;
  size_t fpix = (size_t)fw * fh;
  int err = PD_OK;
  if (fpix > (uint64_t)(data.n + 1) * 4096 * 8) {
    err = PD_ERR_CORRUPT;
    goto done;
  }
  if (!fpix) goto done;
  if (fpix > g->idx_cap) {
    free(g->idx);
    g->idx = (uint8_t *)malloc(fpix);
    g->idx_cap = g->idx ? fpix : 0;
  }
  if (fh > g->rows_cap) {
    free(g->rows);
    g->rows = (uint32_t *)malloc(sizeof(uint32_t) * fh);
    g->rows_cap = g->rows ? fh : 0;
  }
  if (!g->tab) g->tab = (lzw_table *)malloc(sizeof(lzw_table));
  if (!g->idx || !g->rows || !g->tab) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  size_t got = lzw_decode(data.p, data.n, mcs, g->idx, fpix, g->tab);
  uint32_t *rows = g->rows;
  if (iflags & 0x40)
    interlace_rows(fh, rows);
  else
    for (uint32_t y = 0; y < fh; y++) rows[y] = y;
  for (size_t ry = 0; ry * fw < got; ry++) {
    uint32_t y = fy + rows[ry];
    if (y >= sh) continue;
    size_t cnt = got - ry * fw < fw ? got - ry * fw : fw;
    const uint8_t *src = g->idx + ry * fw;
    uint8_t *q = g->canvas + (size_t)y * sw * 4;
    for (uint32_t rx = 0; rx < cnt; rx++) {
      uint32_t x = fx + rx, v = src[rx];
      if (x >= sw) break;
      if ((int)v == transp) continue;
      uint8_t *c = q + (size_t)x * 4;
      if (v < psize) {
        c[0] = pal[v * 3];
        c[1] = pal[v * 3 + 1];
        c[2] = pal[v * 3 + 2];
      } else {
        c[0] = c[1] = c[2] = 0;
      }
      c[3] = 255;
    }
  }
done:
  pd_buf_free(&data);
  return err ? err : rs != 0;
}

static void clear_rect(uint8_t *canvas, uint32_t sw, uint32_t sh,
                       const uint32_t *r) {
  if (r[0] >= sw || r[1] >= sh) return;
  uint32_t w = r[2] < sw - r[0] ? r[2] : sw - r[0];
  uint32_t h = r[3] < sh - r[1] ? r[3] : sh - r[1];
  for (uint32_t y = 0; y < h; y++)
    memset(canvas + ((size_t)(r[1] + y) * sw + r[0]) * 4, 0, (size_t)w * 4);
}

/* Composites frames onto an rgba canvas. anim NULL stops after frame one,
 * leaving it in g->canvas. A truncated stream keeps the frames before it. */
static int gif_decode(const uint8_t *d, size_t n, gif_dec *g, pd_anim *anim,
                      uint32_t *ow, uint32_t *oh) {
  if (n < 13 || memcmp(d, "GIF8", 4) || (d[4] != '7' && d[4] != '9') ||
      d[5] != 'a')
    return PD_ERR_CORRUPT;
  uint32_t sw = pd_rd_le16(d + 6), sh = pd_rd_le16(d + 8);
  uint32_t flags = d[10];
  size_t pos = 13;
  uint8_t gct[768];
  uint32_t gsize = 0;
  if (flags & 0x80) {
    gsize = 2u << (flags & 7);
    if (pos + gsize * 3 > n) return PD_ERR_CORRUPT;
    memcpy(gct, d + pos, gsize * 3);
    pos += gsize * 3;
  }
  int transp = -1, dispose = 0, nframes = 0, err = PD_OK;
  uint32_t delay = 0, loop = 1;
  for (;;) {
    if (pos >= n) return nframes ? PD_OK : PD_ERR_CORRUPT;
    uint8_t b = d[pos++];
    if (b == 0x21) {
      if (pos >= n) return nframes ? PD_OK : PD_ERR_CORRUPT;
      uint8_t label = d[pos++];
      if (label == 0xf9 && pos + 5 < n && d[pos] >= 4) {
        dispose = (d[pos + 1] >> 2) & 7;
        delay = pd_rd_le16(d + pos + 2);
        transp = (d[pos + 1] & 1) ? d[pos + 4] : -1;
      } else if (label == 0xff && pos + 16 < n && d[pos] == 11 &&
                 (!memcmp(d + pos + 1, "NETSCAPE2.0", 11) ||
                  !memcmp(d + pos + 1, "ANIMEXTS1.0", 11)) &&
                 d[pos + 12] >= 3 && d[pos + 13] == 1) {
        uint32_t l = pd_rd_le16(d + pos + 14);
        loop = l ? l + 1 : 0;
      }
      if (read_subblocks(d, n, &pos, NULL))
        return nframes ? PD_OK : PD_ERR_CORRUPT;
      continue;
    }
    if (b == 0) continue;
    if (b != 0x2c) return nframes ? PD_OK : PD_ERR_CORRUPT;
    if (!g->canvas) {
      if (pos + 9 > n) return PD_ERR_CORRUPT;
      uint32_t fx = pd_rd_le16(d + pos), fy = pd_rd_le16(d + pos + 2);
      uint32_t fw = pd_rd_le16(d + pos + 4), fh = pd_rd_le16(d + pos + 6);
      if (!sw || !sh) {
        sw = fx + fw;
        sh = fy + fh;
      }
      if (!sw || !sh) return PD_ERR_CORRUPT;
      /* bounds memory when a small frame claims a huge logical screen */
      uint64_t cap = (uint64_t)fw * fh * 16;
      if ((uint64_t)sw * sh > (cap > (1u << 25) ? cap : (1u << 25)))
        return PD_ERR_LIMIT;
      g->canvas = (uint8_t *)calloc((size_t)sw * sh, 4);
      if (!g->canvas) return PD_ERR_NOMEM;
      *ow = sw;
      *oh = sh;
      if (anim) {
        anim->width = sw;
        anim->height = sh;
      }
    }
    if (dispose == 3 && anim) {
      if (!g->saved) g->saved = (uint8_t *)malloc((size_t)sw * sh * 4);
      if (!g->saved) return PD_ERR_NOMEM;
      memcpy(g->saved, g->canvas, (size_t)sw * sh * 4);
    }
    uint32_t rect[4] = {0, 0, 0, 0};
    err = gif_render(g, d, n, &pos, sw, sh, gct, gsize, transp, rect);
    if (err < 0) return nframes && err != PD_ERR_NOMEM ? PD_OK : err;
    int truncated = err;
    nframes++;
    if (!anim) return PD_OK;
    anim->loop = loop;
    if ((err = pd_anim_push(anim, g->canvas, delay * 10))) return err;
    if (truncated) return PD_OK;
    if (dispose == 2) clear_rect(g->canvas, sw, sh, rect);
    else if (dispose == 3) memcpy(g->canvas, g->saved, (size_t)sw * sh * 4);
    transp = -1;
    dispose = 0;
    delay = 0;
  }
}

static int shrink_rgba(pd_image *canvas, pd_image *out);

int pd_gif_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  gif_dec g;
  memset(&g, 0, sizeof(g));
  uint32_t sw = 0, sh = 0;
  int err = gif_decode(d, n, &g, NULL, &sw, &sh);
  if (err) {
    gif_dec_free(&g);
    return err;
  }
  pd_image canvas = {sw, sh, 4, 8, g.canvas, NULL, 0};
  g.canvas = NULL;
  gif_dec_free(&g);
  return shrink_rgba(&canvas, out);
}

/* Drops alpha and color channels the pixels do not use; frees canvas. */
static int shrink_rgba(pd_image *canvas, pd_image *out) {
  uint32_t sw = canvas->width, sh = canvas->height;
  int alpha = 0, gray = 1, err = PD_OK;
  size_t npix = (size_t)sw * sh;
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *q = canvas->pixels + i * 4;
    if (q[3] != 255) alpha = 1;
    if (q[0] != q[1] || q[1] != q[2]) gray = 0;
  }
  uint32_t ch = gray ? (alpha ? 2 : 1) : (alpha ? 4 : 3);
  if (ch == 4) {
    *out = *canvas;
  } else {
    err = pd_image_convert(canvas, ch, 8, out);
    pd_image_free(canvas);
  }
  return err;
}

int pd_gif_decode_anim(const uint8_t *d, size_t n, pd_anim *out) {
  memset(out, 0, sizeof(*out));
  gif_dec g;
  memset(&g, 0, sizeof(g));
  uint32_t sw = 0, sh = 0;
  int err = gif_decode(d, n, &g, out, &sw, &sh);
  gif_dec_free(&g);
  if (!err && out->count == 1) {
    pd_image canvas = out->frames[0].image;
    err = shrink_rgba(&canvas, &out->frames[0].image);
  }
  if (err) pd_anim_free(out);
  return err;
}


#define WS 33
#define WIDX(r, g, b) ((r) * WS * WS + (g) * WS + (b))

typedef struct {
  int r0, r1, g0, g1, b0, b1, vol;
} wbox;

typedef struct {
  int64_t *wt, *mr, *mg, *mb;
  double *m2;
} wmom;

static int64_t wvol(const wbox *c, const int64_t *m) {
  return m[WIDX(c->r1, c->g1, c->b1)] - m[WIDX(c->r1, c->g1, c->b0)] -
         m[WIDX(c->r1, c->g0, c->b1)] + m[WIDX(c->r1, c->g0, c->b0)] -
         m[WIDX(c->r0, c->g1, c->b1)] + m[WIDX(c->r0, c->g1, c->b0)] +
         m[WIDX(c->r0, c->g0, c->b1)] - m[WIDX(c->r0, c->g0, c->b0)];
}

static double wvol2(const wbox *c, const double *m) {
  return m[WIDX(c->r1, c->g1, c->b1)] - m[WIDX(c->r1, c->g1, c->b0)] -
         m[WIDX(c->r1, c->g0, c->b1)] + m[WIDX(c->r1, c->g0, c->b0)] -
         m[WIDX(c->r0, c->g1, c->b1)] + m[WIDX(c->r0, c->g1, c->b0)] +
         m[WIDX(c->r0, c->g0, c->b1)] - m[WIDX(c->r0, c->g0, c->b0)];
}

static int64_t wbottom(const wbox *c, int dir, const int64_t *m) {
  switch (dir) {
  case 0:
    return -m[WIDX(c->r0, c->g1, c->b1)] + m[WIDX(c->r0, c->g1, c->b0)] +
           m[WIDX(c->r0, c->g0, c->b1)] - m[WIDX(c->r0, c->g0, c->b0)];
  case 1:
    return -m[WIDX(c->r1, c->g0, c->b1)] + m[WIDX(c->r1, c->g0, c->b0)] +
           m[WIDX(c->r0, c->g0, c->b1)] - m[WIDX(c->r0, c->g0, c->b0)];
  default:
    return -m[WIDX(c->r1, c->g1, c->b0)] + m[WIDX(c->r1, c->g0, c->b0)] +
           m[WIDX(c->r0, c->g1, c->b0)] - m[WIDX(c->r0, c->g0, c->b0)];
  }
}

static int64_t wtop(const wbox *c, int dir, int p, const int64_t *m) {
  switch (dir) {
  case 0:
    return m[WIDX(p, c->g1, c->b1)] - m[WIDX(p, c->g1, c->b0)] -
           m[WIDX(p, c->g0, c->b1)] + m[WIDX(p, c->g0, c->b0)];
  case 1:
    return m[WIDX(c->r1, p, c->b1)] - m[WIDX(c->r1, p, c->b0)] -
           m[WIDX(c->r0, p, c->b1)] + m[WIDX(c->r0, p, c->b0)];
  default:
    return m[WIDX(c->r1, c->g1, p)] - m[WIDX(c->r1, c->g0, p)] -
           m[WIDX(c->r0, c->g1, p)] + m[WIDX(c->r0, c->g0, p)];
  }
}

static double wvar(const wbox *c, const wmom *m) {
  double dr = (double)wvol(c, m->mr), dg = (double)wvol(c, m->mg);
  double db = (double)wvol(c, m->mb), w = (double)wvol(c, m->wt);
  if (w <= 0) return 0;
  return wvol2(c, m->m2) - (dr * dr + dg * dg + db * db) / w;
}

static double wmax(const wbox *c, int dir, int first, int last, int *cut,
                   const wmom *m, int64_t wr, int64_t wg, int64_t wb,
                   int64_t ww) {
  int64_t br = wbottom(c, dir, m->mr), bg = wbottom(c, dir, m->mg);
  int64_t bb = wbottom(c, dir, m->mb), bw = wbottom(c, dir, m->wt);
  double best = 0;
  *cut = -1;
  for (int i = first; i < last; i++) {
    double hr = (double)(br + wtop(c, dir, i, m->mr));
    double hg = (double)(bg + wtop(c, dir, i, m->mg));
    double hb = (double)(bb + wtop(c, dir, i, m->mb));
    double hw = (double)(bw + wtop(c, dir, i, m->wt));
    if (hw <= 0) continue;
    double t = (hr * hr + hg * hg + hb * hb) / hw;
    hr = (double)wr - hr;
    hg = (double)wg - hg;
    hb = (double)wb - hb;
    hw = (double)ww - hw;
    if (hw <= 0) continue;
    t += (hr * hr + hg * hg + hb * hb) / hw;
    if (t > best) {
      best = t;
      *cut = i;
    }
  }
  return best;
}

static int wcut(wbox *a, wbox *b, const wmom *m) {
  int64_t wr = wvol(a, m->mr), wg = wvol(a, m->mg), wb = wvol(a, m->mb);
  int64_t ww = wvol(a, m->wt);
  int cr, cg, cb;
  double mr = wmax(a, 0, a->r0 + 1, a->r1, &cr, m, wr, wg, wb, ww);
  double mg = wmax(a, 1, a->g0 + 1, a->g1, &cg, m, wr, wg, wb, ww);
  double mb = wmax(a, 2, a->b0 + 1, a->b1, &cb, m, wr, wg, wb, ww);
  int dir;
  if (mr >= mg && mr >= mb) {
    dir = 0;
    if (cr < 0) return 0;
  } else if (mg >= mr && mg >= mb) {
    dir = 1;
  } else {
    dir = 2;
  }
  b->r1 = a->r1;
  b->g1 = a->g1;
  b->b1 = a->b1;
  if (dir == 0) {
    b->r0 = a->r1 = cr;
    b->g0 = a->g0;
    b->b0 = a->b0;
  } else if (dir == 1) {
    b->g0 = a->g1 = cg;
    b->r0 = a->r0;
    b->b0 = a->b0;
  } else {
    b->b0 = a->b1 = cb;
    b->r0 = a->r0;
    b->g0 = a->g0;
  }
  a->vol = (a->r1 - a->r0) * (a->g1 - a->g0) * (a->b1 - a->b0);
  b->vol = (b->r1 - b->r0) * (b->g1 - b->g0) * (b->b1 - b->b0);
  return 1;
}

/* Nearest-palette search: each 5-bit RGB cell lazily gets the list of
 * entries that can be nearest for some color inside it. */
typedef struct {
  int n;
  uint8_t pal[768];
  uint32_t off[32768];
  uint16_t cnt[32768];
  uint8_t *list;
  size_t len, cap;
} near_tab;

static void nt_reset(near_tab *t, const uint8_t *pal, int n) {
  t->n = n;
  memcpy(t->pal, pal, (size_t)n * 3);
  memset(t->cnt, 0, sizeof(t->cnt));
  t->len = 0;
}

static near_tab *nt_new(const uint8_t *pal, int n) {
  near_tab *t = (near_tab *)calloc(1, sizeof(near_tab));
  if (t) nt_reset(t, pal, n);
  return t;
}

static void nt_free(near_tab *t) {
  if (t) free(t->list);
  free(t);
}

static int nt_build(near_tab *t, uint32_t cell) {
  int lo[3] = {(int)(cell >> 10) * 8, (int)(cell >> 5 & 31) * 8,
               (int)(cell & 31) * 8};
  int dmin[256], best = 1 << 30;
  for (int i = 0; i < t->n; i++) {
    int mn = 0, mx = 0;
    for (int c = 0; c < 3; c++) {
      int v = t->pal[i * 3 + c], l = lo[c], h = lo[c] + 7;
      int d = v < l ? l - v : v > h ? v - h : 0;
      int e = v - l > h - v ? v - l : h - v;
      mn += d * d;
      mx += e * e;
    }
    dmin[i] = mn;
    if (mx < best) best = mx;
  }
  if (t->len + (size_t)t->n > t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 65536;
    while (cap < t->len + (size_t)t->n) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(t->list, cap);
    if (!p) return -1;
    t->list = p;
    t->cap = cap;
  }
  uint32_t k = 0;
  for (int i = 0; i < t->n; i++)
    if (dmin[i] <= best) t->list[t->len + k++] = (uint8_t)i;
  t->off[cell] = (uint32_t)t->len;
  t->cnt[cell] = (uint16_t)k;
  t->len += k;
  return 0;
}

static int nt_nearest(near_tab *t, int r, int g, int b) {
  uint32_t cell = (uint32_t)(r >> 3) << 10 | (uint32_t)(g >> 3) << 5 |
                  (uint32_t)(b >> 3);
  const uint8_t *cand = NULL;
  uint32_t nc = (uint32_t)t->n;
  if (t->cnt[cell] || !nt_build(t, cell)) {
    cand = t->list + t->off[cell];
    nc = t->cnt[cell];
  }
  int best = 1 << 30, bi = 0;
  for (uint32_t k = 0; k < nc; k++) {
    int i = cand ? cand[k] : (int)k;
    const uint8_t *q = t->pal + i * 3;
    int dr = q[0] - r, dg = q[1] - g, db = q[2] - b;
    int d = dr * dr + dg * dg + db * db;
    if (d < best) {
      best = d;
      bi = i;
    }
  }
  return bi;
}

/* Wu (1991) box cuts on opaque pixels, refined by 4 k-means passes.
 * Fills pal with rgb triples and returns the color count. */
static int quantize(const uint8_t *rgba, size_t npix, int maxc, uint8_t *pal) {
  const size_t nb = (size_t)WS * WS * WS;
  wmom m;
  m.wt = (int64_t *)calloc(nb, sizeof(int64_t));
  m.mr = (int64_t *)calloc(nb, sizeof(int64_t));
  m.mg = (int64_t *)calloc(nb, sizeof(int64_t));
  m.mb = (int64_t *)calloc(nb, sizeof(int64_t));
  m.m2 = (double *)calloc(nb, sizeof(double));
  const size_t kb = (size_t)1 << 18;
  uint32_t *kc = (uint32_t *)calloc(kb, sizeof(uint32_t));
  uint64_t *ks = (uint64_t *)calloc(kb * 3, sizeof(uint64_t));
  uint32_t *klist = (uint32_t *)malloc(kb * sizeof(uint32_t));
  int ncol = -1;
  if (!m.wt || !m.mr || !m.mg || !m.mb || !m.m2 || !kc || !ks || !klist)
    goto done;
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *p = rgba + i * 4;
    if (p[3] < 128) continue;
    int r = p[0], g = p[1], b = p[2];
    size_t ix = WIDX((r >> 3) + 1, (g >> 3) + 1, (b >> 3) + 1);
    m.wt[ix]++;
    m.mr[ix] += r;
    m.mg[ix] += g;
    m.mb[ix] += b;
    m.m2[ix] += (double)(r * r + g * g + b * b);
    size_t k = (size_t)(r >> 2) << 12 | (size_t)(g >> 2) << 6 | (b >> 2);
    kc[k]++;
    ks[k * 3] += (uint64_t)r;
    ks[k * 3 + 1] += (uint64_t)g;
    ks[k * 3 + 2] += (uint64_t)b;
  }
  for (int r = 1; r < WS; r++) {
    int64_t aw[WS] = {0}, ar[WS] = {0}, ag[WS] = {0}, ab[WS] = {0};
    double a2[WS] = {0};
    for (int g = 1; g < WS; g++) {
      int64_t lw = 0, lr = 0, lg = 0, lb = 0;
      double l2 = 0;
      for (int b = 1; b < WS; b++) {
        size_t i1 = WIDX(r, g, b), i2 = i1 - WS * WS;
        lw += m.wt[i1];
        lr += m.mr[i1];
        lg += m.mg[i1];
        lb += m.mb[i1];
        l2 += m.m2[i1];
        aw[b] += lw;
        ar[b] += lr;
        ag[b] += lg;
        ab[b] += lb;
        a2[b] += l2;
        m.wt[i1] = m.wt[i2] + aw[b];
        m.mr[i1] = m.mr[i2] + ar[b];
        m.mg[i1] = m.mg[i2] + ag[b];
        m.mb[i1] = m.mb[i2] + ab[b];
        m.m2[i1] = m.m2[i2] + a2[b];
      }
    }
  }
  wbox cube[256];
  double vv[256];
  int K = maxc;
  cube[0].r0 = cube[0].g0 = cube[0].b0 = 0;
  cube[0].r1 = cube[0].g1 = cube[0].b1 = WS - 1;
  int next = 0;
  for (int i = 1; i < K; i++) {
    if (wcut(&cube[next], &cube[i], &m)) {
      vv[next] = cube[next].vol > 1 ? wvar(&cube[next], &m) : 0;
      vv[i] = cube[i].vol > 1 ? wvar(&cube[i], &m) : 0;
    } else {
      vv[next] = 0;
      i--;
    }
    next = 0;
    double t = vv[0];
    for (int k = 1; k <= i; k++)
      if (vv[k] > t) {
        t = vv[k];
        next = k;
      }
    if (t <= 0) {
      K = i + 1;
      break;
    }
  }
  ncol = 0;
  for (int k = 0; k < K; k++) {
    int64_t w = wvol(&cube[k], m.wt);
    if (w <= 0) continue;
    pal[ncol * 3] = (uint8_t)((wvol(&cube[k], m.mr) + w / 2) / w);
    pal[ncol * 3 + 1] = (uint8_t)((wvol(&cube[k], m.mg) + w / 2) / w);
    pal[ncol * 3 + 2] = (uint8_t)((wvol(&cube[k], m.mb) + w / 2) / w);
    ncol++;
  }
  if (!ncol) {
    pal[0] = pal[1] = pal[2] = 0;
    ncol = 1;
    goto done;
  }
  size_t nl = 0;
  for (size_t k = 0; k < kb; k++)
    if (kc[k]) klist[nl++] = (uint32_t)k;
  near_tab *nt = nt_new(pal, ncol);
  if (!nt) {
    ncol = -1;
    goto done;
  }
  for (int it = 0; it < 4; it++) {
    nt_reset(nt, pal, ncol);
    uint64_t sum[256][4];
    memset(sum, 0, sizeof(sum));
    for (size_t j = 0; j < nl; j++) {
      size_t k = klist[j];
      uint64_t c = kc[k];
      int r = (int)((ks[k * 3] + c / 2) / c);
      int g = (int)((ks[k * 3 + 1] + c / 2) / c);
      int b = (int)((ks[k * 3 + 2] + c / 2) / c);
      int pi = nt_nearest(nt, r, g, b);
      sum[pi][0] += ks[k * 3];
      sum[pi][1] += ks[k * 3 + 1];
      sum[pi][2] += ks[k * 3 + 2];
      sum[pi][3] += c;
    }
    for (int i = 0; i < ncol; i++) {
      uint64_t c = sum[i][3];
      if (!c) continue;
      for (int ch = 0; ch < 3; ch++)
        pal[i * 3 + ch] = (uint8_t)((sum[i][ch] + c / 2) / c);
    }
  }
  nt_free(nt);
done:
  free(m.wt);
  free(m.mr);
  free(m.mg);
  free(m.mb);
  free(m.m2);
  free(kc);
  free(ks);
  free(klist);
  return ncol;
}

typedef struct {
  uint32_t key[1 << 16];
  uint8_t val[1 << 16];
} near_cache;

static int cached_nearest(near_cache *c, near_tab *s, int r, int g, int b) {
  uint32_t key = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
  uint32_t h = ((key + 1) * 2654435761u) >> 16;
  if (c->key[h] == key + 1) return c->val[h];
  int v = nt_nearest(s, r, g, b);
  c->key[h] = key + 1;
  c->val[h] = (uint8_t)v;
  return v;
}

/* Maps rgba to indices; transparent pixels get index tix. */
static int map_pixels(const uint8_t *rgba, uint32_t w, uint32_t h,
                      const uint8_t *pal, int ncol, int tix, int strength,
                      uint8_t *idx) {
  near_tab *ps = nt_new(pal, ncol);
  near_cache *nc = (near_cache *)calloc(1, sizeof(near_cache));
  int32_t *e0 = NULL, *e1 = NULL;
  if (!nc || !ps) {
    free(nc);
    nt_free(ps);
    return PD_ERR_NOMEM;
  }
  if (strength > 0) {
    e0 = (int32_t *)calloc(((size_t)w + 2) * 3, sizeof(int32_t));
    e1 = (int32_t *)calloc(((size_t)w + 2) * 3, sizeof(int32_t));
    if (!e0 || !e1) {
      free(nc);
      nt_free(ps);
      free(e0);
      free(e1);
      return PD_ERR_NOMEM;
    }
  }
  for (uint32_t y = 0; y < h; y++) {
    const uint8_t *row = rgba + (size_t)y * w * 4;
    uint8_t *orow = idx + (size_t)y * w;
    if (strength <= 0) {
      for (uint32_t x = 0; x < w; x++) {
        const uint8_t *p = row + x * 4;
        orow[x] = p[3] < 128 ? (uint8_t)tix
                             : (uint8_t)cached_nearest(nc, ps, p[0], p[1],
                                                       p[2]);
      }
      continue;
    }
    int dir = (y & 1) ? -1 : 1;
    memset(e1, 0, ((size_t)w + 2) * 3 * sizeof(int32_t));
    for (uint32_t k = 0; k < w; k++) {
      uint32_t x = dir > 0 ? k : w - 1 - k;
      const uint8_t *p = row + x * 4;
      int32_t *ec = e0 + (x + 1) * 3;
      if (p[3] < 128) {
        orow[x] = (uint8_t)tix;
        continue;
      }
      int v[3];
      for (int c = 0; c < 3; c++) {
        int t = p[c] + ((ec[c] * strength) >> 16);
        v[c] = t < 0 ? 0 : t > 255 ? 255 : t;
      }
      int pi = cached_nearest(nc, ps, v[0], v[1], v[2]);
      orow[x] = (uint8_t)pi;
      for (int c = 0; c < 3; c++) {
        int err = v[c] - pal[pi * 3 + c];
        if (err > 64) err = 64;
        if (err < -64) err = -64;
        ec[3 * dir + c] += err * 7;
        e1[(x + 1 - dir) * 3 + c] += err * 3;
        e1[(x + 1) * 3 + c] += err * 5;
        e1[(x + 1 + dir) * 3 + c] += err;
      }
    }
    int32_t *t = e0;
    e0 = e1;
    e1 = t;
  }
  free(nc);
  nt_free(ps);
  free(e0);
  free(e1);
  return PD_OK;
}


typedef struct {
  const uint8_t *px;
  size_t n;
  int mcs;
  pd_buf out[10];
  int err[10];
} lzw_trials;

static void lzw_trial(void *vctx, int t) {
  static const int modes[5] = {LZW_RESET, LZW_FREEZE, LZW_ADAPTIVE,
                               LZW_ADAPTIVE, LZW_ADAPTIVE};
  static const uint32_t gaps[5] = {0, 0, 1024, 4096, 16384};
  lzw_trials *c = (lzw_trials *)vctx;
  lzw_hash *h = (lzw_hash *)calloc(1, sizeof(lzw_hash));
  if (!h) {
    c->err[t] = PD_ERR_NOMEM;
    return;
  }
  c->err[t] = lzw_encode(c->px, c->n, c->mcs, modes[t % 5], gaps[t % 5],
                         t >= 5, h, &c->out[t]);
  free(h);
}

/* Tries reset / deferred-clear / adaptive-clear LZW, greedy and flexible
 * parsing, and writes the smallest as sub-blocks. */
static int best_lzw(const uint8_t *px, size_t n, int mcs, int effort,
                    int threads, pd_buf *out) {
  lzw_trials *c = (lzw_trials *)calloc(1, sizeof(lzw_trials));
  if (!c) return PD_ERR_NOMEM;
  c->px = px;
  c->n = n;
  c->mcs = mcs;
  int ntry = effort <= 1 ? 1 : effort <= 3 ? 5 : 10;
  pd_parallel_for(ntry, threads, lzw_trial, c);
  int best = -1, err = PD_OK;
  for (int t = 0; t < ntry; t++) {
    if (c->err[t]) err = c->err[t];
    else if (best < 0 || c->out[t].n < c->out[best].n) best = t;
  }
  if (!err) err = put_subblocks(out, c->out[best].p, c->out[best].n);
  for (int t = 0; t < ntry; t++) pd_buf_free(&c->out[t]);
  free(c);
  return err;
}

static int write_gif(pd_buf *out, uint32_t w, uint32_t h, const uint8_t *pal,
                     int npal, int tix, const uint8_t *idx, int effort,
                     int threads) {
  int bits = 1;
  while ((1 << bits) < npal) bits++;
  int mcs = bits < 2 ? 2 : bits;
  int err = pd_buf_put(out, tix >= 0 ? "GIF89a" : "GIF87a", 6);
  err |= pd_buf_le16(out, w);
  err |= pd_buf_le16(out, h);
  err |= pd_buf_u8(out, (uint8_t)(0x80 | 0x70 | (bits - 1)));
  err |= pd_buf_u8(out, 0);
  err |= pd_buf_u8(out, 0);
  for (int i = 0; i < (1 << bits); i++) {
    uint8_t c[3] = {0, 0, 0};
    if (i < npal) memcpy(c, pal + i * 3, 3);
    err |= pd_buf_put(out, c, 3);
  }
  if (tix >= 0) {
    uint8_t gce[8] = {0x21, 0xf9, 4, 1, 0, 0, (uint8_t)tix, 0};
    err |= pd_buf_put(out, gce, 8);
  }
  uint8_t desc[10] = {0x2c, 0, 0, 0, 0, (uint8_t)w, (uint8_t)(w >> 8),
                      (uint8_t)h, (uint8_t)(h >> 8), 0};
  err |= pd_buf_put(out, desc, 10);
  err |= pd_buf_u8(out, (uint8_t)mcs);
  if (err) return PD_ERR_NOMEM;
  if ((err = best_lzw(idx, (size_t)w * h, mcs, effort, threads, out)))
    return err;
  return pd_buf_u8(out, 0x3b);
}

static int cmp_u32(const void *a, const void *b) {
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : x > y;
}

static void map_exact(const uint8_t *rgba, size_t npix, const uint32_t *cols,
                      int nc, int tix, uint8_t *idx) {
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *p = rgba + i * 4;
    if (p[3] < 128) {
      idx[i] = (uint8_t)tix;
      continue;
    }
    uint32_t c = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    int lo = 0, hi = nc - 1;
    while (lo < hi) {
      int mid = (lo + hi) / 2;
      if (cols[mid] < c)
        lo = mid + 1;
      else
        hi = mid;
    }
    idx[i] = (uint8_t)lo;
  }
}

static void cols_to_pal(const uint32_t *cols, int nc, uint8_t *pal) {
  for (int i = 0; i < nc; i++) {
    pal[i * 3] = (uint8_t)(cols[i] >> 16);
    pal[i * 3 + 1] = (uint8_t)(cols[i] >> 8);
    pal[i * 3 + 2] = (uint8_t)cols[i];
  }
}

/* Exact palette when the colors fit, else quantized and dithered by quality.
 * Alpha below 128 maps to a black entry *tix (-1 when unused). */
static int palettize(const uint8_t *rgba, uint32_t w, uint32_t h,
                     int quality, int reserve_t, uint8_t *pal, int *npal_out,
                     int *tix_out, uint8_t *idx, int *quantized) {
  size_t npix = (size_t)w * h;
  int has_t = 0;
  for (size_t i = 0; i < npix; i++)
    if (rgba[i * 4 + 3] < 128) {
      has_t = 1;
      break;
    }
  pd_image view = {w, h, 4, 8, (uint8_t *)rgba, NULL, 0};
  pd_image_info info;
  pd_image_analyze(&view, &info);
  int npal = 0, tix = -1;
  if (info.ncolors <= 256) {
    uint32_t cols[256];
    int nc = 0;
    for (int i = 0; i < info.ncolors; i++) {
      uint32_t c = info.palette[i];
      if ((c >> 24) < 128) continue;
      cols[nc++] = c & 0xffffff;
    }
    qsort(cols, (size_t)nc, sizeof(uint32_t), cmp_u32);
    int k = 0;
    for (int i = 0; i < nc; i++)
      if (!k || cols[k - 1] != cols[i]) cols[k++] = cols[i];
    nc = k;
    cols_to_pal(cols, nc, pal);
    npal = nc;
    if (has_t || (reserve_t && nc < 256)) {
      tix = npal;
      pal[npal * 3] = pal[npal * 3 + 1] = pal[npal * 3 + 2] = 0;
      npal++;
    }
    map_exact(rgba, npix, cols, nc, tix, idx);
  } else {
    has_t |= reserve_t;
    if (quantized) *quantized = 1;
    int maxc = has_t ? 255 : 256;
    npal = quantize(rgba, npix, maxc, pal);
    if (npal < 0) return PD_ERR_NOMEM;
    int q = quality;
    int strength = q <= 40 ? 0 : q >= 100 ? 4096 : (q - 40) * 4096 / 60;
    if (has_t) {
      tix = npal;
      pal[npal * 3] = pal[npal * 3 + 1] = pal[npal * 3 + 2] = 0;
      npal++;
    }
    int err = map_pixels(rgba, w, h, pal, has_t ? npal - 1 : npal, tix,
                         strength, idx);
    if (err) return err;
  }
  if (!npal) {
    pal[0] = pal[1] = pal[2] = 0;
    npal = 1;
  }
  *npal_out = npal;
  *tix_out = tix;
  return PD_OK;
}

int pd_quantize_opaque(pd_image *im, int colors, int quality) {
  size_t npix = (size_t)im->width * im->height;
  pd_image_info info;
  pd_image_analyze(im, &info);
  if (info.ncolors <= colors) return PD_OK;
  uint8_t pal[768];
  uint8_t *idx = (uint8_t *)malloc(npix);
  if (!idx) return PD_ERR_NOMEM;
  int n = quantize(im->pixels, npix, colors, pal);
  int k = quality <= 40    ? 0
          : quality >= 100 ? 4096
                           : (quality - 40) * 4096 / 60;
  int err = n < 1 ? PD_ERR_NOMEM
                  : map_pixels(im->pixels, im->width, im->height, pal, n, -1, k,
                               idx);
  for (size_t i = 0; i < npix && !err; i++)
    memcpy(im->pixels + i * 4, pal + idx[i] * 3, 3);
  free(idx);
  return err;
}

int pd_gif_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  if (img->width > 65535 || img->height > 65535) return PD_ERR_LIMIT;
  pd_options dflt = {90, 6, 0, 0, 0, 0, 0, 0};
  if (!o) o = &dflt;
  pd_image rgba;
  int err = pd_image_convert(img, 4, 8, &rgba);
  if (err) return err;
  uint32_t w = img->width, h = img->height;
  uint8_t *idx = (uint8_t *)malloc((size_t)w * h);
  uint8_t pal[768];
  int npal = 0, tix = -1;
  if (!idx) err = PD_ERR_NOMEM;
  else
    err = palettize(rgba.pixels, w, h, o->quality, 0, pal, &npal, &tix, idx,
                    NULL);
  if (!err)
    err = write_gif(out, w, h, pal, npal, tix, idx, o->effort, o->threads);
  free(idx);
  pd_image_free(&rgba);
  return err;
}


typedef struct {
  uint32_t r[4]; /* x, y, w, h */
  uint32_t delay; /* centiseconds */
  int dispose;
  uint8_t *rgba; /* rect pixels; alpha 0 keeps what is underneath */
  uint8_t *idx;
  int npal, tix, local, quantized;
  uint8_t pal[768];
  pd_buf enc;
  int err;
} anim_frame;

typedef struct {
  anim_frame *f;
  const uint32_t *gcols;
  uint8_t gpal[768];
  int gnc, gtix, quality, effort, threads;
} anim_ctx;

static void anim_palettize(void *vctx, int i) {
  anim_ctx *c = (anim_ctx *)vctx;
  anim_frame *f = &c->f[i];
  size_t npix = (size_t)f->r[2] * f->r[3];
  if (!(f->idx = (uint8_t *)malloc(npix))) {
    f->err = PD_ERR_NOMEM;
    return;
  }
  if (c->gcols) {
    map_exact(f->rgba, npix, c->gcols, c->gnc, c->gtix, f->idx);
    f->npal = c->gnc + (c->gtix >= 0);
    f->tix = c->gtix;
    return;
  }
  f->local = 1;
  f->err = palettize(f->rgba, f->r[2], f->r[3], c->quality, 1, f->pal,
                     &f->npal, &f->tix, f->idx, &f->quantized);
}

static void anim_lzw(void *vctx, int i) {
  anim_ctx *c = (anim_ctx *)vctx;
  anim_frame *f = &c->f[i];
  int bits = 1;
  while ((1 << bits) < f->npal) bits++;
  int mcs = bits < 2 ? 2 : bits;
  f->err = pd_buf_u8(&f->enc, (uint8_t)mcs);
  if (!f->err)
    f->err = best_lzw(f->idx, (size_t)f->r[2] * f->r[3], mcs, c->effort,
                      c->threads, &f->enc);
}

/* Crops a frame to the pixels it draws; dispose 2 needs its full rect. */
static void shrink_frame(anim_frame *f) {
  if (f->dispose == 2 || f->tix < 0) return;
  uint32_t w = f->r[2], h = f->r[3], x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++)
      if (f->idx[(size_t)y * w + x] != f->tix) {
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
      }
  if (x0 > x1) x0 = x1 = y0 = y1 = 0;
  uint32_t nw = x1 - x0 + 1, nh = y1 - y0 + 1;
  if (nw == w && nh == h) return;
  for (uint32_t y = 0; y < nh; y++)
    memmove(f->idx + (size_t)y * nw, f->idx + (size_t)(y0 + y) * w + x0, nw);
  f->r[0] += x0;
  f->r[1] += y0;
  f->r[2] = nw;
  f->r[3] = nh;
}

/* Replays frames as a viewer would and turns pixels that would not change
 * the screen, or stay within tol of the source, into transparent keeps. */
static int refine_keeps(anim_ctx *c, int nfr, uint32_t cw, uint32_t ch,
                        int tol) {
  uint8_t *disp = (uint8_t *)calloc((size_t)cw * ch, 4);
  if (!disp) return PD_ERR_NOMEM;
  for (int i = 0; i < nfr; i++) {
    anim_frame *f = &c->f[i];
    const uint8_t *pal = f->local ? f->pal : c->gpal;
    for (uint32_t y = 0; y < f->r[3]; y++)
      for (uint32_t x = 0; x < f->r[2]; x++) {
        size_t k = (size_t)y * f->r[2] + x;
        int v = f->idx[k];
        if (v == f->tix) continue;
        uint8_t *d = disp + ((size_t)(f->r[1] + y) * cw + f->r[0] + x) * 4;
        const uint8_t *p = pal + v * 3, *s = f->rgba + k * 4;
        int keep = f->tix >= 0 && d[3], t = f->quantized ? tol : -1;
        for (int ch3 = 0; keep && ch3 < 3; ch3++)
          keep = d[ch3] == p[ch3] || abs(d[ch3] - s[ch3]) <= t;
        if (keep) {
          f->idx[k] = (uint8_t)f->tix;
          continue;
        }
        memcpy(d, p, 3);
        d[3] = 255;
      }
    if (f->dispose == 2) clear_rect(disp, cw, ch, f->r);
    shrink_frame(f);
  }
  free(disp);
  return PD_OK;
}

static int px_eq(const uint8_t *a, const uint8_t *b) {
  return !memcmp(a, b, 4);
}

/* Bounding box of pixels where a and b differ; returns 0 when none do. */
static int diff_box(const uint8_t *a, const uint8_t *b, uint32_t w,
                    uint32_t h, uint32_t *box) {
  uint32_t x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < h; y++) {
    const uint8_t *pa = a + (size_t)y * w * 4, *pb = b + (size_t)y * w * 4;
    if (!memcmp(pa, pb, (size_t)w * 4)) continue;
    uint32_t l = 0, r = w - 1;
    while (px_eq(pa + l * 4, pb + l * 4)) l++;
    while (px_eq(pa + r * 4, pb + r * 4)) r--;
    if (l < x0) x0 = l;
    if (r > x1) x1 = r;
    if (y < y0) y0 = y;
    y1 = y;
  }
  if (x0 > x1 || y0 > y1) return 0;
  box[0] = x0;
  box[1] = y0;
  box[2] = x1 - x0 + 1;
  box[3] = y1 - y0 + 1;
  return 1;
}

static void box_union(uint32_t *a, const uint32_t *b) {
  uint32_t x1 = a[0] + a[2] > b[0] + b[2] ? a[0] + a[2] : b[0] + b[2];
  uint32_t y1 = a[1] + a[3] > b[1] + b[3] ? a[1] + a[3] : b[1] + b[3];
  a[0] = a[0] < b[0] ? a[0] : b[0];
  a[1] = a[1] < b[1] ? a[1] : b[1];
  a[2] = x1 - a[0];
  a[3] = y1 - a[1];
}

/* Fills the rect of target, marking pixels equal to base as keep. */
static uint8_t *cut_rect(const uint8_t *target, const uint8_t *base,
                         uint32_t cw, const uint32_t *r) {
  uint8_t *o = (uint8_t *)malloc((size_t)r[2] * r[3] * 4);
  if (!o) return NULL;
  for (uint32_t y = 0; y < r[3]; y++)
    for (uint32_t x = 0; x < r[2]; x++) {
      size_t s = ((size_t)(r[1] + y) * cw + r[0] + x) * 4;
      uint8_t *d = o + ((size_t)y * r[2] + x) * 4;
      if (px_eq(target + s, base + s))
        memset(d, 0, 4);
      else
        memcpy(d, target + s, 4);
    }
  return o;
}

/* GIF alpha is binary: below 128 becomes fully transparent black. */
static void binarize(uint8_t *rgba, size_t npix) {
  for (size_t i = 0; i < npix; i++, rgba += 4) {
    if (rgba[3] < 128)
      memset(rgba, 0, 4);
    else
      rgba[3] = 255;
  }
}

/* Sorted opaque colors; -1 beyond 255 leaves room for a transparent index. */
static int add_colors(const uint8_t *rgba, size_t npix, uint32_t *set,
                      int n) {
  uint32_t last = 0xffffffffu;
  for (size_t i = 0; i < npix; i++, rgba += 4) {
    if (!rgba[3]) continue;
    uint32_t c = (uint32_t)rgba[0] << 16 | (uint32_t)rgba[1] << 8 | rgba[2];
    if (c == last) continue;
    last = c;
    int lo = 0, hi = n;
    while (lo < hi) {
      int mid = (lo + hi) / 2;
      if (set[mid] < c)
        lo = mid + 1;
      else
        hi = mid;
    }
    if (lo < n && set[lo] == c) continue;
    if (n == 255) return -1;
    memmove(set + lo + 1, set + lo, sizeof(uint32_t) * (size_t)(n - lo));
    set[lo] = c;
    n++;
  }
  return n;
}

static int write_anim(pd_buf *out, const pd_anim *a, const anim_frame *fr,
                      int nfr, const uint32_t *gcols, int gnc, int gtix) {
  int gbits = 0;
  if (gcols) {
    gbits = 1;
    while ((1 << gbits) < gnc + (gtix >= 0)) gbits++;
  }
  int err = pd_buf_put(out, "GIF89a", 6);
  err |= pd_buf_le16(out, a->width);
  err |= pd_buf_le16(out, a->height);
  err |= pd_buf_u8(out, (uint8_t)(gcols ? 0xf0 | (gbits - 1) : 0x70));
  err |= pd_buf_u8(out, 0);
  err |= pd_buf_u8(out, 0);
  if (gcols) {
    uint8_t pal[768] = {0};
    cols_to_pal(gcols, gnc, pal);
    err |= pd_buf_put(out, pal, (size_t)3 << gbits);
  }
  if (a->loop != 1) {
    uint32_t l = a->loop ? a->loop - 1 : 0;
    if (l > 65535) l = 65535;
    uint8_t app[19] = {0x21, 0xff, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P',
                       'E', '2', '.', '0', 3, 1, (uint8_t)l,
                       (uint8_t)(l >> 8), 0};
    err |= pd_buf_put(out, app, sizeof(app));
  }
  for (int i = 0; i < nfr && !err; i++) {
    const anim_frame *f = &fr[i];
    uint8_t gce[8] = {0x21, 0xf9, 4,
                      (uint8_t)(f->dispose << 2 | (f->tix >= 0)),
                      (uint8_t)f->delay, (uint8_t)(f->delay >> 8),
                      (uint8_t)(f->tix >= 0 ? f->tix : 0), 0};
    err |= pd_buf_put(out, gce, 8);
    int lbits = 1;
    while ((1 << lbits) < f->npal) lbits++;
    uint8_t desc[10] = {0x2c};
    for (int k = 0; k < 4; k++) {
      desc[1 + k * 2] = (uint8_t)f->r[k];
      desc[2 + k * 2] = (uint8_t)(f->r[k] >> 8);
    }
    desc[9] = (uint8_t)(f->local ? 0x80 | (lbits - 1) : 0);
    err |= pd_buf_put(out, desc, 10);
    if (f->local) {
      uint8_t pal[768] = {0};
      memcpy(pal, f->pal, (size_t)f->npal * 3);
      err |= pd_buf_put(out, pal, (size_t)3 << lbits);
    }
    err |= pd_buf_put(out, f->enc.p, f->enc.n);
  }
  err |= pd_buf_u8(out, 0x3b);
  return err ? PD_ERR_NOMEM : PD_OK;
}

int pd_gif_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out) {
  if (!a->count || !a->width || !a->height) return PD_ERR_ARG;
  if (a->width > 65535 || a->height > 65535) return PD_ERR_LIMIT;
  pd_options dflt = {90, 6, 0, 0, 0, 0, 0, 0};
  if (!o) o = &dflt;
  uint32_t cw = a->width, ch = a->height;
  size_t npix = (size_t)cw * ch, cbytes = npix * 4;
  anim_frame *fr = (anim_frame *)calloc(a->count, sizeof(anim_frame));
  /* the pending frame's rect can still grow, so its base and target stay */
  uint8_t *shown = (uint8_t *)calloc(npix, 4);
  uint8_t *pbase = (uint8_t *)calloc(npix, 4);
  uint8_t *base = (uint8_t *)malloc(cbytes);
  uint8_t *cur = (uint8_t *)malloc(cbytes);
  uint32_t gcols[256];
  int gnc = 0, nfr = 0, err = PD_OK;
  if (!fr || !shown || !pbase || !base || !cur) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (uint32_t i = 0; i < a->count; i++) {
    pd_image tmp;
    const uint8_t *px;
    if ((err = pd_anim_rgba(a, i, &tmp, &px))) goto done;
    memcpy(cur, px, cbytes);
    pd_image_free(&tmp);
    binarize(cur, npix);
    uint32_t delay = (a->frames[i].duration + 5) / 10;
    if (delay > 65535) delay = 65535;
    anim_frame *prev = nfr ? &fr[nfr - 1] : NULL;
    if (prev && prev->delay + delay <= 65535 && !memcmp(cur, shown, cbytes)) {
      prev->delay += delay;
      continue;
    }
    memcpy(base, shown, cbytes);
    if (prev) {
      uint32_t clr[4] = {0, 0, 0, 0};
      for (size_t p = 0; p < npix; p++)
        if (shown[p * 4 + 3] && !cur[p * 4 + 3]) {
          uint32_t pt[4] = {(uint32_t)(p % cw), (uint32_t)(p / cw), 1, 1};
          if (!clr[2]) memcpy(clr, pt, sizeof(pt));
          else box_union(clr, pt);
        }
      if (clr[2]) {
        box_union(prev->r, clr);
        prev->dispose = 2;
        clear_rect(base, cw, ch, prev->r);
      }
      if (!(prev->rgba = cut_rect(shown, pbase, cw, prev->r))) {
        err = PD_ERR_NOMEM;
        goto done;
      }
    }
    uint32_t box[4] = {0, 0, 1, 1};
    diff_box(base, cur, cw, ch, box);
    anim_frame *f = &fr[nfr++];
    memcpy(f->r, box, sizeof(box));
    f->delay = delay;
    f->dispose = 1;
    f->tix = -1;
    uint8_t *t = pbase;
    pbase = base;
    base = t;
    t = shown;
    shown = cur;
    cur = t;
  }
  anim_frame *last = &fr[nfr - 1];
  if (!(last->rgba = cut_rect(shown, pbase, cw, last->r))) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  int has_t = 0;
  for (int i = 0; i < nfr && gnc >= 0; i++) {
    size_t n = (size_t)fr[i].r[2] * fr[i].r[3];
    for (size_t k = 0; k < n && !has_t; k++) has_t = !fr[i].rgba[k * 4 + 3];
    gnc = add_colors(fr[i].rgba, n, gcols, gnc);
  }
  int gtix = gnc >= 0 && has_t ? gnc : -1;
  anim_ctx ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.f = fr;
  ctx.gcols = gnc >= 0 ? gcols : NULL;
  ctx.gnc = gnc;
  ctx.gtix = gtix;
  ctx.quality = o->quality;
  ctx.effort = o->effort;
  ctx.threads = nfr == 1 ? o->threads : 1;
  if (gnc > 0) cols_to_pal(gcols, gnc, ctx.gpal);
  pd_parallel_for(nfr, o->threads, anim_palettize, &ctx);
  for (int i = 0; i < nfr; i++)
    if (fr[i].err) {
      err = fr[i].err;
      goto done;
    }
  int q = o->quality < 1 ? 1 : o->quality > 100 ? 100 : o->quality;
  if ((err = refine_keeps(&ctx, nfr, cw, ch, (100 - q) / 2))) goto done;
  pd_parallel_for(nfr, o->threads, anim_lzw, &ctx);
  for (int i = 0; i < nfr; i++)
    if (fr[i].err) {
      err = fr[i].err;
      goto done;
    }
  err = write_anim(out, a, fr, nfr, ctx.gcols, gnc, gtix);
done:
  free(shown);
  free(pbase);
  free(base);
  free(cur);
  for (int i = 0; i < nfr; i++) {
    free(fr[i].rgba);
    free(fr[i].idx);
    pd_buf_free(&fr[i].enc);
  }
  free(fr);
  return err;
}

typedef struct {
  size_t desc_pos, data_pos, data_end;
  uint32_t w, h;
  int interlaced, has_lct, lct_bits, mcs;
  int keep_raw; /* copy the original image data verbatim */
  int maxidx, tneed; /* max pixel index; max index the table must hold */
  uint8_t *idx; /* raster order */
  pd_buf enc; /* min code size byte + sub-blocks */
  int enc_interlaced, err;
} gif_frame;

typedef struct {
  gif_frame *f;
  int effort, threads;
} opt_ctx;

static int verify_lzw(const uint8_t *sub, size_t n, int mcs,
                      const uint8_t *px, size_t npx) {
  pd_buf raw = {0};
  size_t pos = 0;
  int ok = 0;
  if (read_subblocks(sub, n, &pos, &raw) == 0) {
    uint8_t *tmp = (uint8_t *)malloc(npx ? npx : 1);
    lzw_table *t = (lzw_table *)malloc(sizeof(lzw_table));
    if (tmp && t)
      ok = lzw_decode(raw.p, raw.n, mcs, tmp, npx, t) == npx &&
           !memcmp(tmp, px, npx);
    free(tmp);
    free(t);
  }
  pd_buf_free(&raw);
  return ok;
}

static void opt_frame(void *vctx, int i) {
  opt_ctx *ctx = (opt_ctx *)vctx;
  gif_frame *f = &ctx->f[i];
  if (f->keep_raw) return;
  size_t npx = (size_t)f->w * f->h;
  int bits = 1;
  while ((1 << bits) <= f->maxidx) bits++;
  int mcs = bits < 2 ? 2 : bits;
  uint8_t *il = (uint8_t *)malloc(npx);
  uint32_t *rows = (uint32_t *)malloc(sizeof(uint32_t) * (f->h ? f->h : 1));
  if (!il || !rows) {
    f->err = PD_ERR_NOMEM;
    free(il);
    free(rows);
    return;
  }
  interlace_rows(f->h, rows);
  for (uint32_t k = 0; k < f->h; k++)
    memcpy(il + (size_t)k * f->w, f->idx + (size_t)rows[k] * f->w, f->w);
  pd_buf cand = {0};
  for (int order = 0; order < 2; order++) {
    const uint8_t *src = order ? il : f->idx;
    cand.n = 0;
    if (pd_buf_u8(&cand, (uint8_t)mcs) ||
        best_lzw(src, npx, mcs, ctx->effort, ctx->threads, &cand)) {
      f->err = PD_ERR_NOMEM;
      break;
    }
    if (!verify_lzw(cand.p + 1, cand.n - 1, mcs, src, npx)) continue;
    if (!f->enc.p || cand.n < f->enc.n) {
      pd_buf t = f->enc;
      f->enc = cand;
      cand = t;
      f->enc_interlaced = order;
    }
  }
  pd_buf_free(&cand);
  free(il);
  free(rows);
  if (!f->enc.p) f->keep_raw = 1;
}

static int keep_app(const uint8_t *d, size_t n, size_t pos) {
  if (pos + 12 > n || d[pos] != 11) return 0;
  return !memcmp(d + pos + 1, "NETSCAPE2.0", 11) ||
         !memcmp(d + pos + 1, "ANIMEXTS1.0", 11);
}

int pd_gif_optimize(const uint8_t *d, size_t n, const pd_options *o,
                    pd_buf *out) {
  pd_options dflt = {90, 6, 0, 0, 0, 0, 0, 0};
  if (!o) o = &dflt;
  if (n < 13 || memcmp(d, "GIF8", 4) || (d[4] != '7' && d[4] != '9') ||
      d[5] != 'a')
    return PD_ERR_CORRUPT;
  uint32_t lsd_flags = d[10], bg = d[11];
  size_t pos = 13;
  int gct_bits = 0;
  if (lsd_flags & 0x80) {
    gct_bits = (int)(lsd_flags & 7) + 1;
    pos += (size_t)3 << gct_bits;
    if (pos > n) return PD_ERR_CORRUPT;
  }
  size_t body = pos;
  gif_frame *fr = NULL;
  int nfr = 0, cap = 0, err = PD_OK, gmax = -1;
  lzw_table *tab = (lzw_table *)malloc(sizeof(lzw_table));
  if (!tab) return PD_ERR_NOMEM;
  for (;;) {
    if (pos >= n) {
      err = PD_ERR_CORRUPT;
      goto fail;
    }
    uint8_t b = d[pos];
    if (b == 0x3b) break;
    if (b == 0x21) {
      size_t p = pos + 2;
      if (p > n || read_subblocks(d, n, &p, NULL)) {
        err = PD_ERR_CORRUPT;
        goto fail;
      }
      pos = p;
      continue;
    }
    if (b != 0x2c || pos + 10 > n) {
      err = PD_ERR_CORRUPT;
      goto fail;
    }
    if (nfr == cap) {
      cap = cap ? cap * 2 : 8;
      gif_frame *nf = (gif_frame *)realloc(fr, sizeof(gif_frame) * cap);
      if (!nf) {
        err = PD_ERR_NOMEM;
        goto fail;
      }
      fr = nf;
    }
    gif_frame *f = &fr[nfr++];
    memset(f, 0, sizeof(*f));
    f->desc_pos = pos;
    f->w = pd_rd_le16(d + pos + 5);
    f->h = pd_rd_le16(d + pos + 7);
    uint8_t fl = d[pos + 9];
    f->interlaced = (fl >> 6) & 1;
    f->has_lct = fl >> 7;
    f->lct_bits = (fl & 7) + 1;
    pos += 10;
    if (f->has_lct) pos += (size_t)3 << f->lct_bits;
    if (pos >= n) {
      err = PD_ERR_CORRUPT;
      goto fail;
    }
    f->data_pos = pos;
    f->mcs = d[pos++];
    pd_buf raw = {0};
    int rs = read_subblocks(d, n, &pos, &raw);
    f->data_end = pos;
    if (rs) {
      pd_buf_free(&raw);
      err = rs == -2 ? PD_ERR_NOMEM : PD_ERR_CORRUPT;
      goto fail;
    }
    size_t npx = (size_t)f->w * f->h;
    int tsize = f->has_lct ? 1 << f->lct_bits : gct_bits ? 1 << gct_bits : 0;
    f->keep_raw = 1;
    f->tneed = tsize - 1;
    if (npx && f->mcs >= 1 && f->mcs <= 8 &&
        npx <= (uint64_t)(raw.n + 1) * 4096 * 8) {
      uint8_t *px = (uint8_t *)malloc(npx);
      uint8_t *ras = f->interlaced ? (uint8_t *)malloc(npx) : NULL;
      uint32_t *rows = (uint32_t *)malloc(sizeof(uint32_t) * f->h);
      if (!px || !rows || (f->interlaced && !ras)) {
        free(px);
        free(ras);
        free(rows);
        pd_buf_free(&raw);
        err = PD_ERR_NOMEM;
        goto fail;
      }
      if (lzw_decode(raw.p, raw.n, f->mcs, px, npx, tab) == npx) {
        int mx = 0;
        for (size_t k = 0; k < npx; k++)
          if (px[k] > mx) mx = px[k];
        if (ras) {
          interlace_rows(f->h, rows);
          for (uint32_t k = 0; k < f->h; k++)
            memcpy(ras + (size_t)rows[k] * f->w, px + (size_t)k * f->w, f->w);
          free(px);
          px = ras;
          ras = NULL;
        }
        f->idx = px;
        px = NULL;
        f->keep_raw = 0;
        f->maxidx = mx;
        if (mx < tsize) f->tneed = mx;
      }
      free(px);
      free(ras);
      free(rows);
    }
    pd_buf_free(&raw);
    if (!f->has_lct && f->tneed > gmax) gmax = f->tneed;
  }
  {
    opt_ctx ctx = {fr, o->effort, nfr == 1 ? o->threads : 1};
    pd_parallel_for(nfr, o->threads, opt_frame, &ctx);
    for (int i = 0; i < nfr; i++)
      if (fr[i].err) {
        err = fr[i].err;
        goto fail;
      }
  }

  int new_gbits = gct_bits;
  if (gct_bits) {
    int need = gmax > (int)bg ? gmax : (int)bg;
    int b = 1;
    while ((1 << b) <= need) b++;
    if (b < new_gbits) new_gbits = b;
  }
  size_t out_base = out->n;
  err = pd_buf_put(out, d, 10);
  err |= pd_buf_u8(out, (uint8_t)(gct_bits ? (lsd_flags & 0xf8) |
                                                 (new_gbits - 1)
                                           : lsd_flags));
  err |= pd_buf_put(out, d + 11, 2);
  if (gct_bits) err |= pd_buf_put(out, d + 13, (size_t)3 << new_gbits);
  if (err) {
    err = PD_ERR_NOMEM;
    goto fail;
  }
  pos = body;
  int fi = 0;
  while (d[pos] != 0x3b) {
    if (d[pos] == 0x21) {
      size_t p = pos + 2;
      read_subblocks(d, n, &p, NULL);
      uint8_t label = d[pos + 1];
      int keep = 1;
      if (label == 0xf9 && p - pos == 8 && d[pos + 2] == 4 &&
          d[pos + 3] == 0 && d[pos + 4] == 0 && d[pos + 5] == 0)
        keep = 0;
      if (o->strip) {
        if (label == 0xfe) keep = 0;
        if (label == 0xff && !keep_app(d, n, pos + 2)) keep = 0;
        if (label != 0xf9 && label != 0xfe && label != 0xff && label != 0x01)
          keep = 0;
      }
      if (keep && pd_buf_put(out, d + pos, p - pos)) {
        err = PD_ERR_NOMEM;
        goto fail;
      }
      pos = p;
      continue;
    }
    gif_frame *f = &fr[fi++];
    if (f->keep_raw) {
      err = pd_buf_put(out, d + f->desc_pos, f->data_end - f->desc_pos);
    } else {
      uint8_t desc[10];
      memcpy(desc, d + f->desc_pos, 10);
      int lbits = f->lct_bits;
      if (f->has_lct) {
        int b = 1;
        while ((1 << b) <= f->tneed) b++;
        if (b < lbits) lbits = b;
        desc[9] = (uint8_t)((desc[9] & 0xb8) | (lbits - 1));
      }
      size_t raw_len = f->data_end - f->data_pos;
      int use_enc = f->enc.n < raw_len;
      if (use_enc)
        desc[9] = (uint8_t)((desc[9] & ~0x40) | (f->enc_interlaced << 6));
      err = pd_buf_put(out, desc, 10);
      if (f->has_lct)
        err |= pd_buf_put(out, d + f->desc_pos + 10, (size_t)3 << lbits);
      if (use_enc)
        err |= pd_buf_put(out, f->enc.p, f->enc.n);
      else
        err |= pd_buf_put(out, d + f->data_pos, raw_len);
    }
    if (err) {
      err = PD_ERR_NOMEM;
      goto fail;
    }
    pos = f->data_end;
  }
  if (pd_buf_u8(out, 0x3b)) {
    err = PD_ERR_NOMEM;
    goto fail;
  }
  err = PD_OK;
  if (out->n - out_base >= n) {
    out->n = out_base;
    err = pd_buf_put(out, d, n);
  }
fail:
  for (int i = 0; i < nfr; i++) {
    free(fr[i].idx);
    pd_buf_free(&fr[i].enc);
  }
  free(fr);
  free(tab);
  return err;
}

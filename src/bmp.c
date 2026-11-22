#include "internal.h"

int pd_bmp_decode_dib(const uint8_t *d, size_t n, size_t pix_off, int ico,
                      pd_image *out);

typedef struct {
  uint32_t mask, shift, bits;
} bmp_field;

static void field_init(bmp_field *f, uint32_t mask) {
  f->mask = mask;
  f->shift = 0;
  f->bits = 0;
  if (!mask) return;
  while (!(mask & 1)) {
    mask >>= 1;
    f->shift++;
  }
  while (mask & 1) {
    mask >>= 1;
    f->bits++;
  }
}

static uint32_t field_get(const bmp_field *f, uint32_t px) {
  uint32_t v = (px & f->mask) >> f->shift;
  if (f->bits == 8 || !f->bits) return v;
  uint64_t max = ((uint64_t)1 << f->bits) - 1;
  return (uint32_t)(((uint64_t)v * 255 * 2 + max) / (2 * max));
}

static int rle_decode(const uint8_t *p, const uint8_t *end, int bits,
                      uint8_t *idx, uint32_t w, uint32_t h) {
  uint32_t x = 0, y = 0;
  while (p + 1 < end) {
    uint32_t c = p[0], v = p[1];
    p += 2;
    if (c) {
      for (uint32_t k = 0; k < c; k++, x++) {
        if (x >= w || y >= h) continue;
        uint32_t s = bits == 8 ? v : (k & 1) ? (v & 15) : (v >> 4);
        idx[(size_t)y * w + x] = (uint8_t)s;
      }
      continue;
    }
    if (v == 0) {
      x = 0;
      y++;
    } else if (v == 1) {
      return 0;
    } else if (v == 2) {
      if (p + 1 >= end) return 0;
      x += p[0];
      y += p[1];
      p += 2;
    } else {
      size_t nb = bits == 8 ? v : (v + 1) / 2;
      size_t adv = (nb + 1) & ~(size_t)1;
      if ((size_t)(end - p) < nb) return 0;
      for (uint32_t k = 0; k < v; k++, x++) {
        uint32_t s = bits == 8 ? p[k] : (k & 1) ? (p[k / 2] & 15)
                                                : (p[k / 2] >> 4);
        if (x < w && y < h) idx[(size_t)y * w + x] = (uint8_t)s;
      }
      p += (size_t)(end - p) < adv ? (size_t)(end - p) : adv;
    }
    if (y >= h) return 0;
  }
  return 0;
}

int pd_bmp_decode_dib(const uint8_t *d, size_t n, size_t pix_off, int ico,
                      pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 12) return PD_ERR_CORRUPT;
  uint32_t hs = pd_rd_le32(d);
  int64_t w, h;
  uint32_t bpp, comp = 0, clr_used = 0;
  int core = hs == 12, os2 = hs == 16 || hs == 64;
  if (hs < 12 || hs > n) return PD_ERR_CORRUPT;
  if (core) {
    w = pd_rd_le16(d + 4);
    h = (int16_t)pd_rd_le16(d + 6);
    bpp = pd_rd_le16(d + 10);
  } else {
    if (hs < 16) return PD_ERR_CORRUPT;
    w = (int32_t)pd_rd_le32(d + 4);
    h = (int32_t)pd_rd_le32(d + 8);
    bpp = pd_rd_le16(d + 14);
    if (hs >= 20) comp = pd_rd_le32(d + 16);
    if (hs >= 36) clr_used = pd_rd_le32(d + 32);
  }
  if (os2 && (comp == 3 || comp == 4)) return PD_ERR_UNSUPPORTED;
  if (comp == 4 || comp == 5) return PD_ERR_UNSUPPORTED;
  if (comp > 6) return PD_ERR_CORRUPT;
  int topdown = h < 0;
  if (topdown) h = -h;
  if (ico == 1) h /= 2;
  if (w <= 0 || h <= 0 || w > PD_MAX_DIM || h > PD_MAX_DIM)
    return PD_ERR_CORRUPT;
  if (comp == 1 && bpp != 8) return PD_ERR_CORRUPT;
  if (comp == 2 && bpp != 4) return PD_ERR_CORRUPT;
  if ((comp == 3 || comp == 6) && bpp != 16 && bpp != 32)
    return PD_ERR_CORRUPT;
  if (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8 && bpp != 16 &&
      bpp != 24 && bpp != 32)
    return PD_ERR_UNSUPPORTED;

  size_t pos = hs;
  uint32_t rm = 0, gm = 0, bm = 0, am = 0;
  int have_amask = 0;
  if (bpp == 16) {
    rm = 0x7c00;
    gm = 0x03e0;
    bm = 0x001f;
  } else if (bpp == 32) {
    rm = 0xff0000;
    gm = 0xff00;
    bm = 0xff;
  }
  if (comp == 3 || comp == 6) {
    if (hs >= 52) {
      rm = pd_rd_le32(d + 40);
      gm = pd_rd_le32(d + 44);
      bm = pd_rd_le32(d + 48);
      if (hs >= 56) {
        am = pd_rd_le32(d + 52);
        have_amask = 1;
      }
    } else {
      size_t mb = comp == 6 ? 16 : 12;
      if (pos + mb > n) return PD_ERR_CORRUPT;
      rm = pd_rd_le32(d + pos);
      gm = pd_rd_le32(d + pos + 4);
      bm = pd_rd_le32(d + pos + 8);
      if (comp == 6) {
        am = pd_rd_le32(d + pos + 12);
        have_amask = 1;
      }
      pos += mb;
    }
  } else if (bpp == 32 && hs >= 56 && !os2) {
    am = pd_rd_le32(d + 52);
    have_amask = am != 0;
  }
  if (bpp == 32 && !have_amask && !am) am = 0xff000000u;

  uint32_t pal[256];
  uint32_t npal = 0;
  int gray_pal = 1;
  if (bpp <= 8) {
    uint32_t esz = core ? 3 : 4;
    npal = clr_used ? clr_used : 1u << bpp;
    if (!core && pix_off > pos && pix_off - pos == (size_t)npal * 3) esz = 3;
    if (npal > 256) npal = 256;
    size_t avail = pos < n ? (n - pos) / esz : 0;
    if (npal > avail) npal = (uint32_t)avail;
    memset(pal, 0, sizeof(pal));
    for (uint32_t i = 0; i < npal; i++) {
      const uint8_t *e = d + pos + (size_t)i * esz;
      pal[i] = (uint32_t)e[2] << 16 | (uint32_t)e[1] << 8 | e[0];
    }
    uint64_t pend = pos + (uint64_t)(clr_used ? clr_used : 1u << bpp) * esz;
    pos = pend > n ? n + 1 : (size_t)pend;
    for (uint32_t i = 0; i < (1u << bpp); i++) {
      uint32_t c = pal[i];
      if ((c >> 16 & 255) != (c & 255) || (c >> 8 & 255) != (c & 255))
        gray_pal = 0;
    }
  }
  if (pix_off && pix_off >= hs && pix_off < n) pos = pix_off;
  if (pos > n) return PD_ERR_CORRUPT;
  if (pos < hs) pos = hs;

  uint32_t W = (uint32_t)w, H = (uint32_t)h;
  size_t rowb = (((size_t)W * bpp + 31) / 32) * 4;
  size_t avail = n - pos;
  const uint8_t *pix = d + pos;
  if (comp == 1 || comp == 2) {
    if ((uint64_t)W * H > (uint64_t)avail * 16384 + (1u << 24))
      return PD_ERR_CORRUPT;
  } else if ((uint64_t)rowb * (H - 1) + ((size_t)W * bpp + 7) / 8 > avail) {
    return PD_ERR_CORRUPT;
  }

  bmp_field fr, fg, fb, fa;
  field_init(&fr, rm);
  field_init(&fg, gm);
  field_init(&fb, bm);
  field_init(&fa, am);
  uint32_t och;
  if (bpp <= 8)
    och = gray_pal && !ico ? 1 : 3;
  else
    och = fa.bits ? 4 : 3;
  if (ico) och = 4;
  int err = pd_image_alloc(out, W, H, och, 8);
  if (err) return err;
  uint8_t *o = out->pixels;
  size_t stride = (size_t)W * och;

  uint8_t *idx = NULL;
  if (comp == 1 || comp == 2) {
    idx = (uint8_t *)calloc((size_t)W, H);
    if (!idx) {
      pd_image_free(out);
      return PD_ERR_NOMEM;
    }
    rle_decode(pix, d + n, comp == 1 ? 8 : 4, idx, W, H);
  }

  int any_alpha = 0;
  for (uint32_t y = 0; y < H; y++) {
    uint32_t sy = topdown || idx ? y : H - 1 - y;
    uint8_t *q = o + (size_t)(idx && !topdown ? H - 1 - y : y) * stride;
    const uint8_t *row = idx ? pix : pix + (size_t)sy * rowb;
    for (uint32_t x = 0; x < W; x++, q += och) {
      uint32_t c;
      if (bpp <= 8) {
        uint32_t v;
        if (idx)
          v = idx[(size_t)sy * W + x];
        else if (bpp == 8)
          v = row[x];
        else {
          uint32_t bit = x * bpp;
          v = (row[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1u << bpp) - 1);
        }
        c = pal[v];
        if (och == 1) {
          q[0] = (uint8_t)c;
          continue;
        }
        q[0] = (uint8_t)(c >> 16);
        q[1] = (uint8_t)(c >> 8);
        q[2] = (uint8_t)c;
        if (och == 4) q[3] = 255;
        continue;
      }
      uint32_t px;
      if (bpp == 24) {
        const uint8_t *s = row + (size_t)x * 3;
        q[0] = s[2];
        q[1] = s[1];
        q[2] = s[0];
        if (och == 4) q[3] = 255;
        continue;
      }
      px = bpp == 16 ? pd_rd_le16(row + (size_t)x * 2)
                     : pd_rd_le32(row + (size_t)x * 4);
      q[0] = (uint8_t)field_get(&fr, px);
      q[1] = (uint8_t)field_get(&fg, px);
      q[2] = (uint8_t)field_get(&fb, px);
      if (och == 4) {
        q[3] = fa.bits ? (uint8_t)field_get(&fa, px) : 255;
        if (q[3]) any_alpha = 1;
      }
    }
  }
  free(idx);

  if (och == 4 && fa.bits && !any_alpha) {
    for (size_t i = 0; i < (size_t)W * H; i++) o[i * 4 + 3] = 255;
  }
  if (och == 4 && !ico) {
    size_t i = 0, np = (size_t)W * H;
    while (i < np && o[i * 4 + 3] == 255) i++;
    if (i == np) {
      pd_image rgb;
      if (!pd_image_convert(out, 3, 8, &rgb)) {
        pd_image_free(out);
        *out = rgb;
      }
    }
  }
  if (ico == 1 && (bpp < 32 || !any_alpha)) {
    size_t mrow = (((size_t)W + 31) / 32) * 4;
    size_t moff = pos + rowb * H;
    if (moff <= n && mrow * H <= n - moff) {
      for (uint32_t y = 0; y < H; y++) {
        const uint8_t *m = d + moff + (size_t)(topdown ? y : H - 1 - y) * mrow;
        uint8_t *q = o + (size_t)y * stride;
        for (uint32_t x = 0; x < W; x++)
          if (m[x >> 3] >> (7 - (x & 7)) & 1) q[x * 4 + 3] = 0;
      }
    }
  }
  return PD_OK;
}

int pd_bmp_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 26 || d[0] != 'B' || d[1] != 'M') return PD_ERR_CORRUPT;
  uint32_t off = pd_rd_le32(d + 10);
  size_t rel = off >= 14 ? off - 14 : 0;
  return pd_bmp_decode_dib(d + 14, n - 14, rel, 0, out);
}

int pd_bmp_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  (void)o;
  pd_image_info info;
  pd_image_analyze(img, &info);
  uint32_t mode;
  if (info.has_alpha)
    mode = 32;
  else if (info.is_gray)
    mode = 8;
  else
    mode = 24;
  uint32_t ch = mode == 32 ? 4 : mode == 24 ? 3 : 1;
  pd_image conv;
  const pd_image *src = img;
  int err;
  if (img->channels != ch || img->depth != 8) {
    if ((err = pd_image_convert(img, ch, 8, &conv))) return err;
    src = &conv;
  }
  uint32_t W = img->width, H = img->height;
  size_t rowb = (((size_t)W * mode + 31) / 32) * 4;
  uint32_t hs = mode == 32 ? 108 : 40;
  uint32_t npal = mode == 8 ? 256 : 0;
  uint64_t off = 14 + hs + npal * 4;
  uint64_t total = off + (uint64_t)rowb * H;
  if (total > 0xffffffffu) {
    err = PD_ERR_LIMIT;
    goto done;
  }
  if ((err = pd_buf_grow(out, (size_t)total))) goto done;
  uint8_t *base = out->p + out->n;
  memset(base, 0, (size_t)total);
  pd_buf_put(out, "BM", 2);
  pd_buf_le32(out, (uint32_t)total);
  pd_buf_le32(out, 0);
  pd_buf_le32(out, (uint32_t)off);
  pd_buf_le32(out, hs);
  pd_buf_le32(out, W);
  pd_buf_le32(out, H);
  pd_buf_le16(out, 1);
  pd_buf_le16(out, mode);
  pd_buf_le32(out, mode == 32 ? 3 : 0);
  pd_buf_le32(out, (uint32_t)(rowb * H));
  pd_buf_le32(out, 2835);
  pd_buf_le32(out, 2835);
  pd_buf_le32(out, npal);
  pd_buf_le32(out, 0);
  if (mode == 32) {
    pd_buf_le32(out, 0x00ff0000u);
    pd_buf_le32(out, 0x0000ff00u);
    pd_buf_le32(out, 0x000000ffu);
    pd_buf_le32(out, 0xff000000u);
    pd_buf_le32(out, 0x73524742u);
    out->n += 48;
  }
  for (uint32_t i = 0; i < npal; i++) {
    uint8_t e[4] = {(uint8_t)i, (uint8_t)i, (uint8_t)i, 0};
    pd_buf_put(out, e, 4);
  }
  for (uint32_t y = 0; y < H; y++) {
    const uint8_t *s = src->pixels + (size_t)(H - 1 - y) * W * ch;
    uint8_t *q = out->p + out->n;
    if (ch == 1) {
      memcpy(q, s, W);
    } else {
      for (uint32_t x = 0; x < W; x++, s += ch, q += ch) {
        q[0] = s[2];
        q[1] = s[1];
        q[2] = s[0];
        if (ch == 4) q[3] = s[3];
      }
    }
    out->n += rowb;
  }
done:
  if (src == &conv) pd_image_free(&conv);
  return err;
}

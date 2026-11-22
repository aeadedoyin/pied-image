#include "internal.h"

static uint32_t tga_bits(const uint8_t *s, uint32_t bpp, int alpha16) {
  uint32_t r, g, b, a = 255;
  switch (bpp) {
  case 15:
  case 16: {
    uint32_t v = pd_rd_le16(s);
    r = (v >> 10) & 31;
    g = (v >> 5) & 31;
    b = v & 31;
    r = (r * 510 + 31) / 62;
    g = (g * 510 + 31) / 62;
    b = (b * 510 + 31) / 62;
    if (alpha16) a = (v & 0x8000) ? 255 : 0;
    break;
  }
  case 24:
    b = s[0];
    g = s[1];
    r = s[2];
    break;
  default:
    b = s[0];
    g = s[1];
    r = s[2];
    a = s[3];
    break;
  }
  return a << 24 | r << 16 | g << 8 | b;
}

int pd_tga_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 18) return PD_ERR_CORRUPT;
  uint32_t idlen = d[0], cmtype = d[1], type = d[2];
  uint32_t cmfirst = pd_rd_le16(d + 3), cmlen = pd_rd_le16(d + 5);
  uint32_t cmbits = d[7];
  uint32_t w = pd_rd_le16(d + 12), h = pd_rd_le16(d + 14);
  uint32_t bpp = d[16], desc = d[17];
  uint32_t abits = desc & 15;
  int rle = type >= 9;
  uint32_t base = rle ? type - 8 : type;
  if (type != 1 && type != 2 && type != 3 && type != 9 && type != 10 &&
      type != 11)
    return PD_ERR_UNSUPPORTED;
  if (!w || !h) return PD_ERR_CORRUPT;
  if (cmtype > 1) return PD_ERR_CORRUPT;
  if (base == 1) {
    if (cmtype != 1 || (bpp != 8 && bpp != 16)) return PD_ERR_CORRUPT;
    if (cmbits != 15 && cmbits != 16 && cmbits != 24 && cmbits != 32)
      return PD_ERR_UNSUPPORTED;
  } else if (base == 2) {
    if (bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
      return PD_ERR_UNSUPPORTED;
  } else if (bpp != 8 && bpp != 16) {
    return PD_ERR_UNSUPPORTED;
  }
  size_t pos = 18 + idlen;
  uint32_t cmbytes = (cmbits + 7) / 8;
  if (cmtype == 1) pos += (size_t)cmlen * cmbytes;
  if (pos > n) return PD_ERR_CORRUPT;
  uint32_t pbytes = (bpp + 7) / 8;
  uint64_t npix = (uint64_t)w * h;
  size_t avail = n - pos;
  if (rle ? npix > (uint64_t)avail * 128 : npix * pbytes > avail)
    return PD_ERR_CORRUPT;

  uint32_t *pal = NULL;
  if (base == 1) {
    pal = (uint32_t *)calloc(cmfirst + (size_t)cmlen + 1, sizeof(uint32_t));
    if (!pal) return PD_ERR_NOMEM;
    const uint8_t *cm = d + 18 + idlen;
    for (uint32_t i = 0; i < cmlen; i++)
      pal[cmfirst + i] = tga_bits(cm + (size_t)i * cmbytes, cmbits,
                                  cmbits == 16 && abits == 1);
  }

  int alpha16 = bpp == 16 && abits == 1;
  uint32_t och;
  if (base == 3) {
    och = bpp == 16 ? 2 : 1;
  } else if (base == 1) {
    och = (cmbits == 32 || (cmbits == 16 && abits == 1)) ? 4 : 3;
  } else {
    och = (bpp == 32 || alpha16) ? 4 : 3;
  }
  int err = pd_image_alloc(out, w, h, och, 8);
  if (err) {
    free(pal);
    return err;
  }

  const uint8_t *p = d + pos, *end = d + n;
  uint8_t *o = out->pixels;
  size_t i = 0;
  uint32_t palmax = cmfirst + cmlen;
  while (i < npix) {
    size_t cnt = 1;
    int repeat = 0;
    if (rle) {
      if (p >= end) goto corrupt;
      uint8_t hd = *p++;
      cnt = (size_t)(hd & 127) + 1;
      repeat = hd >> 7;
      if (cnt > npix - i) cnt = npix - i;
    }
    const uint8_t *s = p;
    for (size_t k = 0; k < cnt; k++) {
      if (!repeat || k == 0) {
        if ((size_t)(end - p) < pbytes) goto corrupt;
        s = p;
        p += pbytes;
      }
      uint8_t *q = o + (i + k) * och;
      if (base == 3) {
        q[0] = s[0];
        if (och == 2) q[1] = s[1];
        continue;
      }
      uint32_t c;
      if (base == 1) {
        uint32_t ix = bpp == 8 ? s[0] : pd_rd_le16(s);
        c = ix < palmax ? pal[ix] : 0xff000000u;
      } else {
        c = tga_bits(s, bpp, alpha16);
      }
      q[0] = (uint8_t)(c >> 16);
      q[1] = (uint8_t)(c >> 8);
      q[2] = (uint8_t)c;
      if (och == 4) q[3] = (uint8_t)(c >> 24);
    }
    i += cnt;
  }
  free(pal);
  pal = NULL;

  size_t stride = (size_t)w * och;
  if (desc & 0x10) {
    for (uint32_t y = 0; y < h; y++) {
      uint8_t *row = o + y * stride;
      for (uint32_t a = 0, b = w - 1; a < b; a++, b--)
        for (uint32_t c = 0; c < och; c++) {
          uint8_t t = row[a * och + c];
          row[a * och + c] = row[b * och + c];
          row[b * och + c] = t;
        }
    }
  }
  if (!(desc & 0x20)) {
    uint8_t *tmp = (uint8_t *)malloc(stride);
    if (!tmp) {
      pd_image_free(out);
      return PD_ERR_NOMEM;
    }
    for (uint32_t a = 0, b = h - 1; a < b; a++, b--) {
      memcpy(tmp, o + a * stride, stride);
      memcpy(o + a * stride, o + b * stride, stride);
      memcpy(o + b * stride, tmp, stride);
    }
    free(tmp);
  }
  return PD_OK;
corrupt:
  free(pal);
  pd_image_free(out);
  return PD_ERR_CORRUPT;
}

int pd_tga_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  (void)o;
  if (img->width > 65535 || img->height > 65535) return PD_ERR_LIMIT;
  uint32_t ch = img->channels == 1 ? 1 : img->channels == 3 ? 3 : 4;
  pd_image conv;
  const pd_image *src = img;
  int err;
  if (ch != img->channels || img->depth != 8) {
    if ((err = pd_image_convert(img, ch, 8, &conv))) return err;
    src = &conv;
  }
  uint8_t hdr[18] = {0};
  hdr[2] = ch == 1 ? 11 : 10;
  hdr[12] = (uint8_t)img->width;
  hdr[13] = (uint8_t)(img->width >> 8);
  hdr[14] = (uint8_t)img->height;
  hdr[15] = (uint8_t)(img->height >> 8);
  hdr[16] = (uint8_t)(ch * 8);
  hdr[17] = (uint8_t)(0x20 | (ch == 4 ? 8 : 0));
  size_t w = img->width, stride = w * ch;
  size_t worst = 18 + img->height * (stride * 2 + 2) + 26;
  if ((err = pd_buf_grow(out, worst))) goto done;
  pd_buf_put(out, hdr, 18);
  uint8_t *q = out->p + out->n;
  for (uint32_t y = 0; y < img->height; y++) {
    const uint8_t *row = src->pixels + y * stride;
    size_t x = 0;
    while (x < w) {
      size_t run = 1;
      while (x + run < w && run < 128 &&
             !memcmp(row + (x + run) * ch, row + x * ch, ch))
        run++;
      if (run >= 2) {
        *q++ = (uint8_t)(0x80 | (run - 1));
        const uint8_t *s = row + x * ch;
        if (ch == 1) {
          *q++ = s[0];
        } else {
          *q++ = s[2];
          *q++ = s[1];
          *q++ = s[0];
          if (ch == 4) *q++ = s[3];
        }
        x += run;
        continue;
      }
      size_t lit = 1;
      while (x + lit < w && lit < 128) {
        if (x + lit + 1 < w &&
            !memcmp(row + (x + lit) * ch, row + (x + lit + 1) * ch, ch))
          break;
        lit++;
      }
      *q++ = (uint8_t)(lit - 1);
      for (size_t k = 0; k < lit; k++) {
        const uint8_t *s = row + (x + k) * ch;
        if (ch == 1) {
          *q++ = s[0];
        } else {
          *q++ = s[2];
          *q++ = s[1];
          *q++ = s[0];
          if (ch == 4) *q++ = s[3];
        }
      }
      x += lit;
    }
  }
  out->n = (size_t)(q - out->p);
  static const uint8_t footer[26] = {0, 0, 0, 0, 0, 0, 0, 0, 'T',
                                     'R', 'U', 'E', 'V', 'I', 'S', 'I',
                                     'O', 'N', '-', 'X', 'F', 'I', 'L',
                                     'E', '.', 0};
  err = pd_buf_put(out, footer, 26);
done:
  if (src == &conv) pd_image_free(&conv);
  return err;
}

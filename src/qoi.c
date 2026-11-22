#include "internal.h"

#define QOI_OP_INDEX 0x00
#define QOI_OP_DIFF 0x40
#define QOI_OP_LUMA 0x80
#define QOI_OP_RUN 0xc0
#define QOI_OP_RGB 0xfe
#define QOI_OP_RGBA 0xff
#define QOI_HASH(r, g, b, a) (((r) * 3 + (g) * 5 + (b) * 7 + (a) * 11) & 63)

static const uint8_t qoi_end[8] = {0, 0, 0, 0, 0, 0, 0, 1};

int pd_qoi_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 14 + 8 || memcmp(d, "qoif", 4)) return PD_ERR_CORRUPT;
  uint32_t w = pd_rd_be32(d + 4), h = pd_rd_be32(d + 8);
  uint32_t ch = d[12];
  if (ch != 3 && ch != 4) return PD_ERR_CORRUPT;
  if (!w || !h) return PD_ERR_CORRUPT;
  if ((uint64_t)w * h > (uint64_t)(n - 14) * 62) return PD_ERR_CORRUPT;
  int err = pd_image_alloc(out, w, h, ch, 8);
  if (err) return err;

  uint8_t idx[64][4];
  memset(idx, 0, sizeof(idx));
  uint8_t r = 0, g = 0, b = 0, a = 255;
  const uint8_t *p = d + 14, *end = d + n;
  uint8_t *o = out->pixels;
  size_t npix = (size_t)w * h, i = 0;
  while (i < npix) {
    if (PD_UNLIKELY(p >= end)) goto corrupt;
    uint8_t op = *p++;
    size_t run = 1;
    if (op == QOI_OP_RGB) {
      if (end - p < 3) goto corrupt;
      r = p[0];
      g = p[1];
      b = p[2];
      p += 3;
    } else if (op == QOI_OP_RGBA) {
      if (end - p < 4) goto corrupt;
      r = p[0];
      g = p[1];
      b = p[2];
      a = p[3];
      p += 4;
    } else {
      switch (op & 0xc0) {
      case QOI_OP_INDEX:
        r = idx[op][0];
        g = idx[op][1];
        b = idx[op][2];
        a = idx[op][3];
        break;
      case QOI_OP_DIFF:
        r = (uint8_t)(r + ((op >> 4) & 3) - 2);
        g = (uint8_t)(g + ((op >> 2) & 3) - 2);
        b = (uint8_t)(b + (op & 3) - 2);
        break;
      case QOI_OP_LUMA: {
        if (p >= end) goto corrupt;
        int dg = (op & 0x3f) - 32;
        int b2 = *p++;
        r = (uint8_t)(r + dg - 8 + ((b2 >> 4) & 15));
        g = (uint8_t)(g + dg);
        b = (uint8_t)(b + dg - 8 + (b2 & 15));
        break;
      }
      default:
        run = (size_t)(op & 0x3f) + 1;
        if (run > npix - i) run = npix - i;
        break;
      }
    }
    uint8_t *q = idx[QOI_HASH(r, g, b, a)];
    q[0] = r;
    q[1] = g;
    q[2] = b;
    q[3] = a;
    if (ch == 4) {
      for (size_t k = 0; k < run; k++, o += 4) {
        o[0] = r;
        o[1] = g;
        o[2] = b;
        o[3] = a;
      }
    } else {
      for (size_t k = 0; k < run; k++, o += 3) {
        o[0] = r;
        o[1] = g;
        o[2] = b;
      }
    }
    i += run;
  }
  return PD_OK;
corrupt:
  pd_image_free(out);
  return PD_ERR_CORRUPT;
}

int pd_qoi_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  (void)o;
  pd_image conv;
  const pd_image *src = img;
  uint32_t ch = (img->channels == 2 || img->channels == 4) ? 4 : 3;
  int err;
  if (img->channels != ch || img->depth != 8) {
    if ((err = pd_image_convert(img, ch, 8, &conv))) return err;
    src = &conv;
  }
  size_t npix = (size_t)img->width * img->height;
  size_t base = out->n;
  err = pd_buf_grow(out, 14 + npix * (ch + 1) + 8);
  if (err) goto done;
  uint8_t *w = out->p + base;
  memcpy(w, "qoif", 4);
  w[4] = (uint8_t)(img->width >> 24);
  w[5] = (uint8_t)(img->width >> 16);
  w[6] = (uint8_t)(img->width >> 8);
  w[7] = (uint8_t)img->width;
  w[8] = (uint8_t)(img->height >> 24);
  w[9] = (uint8_t)(img->height >> 16);
  w[10] = (uint8_t)(img->height >> 8);
  w[11] = (uint8_t)img->height;
  w[12] = (uint8_t)ch;
  w[13] = 0;
  w += 14;

  uint32_t idx[64];
  memset(idx, 0, sizeof(idx));
  const uint8_t *s = src->pixels;
  uint8_t pr = 0, pg = 0, pb = 0, pa = 255;
  uint32_t prev = 0xff000000u;
  unsigned run = 0;
  for (size_t i = 0; i < npix; i++, s += ch) {
    uint8_t r = s[0], g = s[1], b = s[2], a = ch == 4 ? s[3] : 255;
    uint32_t px = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    if (px == prev) {
      if (++run == 62) {
        *w++ = (uint8_t)(QOI_OP_RUN | 61);
        run = 0;
      }
      continue;
    }
    if (run) {
      *w++ = (uint8_t)(QOI_OP_RUN | (run - 1));
      run = 0;
    }
    unsigned h = QOI_HASH(r, g, b, a);
    if (idx[h] == px) {
      *w++ = (uint8_t)(QOI_OP_INDEX | h);
    } else {
      idx[h] = px;
      if (a == pa) {
        int dr = (int8_t)(r - pr), dg = (int8_t)(g - pg), db = (int8_t)(b - pb);
        int drg = dr - dg, dbg = db - dg;
        if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 &&
            db <= 1) {
          *w++ = (uint8_t)(QOI_OP_DIFF | (dr + 2) << 4 | (dg + 2) << 2 |
                           (db + 2));
        } else if (dg >= -32 && dg <= 31 && drg >= -8 && drg <= 7 &&
                   dbg >= -8 && dbg <= 7) {
          *w++ = (uint8_t)(QOI_OP_LUMA | (dg + 32));
          *w++ = (uint8_t)((drg + 8) << 4 | (dbg + 8));
        } else {
          w[0] = QOI_OP_RGB;
          w[1] = r;
          w[2] = g;
          w[3] = b;
          w += 4;
        }
      } else {
        w[0] = QOI_OP_RGBA;
        w[1] = r;
        w[2] = g;
        w[3] = b;
        w[4] = a;
        w += 5;
      }
    }
    pr = r;
    pg = g;
    pb = b;
    pa = a;
    prev = px;
  }
  if (run) *w++ = (uint8_t)(QOI_OP_RUN | (run - 1));
  memcpy(w, qoi_end, 8);
  w += 8;
  out->n = (size_t)(w - out->p);
done:
  if (src == &conv) pd_image_free(&conv);
  return err;
}

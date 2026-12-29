#include "internal.h"

static int exif_orientation(const uint8_t *d, size_t n) {
  if (n >= 6 && !memcmp(d, "Exif\0\0", 6)) d += 6, n -= 6;
  if (n < 8) return 1;
  int le = d[0] == 'I';
  if (!(le ? d[1] == 'I' && d[2] == 42 : d[0] == 'M' && d[3] == 42)) return 1;
#define R16(p) (le ? pd_rd_le16(p) : pd_rd_be16(p))
  size_t o = le ? pd_rd_le32(d + 4) : pd_rd_be32(d + 4);
  if (o > n - 2) return 1;
  uint32_t k = R16(d + o);
  for (uint32_t i = 0; i < k; i++) {
    size_t e = o + 2 + 12 * (size_t)i;
    if (e + 12 > n) break;
    if (R16(d + e) != 274) continue;
    uint32_t v = R16(d + e + 8);
    return v >= 1 && v <= 8 ? (int)v : 1;
  }
#undef R16
  return 1;
}

static int probe_jpeg(const uint8_t *d, size_t n, pd_info *f) {
  size_t p = 2;
  while (p + 4 <= n) {
    if (d[p] != 0xFF) {
      p++;
      continue;
    }
    int m = d[p + 1];
    if (m == 0xFF) {
      p++;
      continue;
    }
    if (m == 0 || m == 1 || (m >= 0xD0 && m <= 0xD8)) {
      p += 2;
      continue;
    }
    if (m == 0xD9 || m == 0xDA) break;
    size_t len = pd_rd_be16(d + p + 2);
    if (len < 2 || p + 2 + len > n) break;
    const uint8_t *c = d + p + 4;
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
      if (len < 8 || f->width) return f->width ? PD_OK : PD_ERR_CORRUPT;
      f->depth = 8;
      f->height = pd_rd_be16(c + 1);
      f->width = pd_rd_be16(c + 3);
      f->channels = c[5] == 1 ? 1 : 3;
    }
    if (m == 0xE1 && len >= 16 && !memcmp(c, "Exif\0\0", 6) &&
        f->orientation == 1)
      f->orientation = exif_orientation(c, len - 2);
    if (m == 0xE2 && len >= 16 && !memcmp(c, "ICC_PROFILE\0", 12))
      f->has_icc = 1;
    p += 2 + len;
  }
  return PD_OK;
}

static int probe_png(const uint8_t *d, size_t n, pd_info *f) {
  if (n < 33) return PD_ERR_CORRUPT;
  f->width = pd_rd_be32(d + 16);
  f->height = pd_rd_be32(d + 20);
  f->depth = d[24] == 16 ? 16 : 8;
  int ct = d[25];
  f->has_alpha = ct == 4 || ct == 6;
  f->channels = ct == 0 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 3;
  for (size_t p = 33; p + 12 <= n;) {
    size_t len = pd_rd_be32(d + p);
    if (len > n - p - 12) break;
    const uint8_t *t = d + p + 4, *c = t + 4;
    if (!memcmp(t, "tRNS", 4) && !f->has_alpha) {
      f->has_alpha = 1;
      f->channels++;
    }
    if (!memcmp(t, "iCCP", 4)) f->has_icc = 1;
    if (!memcmp(t, "eXIf", 4)) f->orientation = exif_orientation(c, len);
    if (!memcmp(t, "acTL", 4) && len >= 8 && pd_rd_be32(c))
      f->pages = pd_rd_be32(c);
    p += 12 + len;
  }
  return PD_OK;
}

static int probe_webp(const uint8_t *d, size_t n, pd_info *f) {
  uint32_t frames = 0;
  int ext = 0;
  f->depth = 8;
  f->channels = 3;
  for (size_t p = 12; p + 8 <= n;) {
    size_t len = pd_rd_le32(d + p + 4);
    const uint8_t *c = d + p + 8;
    size_t left = n - p - 8, k = len < left ? len : left;
    if (!memcmp(d + p, "VP8X", 4) && k >= 10) {
      ext = 1;
      f->has_alpha = c[0] >> 4 & 1;
      f->has_icc = c[0] >> 5 & 1;
      f->width = 1 + (c[4] | (uint32_t)c[5] << 8 | (uint32_t)c[6] << 16);
      f->height = 1 + (c[7] | (uint32_t)c[8] << 8 | (uint32_t)c[9] << 16);
    } else if (!memcmp(d + p, "VP8 ", 4) && k >= 10 && !ext) {
      f->width = pd_rd_le16(c + 6) & 0x3FFF;
      f->height = pd_rd_le16(c + 8) & 0x3FFF;
    } else if (!memcmp(d + p, "VP8L", 4) && k >= 5 && !ext) {
      uint32_t b = pd_rd_le32(c + 1);
      f->width = 1 + (b & 0x3FFF);
      f->height = 1 + (b >> 14 & 0x3FFF);
      f->has_alpha = b >> 28 & 1;
    } else if (!memcmp(d + p, "ANMF", 4)) {
      frames++;
    } else if (!memcmp(d + p, "EXIF", 4)) {
      f->orientation = exif_orientation(c, k);
    }
    if (len > left) break;
    p += 8 + len + (len & 1);
  }
  if (frames) f->pages = frames;
  f->channels += (uint32_t)f->has_alpha;
  return f->width && f->height ? PD_OK : PD_ERR_CORRUPT;
}

static size_t skip_blocks(const uint8_t *d, size_t n, size_t p) {
  while (p < n && d[p]) p += 1 + (size_t)d[p];
  return p + 1;
}

static int probe_gif(const uint8_t *d, size_t n, pd_info *f) {
  if (n < 13) return PD_ERR_CORRUPT;
  f->width = pd_rd_le16(d + 6);
  f->height = pd_rd_le16(d + 8);
  f->depth = 8;
  uint32_t frames = 0;
  size_t p = 13 + (d[10] & 0x80 ? (size_t)3 << ((d[10] & 7) + 1) : 0);
  while (p < n) {
    if (d[p] == 0x21 && p + 2 < n) {
      if (d[p + 1] == 0xF9 && p + 4 < n && (d[p + 3] & 1)) f->has_alpha = 1;
      p = skip_blocks(d, n, p + 2);
    } else if (d[p] == 0x2C && p + 10 < n) {
      frames++;
      size_t lct = d[p + 9] & 0x80 ? (size_t)3 << ((d[p + 9] & 7) + 1) : 0;
      p = skip_blocks(d, n, p + 10 + lct + 1);
    } else {
      break;
    }
  }
  if (frames) f->pages = frames;
  f->channels = 3 + (uint32_t)f->has_alpha;
  return f->width && f->height ? PD_OK : PD_ERR_CORRUPT;
}

static int probe_tiff(const uint8_t *d, size_t n, pd_info *f) {
  int le = d[0] == 'I';
#define R16(p) (le ? pd_rd_le16(p) : pd_rd_be16(p))
#define R32(p) (le ? pd_rd_le32(p) : pd_rd_be32(p))
  size_t o = n >= 8 ? R32(d + 4) : 0;
  uint32_t pages = 0, spp = 1, photo = 1, extra = 0, bits = 8;
  for (; o && o + 2 <= n && pages < 65535; pages++) {
    uint32_t k = R16(d + o);
    size_t e = o + 2;
    if (12 * (size_t)k > n - e) break;
    for (uint32_t i = 0; i < k && !pages; i++, e += 12) {
      uint32_t tag = R16(d + e), type = R16(d + e + 2), cnt = R32(d + e + 4);
      uint32_t v = type == 3 ? R16(d + e + 8) : R32(d + e + 8);
      if (tag == 256) f->width = v;
      if (tag == 257) f->height = v;
      if (tag == 258) {
        size_t at = cnt > 2 ? R32(d + e + 8) : 0;
        bits = cnt <= 2 ? v : at + 2 <= n && at < n ? R16(d + at) : 8;
      }
      if (tag == 262) photo = v;
      if (tag == 274 && v >= 1 && v <= 8) f->orientation = (int)v;
      if (tag == 277) spp = v;
      if (tag == 338) extra = cnt;
      if (tag == 34675) f->has_icc = 1;
    }
    e = o + 2 + 12 * (size_t)k;
    if (e + 4 > n) {
      pages++;
      break;
    }
    size_t next = R32(d + e);
    if (next <= o) {
      pages++;
      break;
    }
    o = next;
  }
#undef R16
#undef R32
  if (pages) f->pages = pages;
  uint32_t color = photo <= 1 ? 1 : 3;
  f->has_alpha = extra > 0 && spp > color;
  f->channels = color + (uint32_t)f->has_alpha;
  f->depth = bits > 8 ? 16 : 8;
  return f->width && f->height ? PD_OK : PD_ERR_CORRUPT;
}

int pd_probe(const uint8_t *d, size_t n, pd_info *f) {
  if (!d || !f) return PD_ERR_ARG;
  memset(f, 0, sizeof(*f));
  f->format = pd_detect(d, n);
  f->pages = 1;
  f->orientation = 1;
  int err;
  switch (f->format) {
  case PD_FMT_UNKNOWN: return PD_ERR_UNSUPPORTED;
  case PD_FMT_JPEG: err = probe_jpeg(d, n, f); break;
  case PD_FMT_PNG: err = probe_png(d, n, f); break;
  case PD_FMT_WEBP: err = probe_webp(d, n, f); break;
  case PD_FMT_GIF: err = probe_gif(d, n, f); break;
  case PD_FMT_TIFF: err = probe_tiff(d, n, f); break;
  case PD_FMT_SVG: err = pd_svg_probe(d, n, f); break;
  case PD_FMT_HEIF:
  case PD_FMT_AVIF: err = pd_heif_probe(d, n, f); break;
  default: err = PD_ERR_UNSUPPORTED;
  }
  if (err == PD_ERR_UNSUPPORTED && f->format != PD_FMT_SVG) {
    /* rare formats are small enough to just decode */
    pd_image im;
    if ((err = pd_decode(d, n, &im))) return err;
    f->width = im.width;
    f->height = im.height;
    f->channels = im.channels;
    f->depth = im.depth;
    f->has_alpha = im.channels == 2 || im.channels == 4;
    f->has_icc = im.icc_len > 0;
    pd_image_free(&im);
  }
  if (err) return err;
  if (!f->width || !f->height) return PD_ERR_CORRUPT;
  return f->width > PD_MAX_DIM || f->height > PD_MAX_DIM ? PD_ERR_LIMIT : PD_OK;
}

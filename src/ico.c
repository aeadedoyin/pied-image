#include "internal.h"

int pd_bmp_decode_dib(const uint8_t *d, size_t n, size_t pix_off, int ico,
                      pd_image *out);

static const uint8_t png_sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 26, '\n'};

int pd_ico_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 6 || pd_rd_le16(d) != 0) return PD_ERR_CORRUPT;
  uint32_t type = pd_rd_le16(d + 2), count = pd_rd_le16(d + 4);
  if ((type != 1 && type != 2) || !count) return PD_ERR_CORRUPT;
  if ((size_t)count * 16 > n - 6) return PD_ERR_CORRUPT;
  int best = -1;
  uint64_t best_score = 0;
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t *e = d + 6 + i * 16;
    uint32_t w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256;
    uint32_t size = pd_rd_le32(e + 8), off = pd_rd_le32(e + 12);
    if (off >= n || size > n - off || size < 8) continue;
    const uint8_t *p = d + off;
    uint32_t bpp = type == 1 ? pd_rd_le16(e + 6) : 0;
    if (!memcmp(p, png_sig, 8)) {
      if (size >= 24 && !memcmp(p + 12, "IHDR", 4)) {
        uint32_t pw = pd_rd_be32(p + 16), ph = pd_rd_be32(p + 20);
        if (pw && ph && pw <= 65536 && ph <= 65536) {
          w = pw;
          h = ph;
        }
      }
      if (!bpp) bpp = 32;
    } else if (size >= 16 && pd_rd_le32(p) >= 12) {
      if (!bpp) bpp = pd_rd_le16(p + 14);
    }
    uint64_t score = ((uint64_t)w * h) << 8 | (bpp & 255);
    if (best < 0 || score > best_score) {
      best = (int)i;
      best_score = score;
    }
  }
  if (best < 0) return PD_ERR_CORRUPT;
  const uint8_t *e = d + 6 + best * 16;
  uint32_t size = pd_rd_le32(e + 8), off = pd_rd_le32(e + 12);
  const uint8_t *p = d + off;
  if (!memcmp(p, png_sig, 8)) return pd_png_decode(p, size, out);
  uint32_t eh = e[1] ? e[1] : 256;
  int32_t dh = size >= 12 && pd_rd_le32(p) >= 16 ? (int32_t)pd_rd_le32(p + 8)
                                                 : 0;
  return pd_bmp_decode_dib(p, size, 0, dh == (int32_t)eh ? 2 : 1, out);
}

int pd_ico_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  if (img->width > 256 || img->height > 256) return PD_ERR_LIMIT;
  pd_buf png = {0};
  int err = pd_png_encode(img, o, &png);
  if (err) {
    pd_buf_free(&png);
    return err;
  }
  if (png.n > 0xffffffffu - 22) {
    pd_buf_free(&png);
    return PD_ERR_LIMIT;
  }
  uint8_t hdr[22] = {0, 0, 1, 0, 1, 0};
  hdr[6] = (uint8_t)(img->width & 255);
  hdr[7] = (uint8_t)(img->height & 255);
  hdr[10] = 1;
  hdr[12] = 32;
  hdr[14] = (uint8_t)png.n;
  hdr[15] = (uint8_t)(png.n >> 8);
  hdr[16] = (uint8_t)(png.n >> 16);
  hdr[17] = (uint8_t)(png.n >> 24);
  hdr[18] = 22;
  if (!(err = pd_buf_put(out, hdr, 22))) err = pd_buf_put(out, png.p, png.n);
  pd_buf_free(&png);
  return err;
}

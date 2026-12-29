#include "internal.h"
#include <strings.h>

typedef int (*dec_fn)(const uint8_t *, size_t, pd_image *);
typedef int (*enc_fn)(const pd_image *, const pd_options *, pd_buf *);
typedef int (*opt_fn)(const uint8_t *, size_t, const pd_options *, pd_buf *);

typedef struct {
  const char *name;
  const char *alias;
  dec_fn dec;
  enc_fn enc;
  opt_fn opt;
} codec;

static const codec codecs[PD_FMT_COUNT] = {
    [PD_FMT_UNKNOWN] = {"unknown", NULL, NULL, NULL, NULL},
    [PD_FMT_PNG] = {"png", "apng", pd_png_decode, pd_png_encode,
                    pd_png_optimize},
    [PD_FMT_JPEG] = {"jpeg", "jpg", pd_jpeg_decode, pd_jpeg_encode,
                     pd_jpeg_optimize},
    [PD_FMT_GIF] = {"gif", NULL, pd_gif_decode, pd_gif_encode,
                    pd_gif_optimize},
    [PD_FMT_BMP] = {"bmp", "dib", pd_bmp_decode, pd_bmp_encode, NULL},
    [PD_FMT_TGA] = {"tga", "targa", pd_tga_decode, pd_tga_encode, NULL},
    [PD_FMT_PNM] = {"pnm", "ppm", pd_pnm_decode, pd_pnm_encode, NULL},
    [PD_FMT_QOI] = {"qoi", NULL, pd_qoi_decode, pd_qoi_encode, NULL},
    [PD_FMT_WEBP] = {"webp", NULL, pd_webp_decode, pd_webp_encode,
                     pd_webp_optimize},
    [PD_FMT_TIFF] = {"tiff", "tif", pd_tiff_decode, pd_tiff_encode, NULL},
    [PD_FMT_PIED] = {"pied", "pp", pd_pied_decode, pd_pied_encode, NULL},
    [PD_FMT_ICO] = {"ico", "cur", pd_ico_decode, pd_ico_encode, NULL},
    [PD_FMT_HEIF] = {"heic", "heif", pd_heif_decode, NULL, NULL},
    [PD_FMT_AVIF] = {"avif", NULL, pd_heif_decode, pd_avif_encode, NULL},
    [PD_FMT_ICNS] = {"icns", NULL, pd_icns_decode, pd_icns_encode, NULL},
    [PD_FMT_JXL] = {"jxl", NULL, pd_jxl_decode, NULL, NULL},
    [PD_FMT_SVG] = {"svg", NULL, pd_svg_decode, NULL, NULL},
};

void pd_options_default(pd_options *o) {
  memset(o, 0, sizeof(*o));
  o->quality = 90;
  o->effort = 6;
}

const char *pd_format_name(pd_format f) {
  return (unsigned)f < PD_FMT_COUNT ? codecs[f].name : "unknown";
}

pd_format pd_format_from_name(const char *name) {
  if (!name) return PD_FMT_UNKNOWN;
  if (*name == '.') name++;
  static const char *extra[][2] = {{"pgm", "pnm"}, {"pbm", "pnm"},
                                   {"pam", "pnm"}, {"hif", "heic"}};
  for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++)
    if (!strcasecmp(name, extra[i][0])) name = extra[i][1];
  for (int i = 1; i < PD_FMT_COUNT; i++) {
    if (!strcasecmp(name, codecs[i].name)) return (pd_format)i;
    if (codecs[i].alias && !strcasecmp(name, codecs[i].alias))
      return (pd_format)i;
  }
  return PD_FMT_UNKNOWN;
}

const char *pd_strerror(int err) {
  switch (err) {
  case PD_OK: return "ok";
  case PD_ERR_NOMEM: return "out of memory";
  case PD_ERR_CORRUPT: return "corrupt or truncated data";
  case PD_ERR_UNSUPPORTED: return "unsupported feature or format";
  case PD_ERR_ARG: return "invalid argument";
  case PD_ERR_IO: return "cannot read a file or find a usable font";
  case PD_ERR_LIMIT: return "image exceeds limits";
  }
  return "unknown error";
}

static int is_tga(const uint8_t *d, size_t n) {
  if (n < 18) return 0;
  int cmt = d[1], type = d[2], bpp = d[16];
  if (cmt > 1) return 0;
  if (!(type == 1 || type == 2 || type == 3 || type == 9 || type == 10 ||
        type == 11))
    return 0;
  if (!(bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32))
    return 0;
  if (!pd_rd_le16(d + 12) || !pd_rd_le16(d + 14)) return 0;
  if ((type == 1 || type == 9) != (cmt == 1)) return 0;
  return 1;
}

/* a root <svg> after any byte order mark, prolog, comments or doctype */
static int is_svg(const uint8_t *d, size_t n) {
  size_t i = n >= 3 && !memcmp(d, "\xEF\xBB\xBF", 3) ? 3 : 0;
  while (i < n && (d[i] == ' ' || (d[i] >= 9 && d[i] <= 13))) i++;
  if (i >= n || d[i] != '<') return 0;
  size_t end = n < i + 65536 ? n : i + 65536;
  for (; i + 4 < end; i++) {
    if (d[i] != '<') continue;
    if (!memcmp(d + i, "<svg", 4) &&
        (d[i + 4] == '>' || d[i + 4] <= ' ' || d[i + 4] == '/'))
      return 1;
    if (d[i + 1] == '!' && d[i + 2] == '-') {
      while (i + 3 < end && memcmp(d + i, "-->", 3)) i++;
      continue;
    }
    if (d[i + 1] == '?' || d[i + 1] == '!') continue;
    /* a prefixed root such as <svg:svg */
    return !memcmp(d + i, "<svg:", 5);
  }
  return 0;
}

pd_format pd_detect(const uint8_t *d, size_t n) {
  if (!d || n < 4) return PD_FMT_UNKNOWN;
  if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return PD_FMT_PNG;
  if (d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return PD_FMT_JPEG;
  if (n >= 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6)))
    return PD_FMT_GIF;
  if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4))
    return PD_FMT_WEBP;
  if (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4)) return PD_FMT_TIFF;
  if (!memcmp(d, "qoif", 4)) return PD_FMT_QOI;
  if (!memcmp(d, "PIED", 4)) return PD_FMT_PIED;
  if (!memcmp(d, "icns", 4)) return PD_FMT_ICNS;
  if (d[0] == 0xFF && d[1] == 0x0A) return PD_FMT_JXL;
  if (n >= 12 && !memcmp(d, "\0\0\0\x0CJXL \r\n\x87\n", 12))
    return PD_FMT_JXL;
  if (n >= 12 && !memcmp(d + 4, "ftyp", 4)) {
    const uint8_t *b = d + 8;
    if (!memcmp(b, "avif", 4) || !memcmp(b, "avis", 4)) return PD_FMT_AVIF;
    size_t box = pd_rd_be32(d);
    if (box > n) box = n;
    for (size_t i = 16; i + 4 <= box; i += 4)
      if (!memcmp(d + i, "avif", 4)) return PD_FMT_AVIF;
    return PD_FMT_HEIF;
  }
  if (d[0] == 'B' && d[1] == 'M' && n >= 26) return PD_FMT_BMP;
  if (d[0] == 'P' && d[1] >= '1' && d[1] <= '7' &&
      (d[2] == ' ' || d[2] == '\n' || d[2] == '\r' || d[2] == '\t'))
    return PD_FMT_PNM;
  if (n >= 6 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || d[2] == 2) &&
      d[3] == 0 && (d[4] | d[5]))
    return PD_FMT_ICO;
  if (is_svg(d, n)) return PD_FMT_SVG;
  if (is_tga(d, n)) return PD_FMT_TGA;
  return PD_FMT_UNKNOWN;
}

int pd_decode(const uint8_t *d, size_t n, pd_image *out) {
  if (!d || !out) return PD_ERR_ARG;
  memset(out, 0, sizeof(*out));
  pd_format f = pd_detect(d, n);
  if (!codecs[f].dec) return PD_ERR_UNSUPPORTED;
  return codecs[f].dec(d, n, out);
}

int pd_decode_anim(const uint8_t *d, size_t n, pd_anim *out) {
  if (!d || !out) return PD_ERR_ARG;
  memset(out, 0, sizeof(*out));
  pd_format f = pd_detect(d, n);
  if (f == PD_FMT_GIF) return pd_gif_decode_anim(d, n, out);
  if (f == PD_FMT_WEBP) return pd_webp_decode_anim(d, n, out);
  if (f == PD_FMT_PNG) return pd_png_decode_anim(d, n, out);
  if (!codecs[f].dec) return PD_ERR_UNSUPPORTED;
  pd_image img;
  int err = codecs[f].dec(d, n, &img);
  return err ? err : pd_anim_from_image(out, &img);
}

static int finish(pd_buf *b, int err, uint8_t **out, size_t *len) {
  if (err) {
    pd_buf_free(b);
    *out = NULL;
    *len = 0;
    return err;
  }
  *out = b->p;
  *len = b->n;
  return PD_OK;
}

static const pd_options *opts(const pd_options *o, pd_options *tmp) {
  if (o) return o;
  pd_options_default(tmp);
  return tmp;
}

int pd_encode(const pd_image *img, pd_format f, const pd_options *o,
              uint8_t **out, size_t *len) {
  if (!img || !img->pixels || !out || !len) return PD_ERR_ARG;
  if ((unsigned)f >= PD_FMT_COUNT || !codecs[f].enc) return PD_ERR_UNSUPPORTED;
  pd_options tmp;
  pd_buf b = {0};
  int err = codecs[f].enc(img, opts(o, &tmp), &b);
  return finish(&b, err, out, len);
}

int pd_encode_anim(const pd_anim *a, pd_format f, const pd_options *o,
                   uint8_t **out, size_t *len) {
  if (!a || !a->count || !a->frames || !out || !len) return PD_ERR_ARG;
  if ((unsigned)f >= PD_FMT_COUNT || !codecs[f].enc) return PD_ERR_UNSUPPORTED;
  pd_options tmp;
  o = opts(o, &tmp);
  if (a->count == 1 ||
      (f != PD_FMT_GIF && f != PD_FMT_WEBP && f != PD_FMT_PNG)) {
    pd_image first = a->frames[0].image;
    if (!first.icc_len) {
      first.icc = a->icc;
      first.icc_len = a->icc_len;
    }
    return pd_encode(&first, f, o, out, len);
  }
  pd_buf b = {0};
  int err = f == PD_FMT_GIF    ? pd_gif_encode_anim(a, o, &b)
            : f == PD_FMT_WEBP ? pd_webp_encode_anim(a, o, &b)
                               : pd_png_encode_anim(a, o, &b);
  return finish(&b, err, out, len);
}

int pd_optimize(const uint8_t *d, size_t n, const pd_options *o,
                uint8_t **out, size_t *len) {
  if (!d || !out || !len) return PD_ERR_ARG;
  pd_format f = pd_detect(d, n);
  pd_options tmp;
  o = opts(o, &tmp);
  pd_buf b = {0};
  int err;
  if (codecs[f].opt) {
    err = codecs[f].opt(d, n, o, &b);
  } else if (codecs[f].dec && codecs[f].enc && f != PD_FMT_AVIF) {
    pd_image img;
    err = codecs[f].dec(d, n, &img);
    if (!err) {
      err = codecs[f].enc(&img, o, &b);
      pd_image_free(&img);
    }
  } else {
    return PD_ERR_UNSUPPORTED;
  }
  if (!err && b.n >= n && !o->strip) {
    b.n = 0;
    err = pd_buf_put(&b, d, n);
  }
  return finish(&b, err, out, len);
}

int pd_convert(const uint8_t *d, size_t n, pd_format f, const pd_options *o,
               uint8_t **out, size_t *len) {
  pd_format src = pd_detect(d, n);
  int src_anim = src == PD_FMT_GIF || src == PD_FMT_WEBP || src == PD_FMT_PNG;
  if (src_anim && (f == PD_FMT_GIF || f == PD_FMT_WEBP || f == PD_FMT_PNG)) {
    pd_anim a;
    int err = pd_decode_anim(d, n, &a);
    if (err) return err;
    err = pd_encode_anim(&a, f, o, out, len);
    pd_anim_free(&a);
    return err;
  }
  pd_image img;
  int err = pd_decode(d, n, &img);
  if (err) return err;
  err = pd_encode(&img, f, o, out, len);
  pd_image_free(&img);
  return err;
}

size_t pd_struct_size(int which) {
  static const size_t n[] = {sizeof(pd_image),   sizeof(pd_options),
                             sizeof(pd_info),    sizeof(pd_overlay),
                             sizeof(pd_ops),     sizeof(pd_text)};
  return which >= 0 && which < 6 ? n[which] : 0;
}

#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int pd_bmp_decode_dib(const uint8_t *d, size_t n, size_t pix_off, int ico,
                      pd_image *out);

#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak)) void pd_options_default(pd_options *o) {
  memset(o, 0, sizeof(*o));
  o->quality = 90;
  o->effort = 6;
}
#endif

#define OUT "test/out/formats/"

static int g_fail, g_pass;

static void check(int ok, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void check(int ok, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  printf("%s ", ok ? "PASS" : "FAIL");
  vprintf(fmt, ap);
  printf("\n");
  va_end(ap);
  if (ok)
    g_pass++;
  else
    g_fail++;
}

static uint8_t *read_file(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *p = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1);
  if (p && fread(p, 1, (size_t)sz, f) != (size_t)sz) {
    free(p);
    p = NULL;
  }
  fclose(f);
  *n = (size_t)sz;
  return p;
}

static int write_file(const char *path, const uint8_t *p, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  size_t w = fwrite(p, 1, n, f);
  fclose(f);
  return w == n ? 0 : -1;
}

typedef int (*dec_fn)(const uint8_t *, size_t, pd_image *);
typedef int (*enc_fn)(const pd_image *, const pd_options *, pd_buf *);

static const struct {
  const char *name;
  dec_fn dec;
  enc_fn enc;
} fmts[] = {
    {"gif", pd_gif_decode, pd_gif_encode},
    {"bmp", pd_bmp_decode, pd_bmp_encode},
    {"tga", pd_tga_decode, pd_tga_encode},
    {"pnm", pd_pnm_decode, pd_pnm_encode},
    {"qoi", pd_qoi_decode, pd_qoi_encode},
    {"tiff", pd_tiff_decode, pd_tiff_encode},
    {"ico", pd_ico_decode, pd_ico_encode},
    {"png", pd_png_decode, pd_png_encode},
};
#define NFMT (int)(sizeof(fmts) / sizeof(fmts[0]))

static int fmt_index(const char *name) {
  for (int i = 0; i < NFMT; i++)
    if (!strcmp(fmts[i].name, name)) return i;
  return -1;
}

static int sniff(const uint8_t *d, size_t n) {
  if (n >= 4 && !memcmp(d, "GIF8", 4)) return fmt_index("gif");
  if (n >= 2 && d[0] == 'B' && d[1] == 'M') return fmt_index("bmp");
  if (n >= 4 && !memcmp(d, "qoif", 4)) return fmt_index("qoi");
  if (n >= 4 && (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4)))
    return fmt_index("tiff");
  if (n >= 6 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || d[2] == 2) && !d[3] &&
      (d[4] || d[5]))
    return fmt_index("ico");
  if (n >= 8 && d[0] == 0x89 && d[1] == 'P') return fmt_index("png");
  if (n >= 2 && d[0] == 'P' && d[1] >= '1' && d[1] <= '7')
    return fmt_index("pnm");
  return fmt_index("tga");
}

static int decode_file(const char *path, pd_image *img) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d) return PD_ERR_IO;
  int err = fmts[sniff(d, n)].dec(d, n, img);
  free(d);
  return err;
}

/* Max abs difference in 16-bit units; colors of pixels transparent in both
 * images are ignored. Returns -1 on size mismatch. */
static long img_diff(const pd_image *a, const pd_image *b, size_t *ndiff) {
  if (a->width != b->width || a->height != b->height) return -1;
  pd_image x, y;
  if (pd_image_convert(a, 4, 16, &x)) return -1;
  if (pd_image_convert(b, 4, 16, &y)) {
    pd_image_free(&x);
    return -1;
  }
  const uint16_t *p = (const uint16_t *)x.pixels, *q = (const uint16_t *)y.pixels;
  size_t np = (size_t)a->width * a->height, nd = 0;
  long mx = 0;
  for (size_t i = 0; i < np; i++) {
    int c0 = (p[i * 4 + 3] == 0 && q[i * 4 + 3] == 0) ? 3 : 0;
    long m = 0;
    for (int c = c0; c < 4; c++) {
      long d = labs((long)p[i * 4 + c] - (long)q[i * 4 + c]);
      if (d > m) m = d;
    }
    if (m) nd++;
    if (m > mx) mx = m;
  }
  pd_image_free(&x);
  pd_image_free(&y);
  if (ndiff) *ndiff = nd;
  return mx;
}

static double img_psnr(const pd_image *a, const pd_image *b) {
  pd_image x, y;
  if (pd_image_convert(a, 3, 8, &x)) return 0;
  if (pd_image_convert(b, 3, 8, &y)) {
    pd_image_free(&x);
    return 0;
  }
  size_t ns = (size_t)a->width * a->height * 3;
  double se = 0;
  for (size_t i = 0; i < ns; i++) {
    double d = (double)x.pixels[i] - y.pixels[i];
    se += d * d;
  }
  pd_image_free(&x);
  pd_image_free(&y);
  if (se == 0) return 99;
  return 10 * log10(255.0 * 255.0 / (se / (double)ns));
}

static int sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int sh(const char *fmt, ...) {
  char cmd[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(cmd, sizeof(cmd), fmt, ap);
  va_end(ap);
  return system(cmd);
}

/* Decode `file` with pied, have magick decode it to PAM, compare. */
/* magick maps top-aligned n-bit BMP fields (n != 5) to v << (8 - n);
 * rescale its output to v * 255 / (2^n - 1) before comparing. */
static void fix_fields(pd_image *b, const int *bits) {
  pd_image t;
  if (pd_image_convert(b, 4, 8, &t)) return;
  for (size_t i = 0; i < (size_t)t.width * t.height; i++)
    for (int c = 0; c < 4; c++) {
      int n = bits[c];
      if (n <= 0 || n >= 8 || n == 5) continue;
      uint32_t v = t.pixels[i * 4 + c] >> (8 - n), mx = (1u << n) - 1;
      t.pixels[i * 4 + c] = (uint8_t)((v * 510 + mx) / (2 * mx));
    }
  pd_image_free(b);
  *b = t;
}

static void cmp_magick_ex(const char *file, const char *frame,
                          const char *opts, long tol, const int *bits) {
  char pam[512];
  snprintf(pam, sizeof(pam), "%s.ref.pam", file);
  pd_image a, b;
  int e1 = decode_file(file, &a);
  if (e1) {
    check(0, "%s: pied decode err=%d", file, e1);
    return;
  }
  if (sh("magick '%s%s' %s -depth %u PAM:'%s' 2>/dev/null", file, frame,
         opts, a.depth, pam)) {
    check(0, "%s: magick could not decode", file);
    pd_image_free(&a);
    return;
  }
  int e2 = decode_file(pam, &b);
  if (e2) {
    check(0, "%s: ref decode err=%d", file, e2);
    pd_image_free(&a);
    return;
  }
  if (bits) fix_fields(&b, bits);
  size_t nd = 0;
  long d = img_diff(&a, &b, &nd);
  check(d >= 0 && d <= tol, "%s vs magick: maxdiff=%ld ndiff=%zu (%ux%u c%u d%u)",
        file, d, nd, a.width, a.height, a.channels, a.depth);
  pd_image_free(&a);
  pd_image_free(&b);
}

static void cmp_magick(const char *file, const char *frame, long tol) {
  cmp_magick_ex(file, frame, "", tol, NULL);
}

/* magick generates `name` from source pam with options; then compare. */
static void mk_ex(const char *src, const char *opts, const char *name,
                  long tol, const int *bits) {
  char path[512];
  snprintf(path, sizeof(path), OUT "%s", name);
  char o2[512];
  snprintf(o2, sizeof(o2), "%s", opts);
  char *pre = strrchr(o2, ' ');
  pre = pre ? pre + 1 : o2;
  const char *prefix = "";
  if (*pre && pre[strlen(pre) - 1] == ':') {
    prefix = opts + (pre - o2);
    *pre = 0;
  }
  if (sh("magick '%s' %s %s'%s' 2>/dev/null", src, o2, prefix, path)) {
    check(0, "magick failed: %s %s", opts, name);
    return;
  }
  cmp_magick_ex(path, "", "", tol, bits);
}

static void mk(const char *src, const char *opts, const char *name) {
  mk_ex(src, opts, name, 0, NULL);
}

static int load_pam(const char *path, pd_image *img) {
  return decode_file(path, img);
}

/* Encode with pied, decode with magick and pied, compare against src. */
static void enc_check(const char *fmt, const pd_image *src, const char *tag,
                      long tol, const pd_options *o) {
  int fi = fmt_index(fmt);
  pd_buf b = {0};
  int err = fmts[fi].enc(src, o, &b);
  if (err) {
    check(0, "encode %s %s err=%d", fmt, tag, err);
    pd_buf_free(&b);
    return;
  }
  char path[512], pam[512];
  snprintf(path, sizeof(path), OUT "enc_%s.%s", tag, fmt);
  snprintf(pam, sizeof(pam), OUT "enc_%s.%s.pam", tag, fmt);
  write_file(path, b.p, b.n);
  pd_image a, m;
  if ((err = fmts[fi].dec(b.p, b.n, &a))) {
    check(0, "roundtrip %s %s decode err=%d", fmt, tag, err);
  } else {
    size_t nd;
    long d = img_diff(src, &a, &nd);
    check(d >= 0 && d <= tol, "roundtrip %s %s: %zu bytes maxdiff=%ld", fmt,
          tag, b.n, d);
    pd_image_free(&a);
  }
  const char *pre = !strcmp(fmt, "pnm") ? "" : "";
  if (sh("magick '%s%s' PAM:'%s' 2>/dev/null", pre, path, pam) ||
      load_pam(pam, &m)) {
    check(0, "magick decode of pied %s %s", fmt, tag);
  } else {
    size_t nd;
    long d = img_diff(src, &m, &nd);
    check(d >= 0 && d <= tol, "magick reads pied %s %s: maxdiff=%ld", fmt,
          tag, d);
    pd_image_free(&m);
  }
  pd_buf_free(&b);
}

/* ---------- crafted variants ---------- */

static void put16(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
  put16(p, v & 0xffff);
  put16(p + 2, v >> 16);
}

static void save_and_cmp(const char *name, const pd_buf *b,
                         const pd_image *expect, long mtol) {
  char path[512];
  snprintf(path, sizeof(path), OUT "%s", name);
  write_file(path, b->p, b->n);
  pd_image a;
  int err = fmts[sniff(b->p, b->n)].dec(b->p, b->n, &a);
  if (err) {
    check(0, "%s: pied decode err=%d", name, err);
  } else {
    if (expect) {
      size_t nd;
      long d = img_diff(&a, expect, &nd);
      check(d == 0, "%s vs expected: maxdiff=%ld", name, d);
    }
    pd_image_free(&a);
  }
  if (mtol >= 0) cmp_magick(path, "", mtol);
}

/* BMP: top-down copy of a bottom-up file. */
static void craft_bmp_topdown(const char *src) {
  size_t n;
  uint8_t *d = read_file(src, &n);
  if (!d) return;
  uint32_t off = pd_rd_le32(d + 10);
  int32_t h = (int32_t)pd_rd_le32(d + 22);
  uint32_t w = pd_rd_le32(d + 18), bpp = pd_rd_le16(d + 28);
  size_t rb = (((size_t)w * bpp + 31) / 32) * 4;
  pd_buf b = {0};
  pd_buf_put(&b, d, n);
  for (int32_t y = 0; y < h; y++)
    memcpy(b.p + off + (size_t)y * rb, d + off + (size_t)(h - 1 - y) * rb, rb);
  put32(b.p + 22, (uint32_t)-h);
  pd_image ref;
  if (!decode_file(src, &ref)) {
    char name[256];
    const char *base = strrchr(src, '/');
    snprintf(name, sizeof(name), "td_%s", base ? base + 1 : src);
    save_and_cmp(name, &b, &ref, 0);
    pd_image_free(&ref);
  }
  pd_buf_free(&b);
  free(d);
}

/* Paletted BMP (2 or 4 bit, optional RLE4) built from a <=16 color image. */
static void craft_bmp_pal(const pd_image *img, int bpp, int rle4) {
  pd_image_info info;
  pd_image_analyze(img, &info);
  int nc = info.ncolors;
  if (nc > (1 << bpp)) return;
  uint32_t w = img->width, h = img->height;
  size_t rb = (((size_t)w * bpp + 31) / 32) * 4;
  pd_buf px = {0};
  pd_image rgb;
  pd_image_convert(img, 4, 8, &rgb);
  uint8_t *ix = (uint8_t *)malloc((size_t)w * h);
  for (size_t i = 0; i < (size_t)w * h; i++) {
    const uint8_t *p = rgb.pixels + i * 4;
    uint32_t c = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 |
                 (uint32_t)p[1] << 8 | p[2];
    for (int k = 0; k < nc; k++)
      if (info.palette[k] == c) ix[i] = (uint8_t)k;
  }
  for (uint32_t yy = 0; yy < h; yy++) {
    uint32_t y = h - 1 - yy;
    const uint8_t *r = ix + (size_t)y * w;
    if (!rle4) {
      size_t base = px.n;
      pd_buf_grow(&px, rb);
      memset(px.p + base, 0, rb);
      for (uint32_t x = 0; x < w; x++) {
        size_t bit = (size_t)x * bpp;
        px.p[base + bit / 8] |= (uint8_t)(r[x] << (8 - bpp - bit % 8));
      }
      px.n += rb;
      continue;
    }
    uint32_t x = 0;
    while (x < w) {
      if (yy % 3 == 1 && x + 6 <= w) {
        uint8_t a[5] = {0, 6, (uint8_t)(r[x] << 4 | r[x + 1]),
                        (uint8_t)(r[x + 2] << 4 | r[x + 3]),
                        (uint8_t)(r[x + 4] << 4 | r[x + 5])};
        pd_buf_put(&px, a, 5);
        pd_buf_u8(&px, 0);
        x += 6;
        continue;
      }
      uint32_t run = 1;
      while (x + run < w && run < 254 && r[x + run] == r[x]) run++;
      uint8_t a[2] = {(uint8_t)run, (uint8_t)(r[x] << 4 | r[x])};
      pd_buf_put(&px, a, 2);
      x += run;
    }
    uint8_t eol[2] = {0, 0};
    pd_buf_put(&px, eol, 2);
  }
  if (rle4) {
    uint8_t eob[2] = {0, 1};
    pd_buf_put(&px, eob, 2);
  }
  uint32_t npal = 1u << bpp, off = 14 + 40 + npal * 4;
  pd_buf b = {0};
  uint8_t hdr[54] = {'B', 'M'};
  put32(hdr + 2, off + (uint32_t)px.n);
  put32(hdr + 10, off);
  put32(hdr + 14, 40);
  put32(hdr + 18, w);
  put32(hdr + 22, h);
  put16(hdr + 26, 1);
  put16(hdr + 28, (uint32_t)bpp);
  put32(hdr + 30, rle4 ? 2 : 0);
  put32(hdr + 34, (uint32_t)px.n);
  pd_buf_put(&b, hdr, 54);
  for (uint32_t k = 0; k < npal; k++) {
    uint32_t c = k < (uint32_t)nc ? info.palette[k] : 0;
    uint8_t e[4] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16), 0};
    pd_buf_put(&b, e, 4);
  }
  pd_buf_put(&b, px.p, px.n);
  char name[64];
  snprintf(name, sizeof(name), "craft_%dbit%s.bmp", bpp, rle4 ? "_rle4" : "");
  save_and_cmp(name, &b, img, bpp != 2 ? 0 : -1);
  pd_buf_free(&b);
  pd_buf_free(&px);
  pd_image_free(&rgb);
  free(ix);
}

/* 16-bit TGA (A1R5G5B5), optional alpha bit, top-left/right-left origin. */
static void craft_tga16(const pd_image *img, int alpha, int desc_bits) {
  pd_image rgba;
  pd_image_convert(img, 4, 8, &rgba);
  uint32_t w = img->width, h = img->height;
  pd_buf b = {0};
  uint8_t hdr[18] = {0};
  hdr[2] = 2;
  put16(hdr + 12, w);
  put16(hdr + 14, h);
  hdr[16] = 16;
  hdr[17] = (uint8_t)((alpha ? 1 : 0) | desc_bits);
  pd_buf_put(&b, hdr, 18);
  pd_image exp;
  pd_image_alloc(&exp, w, h, alpha ? 4 : 3, 8);
  for (uint32_t yy = 0; yy < h; yy++)
    for (uint32_t xx = 0; xx < w; xx++) {
      uint32_t y = (desc_bits & 0x20) ? yy : h - 1 - yy;
      uint32_t x = (desc_bits & 0x10) ? w - 1 - xx : xx;
      const uint8_t *p = rgba.pixels + ((size_t)y * w + x) * 4;
      uint32_t r = p[0] >> 3, g = p[1] >> 3, bl = p[2] >> 3;
      uint32_t a = p[3] >= 128;
      uint32_t v = r << 10 | g << 5 | bl | (a << 15);
      pd_buf_le16(&b, v);
      uint8_t *q = exp.pixels + ((size_t)y * w + x) * exp.channels;
      q[0] = (uint8_t)((r * 510 + 31) / 62);
      q[1] = (uint8_t)((g * 510 + 31) / 62);
      q[2] = (uint8_t)((bl * 510 + 31) / 62);
      if (alpha) q[3] = a ? 255 : 0;
    }
  char name[64];
  snprintf(name, sizeof(name), "craft_16%s_o%x.tga", alpha ? "a" : "",
           desc_bits);
  save_and_cmp(name, &b, &exp, 0);
  pd_image_free(&exp);
  pd_image_free(&rgba);
  pd_buf_free(&b);
}

/* Flip an uncompressed magick TGA to top-left origin. */
static void craft_tga_topleft(const char *src) {
  size_t n;
  uint8_t *d = read_file(src, &n);
  if (!d || n < 18) {
    free(d);
    return;
  }
  uint32_t w = pd_rd_le16(d + 12), h = pd_rd_le16(d + 14), bpp = d[16];
  size_t off = 18 + d[0] + (d[1] ? pd_rd_le16(d + 5) * ((d[7] + 7) / 8) : 0);
  size_t rb = (size_t)w * ((bpp + 7) / 8);
  if (d[2] >= 9 || off + rb * h > n) {
    free(d);
    return;
  }
  pd_buf b = {0};
  pd_buf_put(&b, d, n);
  for (uint32_t y = 0; y < h; y++)
    memcpy(b.p + off + y * rb, d + off + (h - 1 - y) * rb, rb);
  b.p[17] ^= 0x20;
  pd_image ref;
  if (!decode_file(src, &ref)) {
    char name[256];
    const char *base = strrchr(src, '/');
    snprintf(name, sizeof(name), "tl_%s", base ? base + 1 : src);
    save_and_cmp(name, &b, &ref, 0);
    pd_image_free(&ref);
  }
  pd_buf_free(&b);
  free(d);
}

/* PGM/PPM with an arbitrary maxval, ascii or raw. */
static void craft_pnm_maxval(const pd_image *src, uint32_t maxval, int ascii) {
  pd_image g;
  uint32_t ch = src->channels >= 3 ? 3 : 1;
  pd_image_convert(src, ch, 16, &g);
  pd_buf b = {0};
  char hdr[64];
  int hl = snprintf(hdr, sizeof(hdr), "P%c\n# comment\n%u %u\n%u\n",
                    ascii ? (ch == 3 ? '3' : '2') : (ch == 3 ? '6' : '5'),
                    g.width, g.height, maxval);
  pd_buf_put(&b, hdr, (size_t)hl);
  size_t ns = (size_t)g.width * g.height * ch;
  const uint16_t *s = (const uint16_t *)g.pixels;
  for (size_t i = 0; i < ns; i++) {
    uint32_t v = (uint32_t)(((uint64_t)s[i] * maxval + 32767) / 65535);
    if (ascii) {
      char t[16];
      int l = snprintf(t, sizeof(t), "%u%c", v, (i % 12 == 11) ? '\n' : ' ');
      pd_buf_put(&b, t, (size_t)l);
    } else if (maxval > 255) {
      pd_buf_be16(&b, v);
    } else {
      pd_buf_u8(&b, (uint8_t)v);
    }
  }
  char name[64];
  snprintf(name, sizeof(name), "craft_max%u_%s_c%u.pnm", maxval,
           ascii ? "ascii" : "raw", ch);
  save_and_cmp(name, &b, NULL, maxval == 255 || maxval == 65535 ? 0 : 1);
  pd_buf_free(&b);
  pd_image_free(&g);
}

/* Old-style (LSB-first) LZW TIFF built from a GIF LZW stream. */
static void craft_tiff_oldlzw(void) {
  pd_image g;
  uint32_t w = 64, h = 48;
  pd_image_alloc(&g, w, h, 1, 8);
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++)
      g.pixels[y * w + x] = (uint8_t)((x * 4 + y * 5 + (x * y) / 7) & 255);
  for (int i = 0; i < 256; i++) g.pixels[i] = (uint8_t)i;
  pd_buf gif = {0};
  pd_options o = {90, 1, 1, 0, 0, 0, 0, 0};
  pd_gif_encode(&g, &o, &gif);
  size_t pos = 13 + 768 + 10;
  if (gif.p[pos] != 8) {
    check(0, "old lzw: unexpected gif layout");
    pd_buf_free(&gif);
    pd_image_free(&g);
    return;
  }
  pos++;
  pd_buf lzw = {0};
  while (gif.p[pos]) {
    pd_buf_put(&lzw, gif.p + pos + 1, gif.p[pos]);
    pos += gif.p[pos] + 1u;
  }
  pd_buf t = {0};
  uint8_t hdr[8] = {'I', 'I', 42, 0, 0, 0, 0, 0};
  pd_buf_put(&t, hdr, 8);
  uint32_t data = (uint32_t)t.n;
  pd_buf_put(&t, lzw.p, lzw.n);
  if (t.n & 1) pd_buf_u8(&t, 0);
  uint32_t ifd = (uint32_t)t.n;
  put32(t.p + 4, ifd);
  uint16_t ids[9] = {256, 257, 258, 259, 262, 273, 277, 278, 279};
  uint32_t vals[9] = {w, h, 8, 5, 1, data, 1, h, (uint32_t)lzw.n};
  pd_buf_le16(&t, 9);
  for (int i = 0; i < 9; i++) {
    pd_buf_le16(&t, ids[i]);
    pd_buf_le16(&t, 4);
    pd_buf_le32(&t, 1);
    pd_buf_le32(&t, vals[i]);
  }
  pd_buf_le32(&t, 0);
  char path[] = OUT "craft_oldlzw.tif";
  write_file(path, t.p, t.n);
  cmp_magick(path, "", 0);
  pd_image a;
  int err = pd_tiff_decode(t.p, t.n, &a);
  if (err) {
    check(0, "old-style LZW tiff decode err=%d", err);
  } else {
    long d = img_diff(&a, &g, NULL);
    check(d == 0, "old-style LZW tiff vs source: maxdiff=%ld", d);
    pd_image_free(&a);
  }
  pd_buf_free(&t);
  pd_buf_free(&lzw);
  pd_buf_free(&gif);
  pd_image_free(&g);
}

/* Rewrites the first IFD of a little-endian TIFF with tag `id` set to a
 * single SHORT `val` (added or replaced). */
static void tiff_set_short(pd_buf *b, uint32_t id, uint32_t val) {
  uint32_t ifd = pd_rd_le32(b->p + 4), ne = pd_rd_le16(b->p + ifd);
  uint8_t ents[64][12];
  uint32_t k = 0;
  int done = 0;
  for (uint32_t i = 0; i < ne && k < 63; i++) {
    const uint8_t *e = b->p + ifd + 2 + i * 12;
    uint32_t t = pd_rd_le16(e);
    if (!done && t >= id) {
      uint8_t ne2[12] = {0};
      put16(ne2, id);
      put16(ne2 + 2, 3);
      put32(ne2 + 4, 1);
      put16(ne2 + 8, val);
      memcpy(ents[k++], ne2, 12);
      done = 1;
      if (t == id) continue;
    }
    memcpy(ents[k++], e, 12);
  }
  if (!done) {
    uint8_t ne2[12] = {0};
    put16(ne2, id);
    put16(ne2 + 2, 3);
    put32(ne2 + 4, 1);
    put16(ne2 + 8, val);
    memcpy(ents[k++], ne2, 12);
  }
  if (b->n & 1) pd_buf_u8(b, 0);
  uint32_t nifd = (uint32_t)b->n;
  pd_buf_le16(b, k);
  for (uint32_t i = 0; i < k; i++) pd_buf_put(b, ents[i], 12);
  pd_buf_le32(b, 0);
  put32(b->p + 4, nifd);
}

static void craft_tiff_variants(void) {
  size_t n;
  uint8_t *d = read_file(OUT "m_bw.tif", &n);
  if (d) {
    pd_image ref;
    decode_file(OUT "m_bw.tif", &ref);
    pd_buf b = {0};
    pd_buf_put(&b, d, n);
    for (size_t i = 8; i < 8 + ((size_t)(ref.width + 7) / 8) * ref.height; i++)
      b.p[i] = (uint8_t)((b.p[i] * 0x0202020202ULL & 0x010884422010ULL) %
                         1023);
    tiff_set_short(&b, 266, 2);
    save_and_cmp("craft_fill2.tif", &b, &ref, 0);
    pd_buf_free(&b);
    pd_image_free(&ref);
    free(d);
  }
  d = read_file(OUT "m_rgb_zip_pred.tif", &n);
  if (d) {
    pd_image ref;
    decode_file(OUT "m_rgb_zip_pred.tif", &ref);
    pd_buf b = {0};
    pd_buf_put(&b, d, n);
    tiff_set_short(&b, 259, 32946);
    save_and_cmp("craft_deflate32946.tif", &b, &ref, 0);
    pd_buf_free(&b);
    pd_image_free(&ref);
    free(d);
  }
  d = read_file(OUT "m_rgba_none.tif", &n);
  if (d) {
    pd_image ref;
    decode_file(OUT "m_rgba_none.tif", &ref);
    pd_buf b = {0};
    pd_buf_put(&b, d, n);
    tiff_set_short(&b, 338, 0);
    save_and_cmp("craft_extra0.tif", &b, NULL, 0);
    pd_buf_free(&b);
    pd_image_free(&ref);
    free(d);
  }
}

/* OS/2 2.x BMP (64-byte header) from a 40-byte-header BMP3 file. */
static void craft_bmp_os2v2(const char *src, const char *name, long mtol) {
  size_t n;
  uint8_t *d = read_file(src, &n);
  if (!d) return;
  uint32_t off = pd_rd_le32(d + 10);
  pd_buf b = {0};
  pd_buf_put(&b, d, 14 + 40);
  uint8_t z[24] = {0};
  pd_buf_put(&b, z, 24);
  pd_buf_put(&b, d + 54, n - 54);
  put32(b.p + 14, 64);
  put32(b.p + 10, off + 24);
  put32(b.p + 2, (uint32_t)b.n);
  pd_image ref;
  if (!decode_file(src, &ref)) {
    save_and_cmp(name, &b, &ref, mtol);
    pd_image_free(&ref);
  }
  pd_buf_free(&b);
  free(d);
}

/* 32-bit BI_RGB BMP; alpha byte kept or zeroed. */
static void craft_bmp32_rgb(const pd_image *src, int keep_alpha) {
  pd_image a;
  pd_image_convert(src, 4, 8, &a);
  uint32_t w = a.width, h = a.height;
  pd_buf b = {0};
  uint8_t hdr[54] = {'B', 'M'};
  put32(hdr + 2, 54 + w * h * 4);
  put32(hdr + 10, 54);
  put32(hdr + 14, 40);
  put32(hdr + 18, w);
  put32(hdr + 22, h);
  put16(hdr + 26, 1);
  put16(hdr + 28, 32);
  pd_buf_put(&b, hdr, 54);
  for (uint32_t yy = 0; yy < h; yy++)
    for (uint32_t x = 0; x < w; x++) {
      uint8_t *p = a.pixels + ((size_t)(h - 1 - yy) * w + x) * 4;
      uint8_t e[4] = {p[2], p[1], p[0], keep_alpha ? p[3] : 0};
      pd_buf_put(&b, e, 4);
    }
  pd_image exp;
  pd_image_convert(&a, keep_alpha ? 4 : 3, 8, &exp);
  save_and_cmp(keep_alpha ? "craft_32argb.bmp" : "craft_32xrgb.bmp", &b,
               &exp, 0);
  pd_image_free(&exp);
  pd_image_free(&a);
  pd_buf_free(&b);
}

/* TGA type 3 with 16 bpp (gray + alpha), optional RLE. */
static void craft_tga_graya(const pd_image *src, int rle) {
  pd_image g;
  pd_image_convert(src, 2, 8, &g);
  uint32_t w = g.width, h = g.height;
  pd_buf b = {0};
  uint8_t hdr[18] = {0};
  hdr[2] = rle ? 11 : 3;
  put16(hdr + 12, w);
  put16(hdr + 14, h);
  hdr[16] = 16;
  hdr[17] = 0x28;
  pd_buf_put(&b, hdr, 18);
  for (size_t i = 0; i < (size_t)w * h; i++) {
    if (rle) {
      size_t run = 1;
      while (i + run < (size_t)w * h && run < 128 &&
             !memcmp(g.pixels + (i + run) * 2, g.pixels + i * 2, 2))
        run++;
      pd_buf_u8(&b, (uint8_t)(0x80 | (run - 1)));
      pd_buf_put(&b, g.pixels + i * 2, 2);
      i += run - 1;
    } else {
      pd_buf_put(&b, g.pixels + i * 2, 2);
    }
  }
  /* magick misreads 16-bit gray TGA, so only the expected image is used */
  save_and_cmp(rle ? "craft_graya_rle.tga" : "craft_graya.tga", &b, &g, -1);
  pd_image_free(&g);
  pd_buf_free(&b);
}

/* Paletted TGA with a 16-bit index-free colormap of 15/16-bit entries. */
static void craft_tga_cmap16(const pd_image *src) {
  pd_image_info info;
  pd_image a;
  pd_image_convert(src, 4, 8, &a);
  pd_image_analyze(&a, &info);
  if (info.ncolors > 256) {
    pd_image_free(&a);
    return;
  }
  uint32_t w = a.width, h = a.height, nc = (uint32_t)info.ncolors;
  pd_buf b = {0};
  uint8_t hdr[18] = {0};
  hdr[1] = 1;
  hdr[2] = 1;
  put16(hdr + 3, 0);
  put16(hdr + 5, nc);
  hdr[7] = 15;
  put16(hdr + 12, w);
  put16(hdr + 14, h);
  hdr[16] = 8;
  hdr[17] = 0x20;
  pd_buf_put(&b, hdr, 18);
  for (uint32_t k = 0; k < nc; k++) {
    uint32_t c = info.palette[k];
    uint32_t r = (c >> 19) & 31, g = (c >> 11) & 31, bl = (c >> 3) & 31;
    pd_buf_le16(&b, r << 10 | g << 5 | bl);
  }
  pd_image exp;
  pd_image_alloc(&exp, w, h, 3, 8);
  for (size_t i = 0; i < (size_t)w * h; i++) {
    const uint8_t *p = a.pixels + i * 4;
    uint32_t c = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 |
                 (uint32_t)p[1] << 8 | p[2];
    uint32_t k = 0;
    while (k < nc && info.palette[k] != c) k++;
    pd_buf_u8(&b, (uint8_t)k);
    for (int ch = 0; ch < 3; ch++) {
      uint32_t v = (c >> (19 - 8 * ch)) & 31;
      exp.pixels[i * 3 + ch] = (uint8_t)((v * 510 + 31) / 62);
    }
  }
  save_and_cmp("craft_cmap15.tga", &b, &exp, 0);
  pd_image_free(&exp);
  pd_image_free(&a);
  pd_buf_free(&b);
}

static void craft_pam(const char *name, const char *tt, uint32_t depth,
                      uint32_t maxval, const uint8_t *samples, uint32_t w,
                      uint32_t h, const pd_image *expect) {
  pd_buf b = {0};
  char hdr[160];
  int hl = snprintf(hdr, sizeof(hdr),
                    "P7\n# c\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL %u\n"
                    "TUPLTYPE %s\nENDHDR\n",
                    w, h, depth, maxval, tt);
  pd_buf_put(&b, hdr, (size_t)hl);
  pd_buf_put(&b, samples, (size_t)w * h * depth);
  save_and_cmp(name, &b, expect, 0);
  pd_buf_free(&b);
}

static void craft_pams(void) {
  uint32_t w = 23, h = 17;
  uint8_t s[23 * 17 * 5];
  pd_image e;
  pd_image_alloc(&e, w, h, 2, 8);
  for (uint32_t i = 0; i < w * h; i++) {
    s[i * 2] = (uint8_t)((i / 3) & 1);
    s[i * 2 + 1] = (uint8_t)((i / 5) & 1);
    e.pixels[i * 2] = s[i * 2] ? 255 : 0;
    e.pixels[i * 2 + 1] = s[i * 2 + 1] ? 255 : 0;
  }
  craft_pam("craft_bwa.pam", "BLACKANDWHITE_ALPHA", 2, 1, s, w, h, &e);
  pd_image_free(&e);
  pd_image_alloc(&e, w, h, 4, 8);
  for (uint32_t i = 0; i < w * h; i++) {
    uint8_t c = (uint8_t)(i * 7), m = (uint8_t)(i * 13), y = (uint8_t)(i * 3);
    uint8_t k = (uint8_t)(i % 5 * 40), a = (uint8_t)(255 - i % 200);
    uint8_t *p = s + i * 5;
    p[0] = c;
    p[1] = m;
    p[2] = y;
    p[3] = k;
    p[4] = a;
    uint8_t cmy[3] = {c, m, y};
    for (int ch = 0; ch < 3; ch++)
      e.pixels[i * 4 + ch] =
          (uint8_t)(((255 - cmy[ch]) * (255 - k) + 127) / 255);
    e.pixels[i * 4 + 3] = a;
  }
  craft_pam("craft_cmyka.pam", "CMYK_ALPHA", 5, 255, s, w, h, &e);
  pd_image_free(&e);
}

/* ICO whose entry is a PNG written by magick. */
static void craft_ico_png(const char *pam, const char *name) {
  char png[512];
  snprintf(png, sizeof(png), "%s.png", pam);
  if (sh("magick '%s' PNG32:'%s' 2>/dev/null", pam, png)) return;
  size_t n;
  uint8_t *d = read_file(png, &n);
  if (!d) return;
  pd_image ref;
  if (load_pam(pam, &ref)) {
    free(d);
    return;
  }
  pd_buf b = {0};
  uint8_t hdr[22] = {0, 0, 1, 0, 1, 0};
  hdr[6] = (uint8_t)ref.width;
  hdr[7] = (uint8_t)ref.height;
  put16(hdr + 10, 1);
  put16(hdr + 12, 32);
  put32(hdr + 14, (uint32_t)n);
  put32(hdr + 18, 22);
  pd_buf_put(&b, hdr, 22);
  pd_buf_put(&b, d, n);
  save_and_cmp(name, &b, &ref, 0);
  pd_image_free(&ref);
  pd_buf_free(&b);
  free(d);
}

/* ICO with a BMP DIB entry built from a magick BMP file. */
static void craft_ico_from_bmp(const char *bmp, const char *name, int mask) {
  size_t n;
  uint8_t *d = read_file(bmp, &n);
  if (!d) return;
  uint32_t off = pd_rd_le32(d + 10);
  uint32_t w = pd_rd_le32(d + 18), h = pd_rd_le32(d + 22);
  uint32_t bpp = pd_rd_le16(d + 28);
  size_t rb = (((size_t)w * bpp + 31) / 32) * 4;
  size_t mrb = (((size_t)w + 31) / 32) * 4;
  pd_buf dib = {0};
  pd_buf_put(&dib, d + 14, off - 14);
  if (mask >= 0) put32(dib.p + 8, h * 2);
  pd_buf_put(&dib, d + off, rb * h);
  pd_image ref;
  decode_file(bmp, &ref);
  pd_image exp;
  pd_image_convert(&ref, 4, 8, &exp);
  for (uint32_t yy = 0; yy < h && mask >= 0; yy++) {
    uint32_t y = h - 1 - yy;
    size_t base = dib.n;
    pd_buf_grow(&dib, mrb);
    memset(dib.p + base, 0, mrb);
    for (uint32_t x = 0; x < w; x++) {
      int t = mask && ((x / 4 + y / 4) % 3 == 0);
      if (t) {
        dib.p[base + x / 8] |= (uint8_t)(0x80 >> (x % 8));
        exp.pixels[((size_t)y * w + x) * 4 + 3] = 0;
      }
    }
    dib.n += mrb;
  }
  pd_buf ico = {0};
  uint8_t hdr[22] = {0, 0, 1, 0, 1, 0};
  hdr[6] = (uint8_t)w;
  hdr[7] = (uint8_t)h;
  put16(hdr + 10, 1);
  put16(hdr + 12, bpp);
  put32(hdr + 14, (uint32_t)dib.n);
  put32(hdr + 18, 22);
  pd_buf_put(&ico, hdr, 22);
  pd_buf_put(&ico, dib.p, dib.n);
  save_and_cmp(name, &ico, &exp, mask >= 0 ? 0 : -1);
  pd_buf_free(&ico);
  pd_buf_free(&dib);
  pd_image_free(&ref);
  pd_image_free(&exp);
  free(d);
}

/* ---------- synthetic images ---------- */

static uint32_t rng_state = 12345;
static uint32_t rng(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}

static void synth(pd_image *img, uint32_t w, uint32_t h, uint32_t ch,
                  uint32_t depth, int ncolors) {
  pd_image_alloc(img, w, h, ch, depth);
  uint32_t max = depth == 16 ? 65535 : 255;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++)
      for (uint32_t c = 0; c < ch; c++) {
        uint32_t v;
        if (ncolors)
          v = ((x / 5 + y / 3 + c * 2) % (uint32_t)ncolors) * max /
              (uint32_t)(ncolors > 1 ? ncolors - 1 : 1);
        else
          v = (uint32_t)((x * 3 + y * 7 + c * 50) * (max / 255) +
                         (rng() % 17)) % (max + 1);
        if ((ch == 2 || ch == 4) && c == ch - 1 && ncolors)
          v = ((x / 7 + y / 5) % 2) ? max : 0;
        if (depth == 16)
          ((uint16_t *)img->pixels)[((size_t)y * w + x) * ch + c] = (uint16_t)v;
        else
          img->pixels[((size_t)y * w + x) * ch + c] = (uint8_t)v;
      }
}

static void selftest(void) {
  pd_options o = {90, 6, 0, 0, 0, 0, 0, 0};
  const char *lossless[] = {"bmp", "tga", "pnm", "tiff", "qoi"};
  for (int f = 0; f < 5; f++)
    for (uint32_t ch = 1; ch <= 4; ch++)
      for (uint32_t depth = 8; depth <= 16; depth += 8) {
        int fi = fmt_index(lossless[f]);
        int exact16 = !strcmp(lossless[f], "pnm") ||
                      !strcmp(lossless[f], "tiff");
        pd_image img;
        synth(&img, 97, 61, ch, depth, 0);
        pd_buf b = {0};
        int err = fmts[fi].enc(&img, &o, &b);
        pd_image a;
        if (!err) err = fmts[fi].dec(b.p, b.n, &a);
        if (err) {
          check(0, "self %s c%u d%u err=%d", lossless[f], ch, depth, err);
        } else {
          long tol = (depth == 16 && !exact16) ? 128 : 0;
          long d = img_diff(&img, &a, NULL);
          int same_shape = depth != 16 || !exact16 || a.depth == 16;
          check(d >= 0 && d <= tol && same_shape,
                "self %s c%u d%u: %zu bytes maxdiff=%ld out c%u d%u",
                lossless[f], ch, depth, b.n, d, a.channels, a.depth);
          pd_image_free(&a);
        }
        pd_buf_free(&b);
        pd_image_free(&img);
      }
  for (uint32_t ch = 1; ch <= 4; ch++) {
    pd_image img;
    synth(&img, 101, 57, ch, 8, 7);
    pd_buf b = {0};
    int err = pd_gif_encode(&img, &o, &b);
    pd_image a;
    if (!err) err = pd_gif_decode(b.p, b.n, &a);
    if (err) {
      check(0, "self gif palette c%u err=%d", ch, err);
    } else {
      long d = img_diff(&img, &a, NULL);
      check(d == 0, "self gif palette c%u: %zu bytes maxdiff=%ld", ch, b.n, d);
      pd_image_free(&a);
    }
    pd_buf_free(&b);
    pd_image_free(&img);
  }
  {
    pd_image img;
    synth(&img, 300, 10, 4, 8, 0);
    pd_buf b = {0};
    check(pd_ico_encode(&img, &o, &b) == PD_ERR_LIMIT, "ico >256 -> LIMIT");
    pd_buf_free(&b);
    pd_image_free(&img);
  }
  {
    pd_image img;
    synth(&img, 64, 64, 4, 16, 0);
    pd_image_set_icc(&img, (const uint8_t *)"fakeicc-profile-bytes!", 22);
    pd_buf b = {0};
    pd_tiff_encode(&img, &o, &b);
    pd_image a;
    int err = pd_tiff_decode(b.p, b.n, &a);
    check(!err && a.icc_len == 22 && !memcmp(a.icc, img.icc, 22),
          "tiff icc roundtrip");
    if (!err) pd_image_free(&a);
    pd_buf_free(&b);
    o.strip = 1;
    pd_tiff_encode(&img, &o, &b);
    err = pd_tiff_decode(b.p, b.n, &a);
    check(!err && a.icc_len == 0, "tiff icc stripped");
    if (!err) pd_image_free(&a);
    o.strip = 0;
    pd_buf_free(&b);
    pd_image_free(&img);
  }
}

/* ---------- magick suite ---------- */

static void suite(void) {
  const char *S = OUT "src_rgb.pam", *SA = OUT "src_rgba.pam",
             *SG = OUT "src_gray.pam", *S16 = OUT "src_rgb16.pam",
             *SA16 = OUT "src_rgba16.pam", *SG16 = OUT "src_gray16.pam",
             *SP = OUT "src_pal16.pam", *SB = OUT "src_bin.pam",
             *SGA = OUT "src_graya.pam", *SBA = OUT "src_binalpha.pam";
  sh("magick rose: PAM:%s", S);
  sh("magick rose: \\( -size 70x46 gradient: -rotate 90 -resize 70x46! \\) "
     "-alpha off -compose CopyOpacity -composite PAM:%s",
     SA);
  sh("magick rose: -colorspace gray PAM:%s", SG);
  sh("magick rose: -evaluate multiply 0.9973 -depth 16 PAM:%s", S16);
  sh("magick %s -evaluate multiply 0.9973 -depth 16 PAM:%s", SA, SA16);
  sh("magick %s -evaluate multiply 0.9973 -depth 16 PAM:%s", SG, SG16);
  sh("magick rose: +dither -colors 16 PAM:%s", SP);
  sh("magick rose: -colorspace gray -threshold 50%% PAM:%s", SB);
  sh("magick %s -colorspace gray PAM:%s", SA, SGA);
  sh("magick %s -channel A -threshold 50%% +channel PAM:%s", SA, SBA);

  /* BMP */
  mk(S, "BMP3:", "m_rgb24.bmp");
  mk(S, "-type palette BMP3:", "m_pal8.bmp");
  mk(SP, "-type palette BMP3:", "m_pal4.bmp");
  mk(SB, "-type bilevel BMP3:", "m_bw1.bmp");
  mk(S, "-define bmp:format=bmp2 BMP2:", "m_os2.bmp");
  mk(SP, "-type palette BMP2:", "m_os2pal.bmp");
  mk(SA, "BMP:", "m_rgba32_v5.bmp");
  mk(SA, "-define bmp:format=bmp4 BMP:", "m_rgba32_v4.bmp");
  static const int b4444[4] = {4, 4, 4, 4}, b1555[4] = {0, 0, 0, 1};
  mk_ex(S, "-define bmp:subtype=RGB565 BMP:", "m_rgb565.bmp", 257, NULL);
  mk_ex(S, "-define bmp:subtype=RGB555 BMP:", "m_rgb555.bmp", 257, NULL);
  mk_ex(SA, "-define bmp:subtype=ARGB4444 BMP:", "m_argb4444.bmp", 0, b4444);
  mk_ex(SBA, "-define bmp:subtype=ARGB1555 BMP:", "m_argb1555.bmp", 257,
        b1555);
  mk(S, "-type palette -compress RLE BMP3:", "m_rle8.bmp");
  mk(SG, "BMP3:", "m_gray.bmp");
  craft_bmp_topdown(OUT "m_rgb24.bmp");
  mk(S, "-type palette -compress none BMP3:", "m_pal8_raw.bmp");
  craft_bmp_topdown(OUT "m_pal8_raw.bmp");
  craft_bmp_topdown(OUT "m_rgba32_v5.bmp");
  craft_bmp_os2v2(OUT "m_rgb24.bmp", "craft_os2v2_24.bmp", 0);
  /* magick reads OS/2 2.x palettes as 3-byte entries; the spec uses 4 */
  craft_bmp_os2v2(OUT "m_pal8_raw.bmp", "craft_os2v2_8.bmp", -1);
  {
    pd_image a;
    if (!load_pam(SA, &a)) {
      craft_bmp32_rgb(&a, 1);
      craft_bmp32_rgb(&a, 0);
      pd_image_free(&a);
    }
    if (!load_pam(SGA, &a)) {
      craft_tga_graya(&a, 0);
      craft_tga_graya(&a, 1);
      pd_image_free(&a);
    }
  }
  {
    pd_image p4;
    sh("magick rose: +dither -colors 4 PAM:" OUT "src_pal4c.pam");
    if (!load_pam(OUT "src_pal4c.pam", &p4)) {
      craft_bmp_pal(&p4, 2, 0);
      craft_bmp_pal(&p4, 4, 1);
      pd_image_free(&p4);
    }
    if (!load_pam(SP, &p4)) {
      craft_bmp_pal(&p4, 4, 1);
      craft_bmp_pal(&p4, 4, 0);
      pd_image_free(&p4);
    }
  }

  /* TGA */
  mk(S, "TGA:", "m_rgb.tga");
  mk(SA, "TGA:", "m_rgba.tga");
  mk(SG, "TGA:", "m_gray.tga");
  mk(SP, "-type palette TGA:", "m_pal.tga");
  mk(S, "-compress RLE TGA:", "m_rgb_rle.tga");
  mk(SA, "-compress RLE TGA:", "m_rgba_rle.tga");
  mk(SG, "-compress RLE TGA:", "m_gray_rle.tga");
  mk(SP, "-type palette -compress RLE TGA:", "m_pal_rle.tga");
  craft_tga_topleft(OUT "m_rgb.tga");
  craft_tga_topleft(OUT "m_rgba.tga");
  craft_tga_topleft(OUT "m_pal.tga");
  {
    pd_image a;
    if (!load_pam(SBA, &a)) {
      craft_tga16(&a, 0, 0);
      craft_tga16(&a, 1, 0);
      craft_tga16(&a, 1, 0x20);
      craft_tga16(&a, 0, 0x30);
      craft_tga_cmap16(&a);
      pd_image_free(&a);
    }
  }

  /* PNM */
  mk(SB, "PBM:", "m_p4.pbm");
  mk(SB, "-compress none PBM:", "m_p1.pbm");
  mk(SG, "PGM:", "m_p5.pgm");
  mk(SG, "-compress none PGM:", "m_p2.pgm");
  mk(S, "PPM:", "m_p6.ppm");
  mk(S, "-compress none PPM:", "m_p3.ppm");
  mk(SG16, "PGM:", "m_p5_16.pgm");
  mk(S16, "PPM:", "m_p6_16.ppm");
  mk(S16, "-compress none PPM:", "m_p3_16.ppm");
  mk(SG, "-depth 12 PGM:", "m_p5_12.pgm");
  mk(S, "-depth 4 PPM:", "m_p6_4.ppm");
  mk(SG, "PAM:", "m_gray.pam");
  mk(SGA, "PAM:", "m_graya.pam");
  mk(S, "PAM:", "m_rgb.pam");
  mk(SA, "PAM:", "m_rgba.pam");
  mk(SA16, "PAM:", "m_rgba16.pam");
  mk(SB, "-type bilevel PAM:", "m_bw.pam");
  mk(S, "-colorspace cmyk PAM:", "m_cmyk.pam");
  craft_pams();
  {
    pd_image a;
    if (!load_pam(S16, &a)) {
      craft_pnm_maxval(&a, 1000, 1);
      craft_pnm_maxval(&a, 1000, 0);
      craft_pnm_maxval(&a, 100, 0);
      craft_pnm_maxval(&a, 4095, 0);
      craft_pnm_maxval(&a, 4095, 1);
      craft_pnm_maxval(&a, 7, 0);
      craft_pnm_maxval(&a, 65535, 1);
      pd_image_free(&a);
    }
    if (!load_pam(SG16, &a)) {
      craft_pnm_maxval(&a, 300, 0);
      craft_pnm_maxval(&a, 31, 1);
      pd_image_free(&a);
    }
  }

  /* QOI */
  mk(S, "QOI:", "m_rgb.qoi");
  mk(SA, "QOI:", "m_rgba.qoi");

  /* GIF */
  mk(S, "GIF:", "m_photo.gif");
  mk(S, "-interlace GIF GIF:", "m_interlace.gif");
  mk(SP, "GIF:", "m_pal16.gif");
  mk(SG, "GIF:", "m_gray.gif");
  mk(SBA, "GIF:", "m_transp.gif");
  mk(SB, "GIF:", "m_bw.gif");
  mk(SBA, "-interlace GIF GIF:", "m_transp_il.gif");
  sh("magick -size 90x60 xc:none \\( %s -resize 40x30! -repage +20+10 \\) "
     "-layers flatten -alpha set GIF:" OUT "m_offset_src.gif",
     SBA);
  sh("magick -dispose none -size 90x60 xc:none -alpha set \\( %s -resize 40x30! "
     "-repage +20+10 \\) -delete 0 -set page 90x60+20+10 GIF:" OUT
     "m_offset.gif",
     SBA);
  cmp_magick_ex(OUT "m_offset.gif", "[0]", "-coalesce", 0, NULL);
  sh("magick %s \\( %s -negate \\) \\( %s -flip \\) -loop 0 -set delay 7 "
     "GIF:" OUT "m_anim_lct.gif",
     S, SP, SBA);
  cmp_magick(OUT "m_anim_lct.gif", "[0]", 0);

  /* TIFF */
  const char *tvars[][2] = {
      {"-compress None", "none"},
      {"-compress LZW -define tiff:predictor=1", "lzw"},
      {"-compress Zip -define tiff:predictor=1", "zip"},
      {"-compress RLE", "packbits"},
      {"-compress LZW -define tiff:predictor=2", "lzw_pred"},
      {"-compress Zip -define tiff:predictor=2", "zip_pred"},
      {"-compress LZW -define tiff:endian=msb", "lzw_be"},
      {"-compress Zip -define tiff:predictor=2 -define tiff:endian=msb",
       "zip_pred_be"},
      {"-compress LZW -interlace Plane", "lzw_planar"},
      {"-compress Zip -define tiff:tile-geometry=32x16", "zip_tiles"},
      {"-compress None -define tiff:tile-geometry=16x16 -interlace Plane",
       "tiles_planar"},
      {"-compress LZW -define tiff:rows-per-strip=7", "lzw_rps7"},
  };
  const char *tsrc[][2] = {{S, "rgb"},     {SA, "rgba"},   {SG, "gray"},
                           {S16, "rgb16"}, {SA16, "rgba16"},
                           {SG16, "gray16"}, {SGA, "graya"}};
  for (size_t v = 0; v < sizeof(tvars) / sizeof(tvars[0]); v++)
    for (size_t s = 0; s < sizeof(tsrc) / sizeof(tsrc[0]); s++) {
      char name[128], opts[256];
      snprintf(name, sizeof(name), "m_%s_%s.tif", tsrc[s][1], tvars[v][1]);
      snprintf(opts, sizeof(opts), "%s TIFF:", tvars[v][0]);
      mk(tsrc[s][0], opts, name);
    }
  mk(SP, "-type palette -compress LZW TIFF:", "m_pal_lzw.tif");
  mk(SP, "-type palette -compress None -depth 4 TIFF:", "m_pal4.tif");
  mk(SB, "-type bilevel -depth 1 -compress None TIFF:", "m_bw.tif");
  mk(SB, "-type bilevel -depth 1 -compress RLE TIFF:", "m_bw_pb.tif");
  mk(SB, "-type bilevel -depth 1 -compress LZW TIFF:", "m_bw_lzw.tif");
  mk(SB, "-type bilevel -depth 1 -compress Zip TIFF:", "m_bw_zip.tif");
  mk(S, "-crop 61x46+0+0 +repage -type bilevel -depth 1 -compress None TIFF:",
     "m_bw_odd.tif");
  mk(SG, "-define tiff:fill-order=lsb -depth 1 -compress None TIFF:",
     "m_bw_lsbfill.tif");
  mk(SG, "-define quantum:polarity=min-is-white -compress LZW TIFF:",
     "m_miniswhite.tif");
  mk(SB,
     "-type bilevel -depth 1 -define quantum:polarity=min-is-white "
     "-compress None TIFF:",
     "m_bw_miniswhite.tif");
  mk(SA, "-define tiff:alpha=associated -compress LZW TIFF:", "m_assoc.tif");
  mk(SA, "-define tiff:alpha=unassociated -compress Zip TIFF:", "m_unassoc.tif");
  /* magick un-premultiplies in floating point: allow 1/65535 */
  mk_ex(SA16, "-define tiff:alpha=associated -compress Zip TIFF:",
        "m_assoc16.tif", 1, NULL);
  mk(SGA, "-define tiff:alpha=associated -compress LZW TIFF:",
     "m_assoc_gray.tif");
  mk(SG, "-depth 4 -compress None TIFF:", "m_gray4.tif");
  craft_tiff_oldlzw();
  craft_tiff_variants();
  {
    static const char icc[] = OUT "fake.icc";
    uint8_t prof[132] = {0};
    put32(prof, 0);
    prof[0] = 0;
    prof[1] = 0;
    prof[2] = 0;
    prof[3] = 132;
    memcpy(prof + 12, "mntr", 4);
    memcpy(prof + 16, "RGB ", 4);
    memcpy(prof + 20, "XYZ ", 4);
    memcpy(prof + 36, "acsp", 4);
    prof[8] = 2;
    prof[9] = 0x10;
    write_file(icc, prof, sizeof(prof));
    pd_image a;
    if (!load_pam(S, &a)) {
      pd_image_set_icc(&a, prof, sizeof(prof));
      pd_options o = {90, 6, 0, 0, 0, 0, 0, 0};
      pd_buf b = {0};
      pd_tiff_encode(&a, &o, &b);
      write_file(OUT "enc_icc.tif", b.p, b.n);
      pd_buf_free(&b);
      int r = sh("magick " OUT "enc_icc.tif ICC:" OUT "enc_icc.out.icc "
                 "2>/dev/null");
      size_t n = 0;
      uint8_t *got = read_file(OUT "enc_icc.out.icc", &n);
      check(!r && got && n == sizeof(prof) && !memcmp(got, prof, n),
            "magick extracts pied TIFF ICC (%zu bytes)", n);
      free(got);
      pd_image_free(&a);
    }
  }

  /* ICO */
  sh("magick %s -resize 48x48! PAM:" OUT "src_ico48.pam", SA);
  mk(OUT "src_ico48.pam", "ICO:", "m_rgba48.ico");
  sh("magick %s -resize 256x256! PAM:" OUT "src_ico256.pam", SA);
  mk(OUT "src_ico256.pam", "ICO:", "m_rgba256_png.ico");
  sh("magick %s -define icon:auto-resize=64,32,16 ICO:" OUT "m_multi.ico", SA);
  cmp_magick(OUT "m_multi.ico", "[0]", 0);
  sh("magick %s -resize 32x24! -type palette -compress none BMP3:" OUT "ico_src8.bmp", S);
  craft_ico_from_bmp(OUT "ico_src8.bmp", "craft_pal8.ico", 1);
  sh("magick %s -resize 32x24! BMP3:" OUT "ico_src24.bmp", S);
  craft_ico_from_bmp(OUT "ico_src24.bmp", "craft_rgb24.ico", 1);
  sh("magick %s -resize 30x20! -type palette -compress none BMP3:" OUT "ico_src4.bmp", SP);
  craft_ico_from_bmp(OUT "ico_src4.bmp", "craft_pal4.ico", 1);
  sh("magick %s -resize 33x21! -type bilevel BMP3:" OUT "ico_src1.bmp", SB);
  craft_ico_from_bmp(OUT "ico_src1.bmp", "craft_bw1.ico", 1);
  craft_ico_from_bmp(OUT "ico_src24.bmp", "craft_nomask24.ico", -1);
  craft_ico_png(OUT "src_ico48.pam", "craft_png48.ico");
  craft_ico_png(OUT "src_ico256.pam", "craft_png256.ico");

  /* pied encoders read back by magick */
  pd_options o = {90, 6, 0, 0, 0, 0, 0, 0};
  const char *srcs[][2] = {{S, "rgb"},       {SA, "rgba"},  {SG, "gray"},
                           {SGA, "graya"},   {S16, "rgb16"}, {SA16, "rgba16"},
                           {SG16, "gray16"}, {SP, "pal16"}, {SBA, "binalpha"}};
  for (size_t s = 0; s < sizeof(srcs) / sizeof(srcs[0]); s++) {
    pd_image a, a8;
    if (load_pam(srcs[s][0], &a)) continue;
    pd_image_convert(&a, a.channels, 8, &a8);
    int d16 = a.depth == 16;
    enc_check("pnm", &a, srcs[s][1], 0, &o);
    enc_check("tiff", &a, srcs[s][1], 0, &o);
    enc_check("bmp", d16 ? &a8 : &a, srcs[s][1], 0, &o);
    enc_check("tga", d16 ? &a8 : &a, srcs[s][1], 0, &o);
    enc_check("qoi", d16 ? &a8 : &a, srcs[s][1], 0, &o);
    pd_image_info info;
    pd_image_analyze(&a8, &info);
    int exact = info.ncolors <= 256 && (!info.has_alpha || info.binary_alpha);
    if (exact) enc_check("gif", &a8, srcs[s][1], 0, &o);
    pd_image_free(&a);
    pd_image_free(&a8);
  }
  {
    pd_image a;
    if (!load_pam(OUT "src_ico48.pam", &a)) {
      enc_check("ico", &a, "rgba48", 0, &o);
      pd_image_free(&a);
    }
    if (!load_pam(OUT "src_ico256.pam", &a)) {
      enc_check("ico", &a, "rgba256", 0, &o);
      pd_image_free(&a);
    }
  }
}

/* ---------- GIF quantizer quality ---------- */

static void gif_quality(const char *src) {
  pd_image a;
  if (load_pam(src, &a)) return;
  int qs[3] = {30, 90, 100};
  for (int i = 0; i < 3; i++) {
    pd_options o = {qs[i], 6, 0, 0, 0, 0, 0, 0};
    pd_buf b = {0};
    pd_gif_encode(&a, &o, &b);
    pd_image d;
    if (!pd_gif_decode(b.p, b.n, &d)) {
      printf("INFO gif quantize %s q%d: %zu bytes psnr=%.2f dB\n", src, qs[i],
             b.n, img_psnr(&a, &d));
      pd_image_free(&d);
    }
    char path[512];
    snprintf(path, sizeof(path), "%s.q%d.gif", src, qs[i]);
    write_file(path, b.p, b.n);
    pd_buf_free(&b);
  }
  sh("magick '%s' -colors 256 GIF:'%s.magick.gif'", src, src);
  pd_image m;
  char path[512];
  snprintf(path, sizeof(path), "%s.magick.gif", src);
  size_t n = 0;
  uint8_t *d = read_file(path, &n);
  if (d && !pd_gif_decode(d, n, &m)) {
    printf("INFO gif magick -colors 256 %s: %zu bytes psnr=%.2f dB\n", src, n,
           img_psnr(&a, &m));
    pd_image_free(&m);
  }
  free(d);
  pd_image_free(&a);
}

/* ---------- GIF optimizer ---------- */

static void gifopt(const char *path, int strip) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d) return;
  pd_options o = {90, 6, 0, 0, strip, 0, 0, 0};
  pd_buf b = {0};
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  int err = pd_gif_optimize(d, n, &o, &b);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  if (err) {
    check(0, "gifopt %s err=%d", path, err);
    free(d);
    return;
  }
  char opath[512];
  snprintf(opath, sizeof(opath), "%s.opt%s.gif", path, strip ? "s" : "");
  write_file(opath, b.p, b.n);
  int r = sh("magick '%s' -coalesce RGBA:'%s.a.rgba' 2>/dev/null && "
             "magick '%s' -coalesce RGBA:'%s.b.rgba' 2>/dev/null && "
             "cmp -s '%s.a.rgba' '%s.b.rgba' && "
             "[ \"$(magick identify -verbose '%s' | grep -E "
             "'Iterations|Delay|Dispose|Page geometry')\" = "
             "\"$(magick identify -verbose '%s' | grep -E "
             "'Iterations|Delay|Dispose|Page geometry')\" ]",
             path, opath, opath, opath, opath, opath, path, opath);
  pd_image x, y;
  int same0 = 0;
  if (!pd_gif_decode(d, n, &x)) {
    if (!pd_gif_decode(b.p, b.n, &y)) {
      same0 = img_diff(&x, &y, NULL) == 0;
      pd_image_free(&y);
    }
    pd_image_free(&x);
  }
  check(r == 0 && same0 && b.n <= n,
        "gifopt%s %s: %zu -> %zu bytes (%.2f%%) %.1f ms, frames identical",
        strip ? " strip" : "", path, n, b.n,
        100.0 * ((double)b.n - (double)n) / (double)n, ms);
  pd_buf_free(&b);
  free(d);
}

/* GIF with uncompressed-style LZW: literal codes, clear before width grows,
 * plus a comment and an unknown application extension. */
static void craft_gif_literal(const char *pam, const char *out) {
  pd_image img, rgba;
  if (load_pam(pam, &img)) return;
  pd_image_convert(&img, 4, 8, &rgba);
  pd_image_info info;
  pd_image_analyze(&rgba, &info);
  if (info.ncolors > 256) {
    pd_image_free(&img);
    pd_image_free(&rgba);
    return;
  }
  int bits = 1;
  while ((1 << bits) < info.ncolors) bits++;
  int mcs = bits < 2 ? 2 : bits;
  uint32_t clear = 1u << mcs, w = img.width, h = img.height;
  pd_buf b = {0};
  pd_buf_put(&b, "GIF89a", 6);
  pd_buf_le16(&b, w);
  pd_buf_le16(&b, h);
  pd_buf_u8(&b, (uint8_t)(0xf0 | (mcs - 1)));
  pd_buf_u8(&b, 0);
  pd_buf_u8(&b, 0);
  for (uint32_t i = 0; i < clear; i++) {
    uint32_t c = (int)i < info.ncolors ? info.palette[i] : 0;
    uint8_t e[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
    pd_buf_put(&b, e, 3);
  }
  static const uint8_t ext[] = {0x21, 0xfe, 5, 'h', 'e', 'l', 'l', 'o', 0,
                                0x21, 0xff, 11, 'X', 'M', 'P', ' ', 'D',
                                'a', 't', 'a', 'X', 'M', 'P', 3, 1, 2, 3, 0};
  pd_buf_put(&b, ext, sizeof(ext));
  uint8_t desc[10] = {0x2c, 0, 0, 0, 0, (uint8_t)w, (uint8_t)(w >> 8),
                      (uint8_t)h, (uint8_t)(h >> 8), 0};
  pd_buf_put(&b, desc, 10);
  pd_buf_u8(&b, (uint8_t)mcs);
  pd_buf raw = {0};
  uint64_t acc = 0;
  uint32_t nb = 0, width = (uint32_t)mcs + 1, k = 0;
#define PUT(c)                                                                \
  do {                                                                        \
    acc |= (uint64_t)(c) << nb;                                               \
    nb += width;                                                              \
    while (nb >= 8) {                                                         \
      pd_buf_u8(&raw, (uint8_t)acc);                                          \
      acc >>= 8;                                                              \
      nb -= 8;                                                                \
    }                                                                         \
  } while (0)
  for (size_t i = 0; i < (size_t)w * h; i++) {
    if (k % (clear - 2) == 0) PUT(clear);
    k++;
    const uint8_t *p = rgba.pixels + i * 4;
    uint32_t c = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 |
                 (uint32_t)p[1] << 8 | p[2];
    uint32_t ix = 0;
    while ((int)ix < info.ncolors && info.palette[ix] != c) ix++;
    PUT(ix);
  }
  PUT(clear + 1);
  if (nb) pd_buf_u8(&raw, (uint8_t)acc);
#undef PUT
  for (size_t i = 0; i < raw.n; i += 255) {
    size_t m = raw.n - i < 255 ? raw.n - i : 255;
    pd_buf_u8(&b, (uint8_t)m);
    pd_buf_put(&b, raw.p + i, m);
  }
  pd_buf_u8(&b, 0);
  pd_buf_u8(&b, 0x3b);
  write_file(out, b.p, b.n);
  pd_buf_free(&b);
  pd_buf_free(&raw);
  pd_image_free(&img);
  pd_image_free(&rgba);
}

static void gifopt_suite(void) {
  craft_gif_literal(OUT "src_pal16.pam", OUT "o_literal16.gif");
  sh("magick -seed 5 -size 200x150 plasma:fractal +dither -colors 200 "
     "PAM:" OUT "src_plasma200.pam");
  craft_gif_literal(OUT "src_plasma200.pam", OUT "o_literal200.gif");
  const char *S = OUT "src_rgb.pam", *SP = OUT "src_pal16.pam",
             *SBA = OUT "src_binalpha.pam";
  sh("magick %s \\( %s -negate \\) \\( %s -flip \\) -loop 0 -set delay 7 "
     "GIF:" OUT "o_anim_lct.gif",
     S, SP, SBA);
  sh("magick rose: -resize 400%% \\( +clone -rotate 3 -resize 280x184! \\) "
     "\\( +clone -rotate 6 -resize 280x184! \\) -loop 3 -set delay 12 "
     "-set dispose background -layers optimize GIF:" OUT "o_anim_opt.gif");
  sh("magick rose: -resize 600%% -set comment 'hello world' "
     "-interlace GIF GIF:" OUT "o_big_il.gif");
  sh("magick -seed 3 -size 320x240 plasma:fractal +dither -colors 64 "
     "GIF:" OUT "o_plasma64.gif");
  sh("magick -size 320x240 gradient:red-blue -colors 32 GIF:" OUT
     "o_grad.gif");
  sh("magick logo: GIF:" OUT "o_logo.gif");
  sh("magick -delay 5 -dispose previous -size 100x100 xc:white "
     "\\( -size 30x30 xc:red -repage +10+10 \\) "
     "\\( -size 30x30 xc:blue -repage +50+40 \\) -loop 0 GIF:" OUT
     "o_dispose.gif");
  const char *files[] = {"o_anim_lct.gif", "o_anim_opt.gif", "o_big_il.gif",
                         "o_plasma64.gif", "o_grad.gif",     "o_logo.gif",
                         "o_dispose.gif",  "m_photo.gif",    "m_transp.gif",
                         "o_literal16.gif", "o_literal200.gif"};
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
    char p[256];
    snprintf(p, sizeof(p), OUT "%s", files[i]);
    gifopt(p, 0);
    gifopt(p, 1);
  }
}

/* ---------- fuzz ---------- */

static void fuzz_one(const char *path, int iters) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d || !n) {
    free(d);
    return;
  }
  int fi = sniff(d, n);
  uint8_t *m = (uint8_t *)malloc(n + 16);
  int ok = 0;
  for (int it = 0; it < iters; it++) {
    size_t len = n;
    memcpy(m, d, n);
    uint32_t mode = rng() % 6;
    if (mode == 0) {
      len = rng() % n;
    } else if (mode >= 4) {
      static const uint32_t vals[] = {0,          1,          0x7f,
                                      0x80,       0xff,       0x100,
                                      0x7fff,     0xffff,     0x10000,
                                      0x7fffffff, 0xffffffff, 0x1000};
      int k = 1 + (int)(rng() % 3);
      while (k--) {
        size_t pos = rng() % n;
        if (mode == 5 && n > 256) pos = n - 1 - rng() % 256;
        uint32_t v = vals[rng() % (sizeof(vals) / sizeof(vals[0]))];
        int wbytes = 1 << (rng() % 3);
        for (int b = 0; b < wbytes && pos + (size_t)b < n; b++)
          m[pos + (size_t)b] =
              (uint8_t)((rng() & 1) ? v >> (8 * b) : v >> (8 * (wbytes - 1 - b)));
      }
    } else {
      int flips = 1 + (int)(rng() % 8);
      for (int k = 0; k < flips; k++) {
        size_t pos = rng() % (n < 64 || (rng() & 1) ? n : 64);
        m[pos] = mode == 1 ? (uint8_t)rng() : (uint8_t)(m[pos] ^ (1u << (rng() % 8)));
      }
      if (mode == 3) len = n - rng() % (n / 4 + 1);
    }
    pd_image img;
    if (!fmts[fi].dec(m, len, &img)) {
      ok++;
      pd_image_free(&img);
    }
    if (fi == fmt_index("gif") && (it & 3) == 0) {
      pd_buf b = {0};
      pd_options o = {90, 2, 1, 0, it & 8 ? 1 : 0, 0, 0, 0};
      if (!pd_gif_optimize(m, len, &o, &b)) {
        pd_image x;
        if (!pd_gif_decode(b.p, b.n, &x)) pd_image_free(&x);
      }
      pd_buf_free(&b);
    }
  }
  printf("FUZZ %s: %d iterations, %d decoded ok\n", path, iters, ok);
  free(m);
  free(d);
}

static int run_fuzz(int iters, int argc, char **argv) {
  const char *seed = getenv("FUZZ_SEED");
  if (seed && atoi(seed)) rng_state = (uint32_t)atoi(seed);
  for (int i = 0; i < argc; i++) fuzz_one(argv[i], iters);
  return 0;
}

static double now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void bench(const char *path, int reps) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d) return;
  int fi = sniff(d, n);
  pd_image img;
  double t0 = now_ms();
  for (int i = 0; i < reps; i++) {
    if (fmts[fi].dec(d, n, &img)) {
      printf("%s: decode failed\n", path);
      free(d);
      return;
    }
    if (i + 1 < reps) pd_image_free(&img);
  }
  double dt = (now_ms() - t0) / reps;
  double mp = (double)img.width * img.height / 1e6;
  printf("BENCH %s decode %ux%u: %.2f ms (%.0f MP/s)\n", path, img.width,
         img.height, dt, mp / (dt / 1e3));
  pd_options o = {90, 6, 0, 0, 0, 0, 0, 0};
  pd_buf b = {0};
  t0 = now_ms();
  for (int i = 0; i < reps; i++) {
    b.n = 0;
    fmts[fi].enc(&img, &o, &b);
  }
  dt = (now_ms() - t0) / reps;
  printf("BENCH %s encode: %.2f ms (%.0f MP/s) %zu bytes (input %zu)\n", path,
         dt, mp / (dt / 1e3), b.n, n);
  pd_buf_free(&b);
  pd_image_free(&img);
  free(d);
}

int main(int argc, char **argv) {
  if (argc >= 4 && !strcmp(argv[1], "bench")) {
    for (int i = 3; i < argc; i++) bench(argv[i], atoi(argv[2]));
    return 0;
  }
  if (argc >= 2 && !strcmp(argv[1], "fuzz") && argc >= 4)
    return run_fuzz(atoi(argv[2]), argc - 3, argv + 3);
  if (argc >= 3 && !strcmp(argv[1], "decode")) {
    pd_image img;
    int err = decode_file(argv[2], &img);
    printf("%s: err=%d %ux%u c%u d%u\n", argv[2], err, img.width, img.height,
           img.channels, img.depth);
    if (!err && argc >= 4) {
      pd_buf b = {0};
      pd_pnm_encode(&img, NULL, &b);
      write_file(argv[3], b.p, b.n);
      pd_buf_free(&b);
    }
    if (!err) pd_image_free(&img);
    return err != 0;
  }
  if (argc >= 3 && !strcmp(argv[1], "gifopt")) {
    for (int i = 2; i < argc; i++) gifopt(argv[i], 0);
    return g_fail != 0;
  }
  sh("mkdir -p " OUT);
  int all = argc < 2;
  if (all || !strcmp(argv[1], "self")) selftest();
  if (all || !strcmp(argv[1], "suite")) suite();
  if (all || !strcmp(argv[1], "gifq")) {
    sh("magick rose: -resize 300%% PAM:" OUT "q_rose.pam");
    sh("magick -seed 7 -size 256x256 plasma:fractal PAM:" OUT "q_plasma.pam");
    gif_quality(OUT "q_rose.pam");
    gif_quality(OUT "q_plasma.pam");
  }
  if (all || !strcmp(argv[1], "gifopt")) gifopt_suite();
  printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail != 0;
}

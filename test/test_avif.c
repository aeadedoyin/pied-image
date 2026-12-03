/* AVIF encoder tests: pied's decoder, dav1d, ffmpeg and libheif as oracles.
 * Run from the repo root; scratch files go to test/out/avif. */
#include "av1.h"
#include "internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_pass, g_fail, g_have_dav1d, g_have_ffmpeg, g_have_heif;
static const char *g_dir = "test/out/avif";

static void check(int ok, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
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
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *p = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1);
  if (p && sz > 0 && fread(p, 1, (size_t)sz, f) != (size_t)sz) {
    free(p);
    p = NULL;
  }
  fclose(f);
  *n = sz > 0 ? (size_t)sz : 0;
  return p;
}

static int write_file(const char *path, const void *p, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f)
    return -1;
  size_t w = fwrite(p, 1, n, f);
  fclose(f);
  return w == n ? 0 : -1;
}

static int run(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int run(const char *fmt, ...) {
  char cmd[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(cmd, sizeof(cmd), fmt, ap);
  va_end(ap);
  return system(cmd);
}

static uint32_t g_seed = 12345;
static uint32_t rnd(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return g_seed >> 8;
}

/* smooth gradients, a few hard edges and mild noise, like a photo */
static void synth(pd_image *img, uint32_t w, uint32_t h, int ch, int depth,
                  int kind) {
  pd_image_alloc(img, w, h, (uint32_t)ch, (uint32_t)depth);
  int mx = depth == 16 ? 65535 : 255;
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++)
      for (int c = 0; c < ch; c++) {
        double v;
        if (c == 3 || (ch == 2 && c == 1)) {
          v = (x * 7 + y * 3) % 97 < 80 ? 1.0 : (x % 13) / 13.0;
        } else if (kind == 1 || kind == 4) {
          int k = ((x / 9) + (y / 7) * 3 + c) % 5;
          v = k * 0.22 + 0.05;
          if (kind == 4 && x >= w / 2)
            v += ((x + 2 * y) % 5) * 0.004;
        } else if (kind == 3) {
          double e = (rnd() % 3) / 4095.0;
          v = (rnd() & 1) ? 1.0 - e : e;
        } else {
          double g = 0.5 + 0.4 * sin(x * 0.031 + c) * cos(y * 0.023 - c);
          if (((x / 37) + (y / 29)) % 4 == 0)
            g = 1.0 - g * 0.6;
          g += ((int)(rnd() % 1001) - 500) * (kind == 2 ? 0.0004 : 0.00004);
          v = g;
        }
        if (ch < 3 && c == 0 && kind == 0)
          v = 0.3 + 0.6 * ((x + y) % 200) / 200.0;
        int iv = (int)(v * mx + 0.5);
        iv = iv < 0 ? 0 : iv > mx ? mx : iv;
        size_t o = ((size_t)y * w + x) * (size_t)ch + (size_t)c;
        if (depth == 16)
          ((uint16_t *)img->pixels)[o] = (uint16_t)iv;
        else
          img->pixels[o] = (uint8_t)iv;
      }
}

/* ---- a small reader for the boxes the encoder writes ---- */

typedef struct {
  uint32_t id, type;
  int method, hidden;
  size_t off, len;
  uint8_t props[16];
  int nprops;
} titem_t;

typedef struct {
  const uint8_t *d;
  size_t n;
  titem_t it[600];
  int nit;
  uint32_t primary;
  const uint8_t *idat;
  size_t idat_n;
  struct {
    uint32_t type;
    const uint8_t *p;
    size_t n;
  } prop[200];
  int nprop;
  struct {
    uint32_t type, from, to[520];
    int nto;
  } ref[8];
  int nref;
} tfile_t;

#define FCC(a, b, c, d)                                                        \
  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))

static titem_t *t_item(const tfile_t *f, uint32_t id) {
  for (int i = 0; i < f->nit; i++)
    if (f->it[i].id == id)
      return (titem_t *)&f->it[i];
  return NULL;
}

static int t_parse_meta(tfile_t *f, const uint8_t *p, size_t n) {
  size_t pos = 4;
  while (pos + 8 <= n) {
    uint32_t sz = pd_rd_be32(p + pos), ty = pd_rd_be32(p + pos + 4);
    if (sz < 8 || pos + sz > n)
      return -1;
    const uint8_t *b = p + pos + 8;
    size_t bn = sz - 8;
    if (ty == FCC('p', 'i', 't', 'm')) {
      f->primary = pd_rd_be16(b + 4);
    } else if (ty == FCC('i', 'i', 'n', 'f')) {
      size_t q = 6;
      int cnt = (int)pd_rd_be16(b + 4);
      for (int i = 0; i < cnt && q + 8 <= bn; i++) {
        uint32_t isz = pd_rd_be32(b + q);
        const uint8_t *e = b + q + 8;
        titem_t *it = t_item(f, pd_rd_be16(e + 4));
        if (!it) {
          it = &f->it[f->nit++];
          memset(it, 0, sizeof(*it));
          it->id = pd_rd_be16(e + 4);
        }
        it->hidden = e[3] & 1;
        it->type = pd_rd_be32(e + 8);
        q += isz;
      }
    } else if (ty == FCC('i', 'l', 'o', 'c')) {
      int v = b[0];
      if (b[4] != 0x44 || b[5] != 0)
        return -1;
      int cnt = (int)pd_rd_be16(b + 6);
      size_t q = 8;
      for (int i = 0; i < cnt; i++) {
        uint32_t id = pd_rd_be16(b + q);
        q += 2;
        int m = 0;
        if (v == 1) {
          m = (int)pd_rd_be16(b + q) & 15;
          q += 2;
        }
        q += 2;
        if (pd_rd_be16(b + q) != 1)
          return -1;
        q += 2;
        titem_t *it = t_item(f, id);
        if (!it) {
          it = &f->it[f->nit++];
          memset(it, 0, sizeof(*it));
          it->id = id;
        }
        it->method = m;
        it->off = pd_rd_be32(b + q);
        it->len = pd_rd_be32(b + q + 4);
        q += 8;
      }
    } else if (ty == FCC('i', 'r', 'e', 'f')) {
      size_t q = 4;
      while (q + 8 <= bn && f->nref < 8) {
        uint32_t rs = pd_rd_be32(b + q);
        const uint8_t *r = b + q + 8;
        f->ref[f->nref].type = pd_rd_be32(b + q + 4);
        f->ref[f->nref].from = pd_rd_be16(r);
        int k = (int)pd_rd_be16(r + 2);
        f->ref[f->nref].nto = k;
        for (int j = 0; j < k && j < 520; j++)
          f->ref[f->nref].to[j] = pd_rd_be16(r + 4 + 2 * j);
        f->nref++;
        q += rs;
      }
    } else if (ty == FCC('i', 'p', 'r', 'p')) {
      size_t q = 0;
      while (q + 8 <= bn) {
        uint32_t cs = pd_rd_be32(b + q), ct = pd_rd_be32(b + q + 4);
        const uint8_t *c = b + q + 8;
        if (ct == FCC('i', 'p', 'c', 'o')) {
          size_t k = 0;
          while (k + 8 <= cs - 8 && f->nprop < 200) {
            uint32_t ps = pd_rd_be32(c + k);
            f->prop[f->nprop].type = pd_rd_be32(c + k + 4);
            f->prop[f->nprop].p = c + k + 8;
            f->prop[f->nprop].n = ps - 8;
            f->nprop++;
            k += ps;
          }
        } else if (ct == FCC('i', 'p', 'm', 'a')) {
          uint32_t cnt = pd_rd_be32(c + 4);
          size_t k = 8;
          for (uint32_t i = 0; i < cnt; i++) {
            titem_t *it = t_item(f, pd_rd_be16(c + k));
            int na = c[k + 2];
            k += 3;
            for (int j = 0; j < na; j++) {
              if (it && it->nprops < 16)
                it->props[it->nprops++] = c[k + (size_t)j];
            }
            k += (size_t)na;
          }
        }
        q += cs;
      }
    } else if (ty == FCC('i', 'd', 'a', 't')) {
      f->idat = b;
      f->idat_n = bn;
    }
    pos += sz;
  }
  return 0;
}

static int t_parse(tfile_t *f, const uint8_t *d, size_t n) {
  memset(f, 0, sizeof(*f));
  f->d = d;
  f->n = n;
  size_t pos = 0;
  while (pos + 8 <= n) {
    uint32_t sz = pd_rd_be32(d + pos), ty = pd_rd_be32(d + pos + 4);
    if (sz < 8 || pos + sz > n)
      return -1;
    if (ty == FCC('m', 'e', 't', 'a') &&
        t_parse_meta(f, d + pos + 8, sz - 8))
      return -1;
    pos += sz;
  }
  return f->primary ? 0 : -1;
}

static const uint8_t *t_prop(const tfile_t *f, const titem_t *it,
                             uint32_t type, size_t *n) {
  for (int i = 0; i < it->nprops; i++) {
    int k = (it->props[i] & 0x7f) - 1;
    if (k >= 0 && k < f->nprop && f->prop[k].type == type) {
      *n = f->prop[k].n;
      return f->prop[k].p;
    }
  }
  return NULL;
}

static const uint8_t *t_data(const tfile_t *f, const titem_t *it) {
  if (it->method == 1)
    return it->off + it->len <= f->idat_n ? f->idat + it->off : NULL;
  return it->off + it->len <= f->n ? f->d + it->off : NULL;
}

static int t_ref(const tfile_t *f, uint32_t type, uint32_t from) {
  for (int i = 0; i < f->nref; i++)
    if (f->ref[i].type == type && f->ref[i].from == from)
      return i;
  return -1;
}

/* planes of an image item, tiles composed and cropped to the grid size */
typedef struct {
  int w, h, np, ssx, ssy, bd;
  uint16_t *pl[3];
} yuv_t;

static void yuv_free(yuv_t *y) {
  for (int p = 0; p < 3; p++)
    free(y->pl[p]);
  memset(y, 0, sizeof(*y));
}

static int coded_tile(const tfile_t *f, const titem_t *it, hevc_picture *pic) {
  size_t cn;
  const uint8_t *c = t_prop(f, it, FCC('a', 'v', '1', 'C'), &cn);
  const uint8_t *d = t_data(f, it);
  if (!c || cn < 4 || !d)
    return -1;
  return pd_av1_decode(c + 4, cn - 4, d, it->len, pic);
}

static int item_yuv(const tfile_t *f, uint32_t id, yuv_t *y, int *ntiles) {
  memset(y, 0, sizeof(*y));
  titem_t *it = t_item(f, id);
  if (!it)
    return -1;
  uint32_t tiles[600];
  int rows = 1, cols = 1, n = 1;
  tiles[0] = id;
  if (it->type == FCC('g', 'r', 'i', 'd')) {
    const uint8_t *g = t_data(f, it);
    int r = t_ref(f, FCC('d', 'i', 'm', 'g'), id);
    if (!g || r < 0)
      return -1;
    rows = g[2] + 1;
    cols = g[3] + 1;
    if (g[1] & 1) {
      y->w = (int)pd_rd_be32(g + 4);
      y->h = (int)pd_rd_be32(g + 8);
    } else {
      y->w = (int)pd_rd_be16(g + 4);
      y->h = (int)pd_rd_be16(g + 6);
    }
    n = rows * cols;
    if (f->ref[r].nto != n || n > 600)
      return -1;
    for (int i = 0; i < n; i++)
      tiles[i] = f->ref[r].to[i];
  }
  *ntiles = n;
  int tw = 0, th = 0;
  for (int i = 0; i < n; i++) {
    hevc_picture pic;
    titem_t *ti = t_item(f, tiles[i]);
    if (!ti || coded_tile(f, ti, &pic))
      return -1;
    if (i == 0) {
      tw = pic.width;
      th = pic.height;
      if (n == 1) {
        y->w = tw;
        y->h = th;
      }
      y->np = pic.chroma_format ? 3 : 1;
      y->ssx = pic.chroma_format == 1 || pic.chroma_format == 2;
      y->ssy = pic.chroma_format == 1;
      y->bd = pic.bit_depth;
      for (int p = 0; p < y->np; p++) {
        int pw = p ? (y->w + y->ssx) >> y->ssx : y->w;
        int ph = p ? (y->h + y->ssy) >> y->ssy : y->h;
        y->pl[p] = (uint16_t *)calloc((size_t)pw * ph, 2);
      }
    }
    if (pic.width != tw || pic.height != th) {
      pd_hevc_picture_free(&pic);
      return -1;
    }
    int x0 = (i % cols) * tw, y0 = (i / cols) * th;
    for (int p = 0; p < y->np; p++) {
      int sx = p ? y->ssx : 0, sy = p ? y->ssy : 0;
      int pw = p ? (y->w + sx) >> sx : y->w, ph = p ? (y->h + sy) >> sy : y->h;
      int ox = x0 >> sx, oy = y0 >> sy;
      int cw = p ? (tw + sx) >> sx : tw, chh = p ? (th + sy) >> sy : th;
      for (int r = 0; r < chh && oy + r < ph; r++)
        for (int c = 0; c < cw && ox + c < pw; c++)
          y->pl[p][(size_t)(oy + r) * pw + ox + c] =
              pic.plane[p][(size_t)r * pic.stride[p] + c];
    }
    pd_hevc_picture_free(&pic);
  }
  return 0;
}

/* compares the top-left rw x rh of the planes with raw planar data, 8-bit
 * or little-endian 16-bit; -1 when the sizes disagree */
static long yuv_cmp_crop(const yuv_t *y, const uint8_t *raw, size_t n, int rw,
                         int rh) {
  int bps = y->bd > 8 ? 2 : 1;
  size_t pos = 0;
  long diff = 0;
  for (int p = 0; p < y->np; p++) {
    int sx = p ? y->ssx : 0, sy = p ? y->ssy : 0;
    int pw = p ? (y->w + sx) >> sx : y->w;
    int cw = p ? (rw + sx) >> sx : rw, ch = p ? (rh + sy) >> sy : rh;
    for (int r = 0; r < ch; r++)
      for (int c = 0; c < cw; c++) {
        if (pos + (size_t)bps > n)
          return -1;
        int v = bps == 2 ? raw[pos] | raw[pos + 1] << 8 : raw[pos];
        pos += (size_t)bps;
        diff += v != y->pl[p][(size_t)r * pw + c];
      }
  }
  return pos == n ? diff : -1;
}

static long yuv_cmp_raw(const yuv_t *y, const uint8_t *raw, size_t n) {
  return yuv_cmp_crop(y, raw, n, y->w, y->h);
}

static const char *ff_fmt(const yuv_t *y, int ident) {
  static char b[32];
  const char *base = y->np == 1         ? "gray"
                     : ident            ? "gbrp"
                     : !y->ssx          ? "yuv444p"
                     : y->ssy           ? "yuv420p"
                                        : "yuv422p";
  if (y->bd == 8)
    snprintf(b, sizeof(b), "%s", base);
  else
    snprintf(b, sizeof(b), "%s%dle", base, y->bd);
  return b;
}

/* ffmpeg orders gbrp planes G, B, R, the coded order with identity, and
 * trims odd grid sizes to whole chroma samples */
static int ffmpeg_check(const char *path, const yuv_t *y, int ident,
                        int grid) {
  char out[512];
  snprintf(out, sizeof(out), "%s/ff.raw", g_dir);
  remove(out);
  if (run("ffmpeg -v error -i %s -frames:v 1 -f rawvideo -pix_fmt %s -y %s",
          path, ff_fmt(y, ident), out))
    return -1;
  size_t n;
  uint8_t *raw = read_file(out, &n);
  if (!raw)
    return -1;
  long d = yuv_cmp_raw(y, raw, n);
  if (d < 0 && grid)
    d = yuv_cmp_crop(y, raw, n, y->w & ~y->ssx, y->h & ~y->ssy);
  free(raw);
  return (int)d;
}

/* every coded item through dav1d, against pied's decode of that item */
static int dav1d_check(const tfile_t *f, int *count) {
  int bad = 0;
  *count = 0;
  for (int i = 0; i < f->nit; i++) {
    const titem_t *it = &f->it[i];
    if (it->type != FCC('a', 'v', '0', '1'))
      continue;
    char obu[512], yuv[512];
    snprintf(obu, sizeof(obu), "%s/t.obu", g_dir);
    snprintf(yuv, sizeof(yuv), "%s/t.yuv", g_dir);
    remove(yuv);
    const uint8_t *d = t_data(f, it);
    hevc_picture pic;
    /* dav1d's section5 reader wants a temporal delimiter first */
    uint8_t *td = d ? (uint8_t *)malloc(it->len + 2) : NULL;
    if (td) {
      td[0] = 0x12;
      td[1] = 0;
      memcpy(td + 2, d, it->len);
    }
    int werr = !td || write_file(obu, td, it->len + 2);
    free(td);
    if (werr || coded_tile(f, it, &pic)) {
      bad++;
      continue;
    }
    yuv_t y;
    memset(&y, 0, sizeof(y));
    y.w = pic.width;
    y.h = pic.height;
    y.np = pic.chroma_format ? 3 : 1;
    y.ssx = pic.chroma_format == 1 || pic.chroma_format == 2;
    y.ssy = pic.chroma_format == 1;
    y.bd = pic.bit_depth;
    for (int p = 0; p < y.np; p++) {
      int pw = p ? (y.w + y.ssx) >> y.ssx : y.w;
      int ph = p ? (y.h + y.ssy) >> y.ssy : y.h;
      y.pl[p] = (uint16_t *)malloc((size_t)pw * ph * 2);
      for (int r = 0; r < ph; r++)
        memcpy(y.pl[p] + (size_t)r * pw, pic.plane[p] + r * pic.stride[p],
               (size_t)pw * 2);
    }
    pd_hevc_picture_free(&pic);
    size_t n;
    uint8_t *raw = NULL;
    if (!run("dav1d -q --demuxer section5 -i %s -o %s", obu, yuv))
      raw = read_file(yuv, &n);
    long dd = raw ? yuv_cmp_raw(&y, raw, n) : -1;
    if (raw && dd < 0 && y.np == 1) {
      /* dav1d writes neutral chroma planes for monochrome */
      int pw = (y.w + 1) >> 1, ph = (y.h + 1) >> 1, bps = y.bd > 8 ? 2 : 1;
      size_t extra = (size_t)pw * ph * 2 * (size_t)bps;
      if (n > extra)
        dd = yuv_cmp_raw(&y, raw, n - extra);
    }
    free(raw);
    yuv_free(&y);
    if (dd != 0)
      bad++;
    (*count)++;
  }
  return bad;
}

static double psnr_rgb(const pd_image *a, const pd_image *b) {
  pd_image x, y;
  memset(&x, 0, sizeof(x));
  memset(&y, 0, sizeof(y));
  if (pd_image_convert(a, 4, 8, &x) || pd_image_convert(b, 4, 8, &y))
    return -1;
  double se = 0;
  size_t n = (size_t)a->width * a->height * 4;
  for (size_t i = 0; i < n; i++) {
    double d = (double)x.pixels[i] - y.pixels[i];
    se += d * d;
  }
  pd_image_free(&x);
  pd_image_free(&y);
  return se ? 10 * log10(255.0 * 255 * (double)n / se) : 99;
}

/* libheif keeps alpha in PNG output; compare it with pied's alpha */
static long heif_alpha_check(const char *path, const pd_image *dec, int bd) {
  char png[512];
  snprintf(png, sizeof(png), "%s/h.png", g_dir);
  remove(png);
  if (run("heif-dec --quiet %s %s >/dev/null 2>&1", path, png))
    return -1;
  size_t n;
  uint8_t *b = read_file(png, &n);
  pd_image h, x, y;
  memset(&x, 0, sizeof(x));
  memset(&y, 0, sizeof(y));
  int e = b ? pd_decode(b, n, &h) : -1;
  free(b);
  if (e)
    return -1;
  long diff = -1;
  /* libheif shifts high bit depth alpha up; pied rescales it */
  uint32_t mx = (1u << bd) - 1, sh = 16 - (uint32_t)bd;
  if (h.width == dec->width && h.height == dec->height &&
      !pd_image_convert(&h, 4, dec->depth, &x) &&
      !pd_image_convert(dec, 4, dec->depth, &y)) {
    diff = 0;
    size_t np = (size_t)h.width * h.height;
    for (size_t i = 0; i < np; i++)
      if (dec->depth == 16) {
        uint32_t a = ((uint16_t *)(void *)x.pixels)[i * 4 + 3];
        uint32_t b = ((uint16_t *)(void *)y.pixels)[i * 4 + 3];
        a = sh ? (a + (1u << (sh - 1))) >> sh : a;
        diff += (a > mx ? mx : a) != (b * mx + 32767) / 65535;
      } else {
        diff += x.pixels[i * 4 + 3] != y.pixels[i * 4 + 3];
      }
  }
  pd_image_free(&h);
  pd_image_free(&x);
  pd_image_free(&y);
  return diff;
}

typedef struct {
  const char *name;
  uint32_t w, h, tile;
  int ch, depth, kind, q, lossless, sub, effort;
  int bits, want_bd; /* 16-bit content precision, expected coded depth */
} tcase_t;

/* keeps only what a bits-deep sample holds, expanded back to 16 bits the
 * way pied's decoder does: Q16 scale for color, exact rounding for alpha */
static void quantize16(pd_image *img, int bits) {
  uint32_t mx = (1u << bits) - 1, ch = img->channels;
  int64_t f = llround(65535.0 / mx * 65536);
  uint16_t *p = (uint16_t *)(void *)img->pixels;
  size_t n = (size_t)img->width * img->height * ch;
  for (size_t i = 0; i < n; i++) {
    uint32_t q = (p[i] * mx + 32767) / 65535;
    int alpha = (ch == 2 || ch == 4) && i % ch == ch - 1;
    p[i] = alpha ? (uint16_t)((q * 65535 + mx / 2) / mx)
                 : (uint16_t)((f * q + 32768) >> 16);
  }
}

static int same16(const pd_image *a, const pd_image *b) {
  pd_image x;
  memset(&x, 0, sizeof(x));
  if (pd_image_convert(b, a->channels, 16, &x))
    return 0;
  size_t n = (size_t)a->width * a->height * a->channels * 2;
  int ok = !memcmp(a->pixels, x.pixels, n);
  if (!ok) {
    const uint16_t *pa = (const uint16_t *)(void *)a->pixels;
    const uint16_t *pb = (const uint16_t *)(void *)x.pixels;
    for (size_t i = 0; i < n / 2; i++)
      if (pa[i] != pb[i]) {
        printf("  first diff at %zu: %u vs %u\n", i, pa[i], pb[i]);
        break;
      }
  }
  pd_image_free(&x);
  return ok;
}

/* encodes, then checks pied, dav1d, ffmpeg and libheif agree */
static void run_case(const tcase_t *c, size_t *bytes, double *psnr) {
  pd_image img;
  synth(&img, c->w, c->h, c->ch, c->depth, c->kind);
  if (c->bits)
    quantize16(&img, c->bits);
  pd_options o;
  pd_options_default(&o);
  o.quality = c->q;
  o.lossless = c->lossless;
  o.subsample = c->sub;
  o.effort = c->effort;
  pd_buf out = {0};
  int e = pd_avif_encode_tiled(&img, &o, c->tile, &out);
  check(!e, "%s: encode err=%d", c->name, e);
  if (e) {
    pd_image_free(&img);
    return;
  }
  char path[512];
  snprintf(path, sizeof(path), "%s/%s.avif", g_dir, c->name);
  write_file(path, out.p, out.n);
  if (bytes)
    *bytes = out.n;
  pd_image dec;
  e = pd_decode(out.p, out.n, &dec);
  int have_dec = !e;
  check(!e && dec.width == c->w && dec.height == c->h,
        "%s: pied decode err=%d", c->name, e);
  if (!e) {
    double p = psnr_rgb(&img, &dec);
    if (psnr)
      *psnr = p;
    if (c->lossless && c->depth == 8)
      check(p == 99, "%s: lossless round trip psnr %.2f", c->name, p);
    else if (c->lossless && c->bits && c->bits == c->want_bd)
      check(same16(&img, &dec), "%s: lossless 16-bit round trip", c->name);
    else
      check(p > (c->kind == 2 || (c->sub && c->kind) ? 18 : 30),
            "%s: psnr %.2f", c->name, p);
  }
  tfile_t f;
  if (t_parse(&f, out.p, out.n)) {
    check(0, "%s: container parse", c->name);
  } else {
    yuv_t y;
    int nt = 0;
    int ident = c->lossless && c->ch >= 3;
    e = item_yuv(&f, f.primary, &y, &nt);
    check(!e, "%s: compose %d tiles", c->name, nt);
    if (!e && c->want_bd)
      check(y.bd == c->want_bd, "%s: coded at %d bits", c->name, y.bd);
    if (g_have_dav1d) {
      int cnt;
      int bad = dav1d_check(&f, &cnt);
      check(bad == 0, "%s: dav1d matches pied on %d coded items", c->name,
            cnt);
    }
    if (!e && g_have_ffmpeg) {
      int d = ffmpeg_check(path, &y, ident, nt > 1);
      check(d == 0, "%s: ffmpeg (dav1d) image matches pied, %d diffs",
            c->name, d);
    }
    if (!e && g_have_heif) {
      char y4m[512];
      snprintf(y4m, sizeof(y4m), "%s/h.y4m", g_dir);
      remove(y4m);
      int r = run("heif-dec --quiet %s %s >/dev/null 2>&1", path, y4m);
      size_t n = 0;
      uint8_t *raw = r ? NULL : read_file(y4m, &n);
      if (raw && y.np == 3 && y.ssx && y.ssy && !ident && c->ch < 4 &&
          y.bd == 8) {
        /* y4m: header line, then FRAME line, then planes */
        size_t k = 0, lines = 0;
        while (k < n && lines < 2)
          if (raw[k++] == '\n')
            lines++;
        long d = yuv_cmp_raw(&y, raw + k, n - k);
        check(d == 0, "%s: libheif (aom) image matches pied, %ld diffs",
              c->name, d);
      } else {
        check(raw != NULL, "%s: libheif (aom) decodes", c->name);
      }
      free(raw);
      if ((c->ch == 2 || c->ch == 4) && have_dec)
        check(heif_alpha_check(path, &dec, y.bd) == 0,
              "%s: libheif alpha matches pied", c->name);
    }
    yuv_free(&y);
  }
  if (have_dec)
    pd_image_free(&dec);
  pd_buf_free(&out);
  pd_image_free(&img);
}

static void test_grid(void) {
  const tcase_t cases[] = {
      {"grid_444", 200, 150, 64, 3, 8, 0, 60, 0, 0, 4, 0, 8},
      {"grid_420_alpha", 203, 131, 64, 4, 8, 0, 50, 0, 420, 4, 0, 8},
      {"grid_422", 190, 70, 128, 3, 8, 0, 70, 0, 422, 4, 0, 8},
      {"grid_gray", 150, 150, 64, 1, 8, 0, 60, 0, 0, 4, 0, 8},
      {"grid_lossless", 140, 100, 64, 4, 8, 1, 0, 1, 0, 2, 0, 8},
      {"grid_420_q20", 260, 64, 128, 3, 8, 0, 20, 0, 420, 6, 0, 8},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    run_case(&cases[i], NULL, NULL);
  /* over 16384 px per side through the public entry point */
  const tcase_t wide = {"grid_wide", 16500, 24, 16384, 3, 8, 0, 50, 0, 420,
                        2,           0,     8};
  run_case(&wide, NULL, NULL);
  const tcase_t tall = {"grid_tall", 20, 17000, 16384, 4, 8, 0, 50, 0, 0,
                        2,           0,     8};
  run_case(&tall, NULL, NULL);
}

static void test_depth(void) {
  const tcase_t cases[] = {
      {"hbd_444", 160, 120, 16384, 3, 16, 0, 60, 0, 0, 4, 0, 10},
      {"hbd_420", 161, 97, 16384, 3, 16, 0, 50, 0, 420, 4, 0, 10},
      {"hbd_422", 120, 80, 16384, 3, 16, 0, 70, 0, 422, 4, 0, 10},
      {"hbd_gray_alpha", 100, 90, 16384, 2, 16, 0, 60, 0, 0, 4, 0, 10},
      {"hbd_alpha_420", 100, 90, 16384, 4, 16, 0, 40, 0, 420, 6, 0, 10},
      {"hbd_8bit_content", 100, 90, 16384, 3, 16, 0, 60, 0, 0, 4, 8, 8},
      {"hbd_ll10", 90, 70, 16384, 4, 16, 0, 0, 1, 0, 2, 10, 10},
      {"hbd_ll12", 90, 70, 16384, 4, 16, 0, 0, 1, 0, 2, 12, 12},
      {"hbd_ll16", 90, 70, 16384, 3, 16, 0, 0, 1, 0, 2, 0, 12},
      {"hbd_ll12_noise", 64, 64, 16384, 3, 16, 3, 0, 1, 0, 4, 12, 12},
      {"ll8_noise", 64, 64, 16384, 3, 8, 3, 0, 1, 0, 4, 0, 8},
      {"hbd_12_420", 130, 66, 16384, 3, 16, 0, 60, 0, 420, 4, 12, 12},
      {"hbd_12_444", 130, 66, 16384, 3, 16, 2, 80, 0, 0, 6, 12, 12},
      {"hbd_12_422", 66, 130, 16384, 3, 16, 0, 30, 0, 422, 4, 12, 12},
      {"hbd_12_gray", 66, 66, 16384, 1, 16, 0, 60, 0, 0, 4, 12, 12},
      {"hbd_10_screen", 128, 96, 16384, 3, 16, 1, 60, 0, 0, 6, 10, 10},
      {"hbd_grid", 150, 100, 64, 4, 16, 0, 60, 0, 420, 4, 0, 10},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    run_case(&cases[i], NULL, NULL);
}

/* loop restoration runs from effort 4, self-guided from 7, sizes at 9 */
static void test_lr(void) {
  const tcase_t cases[] = {
      {"lr_e4_444", 300, 200, 16384, 3, 8, 2, 50, 0, 0, 4, 0, 8},
      {"lr_e7_420", 333, 211, 16384, 3, 8, 2, 40, 0, 420, 7, 0, 8},
      {"lr_e9_422", 259, 190, 16384, 4, 8, 0, 60, 0, 422, 9, 0, 8},
      {"lr_e7_gray", 270, 140, 16384, 1, 8, 2, 30, 0, 0, 7, 0, 8},
      {"lr_e9_10bit", 300, 170, 16384, 3, 16, 2, 50, 0, 420, 9, 0, 10},
      {"lr_e7_12bit", 260, 150, 16384, 3, 16, 2, 50, 0, 0, 7, 12, 12},
      {"lr_e8_grid", 300, 200, 128, 3, 8, 2, 40, 0, 0, 8, 0, 8},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    run_case(&cases[i], NULL, NULL);
}

/* exact palettes (kind 1) and k-means palettes (kind 4, 5 shades a color) */
static void test_palette(void) {
  const tcase_t cases[] = {
      {"pal_444", 240, 160, 16384, 3, 8, 1, 60, 0, 0, 6, 0, 8},
      {"pal_fit_444", 240, 160, 16384, 3, 8, 4, 50, 0, 0, 6, 0, 8},
      {"pal_fit_420", 241, 163, 16384, 3, 8, 4, 40, 0, 420, 4, 0, 8},
      {"pal_fit_422", 200, 120, 16384, 4, 8, 4, 70, 0, 422, 9, 0, 8},
      {"pal_gray", 200, 120, 16384, 1, 8, 4, 50, 0, 0, 7, 0, 8},
      {"pal_lossless", 160, 96, 16384, 3, 8, 4, 0, 1, 0, 6, 0, 8},
      {"pal_10bit", 200, 130, 16384, 3, 16, 4, 60, 0, 420, 6, 10, 10},
      {"pal_12bit", 150, 100, 16384, 3, 16, 4, 60, 0, 0, 6, 12, 12},
      {"pal_grid", 200, 140, 64, 3, 8, 4, 50, 0, 0, 6, 0, 8},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    run_case(&cases[i], NULL, NULL);
}

static void test_tiny(void) {
  const tcase_t cases[] = {
      {"tiny_1x1", 1, 1, 16384, 3, 8, 0, 60, 0, 0, 9, 0, 8},
      {"tiny_3x2_420", 3, 2, 16384, 4, 8, 1, 60, 0, 420, 9, 0, 8},
      {"tiny_9x5_422", 9, 5, 16384, 3, 16, 4, 60, 0, 422, 9, 0, 10},
      {"tiny_70x1", 70, 1, 16384, 1, 8, 0, 40, 0, 0, 9, 0, 8},
      {"tiny_1x70", 1, 70, 16384, 3, 8, 4, 40, 0, 0, 7, 0, 8},
      {"tiny_grid", 5, 7, 2, 3, 8, 0, 50, 0, 420, 4, 0, 8},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    run_case(&cases[i], NULL, NULL);
}

/* oracle checks on existing files: avif_t check a.avif ... */
static void check_files(int n, char **paths) {
  for (int i = 0; i < n; i++) {
    size_t len;
    uint8_t *d = read_file(paths[i], &len);
    tfile_t f;
    if (!d || t_parse(&f, d, len)) {
      check(0, "%s: read", paths[i]);
      free(d);
      continue;
    }
    yuv_t y;
    int nt = 0, cnt = 0;
    int e = item_yuv(&f, f.primary, &y, &nt);
    check(!e, "%s: pied decodes %d tiles", paths[i], nt);
    if (g_have_dav1d)
      check(dav1d_check(&f, &cnt) == 0, "%s: dav1d matches on %d items",
            paths[i], cnt);
    size_t cn = 0;
    const uint8_t *col =
        t_prop(&f, t_item(&f, f.primary), FCC('c', 'o', 'l', 'r'), &cn);
    int ident = col && cn >= 11 && !memcmp(col, "nclx", 4) && col[8] == 0 &&
                col[9] == 0;
    if (!e && g_have_ffmpeg)
      check(ffmpeg_check(paths[i], &y, ident, nt > 1) == 0,
            "%s: ffmpeg matches", paths[i]);
    if (!e)
      yuv_free(&y);
    free(d);
  }
}

int main(int argc, char **argv) {
  const char *only = argc > 1 ? argv[1] : NULL;
  mkdir("test/out", 0755);
  mkdir(g_dir, 0755);
  g_have_dav1d = !system("dav1d --version >/dev/null 2>&1");
  g_have_ffmpeg = !system("ffmpeg -v error -decoders 2>/dev/null | "
                          "grep -q libdav1d");
  g_have_heif = !system("heif-dec --version >/dev/null 2>&1");
  printf("oracles: dav1d %d, ffmpeg %d, libheif %d\n", g_have_dav1d,
         g_have_ffmpeg, g_have_heif);
  if (only && !strcmp(only, "check")) {
    check_files(argc - 2, argv + 2);
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail != 0;
  }
  if (!only || !strcmp(only, "grid"))
    test_grid();
  if (!only || !strcmp(only, "depth"))
    test_depth();
  if (!only || !strcmp(only, "palette"))
    test_palette();
  if (!only || !strcmp(only, "tiny"))
    test_tiny();
  if (!only || !strcmp(only, "lr"))
    test_lr();
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail != 0;
}

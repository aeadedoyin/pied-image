#include "av1.h"
#include "hevc.h"
#include "internal.h"
#include <stdio.h>
#include <time.h>

/* api.c is not linked into this test; png.c needs this */
__attribute__((weak)) void pd_options_default(pd_options *o) {
  memset(o, 0, sizeof(*o));
  o->quality = 90;
  o->effort = 6;
}

static uint8_t *slurp(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz < 0) {
    fclose(f);
    return NULL;
  }
  uint8_t *p = (uint8_t *)malloc((size_t)sz + 1);
  if (!p) {
    fclose(f);
    return NULL;
  }
  *n = fread(p, 1, (size_t)sz, f);
  fclose(f);
  return p;
}

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int write_pam(const char *path, const pd_image *img) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  static const char *tt[] = {"", "GRAYSCALE", "GRAYSCALE_ALPHA", "RGB",
                             "RGB_ALPHA"};
  fprintf(f,
          "P7\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL %u\nTUPLTYPE %s\n"
          "ENDHDR\n",
          img->width, img->height, img->channels,
          img->depth == 16 ? 65535u : 255u, tt[img->channels]);
  size_t n = (size_t)img->width * img->height * img->channels;
  if (img->depth == 8) {
    fwrite(img->pixels, 1, n, f);
  } else {
    const uint16_t *s = (const uint16_t *)img->pixels;
    for (size_t i = 0; i < n; i++) {
      fputc(s[i] >> 8, f);
      fputc(s[i] & 255, f);
    }
  }
  fclose(f);
  return 0;
}

/* minimal PNM/PAM reader for reference images from magick */
static int read_pnm(const char *path, pd_image *img) {
  size_t n;
  uint8_t *d = slurp(path, &n);
  if (!d) return -1;
  int e = pd_png_decode(d, n, img);
  if (e == PD_OK) {
    free(d);
    return 0;
  }
  unsigned w = 0, h = 0, mx = 0, ch = 0;
  size_t pos = 0;
  if (n > 2 && d[0] == 'P' && d[1] == '6') {
    int vals[3], k = 0;
    pos = 2;
    while (k < 3 && pos < n) {
      while (pos < n && (d[pos] == ' ' || d[pos] == '\n' || d[pos] == '\r' ||
                         d[pos] == '\t'))
        pos++;
      if (pos < n && d[pos] == '#') {
        while (pos < n && d[pos] != '\n') pos++;
        continue;
      }
      int v = 0;
      while (pos < n && d[pos] >= '0' && d[pos] <= '9')
        v = v * 10 + d[pos++] - '0';
      vals[k++] = v;
    }
    pos++;
    w = (unsigned)vals[0];
    h = (unsigned)vals[1];
    mx = (unsigned)vals[2];
    ch = 3;
  } else if (n > 2 && d[0] == 'P' && d[1] == '7') {
    char *s = (char *)d;
    char *endhdr = strstr(s, "ENDHDR\n");
    if (!endhdr) {
      free(d);
      return -1;
    }
    sscanf(strstr(s, "WIDTH"), "WIDTH %u", &w);
    sscanf(strstr(s, "HEIGHT"), "HEIGHT %u", &h);
    sscanf(strstr(s, "DEPTH"), "DEPTH %u", &ch);
    sscanf(strstr(s, "MAXVAL"), "MAXVAL %u", &mx);
    pos = (size_t)(endhdr - s) + 7;
  } else {
    free(d);
    return -1;
  }
  int depth = mx > 255 ? 16 : 8;
  if (pd_image_alloc(img, w, h, ch, (uint32_t)depth)) {
    free(d);
    return -1;
  }
  size_t cnt = (size_t)w * h * ch;
  if (pos + cnt * (size_t)(depth / 8) > n) {
    free(d);
    pd_image_free(img);
    return -1;
  }
  for (size_t i = 0; i < cnt; i++) {
    if (depth == 8)
      img->pixels[i] = d[pos + i];
    else
      ((uint16_t *)img->pixels)[i] =
          (uint16_t)(d[pos + 2 * i] << 8 | d[pos + 2 * i + 1]);
  }
  free(d);
  return 0;
}

/* reports differences in 8-bit units whatever the sample depths */
static int compare(const pd_image *a, const pd_image *b, int verbose) {
  if (a->width != b->width || a->height != b->height) {
    printf("  size mismatch %ux%u vs %ux%u\n", a->width, a->height, b->width,
           b->height);
    return -1;
  }
  uint32_t ca = a->channels, cb = b->channels;
  uint32_t nc = ca < cb ? ca : cb;
  size_t npix = (size_t)a->width * a->height;
  double sum = 0, mx = 0, sa = a->depth == 16 ? 257.0 : 1.0;
  double sb = b->depth == 16 ? 257.0 : 1.0;
  size_t over2 = 0;
  for (size_t i = 0; i < npix; i++) {
    for (uint32_t c = 0; c < nc; c++) {
      double va = a->depth == 16 ? ((uint16_t *)a->pixels)[i * ca + c]
                                 : a->pixels[i * ca + c];
      double vb = b->depth == 16 ? ((uint16_t *)b->pixels)[i * cb + c]
                                 : b->pixels[i * cb + c];
      double df = va / sa - vb / sb;
      if (df < 0) df = -df;
      if (df > mx) mx = df;
      if (df > 2) over2++;
      sum += df;
    }
  }
  if (verbose)
    printf("  max abs diff %.3f, mean %.4f (8-bit units), >2: %zu, %u ch\n",
           mx, sum / (double)(npix * nc), over2, nc);
  return mx > 0;
}

static int cmd_decode(const char *in, const char *outp, const char *ref) {
  size_t n;
  uint8_t *d = slurp(in, &n);
  if (!d) {
    printf("cannot read %s\n", in);
    return 1;
  }
  pd_image img;
  double t0 = now();
  int e = pd_heif_decode(d, n, &img);
  double t1 = now();
  free(d);
  if (e) {
    printf("%s: error %d\n", in, e);
    return 1;
  }
  printf("%s: %ux%u ch %u depth %u icc %zu, %.1f ms\n", in, img.width,
         img.height, img.channels, img.depth, img.icc_len, (t1 - t0) * 1e3);
  if (outp) write_pam(outp, &img);
  if (ref) {
    pd_image r;
    if (read_pnm(ref, &r) == 0) {
      compare(&img, &r, 1);
      pd_image_free(&r);
    } else {
      printf("  cannot read reference %s\n", ref);
    }
  }
  pd_image_free(&img);
  return 0;
}

static int cmd_bench(const char *in, int iters) {
  size_t n;
  uint8_t *d = slurp(in, &n);
  if (!d) return 1;
  double best = 1e9;
  for (int i = 0; i < iters; i++) {
    pd_image img;
    double t0 = now();
    int e = pd_heif_decode(d, n, &img);
    double t = now() - t0;
    if (e) {
      printf("error %d\n", e);
      free(d);
      return 1;
    }
    pd_image_free(&img);
    if (t < best) best = t;
  }
  printf("%s: best of %d: %.1f ms\n", in, iters, best * 1e3);
  free(d);
  return 0;
}

static uint64_t rng = 88172645463325252ull;
static uint64_t xs(void) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

typedef int (*dec_fn)(const uint8_t *, size_t, pd_image *);

static int cmd_fuzz(dec_fn fn, int nfiles, char **files, int iters,
                    uint64_t seed) {
  const char *env = getenv("FUZZ_SEED");
  if (env) seed = strtoull(env, NULL, 10);
  rng = seed ? seed * 2654435761ull + 1 : rng;
  int counts[8] = {0};
  for (int f = 0; f < nfiles; f++) {
    size_t n;
    uint8_t *d = slurp(files[f], &n);
    if (!d) continue;
    uint8_t *m = (uint8_t *)malloc(n);
    for (int it = 0; it < iters; it++) {
      memcpy(m, d, n);
      size_t len = n;
      int mode = (int)(xs() % 4);
      if (mode == 0) {
        len = (size_t)(xs() % (n + 1));
      } else {
        int flips = 1 + (int)(xs() % (mode == 3 ? 64 : 8));
        size_t span = (xs() % 3 == 0 && n > 256) ? 256 : n;
        for (int k = 0; k < flips; k++) {
          size_t pos = (size_t)(xs() % span);
          if (mode == 1)
            m[pos] ^= (uint8_t)(1u << (xs() % 8));
          else
            m[pos] = (uint8_t)xs();
        }
        if (mode == 3 && xs() % 2) len = (size_t)(xs() % (n + 1));
      }
      pd_image img;
      int e = fn(m, len, &img);
      if (!e) pd_image_free(&img);
      counts[-e < 8 && e <= 0 ? -e : 7]++;
    }
    free(m);
    free(d);
  }
  printf("fuzz: ok %d nomem %d corrupt %d unsupported %d limit %d other %d\n",
         counts[0], counts[1], counts[2], counts[3], counts[6],
         counts[4] + counts[5] + counts[7]);
  return 0;
}

static int cmd_icns_roundtrip(void) {
  static const uint32_t sizes[] = {16, 32, 64, 128, 256, 512, 1024};
  int fails = 0;
  for (int i = 0; i < 7; i++) {
    pd_image img;
    if (pd_image_alloc(&img, sizes[i], sizes[i], 4, 8)) return 1;
    for (size_t k = 0; k < (size_t)sizes[i] * sizes[i] * 4; k++)
      img.pixels[k] = (uint8_t)(k * 7 + k / 13);
    pd_options o;
    memset(&o, 0, sizeof(o));
    o.effort = 1;
    pd_buf b = {0, 0, 0};
    int e = pd_icns_encode(&img, &o, &b);
    pd_image back;
    if (!e) e = pd_icns_decode(b.p, b.n, &back);
    if (!e) {
      if (back.width != img.width || compare(&img, &back, 0) != 0) e = -99;
      pd_image_free(&back);
    }
    if (e) {
      printf("icns roundtrip %u: FAIL %d\n", sizes[i], e);
      fails++;
    }
    pd_buf_free(&b);
    pd_image_free(&img);
  }
  pd_image odd;
  pd_image_alloc(&odd, 20, 20, 4, 8);
  memset(odd.pixels, 0, 20 * 20 * 4);
  pd_buf b = {0, 0, 0};
  if (pd_icns_encode(&odd, NULL, &b) != PD_ERR_LIMIT) {
    printf("icns: non-standard size not rejected\n");
    fails++;
  }
  pd_buf_free(&b);
  pd_image_free(&odd);
  printf("icns roundtrip: %s\n", fails ? "FAIL" : "ok");
  return fails != 0;
}

static int cmd_icns(const char *in, const char *ref) {
  size_t n;
  uint8_t *d = slurp(in, &n);
  if (!d) return 1;
  pd_image img;
  int e = pd_icns_decode(d, n, &img);
  free(d);
  if (e) {
    printf("%s: error %d\n", in, e);
    return 1;
  }
  printf("%s: %ux%u ch %u\n", in, img.width, img.height, img.channels);
  if (ref) {
    pd_image r;
    if (read_pnm(ref, &r) == 0) {
      compare(&img, &r, 1);
      pd_image_free(&r);
    }
  }
  pd_image_free(&img);
  return 0;
}

static hevc_nal *annexb(const uint8_t *d, size_t n, int *count) {
  int cap = 64, cnt = 0;
  hevc_nal *nals = (hevc_nal *)malloc(sizeof(hevc_nal) * (size_t)cap);
  size_t i = 0, start = 0;
  int have = 0;
  while (i + 3 <= n) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
      if (have) {
        size_t e = i;
        while (e > start && d[e - 1] == 0) e--;
        if (cnt == cap)
          nals = (hevc_nal *)realloc(nals, sizeof(*nals) * (size_t)(cap *= 2));
        nals[cnt].p = d + start;
        nals[cnt++].n = e - start;
      }
      i += 3;
      start = i;
      have = 1;
    } else {
      i++;
    }
  }
  if (have) {
    if (cnt == cap)
      nals = (hevc_nal *)realloc(nals, sizeof(hevc_nal) * (size_t)(cap *= 2));
    nals[cnt].p = d + start;
    nals[cnt++].n = n - start;
  }
  *count = cnt;
  return nals;
}

static int hevc_as_image(const uint8_t *d, size_t n, pd_image *img) {
  int cnt;
  hevc_nal *nals = annexb(d, n, &cnt);
  hevc_picture pic;
  int e = pd_hevc_decode(nals, cnt, &pic);
  free(nals);
  if (e) return e;
  pd_hevc_picture_free(&pic);
  memset(img, 0, sizeof(*img));
  return PD_ERR_CORRUPT;
}

static int av1_as_image(const uint8_t *d, size_t n, pd_image *img) {
  hevc_picture pic;
  memset(img, 0, sizeof(*img));
  int e = pd_av1_decode(NULL, 0, d, n, &pic);
  if (!e) pd_hevc_picture_free(&pic);
  return e;
}

static int cmd_yuv(const char *in, const char *outp) {
  size_t n;
  uint8_t *d = slurp(in, &n);
  if (!d) return 1;
  int cnt;
  hevc_nal *nals = annexb(d, n, &cnt);
  hevc_picture pic;
  int e = pd_hevc_decode(nals, cnt, &pic);
  if (e) {
    printf("decode error %d\n", e);
    free(nals);
    free(d);
    return 1;
  }
  FILE *o = fopen(outp, "wb");
  int nc = pic.chroma_format ? 3 : 1;
  int full = getenv("YUV_FULL") != NULL;
  for (int c = 0; c < nc && o; c++) {
    int sx = c && (pic.chroma_format == 1 || pic.chroma_format == 2);
    int sy = c && pic.chroma_format == 1;
    int w = c ? pic.cwidth : pic.width, h = c ? pic.cheight : pic.height;
    const uint16_t *base = pic.plane[c];
    if (full) {
      base -= (size_t)(pic.crop_top >> sy) * pic.stride[c] +
              (size_t)(pic.crop_left >> sx);
      w = pic.coded_width >> sx;
      h = pic.coded_height >> sy;
    }
    int bd = c ? pic.bit_depth_chroma : pic.bit_depth;
    for (int y = 0; y < h; y++) {
      const uint16_t *row = base + (size_t)y * pic.stride[c];
      for (int x = 0; x < w; x++) {
        fputc(row[x] & 255, o);
        if (bd > 8) fputc(row[x] >> 8, o);
      }
    }
  }
  if (o) fclose(o);
  pd_hevc_picture_free(&pic);
  free(nals);
  free(d);
  return 0;
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "decode"))
    return cmd_decode(argv[2], argc > 3 ? argv[3] : NULL,
                      argc > 4 ? argv[4] : NULL);
  if (argc >= 3 && !strcmp(argv[1], "bench"))
    return cmd_bench(argv[2], argc > 3 ? atoi(argv[3]) : 3);
  if (argc >= 4 && !strcmp(argv[1], "yuv")) return cmd_yuv(argv[2], argv[3]);
  if (argc >= 4 && !strcmp(argv[1], "fuzz"))
    return cmd_fuzz(pd_heif_decode, argc - 3, argv + 3, atoi(argv[2]), 0);
  if (argc >= 4 && !strcmp(argv[1], "fuzz-hevc"))
    return cmd_fuzz(hevc_as_image, argc - 3, argv + 3, atoi(argv[2]), 0);
  if (argc >= 4 && !strcmp(argv[1], "fuzz-av1"))
    return cmd_fuzz(av1_as_image, argc - 3, argv + 3, atoi(argv[2]), 0);
  if (argc >= 4 && !strcmp(argv[1], "fuzz-icns"))
    return cmd_fuzz(pd_icns_decode, argc - 3, argv + 3, atoi(argv[2]), 0);
  if (argc >= 3 && !strcmp(argv[1], "icns"))
    return cmd_icns(argv[2], argc > 3 ? argv[3] : NULL);
  if (argc >= 2 && !strcmp(argv[1], "icns-roundtrip"))
    return cmd_icns_roundtrip();
  printf("usage: test_heif decode|bench|yuv|fuzz|fuzz-av1|fuzz-icns|icns|"
         "icns-roundtrip ...\n");
  return 2;
}

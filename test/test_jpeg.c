#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int read_file(const char *path, uint8_t **out, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *p = (uint8_t *)malloc(len > 0 ? (size_t)len : 1);
  if (!p || fread(p, 1, (size_t)len, f) != (size_t)len) {
    fclose(f);
    free(p);
    return -1;
  }
  fclose(f);
  *out = p;
  *n = (size_t)len;
  return 0;
}

static int write_file(const char *path, const uint8_t *p, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  size_t w = fwrite(p, 1, n, f);
  fclose(f);
  return w == n ? 0 : -1;
}

static int write_pnm(const char *path, const pd_image *img) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  fprintf(f, "P%d\n%u %u\n255\n", img->channels == 1 ? 5 : 6, img->width,
          img->height);
  size_t n = (size_t)img->width * img->height * img->channels;
  fwrite(img->pixels, 1, n, f);
  fclose(f);
  return 0;
}

static int pnm_int(const uint8_t *d, size_t n, size_t *pos) {
  while (*pos < n) {
    if (d[*pos] == '#') {
      while (*pos < n && d[*pos] != '\n') (*pos)++;
    } else if (d[*pos] == ' ' || d[*pos] == '\n' || d[*pos] == '\r' ||
               d[*pos] == '\t') {
      (*pos)++;
    } else {
      break;
    }
  }
  int v = 0;
  while (*pos < n && d[*pos] >= '0' && d[*pos] <= '9')
    v = v * 10 + (d[(*pos)++] - '0');
  return v;
}

static int read_pnm(const char *path, pd_image *img) {
  uint8_t *d;
  size_t n;
  if (read_file(path, &d, &n)) return -1;
  if (n < 3 || d[0] != 'P' || (d[1] != '5' && d[1] != '6')) {
    free(d);
    return -1;
  }
  int ch = d[1] == '5' ? 1 : 3;
  size_t pos = 2;
  int w = pnm_int(d, n, &pos), h = pnm_int(d, n, &pos);
  int mx = pnm_int(d, n, &pos);
  pos++;
  if (mx != 255 || pd_image_alloc(img, (uint32_t)w, (uint32_t)h,
                                  (uint32_t)ch, 8)) {
    free(d);
    return -1;
  }
  size_t sz = (size_t)w * h * ch;
  if (pos + sz > n) {
    free(d);
    pd_image_free(img);
    return -1;
  }
  memcpy(img->pixels, d + pos, sz);
  free(d);
  return 0;
}

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void opts(pd_options *o) {
  memset(o, 0, sizeof(*o));
  o->quality = 90;
  o->effort = 6;
}

static int cmp_images(const pd_image *a, const pd_image *b, int *maxd,
                      double *mean) {
  if (a->width != b->width || a->height != b->height ||
      a->channels != b->channels)
    return -1;
  size_t n = (size_t)a->width * a->height * a->channels;
  int mx = 0;
  double sum = 0;
  for (size_t i = 0; i < n; i++) {
    int d = abs((int)a->pixels[i] - (int)b->pixels[i]);
    if (d > mx) mx = d;
    sum += d;
  }
  *maxd = mx;
  *mean = sum / (double)n;
  return 0;
}

static double psnr(const pd_image *a, const pd_image *b) {
  size_t n = (size_t)a->width * a->height * a->channels;
  double se = 0;
  for (size_t i = 0; i < n; i++) {
    double d = (double)a->pixels[i] - b->pixels[i];
    se += d * d;
  }
  if (se == 0) return 99;
  return 10 * log10(255.0 * 255.0 / (se / n));
}

static int cmd_dec(const char *in, const char *out) {
  uint8_t *d;
  size_t n;
  if (read_file(in, &d, &n)) return 2;
  pd_image img;
  double t = now();
  int err = pd_jpeg_decode(d, n, &img);
  t = now() - t;
  free(d);
  if (err) {
    fprintf(stderr, "decode %s: %d\n", in, err);
    return 1;
  }
  fprintf(stderr, "decoded %ux%u ch%u icc=%zu in %.1f ms\n", img.width,
          img.height, img.channels, img.icc_len, t * 1000);
  if (out) write_pnm(out, &img);
  pd_image_free(&img);
  return 0;
}

static int cmd_cmp(const char *a, const char *b) {
  pd_image x, y;
  if (read_pnm(a, &x) || read_pnm(b, &y)) return 2;
  int mx;
  double mean;
  if (cmp_images(&x, &y, &mx, &mean)) {
    printf("shape mismatch\n");
    return 1;
  }
  printf("max %d mean %.4f psnr %.2f\n", mx, mean, psnr(&x, &y));
  pd_image_free(&x);
  pd_image_free(&y);
  return 0;
}

static int cmd_enc(int argc, char **argv) {
  pd_image img;
  if (read_pnm(argv[0], &img)) return 2;
  pd_options o;
  opts(&o);
  if (argc > 2) o.quality = atoi(argv[2]);
  if (argc > 3) o.subsample = atoi(argv[3]);
  if (argc > 4) o.progressive = atoi(argv[4]);
  if (argc > 5) o.effort = atoi(argv[5]);
  pd_buf b = {0};
  double t = now();
  int err = pd_jpeg_encode(&img, &o, &b);
  t = now() - t;
  if (err) {
    fprintf(stderr, "encode: %d\n", err);
    return 1;
  }
  fprintf(stderr, "encoded %zu bytes in %.1f ms\n", b.n, t * 1000);
  write_file(argv[1], b.p, b.n);
  pd_buf_free(&b);
  pd_image_free(&img);
  return 0;
}

static int cmd_opt(int argc, char **argv) {
  uint8_t *d;
  size_t n;
  if (read_file(argv[0], &d, &n)) return 2;
  pd_options o;
  opts(&o);
  if (argc > 2) o.strip = atoi(argv[2]);
  if (argc > 3) o.effort = atoi(argv[3]);
  pd_buf b = {0};
  double t = now();
  int err = pd_jpeg_optimize(d, n, &o, &b);
  t = now() - t;
  if (err) {
    fprintf(stderr, "optimize: %d\n", err);
    free(d);
    return 1;
  }
  printf("%zu -> %zu bytes in %.1f ms\n", n, b.n, t * 1000);
  write_file(argv[1], b.p, b.n);
  pd_buf_free(&b);
  free(d);
  return 0;
}

static uint64_t rng_state = 88172645463325252ull;
static uint32_t rnd(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 7;
  rng_state ^= rng_state << 17;
  return (uint32_t)(rng_state >> 16);
}

static int cmd_fuzz(int argc, char **argv) {
  int iters = atoi(argv[0]);
  rng_state ^= (uint64_t)atoi(argv[1]) * 0x9E3779B97F4A7C15ull;
  int nf = argc - 2;
  uint8_t *data[64];
  size_t len[64];
  for (int i = 0; i < nf && i < 64; i++)
    if (read_file(argv[2 + i], &data[i], &len[i])) return 2;
  int ok = 0, fail = 0;
  for (int it = 0; it < iters; it++) {
    int fi = (int)(rnd() % (uint32_t)nf);
    size_t n = len[fi];
    uint8_t *m = (uint8_t *)malloc(n);
    memcpy(m, data[fi], n);
    int kind = (int)(rnd() % 4);
    if (kind == 0) {
      n = rnd() % n;
    } else {
      int flips = 1 + (int)(rnd() % (kind == 3 ? 64 : 8));
      for (int k = 0; k < flips; k++) {
        size_t at = kind == 2 ? rnd() % (n < 1024 ? n : 1024) : rnd() % n;
        m[at] = (uint8_t)rnd();
      }
      if (rnd() % 3 == 0) n = rnd() % n + 1;
    }
    pd_image img;
    int err = pd_jpeg_decode(m, n, &img);
    if (!err) {
      ok++;
      pd_image_free(&img);
    } else {
      fail++;
    }
    if (it % 4 == 0) {
      pd_options o;
      opts(&o);
      o.effort = it % 8 ? 6 : 3;
      pd_buf b = {0};
      if (!pd_jpeg_optimize(m, n, &o, &b)) {
        pd_image a, c;
        if (!pd_jpeg_decode(b.p, b.n, &c)) {
          if (!pd_jpeg_decode(m, n, &a)) {
            int mx;
            double mean;
            if (cmp_images(&a, &c, &mx, &mean) || mx) {
              printf("optimize mismatch iter %d\n", it);
              write_file("test/out/jpeg/fuzz_bad.jpg", m, n);
              return 1;
            }
            pd_image_free(&a);
          }
          pd_image_free(&c);
        }
      }
      pd_buf_free(&b);
    }
    free(m);
  }
  printf("fuzz: %d iterations, %d decoded, %d rejected\n", iters, ok, fail);
  for (int i = 0; i < nf; i++) free(data[i]);
  return 0;
}

static int failures = 0;
#define CHECK(c, ...)                                                        \
  do {                                                                       \
    if (!(c)) {                                                              \
      failures++;                                                            \
      printf("FAIL %s:%d: ", __FILE__, __LINE__);                            \
      printf(__VA_ARGS__);                                                   \
      printf("\n");                                                          \
    }                                                                        \
  } while (0)

static void synth(pd_image *img, uint32_t w, uint32_t h, uint32_t ch,
                  uint32_t depth) {
  pd_image_alloc(img, w, h, ch, depth);
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      for (uint32_t c = 0; c < ch; c++) {
        double v = 128 + 90 * sin((x * (c + 1) + y * 0.7) * 0.05) +
                   20 * cos(y * 0.11 + c) + (int)(rnd() % 9) - 4;
        if (c == 3) v = 255 - (x & 63);
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        size_t i = ((size_t)y * w + x) * ch + c;
        if (depth == 16)
          ((uint16_t *)img->pixels)[i] = (uint16_t)(v * 257);
        else
          img->pixels[i] = (uint8_t)v;
      }
    }
  }
}

static void check_optimize(const uint8_t *jpg, size_t n, const char *what) {
  pd_options o;
  opts(&o);
  for (int effort = 3; effort <= 6; effort += 3) {
    o.effort = effort;
    pd_buf b = {0};
    int err = pd_jpeg_optimize(jpg, n, &o, &b);
    CHECK(!err, "%s optimize err %d", what, err);
    if (err) continue;
    CHECK(b.n <= n, "%s optimize grew %zu -> %zu", what, n, b.n);
    pd_image a, c;
    int e1 = pd_jpeg_decode(jpg, n, &a), e2 = pd_jpeg_decode(b.p, b.n, &c);
    CHECK(!e1 && !e2, "%s decode after optimize %d %d", what, e1, e2);
    if (!e1 && !e2) {
      int mx;
      double mean;
      CHECK(!cmp_images(&a, &c, &mx, &mean) && mx == 0,
            "%s optimize changed pixels", what);
      pd_image_free(&a);
      pd_image_free(&c);
    }
    pd_buf_free(&b);
  }
}

static int selftest(void) {
  static const uint32_t sizes[][2] = {{1, 1},   {7, 5},    {8, 8},
                                      {17, 33}, {65, 31},  {640, 480},
                                      {333, 2}, {2, 333}};
  static const int subs[] = {444, 422, 420, 0};
  for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
    for (uint32_t ch = 1; ch <= 4; ch++) {
      pd_image img;
      synth(&img, sizes[si][0], sizes[si][1], ch, si == 3 ? 16 : 8);
      pd_image ref;
      pd_image_convert(&img, ch <= 2 ? 1 : 3, 8, &ref);
      for (int sub = 0; sub < 4; sub++) {
        for (int prog = 0; prog <= 1; prog++) {
          pd_options o;
          opts(&o);
          o.quality = 92;
          o.subsample = subs[sub];
          o.progressive = prog;
          o.threads = (int)(si % 3);
          pd_buf b = {0};
          char what[96];
          snprintf(what, sizeof(what), "%ux%u ch%u sub%d prog%d",
                   sizes[si][0], sizes[si][1], ch, subs[sub], prog);
          int err = pd_jpeg_encode(&img, &o, &b);
          CHECK(!err, "%s encode %d", what, err);
          if (err) continue;
          pd_image dec;
          err = pd_jpeg_decode(b.p, b.n, &dec);
          CHECK(!err, "%s decode %d", what, err);
          if (!err) {
            CHECK(dec.width == img.width && dec.height == img.height &&
                      dec.channels == ref.channels,
                  "%s shape", what);
            if (dec.channels == ref.channels && dec.width == ref.width &&
                dec.height == ref.height) {
              double p = psnr(&ref, &dec);
              double need = ref.width * ref.height < 64 ? 25 : 30;
              CHECK(p > need, "%s psnr %.2f", what, p);
            }
            pd_image_free(&dec);
          }
          if (sub == 2 || si == 5) check_optimize(b.p, b.n, what);
          pd_buf_free(&b);
        }
      }
      pd_image_free(&img);
      pd_image_free(&ref);
    }
  }

  pd_image img;
  synth(&img, 96, 64, 3, 8);
  size_t icc_n = 150000;
  img.icc = (uint8_t *)malloc(icc_n);
  img.icc_len = icc_n;
  for (size_t i = 0; i < icc_n; i++) img.icc[i] = (uint8_t)(i * 7 + (i >> 9));
  pd_options o;
  opts(&o);
  pd_buf b = {0};
  CHECK(!pd_jpeg_encode(&img, &o, &b), "icc encode");
  pd_image dec;
  CHECK(!pd_jpeg_decode(b.p, b.n, &dec), "icc decode");
  CHECK(dec.icc_len == icc_n && !memcmp(dec.icc, img.icc, icc_n),
        "icc roundtrip len %zu", dec.icc_len);
  pd_image_free(&dec);
  write_file("test/out/jpeg/self_icc.jpg", b.p, b.n);
  pd_buf ob = {0};
  CHECK(!pd_jpeg_optimize(b.p, b.n, &o, &ob), "icc optimize");
  CHECK(!pd_jpeg_decode(ob.p, ob.n, &dec), "icc opt decode");
  CHECK(dec.icc_len == icc_n && !memcmp(dec.icc, img.icc, icc_n),
        "icc kept by optimize");
  pd_image_free(&dec);
  pd_buf_free(&ob);
  o.strip = 1;
  CHECK(!pd_jpeg_optimize(b.p, b.n, &o, &ob), "strip optimize");
  CHECK(!pd_jpeg_decode(ob.p, ob.n, &dec), "strip decode");
  CHECK(dec.icc_len == 0, "strip drops icc");
  pd_image_free(&dec);
  pd_buf_free(&ob);
  pd_buf_free(&b);
  CHECK(!pd_jpeg_encode(&img, &o, &b), "strip encode");
  CHECK(b.n > 4 && b.p[2] == 0xFF && b.p[3] == 0xDB, "strip writes no APPn");
  for (size_t cut = 0; cut < b.n; cut += 1) {
    if (!pd_jpeg_decode(b.p, cut, &dec)) pd_image_free(&dec);
  }
  pd_buf_free(&b);
  o.progressive = 1;
  CHECK(!pd_jpeg_encode(&img, &o, &b), "prog encode");
  for (size_t cut = 0; cut < b.n; cut += 1) {
    if (!pd_jpeg_decode(b.p, cut, &dec)) pd_image_free(&dec);
  }
  pd_buf_free(&b);
  pd_image_free(&img);

  static const uint8_t junk[] = {0xFF, 0xD8, 0xFF, 0xC0, 0, 11, 8, 0, 0};
  CHECK(pd_jpeg_decode(junk, sizeof(junk), &dec) != 0, "junk rejected");
  CHECK(pd_jpeg_decode(junk, 1, &dec) != 0, "tiny rejected");
  printf("selftest: %s (%d failures)\n", failures ? "FAILED" : "ok",
         failures);
  return failures ? 1 : 0;
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "dec"))
    return cmd_dec(argv[2], argc > 3 ? argv[3] : NULL);
  if (argc >= 4 && !strcmp(argv[1], "cmp")) return cmd_cmp(argv[2], argv[3]);
  if (argc >= 4 && !strcmp(argv[1], "enc")) return cmd_enc(argc - 2, argv + 2);
  if (argc >= 4 && !strcmp(argv[1], "opt")) return cmd_opt(argc - 2, argv + 2);
  if (argc >= 5 && !strcmp(argv[1], "fuzz"))
    return cmd_fuzz(argc - 2, argv + 2);
  return selftest();
}

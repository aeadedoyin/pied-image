/* WebP module tests: decode vs reference PAM, round trips, fuzzing. */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

static uint8_t *read_file(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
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

static int write_file(const char *path, const uint8_t *p, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f) return -1;
  size_t w = fwrite(p, 1, n, f);
  fclose(f);
  return w == n ? 0 : -1;
}

/* Minimal PAM/PPM reader (8-bit). */
static int read_pam(const char *path, pd_image *img) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d) return -1;
  uint32_t w = 0, h = 0, depth = 0, maxv = 0;
  size_t pos = 0;
  int ok = 0;
  if (n > 2 && d[0] == 'P' && d[1] == '7') {
    char line[256];
    pos = 3;
    while (pos < n) {
      size_t k = 0;
      while (pos < n && d[pos] != '\n' && k < sizeof(line) - 1)
        line[k++] = (char)d[pos++];
      line[k] = 0;
      pos++;
      if (!strncmp(line, "WIDTH", 5)) w = (uint32_t)atoi(line + 6);
      if (!strncmp(line, "HEIGHT", 6)) h = (uint32_t)atoi(line + 7);
      if (!strncmp(line, "DEPTH", 5)) depth = (uint32_t)atoi(line + 6);
      if (!strncmp(line, "MAXVAL", 6)) maxv = (uint32_t)atoi(line + 7);
      if (!strncmp(line, "ENDHDR", 6)) {
        ok = 1;
        break;
      }
    }
  } else if (n > 2 && d[0] == 'P' && (d[1] == '6' || d[1] == '5')) {
    unsigned a, b, c;
    int used = 0;
    char tmp[64];
    size_t k = n < 63 ? n : 63;
    memcpy(tmp, d, k);
    tmp[k] = 0;
    if (sscanf(tmp + 2, "%u %u %u%n", &a, &b, &c, &used) == 3) {
      w = a;
      h = b;
      maxv = c;
      depth = d[1] == '6' ? 3 : 1;
      pos = 2 + (size_t)used + 1;
      ok = 1;
    }
  }
  if (!ok || maxv != 255 || !w || !h || depth < 1 || depth > 4 ||
      pos + (size_t)w * h * depth > n) {
    free(d);
    return -1;
  }
  if (pd_image_alloc(img, w, h, depth, 8)) {
    free(d);
    return -1;
  }
  memcpy(img->pixels, d + pos, (size_t)w * h * depth);
  free(d);
  return 0;
}

static int write_pam(const char *path, const pd_image *img) {
  pd_image rgba;
  if (pd_image_convert(img, 4, 8, &rgba)) return -1;
  char hdr[128];
  int hl = snprintf(hdr, sizeof(hdr),
                    "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\n"
                    "TUPLTYPE RGB_ALPHA\nENDHDR\n",
                    rgba.width, rgba.height);
  size_t sz = (size_t)rgba.width * rgba.height * 4;
  uint8_t *buf = (uint8_t *)malloc((size_t)hl + sz);
  memcpy(buf, hdr, (size_t)hl);
  memcpy(buf + hl, rgba.pixels, sz);
  int r = write_file(path, buf, (size_t)hl + sz);
  free(buf);
  pd_image_free(&rgba);
  return r;
}

/* Compares two images as RGBA; returns max abs diff, fills mean. */
static int img_diff(const pd_image *a, const pd_image *b, double *mean) {
  if (a->width != b->width || a->height != b->height) return 999;
  pd_image ra, rb;
  if (pd_image_convert(a, 4, 8, &ra)) return 999;
  if (pd_image_convert(b, 4, 8, &rb)) {
    pd_image_free(&ra);
    return 999;
  }
  size_t n = (size_t)a->width * a->height * 4;
  int mx = 0;
  double sum = 0;
  for (size_t i = 0; i < n; i++) {
    int dd = abs((int)ra.pixels[i] - (int)rb.pixels[i]);
    if (dd > mx) mx = dd;
    sum += dd;
  }
  *mean = sum / (double)n;
  pd_image_free(&ra);
  pd_image_free(&rb);
  return mx;
}

static double now_sec(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int cmd_dec(int argc, char **argv) {
  if (argc < 4) return 2;
  size_t n;
  uint8_t *d = read_file(argv[2], &n);
  if (!d) return 1;
  pd_image img;
  int err = pd_webp_decode(d, n, &img);
  free(d);
  if (err) {
    fprintf(stderr, "decode error %d\n", err);
    return 1;
  }
  int r = write_pam(argv[3], &img);
  pd_image_free(&img);
  return r ? 1 : 0;
}

static int cmd_cmp(int argc, char **argv) {
  if (argc < 4) return 2;
  size_t n;
  uint8_t *d = read_file(argv[2], &n);
  if (!d) return 1;
  pd_image img, ref;
  double t0 = now_sec();
  int err = pd_webp_decode(d, n, &img);
  double t1 = now_sec();
  free(d);
  if (err) {
    printf("%s: decode error %d\n", argv[2], err);
    return 1;
  }
  if (read_pam(argv[3], &ref)) {
    printf("%s: cannot read ref\n", argv[3]);
    pd_image_free(&img);
    return 1;
  }
  double mean = 0;
  int mx = img_diff(&img, &ref, &mean);
  printf("%s: %ux%u ch%u max %d mean %.4f icc %zu dec %.1f ms\n", argv[2],
         img.width, img.height, img.channels, mx, mean, img.icc_len,
         (t1 - t0) * 1e3);
  pd_image_free(&img);
  pd_image_free(&ref);
  return mx ? 3 : 0;
}

static int cmd_enc(int argc, char **argv) {
  if (argc < 4) return 2;
  pd_image img;
  if (read_pam(argv[2], &img)) {
    fprintf(stderr, "cannot read %s\n", argv[2]);
    return 1;
  }
  pd_options opt;
  memset(&opt, 0, sizeof(opt));
  opt.quality = 90;
  opt.effort = argc > 4 ? atoi(argv[4]) : 6;
  opt.lossless = argc > 5 ? atoi(argv[5]) : 1;
  opt.quality = argc > 6 ? atoi(argv[6]) : 90;
  opt.threads = argc > 7 ? atoi(argv[7]) : 0;
  if (argc > 8) {
    size_t il;
    uint8_t *icc = read_file(argv[8], &il);
    if (icc) pd_image_set_icc(&img, icc, il);
    free(icc);
  }
  pd_buf out = {0};
  double t0 = now_sec();
  int err = pd_webp_encode(&img, &opt, &out);
  double t1 = now_sec();
  if (err) {
    fprintf(stderr, "encode error %d\n", err);
    pd_image_free(&img);
    return 1;
  }
  write_file(argv[3], out.p, out.n);
  pd_image dec;
  err = pd_webp_decode(out.p, out.n, &dec);
  double mean = 0;
  int mx = err ? 999 : img_diff(&img, &dec, &mean);
  printf("%s: %zu bytes, %.1f ms, self-decode max %d mean %.4f\n", argv[2],
         out.n, (t1 - t0) * 1e3, mx, mean);
  if (!err) pd_image_free(&dec);
  pd_buf_free(&out);
  pd_image_free(&img);
  return 0;
}

static int cmd_pamdiff(int argc, char **argv) {
  if (argc < 4) return 2;
  pd_image a, b;
  if (read_pam(argv[2], &a) || read_pam(argv[3], &b)) return 1;
  double mean = 0;
  int mx = img_diff(&a, &b, &mean);
  printf("%s vs %s: max %d mean %.4f\n", argv[2], argv[3], mx, mean);
  pd_image_free(&a);
  pd_image_free(&b);
  return mx ? 3 : 0;
}

static int cmd_bench(int argc, char **argv) {
  if (argc < 5) return 2;
  pd_image img;
  if (read_pam(argv[2], &img)) return 1;
  pd_options opt;
  memset(&opt, 0, sizeof(opt));
  opt.effort = atoi(argv[3]);
  opt.lossless = argc > 5 ? atoi(argv[5]) : 1;
  opt.quality = argc > 6 ? atoi(argv[6]) : 90;
  opt.threads = argc > 7 ? atoi(argv[7]) : 0;
  int reps = atoi(argv[4]);
  double t0 = now_sec();
  size_t sz = 0;
  for (int i = 0; i < reps; i++) {
    pd_buf out = {0};
    pd_webp_encode(&img, &opt, &out);
    sz = out.n;
    pd_buf_free(&out);
  }
  printf("%s: %zu bytes, %.1f ms avg\n", argv[2], sz,
         (now_sec() - t0) * 1e3 / reps);
  pd_image_free(&img);
  return 0;
}

/* PSNR over RGB and mean SSIM of luma on 8x8 windows (stride 4). */
static int cmd_metric(int argc, char **argv) {
  if (argc < 4) return 2;
  pd_image a0, b0, a, b;
  if (read_pam(argv[2], &a0) || read_pam(argv[3], &b0)) return 1;
  if (a0.width != b0.width || a0.height != b0.height) return 1;
  pd_image_convert(&a0, 3, 8, &a);
  pd_image_convert(&b0, 3, 8, &b);
  size_t n = (size_t)a.width * a.height;
  double se = 0;
  for (size_t i = 0; i < 3 * n; i++) {
    double d = (double)a.pixels[i] - b.pixels[i];
    se += d * d;
  }
  double mse = se / (3.0 * n);
  double psnr = mse > 0 ? 10 * log10(255.0 * 255.0 / mse) : 99;
  uint32_t w = a.width, h = a.height;
  double *ya = (double *)malloc(sizeof(double) * n);
  double *yb = (double *)malloc(sizeof(double) * n);
  for (size_t i = 0; i < n; i++) {
    const uint8_t *p = a.pixels + 3 * i, *q = b.pixels + 3 * i;
    ya[i] = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
    yb[i] = 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2];
  }
  const double c1 = 6.5025, c2 = 58.5225;
  double ss = 0;
  long cnt = 0;
  for (uint32_t y = 0; y + 8 <= h; y += 4)
    for (uint32_t x = 0; x + 8 <= w; x += 4) {
      double ma = 0, mb = 0, va = 0, vb = 0, cv = 0;
      for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++) {
          double u = ya[(size_t)(y + j) * w + x + i];
          double v = yb[(size_t)(y + j) * w + x + i];
          ma += u;
          mb += v;
          va += u * u;
          vb += v * v;
          cv += u * v;
        }
      ma /= 64;
      mb /= 64;
      va = va / 64 - ma * ma;
      vb = vb / 64 - mb * mb;
      cv = cv / 64 - ma * mb;
      ss += ((2 * ma * mb + c1) * (2 * cv + c2)) /
            ((ma * ma + mb * mb + c1) * (va + vb + c2));
      cnt++;
    }
  printf("%.4f %.5f\n", psnr, cnt ? ss / cnt : 1.0);
  free(ya);
  free(yb);
  pd_image_free(&a0);
  pd_image_free(&b0);
  pd_image_free(&a);
  pd_image_free(&b);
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
  if (argc < 4) return 2;
  long iters = atol(argv[2]);
  int nf = argc - 3;
  rng_state ^= (uint64_t)iters * 0x9e3779b97f4a7c15ull;
  long ok = 0, fail = 0;
  for (long it = 0; it < iters; it++) {
    size_t n;
    uint8_t *d = read_file(argv[3 + it % nf], &n);
    if (!d || n < 16) {
      free(d);
      continue;
    }
    size_t len = n;
    int mode = (int)(rnd() % 4);
    if (mode == 0 || mode == 3) len = 12 + rnd() % (n - 12);
    if (mode >= 1) {
      int flips = 1 + (int)(rnd() % 8);
      for (int k = 0; k < flips; k++) {
        size_t at = rnd() % len;
        if (rnd() & 1)
          d[at] ^= (uint8_t)(1u << (rnd() % 8));
        else
          d[at] = (uint8_t)rnd();
      }
    }
    uint8_t *copy = (uint8_t *)malloc(len);
    memcpy(copy, d, len);
    free(d);
    pd_image img;
    if (pd_webp_decode(copy, len, &img) == PD_OK) {
      ok++;
      if (it % 4 == 0 && (size_t)img.width * img.height <= (1u << 16)) {
        pd_options o;
        memset(&o, 0, sizeof(o));
        o.lossless = (int)(rnd() % 4 == 0);
        o.quality = 1 + (int)(rnd() % 100);
        o.effort = (int)(rnd() % 10);
        o.threads = 1 + (int)(rnd() % 4);
        pd_buf b = {0};
        pd_image back;
        if (pd_webp_encode(&img, &o, &b) != PD_OK ||
            pd_webp_decode(b.p, b.n, &back) != PD_OK) {
          printf("fuzz: re-encode failed at iteration %ld\n", it);
          return 1;
        }
        if (back.width != img.width || back.height != img.height) {
          printf("fuzz: size mismatch at iteration %ld\n", it);
          return 1;
        }
        pd_image_free(&back);
        pd_buf_free(&b);
      }
      pd_image_free(&img);
    } else {
      fail++;
    }
    free(copy);
  }
  printf("fuzz: %ld iterations, %ld decoded, %ld rejected\n", iters, ok,
         fail);
  return 0;
}

static void synth(pd_image *img, uint32_t w, uint32_t h, int ch, int kind) {
  pd_image_alloc(img, w, h, (uint32_t)ch, 8);
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      uint8_t *p = img->pixels + ((size_t)y * w + x) * ch;
      for (int c = 0; c < ch; c++) {
        uint32_t v;
        if (kind == 0)
          v = rnd();
        else if (kind == 1)
          v = (x * 3 + y * 5 + (uint32_t)c * 40) & 255;
        else
          v = ((x / 7 + y / 5) % 3) * 100 + (uint32_t)c;
        p[c] = (uint8_t)v;
      }
    }
}

static int cmd_selftest(void) {
  int fails = 0;
  const uint32_t sizes[][2] = {{1, 1}, {1, 7}, {7, 1}, {3, 3},
                               {17, 9}, {64, 64}, {129, 33}};
  for (int kind = 0; kind < 3; kind++)
    for (int ch = 1; ch <= 4; ch++)
      for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
        for (int effort = 0; effort <= 9; effort += 3) {
          pd_image img, dec;
          synth(&img, sizes[s][0], sizes[s][1], ch, kind);
          pd_options opt;
          memset(&opt, 0, sizeof(opt));
          opt.effort = effort;
          opt.lossless = 1;
          opt.threads = 1;
          pd_buf out = {0};
          int err = pd_webp_encode(&img, &opt, &out);
          if (!err) err = pd_webp_decode(out.p, out.n, &dec);
          double mean;
          int mx = err ? 999 : img_diff(&img, &dec, &mean);
          if (mx) {
            printf("FAIL kind %d ch %d size %ux%u effort %d err %d mx %d\n",
                   kind, ch, sizes[s][0], sizes[s][1], effort, err, mx);
            fails++;
          }
          if (!err) pd_image_free(&dec);
          pd_buf_free(&out);
          pd_image_free(&img);
        }
  printf("selftest: %d failures\n", fails);
  return fails ? 1 : 0;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr,
            "usage: %s dec|cmp|enc|fuzz|selftest ...\n"
            "  dec in.webp out.pam\n"
            "  cmp in.webp ref.pam\n"
            "  enc in.pam out.webp [effort lossless quality threads icc]\n"
            "  fuzz iters files...\n",
            argv[0]);
    return 2;
  }
  if (!strcmp(argv[1], "dec")) return cmd_dec(argc, argv);
  if (!strcmp(argv[1], "cmp")) return cmd_cmp(argc, argv);
  if (!strcmp(argv[1], "enc")) return cmd_enc(argc, argv);
  if (!strcmp(argv[1], "bench")) return cmd_bench(argc, argv);
  if (!strcmp(argv[1], "metric")) return cmd_metric(argc, argv);
  if (!strcmp(argv[1], "pamdiff")) return cmd_pamdiff(argc, argv);
  if (!strcmp(argv[1], "fuzz")) return cmd_fuzz(argc, argv);
  if (!strcmp(argv[1], "selftest")) return cmd_selftest();
  return 2;
}

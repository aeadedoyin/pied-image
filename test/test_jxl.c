/* JPEG XL decoder tests: cjxl/djxl as oracles, timing, fuzzing. */
#include "internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* PAM/PGM/PPM reader, maxval 255 or 65535 (big-endian samples) */
static int read_pnm(const char *path, pd_image *img) {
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
  uint32_t bps = maxv > 255 ? 2 : 1;
  if (!ok || !maxv || maxv > 65535 || !w || !h || depth < 1 ||
      depth > 4 || pos + (size_t)w * h * depth * bps > n) {
    free(d);
    return -1;
  }
  if (pd_image_alloc(img, w, h, depth, bps * 8)) {
    free(d);
    return -1;
  }
  size_t ns = (size_t)w * h * depth;
  uint32_t full = bps == 1 ? 255 : 65535;
  for (size_t i = 0; i < ns; i++) {
    uint32_t v = d[pos + i];
    if (bps == 2) v = (uint32_t)d[pos + 2 * i] << 8 | d[pos + 2 * i + 1];
    v = (v * full + maxv / 2) / maxv;
    if (bps == 1) img->pixels[i] = (uint8_t)v;
    else ((uint16_t *)img->pixels)[i] = (uint16_t)v;
  }
  free(d);
  return 0;
}

static int write_pam(const char *path, const pd_image *img) {
  const char *tt[5] = {"", "GRAYSCALE", "GRAYSCALE_ALPHA", "RGB",
                       "RGB_ALPHA"};
  char hdr[160];
  uint32_t mx = img->depth == 16 ? 65535 : 255;
  int hl = snprintf(hdr, sizeof(hdr),
                    "P7\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL %u\n"
                    "TUPLTYPE %s\nENDHDR\n",
                    img->width, img->height, img->channels, mx,
                    tt[img->channels]);
  size_t ns = (size_t)img->width * img->height * img->channels;
  size_t sz = ns * (img->depth / 8);
  uint8_t *buf = (uint8_t *)malloc((size_t)hl + sz);
  memcpy(buf, hdr, (size_t)hl);
  if (img->depth == 8) {
    memcpy(buf + hl, img->pixels, sz);
  } else {
    const uint16_t *s = (const uint16_t *)img->pixels;
    for (size_t i = 0; i < ns; i++) {
      buf[hl + 2 * i] = (uint8_t)(s[i] >> 8);
      buf[hl + 2 * i + 1] = (uint8_t)s[i];
    }
  }
  int r = write_file(path, buf, (size_t)hl + sz);
  free(buf);
  return r;
}

static uint32_t sample(const pd_image *m, size_t i) {
  return m->depth == 16 ? ((const uint16_t *)m->pixels)[i] : m->pixels[i];
}

/* compares at the reference's channel count and depth */
static int img_cmp(const pd_image *a, const pd_image *ref, int *mx,
                   double *psnr) {
  if (a->width != ref->width || a->height != ref->height) return -1;
  pd_image c;
  if (pd_image_convert(a, ref->channels, ref->depth, &c)) return -1;
  size_t n = (size_t)a->width * a->height * ref->channels;
  double se = 0, peak = ref->depth == 16 ? 65535.0 : 255.0;
  int m = 0;
  for (size_t i = 0; i < n; i++) {
    int d = (int)sample(&c, i) - (int)sample(ref, i);
    if (d < 0) d = -d;
    if (d > m) m = d;
    se += (double)d * d;
  }
  pd_image_free(&c);
  *mx = m;
  *psnr = se > 0 ? 10 * log10(peak * peak * (double)n / se) : 99.0;
  return 0;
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
  int err = pd_jxl_decode(d, n, &img);
  free(d);
  if (err) {
    fprintf(stderr, "decode error %d\n", err);
    return 1;
  }
  int r = write_pam(argv[3], &img);
  pd_image_free(&img);
  return r ? 1 : 0;
}

/* exits 0 when exact, 3 when different, 1 on failure */
static int cmd_cmp(int argc, char **argv) {
  if (argc < 4) return 2;
  size_t n;
  uint8_t *d = read_file(argv[2], &n);
  if (!d) return 1;
  pd_image img, ref;
  double t0 = now_sec();
  int err = pd_jxl_decode(d, n, &img);
  double t1 = now_sec();
  free(d);
  if (err) {
    printf("%s: decode error %d\n", argv[2], err);
    return 1;
  }
  if (read_pnm(argv[3], &ref)) {
    printf("%s: cannot read ref\n", argv[3]);
    pd_image_free(&img);
    return 1;
  }
  int mx = 0;
  double psnr = 0;
  if (img_cmp(&img, &ref, &mx, &psnr)) {
    printf("%s: size mismatch %ux%u vs %ux%u\n", argv[2], img.width,
           img.height, ref.width, ref.height);
    mx = 9999;
  } else {
    printf("%s: %ux%u ch%u d%u max %d psnr %.2f dec %.1f ms\n", argv[2],
           img.width, img.height, img.channels, img.depth, mx, psnr,
           (t1 - t0) * 1e3);
  }
  pd_image_free(&img);
  pd_image_free(&ref);
  return mx ? 3 : 0;
}

static int cmd_time(int argc, char **argv) {
  if (argc < 4) return 2;
  size_t n;
  uint8_t *d = read_file(argv[2], &n);
  if (!d) return 1;
  int reps = atoi(argv[3]);
  double best = 1e9;
  for (int i = 0; i < reps; i++) {
    pd_image img;
    double t0 = now_sec();
    int err = pd_jxl_decode(d, n, &img);
    double t = now_sec() - t0;
    if (err) {
      printf("decode error %d\n", err);
      free(d);
      return 1;
    }
    pd_image_free(&img);
    if (t < best) best = t;
  }
  printf("%s: best of %d: %.1f ms\n", argv[2], reps, best * 1e3);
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
    if (mode == 0 || mode == 3) len = 3 + rnd() % (n - 3);
    if (mode >= 1) {
      int flips = 1 + (int)(rnd() % 8);
      for (int k = 0; k < flips; k++) {
        size_t at = 2 + rnd() % (len - 2);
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
    if (pd_decode(copy, len, &img) == PD_OK) {
      ok++;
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

static int check(int ok, const char *what) {
  if (!ok) printf("FAIL: %s\n", what);
  return ok ? 0 : 1;
}

/* encodes src with cjxl args, decodes with djxl and with pied, compares */
static int oracle(const char *src, const char *args, const char *tag,
                  int need_exact, double min_psnr) {
  char cmd[2048], jxl[512], ref[512];
  snprintf(jxl, sizeof(jxl), "test/out/jxl/t_%s.jxl", tag);
  snprintf(ref, sizeof(ref), "test/out/jxl/t_%s.pam", tag);
  snprintf(cmd, sizeof(cmd), "cjxl %s '%s' %s >/dev/null 2>&1", args, src,
           jxl);
  if (system(cmd)) {
    printf("skip %s (cjxl failed)\n", tag);
    return 0;
  }
  snprintf(cmd, sizeof(cmd), "djxl %s %s >/dev/null 2>&1", jxl, ref);
  if (system(cmd)) {
    printf("skip %s (djxl failed)\n", tag);
    return 0;
  }
  size_t n;
  uint8_t *d = read_file(jxl, &n);
  pd_image img, r;
  int err = d ? pd_decode(d, n, &img) : -1;
  free(d);
  if (err) {
    printf("%-28s decode error %d\n", tag, err);
    return 1;
  }
  if (read_pnm(ref, &r)) {
    pd_image_free(&img);
    printf("%-28s cannot read ref\n", tag);
    return 1;
  }
  int mx;
  double psnr;
  int bad = img_cmp(&img, &r, &mx, &psnr) != 0;
  printf("%-28s %5ux%-5u ch%u d%-2u max %-5d psnr %6.2f\n", tag, img.width,
         img.height, r.channels, r.depth, bad ? -1 : mx, bad ? 0 : psnr);
  pd_image_free(&img);
  pd_image_free(&r);
  if (bad) return 1;
  if (need_exact) return mx != 0;
  return psnr < min_psnr;
}

static int cmd_suite(int argc, char **argv) {
  const char *dir = argc > 2 ? argv[2] : "test/out/jxl";
  static const char *lossless[] = {"rose.png", "coast.png", "gray8.png",
                                   "gray16.png", "rgba.png", "grad.png",
                                   "pal8.png"};
  int fails = 0;
  char src[512], tag[128], args[128];
  for (size_t i = 0; i < sizeof(lossless) / sizeof(*lossless); i++) {
    snprintf(src, sizeof(src), "%s/%s", dir, lossless[i]);
    for (int e = 1; e <= 9; e++) {
      snprintf(args, sizeof(args), "-d 0 -e %d", e);
      snprintf(tag, sizeof(tag), "%.*s_e%d", (int)strcspn(lossless[i], "."),
               lossless[i], e);
      fails += oracle(src, args, tag, 1, 0);
    }
  }
  static const char *lossy[] = {
      "rose.png",    "coast.png", "gray8.png", "rgba.png",      "gray16.png",
      "granite.png", "logo.png",  "rock.png",  "sonoma1500.png"};
  static const char *modes[] = {
      "-d 1 -e 3", "-d 1 -e 7", "-d 3 -e 7", "-d 8 -e 7", "-d 0.3 -e 8",
      "-d 25 -e 7", "-d 1 -p", "-d 1 --progressive_dc=1",
      "-d 1 --progressive_dc=2", "-d 1 --epf=3 --gaborish=0",
      "-d 1 --patches=1 -e 5", "-d 2 -m 1", "-d 1 --resampling=2",
      "-d 1 --resampling=4", "-d 1 --photon_noise_iso=3200"};
  int nm = (int)(sizeof(modes) / sizeof(*modes));
  for (size_t i = 0; i < sizeof(lossy) / sizeof(*lossy); i++) {
    snprintf(src, sizeof(src), "%s/%s", dir, lossy[i]);
    for (int k = 0; k < nm; k++) {
      snprintf(tag, sizeof(tag), "%.*s_m%d", (int)strcspn(lossy[i], "."),
               lossy[i], k);
      /* the last mode adds grain, which pied leaves out */
      fails += oracle(src, modes[k], tag, 0, k == nm - 1 ? 38 : 54);
    }
  }
  static const char *jpegs[] = {"j444.jpg", "j420.jpg", "j422.jpg",
                                "j440.jpg", "jgray.jpg"};
  for (size_t i = 0; i < sizeof(jpegs) / sizeof(*jpegs); i++) {
    snprintf(src, sizeof(src), "%s/%s", dir, jpegs[i]);
    snprintf(tag, sizeof(tag), "jpeg%d", (int)i);
    fails += oracle(src, "", tag, 0, 54);
  }
  printf("suite: %d failures\n", fails);
  return fails ? 1 : 0;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s dec|cmp|time|fuzz|suite ...\n", argv[0]);
    return 2;
  }
  if (!strcmp(argv[1], "dec")) return cmd_dec(argc, argv);
  if (!strcmp(argv[1], "cmp")) return cmd_cmp(argc, argv);
  if (!strcmp(argv[1], "time")) return cmd_time(argc, argv);
  if (!strcmp(argv[1], "fuzz")) return cmd_fuzz(argc, argv);
  if (!strcmp(argv[1], "suite")) return cmd_suite(argc, argv);
  (void)check;
  return 2;
}

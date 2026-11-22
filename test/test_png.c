#include "../src/internal.h"
#include <stdio.h>
#include <time.h>

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

static uint8_t *slurp(const char *p, size_t *n) {
  FILE *f = fopen(p, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  *n = (size_t)ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc(*n + 1);
  if (fread(d, 1, *n, f) != *n) { fclose(f); free(d); return NULL; }
  fclose(f);
  return d;
}

static int same(const pd_image *a, const pd_image *b) {
  pd_image x, y;
  if (pd_image_convert(a, 4, 16, &x) || pd_image_convert(b, 4, 16, &y)) return 0;
  int ok = a->width == b->width && a->height == b->height &&
           !memcmp(x.pixels, y.pixels, (size_t)a->width * a->height * 8);
  pd_image_free(&x);
  pd_image_free(&y);
  return ok;
}

static void write_pam(const char *path, const pd_image *img) {
  pd_image t;
  pd_image_convert(img, 4, 8, &t);
  FILE *f = fopen(path, "wb");
  fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", t.width, t.height);
  fwrite(t.pixels, 1, (size_t)t.width * t.height * 4, f);
  fclose(f);
  pd_image_free(&t);
}

int main(int argc, char **argv) {
  int effort = atoi(argv[1]);
  int rc = 0;
  for (int i = 2; i < argc; i++) {
    size_t n;
    uint8_t *d = slurp(argv[i], &n);
    if (!d) { printf("%s: read fail\n", argv[i]); rc = 1; continue; }
    pd_image a, b;
    double t0 = now();
    int err = pd_png_decode(d, n, &a);
    double t1 = now();
    if (err) { printf("%s: decode %s\n", argv[i], pd_strerror(err)); rc = 1; free(d); continue; }
    char pam[1024];
    snprintf(pam, sizeof pam, "%s.pp.pam", argv[i]);
    write_pam(pam, &a);
    pd_options o;
    pd_options_default(&o);
    o.effort = effort;
    pd_buf out = {0};
    err = pd_png_optimize(d, n, &o, &out);
    double t2 = now();
    if (err) { printf("%s: optimize %s\n", argv[i], pd_strerror(err)); rc = 1; continue; }
    err = pd_png_decode(out.p, out.n, &b);
    int ok = !err && same(&a, &b);
    char op[1024];
    snprintf(op, sizeof op, "%s.opt.png", argv[i]);
    FILE *f = fopen(op, "wb"); fwrite(out.p, 1, out.n, f); fclose(f);
    printf("%-40s %5ux%-5u ch%u d%u  %9zu -> %9zu (%5.1f%%)  dec %6.1fms opt %7.1fms %s\n",
           argv[i], a.width, a.height, a.channels, a.depth, n, out.n,
           100.0 * out.n / n, (t1 - t0) * 1e3, (t2 - t1) * 1e3, ok ? "LOSSLESS" : "MISMATCH");
    if (!ok) rc = 1;
    pd_image_free(&a);
    if (!err) pd_image_free(&b);
    pd_buf_free(&out);
    free(d);
  }
  return rc;
}

#include "../src/internal.h"
#include <stdio.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static uint8_t *slurp(const char *p, size_t *n) {
  FILE *f = fopen(p, "rb"); if (!f) return NULL;
  fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc(*n + 1); if (fread(d, 1, *n, f) != *n) { fclose(f); free(d); return NULL; }
  fclose(f); return d;
}
int main(int argc, char **argv) {
  int effort = atoi(argv[1]), rc = 0;
  for (int i = 2; i < argc; i++) {
    size_t n; uint8_t *d = slurp(argv[i], &n);
    pd_image a, b;
    if (!d || pd_decode(d, n, &a)) { printf("%s: decode fail\n", argv[i]); rc = 1; continue; }
    pd_options o; pd_options_default(&o); o.effort = effort;
    pd_buf out = {0};
    double t0 = now();
    int err = pd_pied_encode(&a, &o, &out);
    double t1 = now();
    if (!err) err = pd_pied_decode(out.p, out.n, &b);
    double t2 = now();
    int ok = !err && a.width == b.width && a.channels == b.channels && a.depth == b.depth &&
             !memcmp(a.pixels, b.pixels, pd_image_stride(&a) * a.height);
    char op[1024]; snprintf(op, sizeof op, "%s.pied", argv[i]);
    FILE *f = fopen(op, "wb"); fwrite(out.p, 1, out.n, f); fclose(f);
    printf("%-28s %9zu png -> %9zu pied (%5.1f%%) %.3f bpp  enc %6.1fms dec %6.1fms %s\n",
           strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i], n, out.n, 100.0 * out.n / n,
           8.0 * out.n / ((double)a.width * a.height), (t1 - t0) * 1e3, (t2 - t1) * 1e3, ok ? "LOSSLESS" : "MISMATCH");
    if (!ok) rc = 1;
    pd_image_free(&a); if (!err) pd_image_free(&b); pd_buf_free(&out); free(d);
  }
  return rc;
}

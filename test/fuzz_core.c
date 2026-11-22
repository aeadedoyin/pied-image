#include "../src/internal.h"
#include <stdio.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static uint8_t *slurp(const char *p, size_t *n) {
  FILE *f = fopen(p, "rb"); if (!f) return NULL;
  fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc(*n); if (fread(d, 1, *n, f) != *n) { fclose(f); free(d); return NULL; }
  fclose(f); return d;
}
static uint64_t s = 88172645463325252ull;
static uint32_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)s; }
int main(int argc, char **argv) {
  int iters = atoi(argv[1]);
  long ok = 0, bad = 0;
  for (int f = 2; f < argc; f++) {
    size_t n; uint8_t *d = slurp(argv[f], &n); if (!d) continue;
    uint8_t *m = malloc(n);
    for (int it = 0; it < iters; it++) {
      memcpy(m, d, n);
      size_t len = n;
      int mode = rnd() % 3;
      if (mode == 0) len = rnd() % n + 1;
      int flips = 1 + rnd() % 8;
      if (mode) for (int k = 0; k < flips; k++) m[rnd() % len] ^= (uint8_t)(1 + rnd() % 255);
      double t0 = now();
      pd_image img;
      int err = pd_decode(m, len, &img);
      if (!err) { ok++; pd_image_free(&img); } else bad++;
      if (it % 4 == 0) {
        pd_options o; pd_options_default(&o); o.effort = 1;
        uint8_t *out; size_t on;
        if (!pd_optimize(m, len, &o, &out, &on)) pd_free(out);
      }
      if (now() - t0 > 0.5) {
        fprintf(stderr, "slow %.2fs on %s iter %d\n", now() - t0, argv[f], it);
        char p[64]; snprintf(p, sizeof p, "/tmp/ppcli/slow_%d.bin", it);
        FILE *o = fopen(p, "wb"); fwrite(m, 1, len, o); fclose(o);
      }
    }
    free(m); free(d);
  }
  printf("fuzz done: %ld decoded, %ld rejected\n", ok, bad);
  return 0;
}

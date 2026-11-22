#include "../src/internal.h"
#include <stdio.h>
#include <time.h>

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return 2;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc(n + 1);
  if (fread(d, 1, n, f) != (size_t)n) return 2;
  fclose(f);
  int threads = argc > 3 ? atoi(argv[3]) : 1;
  for (int e = 0; e <= 9; e++) {
    if (argc > 2 && atoi(argv[2]) >= 0 && e != atoi(argv[2])) continue;
    pd_buf out = {0}, back = {0};
    double t0 = now();
    int err = pd_deflate_mt(d, n, e, 1, threads, &out);
    double t1 = now();
    if (err) { printf("e%d deflate err %d\n", e, err); return 1; }
    err = pd_inflate(out.p, out.n, &back, 1);
    double t2 = now();
    int ok = !err && back.n == (size_t)n && !memcmp(back.p, d, n);
    printf("e%d size %zu  enc %.1f MB/s  dec %.1f MB/s  %s\n", e, out.n,
           n / 1e6 / (t1 - t0), n / 1e6 / (t2 - t1), ok ? "OK" : "FAIL");
    char path[512];
    snprintf(path, sizeof path, "test/out/deflate/e%d.zz", e);
    FILE *o = fopen(path, "wb");
    fwrite(out.p, 1, out.n, o);
    fclose(o);
    pd_buf_free(&out);
    pd_buf_free(&back);
    if (!ok) return 1;
  }
  return 0;
}

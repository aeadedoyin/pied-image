/* fuzz_render SECONDS SEED FILE...: mutated inputs through random renders */
#include "../src/internal.h"
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static uint64_t s;
static uint32_t rnd(uint32_t n) {
  s ^= s << 13;
  s ^= s >> 7;
  s ^= s << 17;
  return n ? (uint32_t)(s >> 11) % n : 0;
}

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static uint8_t *slurp(const char *p, size_t *n) {
  FILE *f = fopen(p, "rb");
  pd_buf b = {0};
  uint8_t tmp[4096];
  size_t k;
  while (f && (k = fread(tmp, 1, sizeof(tmp), f)) > 0) pd_buf_put(&b, tmp, k);
  if (f) fclose(f);
  *n = b.n;
  return b.p;
}

static size_t mutate(uint8_t *m, size_t n, size_t cap) {
  int k = (int)rnd(6);
  for (int i = 0; i < k; i++) {
    size_t a = rnd((uint32_t)n), b = rnd((uint32_t)n), len = rnd(64);
    size_t head = n < 512 ? n : 512;
    switch (rnd(5)) {
    case 0:
      m[a] = (uint8_t)rnd(256);
      break;
    case 1:
      m[rnd((uint32_t)head)] ^= (uint8_t)(1u << rnd(8));
      break;
    case 2:
      if (a + len <= n && b + len <= n) memmove(m + a, m + b, len);
      break;
    case 3:
      if (n + len <= cap) {
        memmove(m + a + len, m + a, n - a);
        n += len;
      }
      break;
    default:
      if (m[a] >= '0' && m[a] <= '9') m[a] = (uint8_t)('0' + rnd(10));
      else if (!rnd(8)) n = a + 1;
    }
  }
  return n;
}

static void random_ops(pd_ops *o, pd_overlay *v, const uint8_t *d, size_t n) {
  static double at[8];
  memset(o, 0, sizeof(*o));
  memset(v, 0, sizeof(*v));
  o->auto_orient = (int)rnd(2);
  if (!rnd(3)) o->crop = (pd_rect){rnd(20), rnd(20), 1 + rnd(90), 1 + rnd(90)};
  if (rnd(4)) o->width = 1 + rnd(200);
  if (rnd(4)) o->height = 1 + rnd(200);
  o->fit = (int)rnd(5);
  o->gravity = (int)rnd(9);
  o->kernel = (int)rnd(6);
  o->no_enlarge = (int)rnd(2);
  o->no_reduce = !rnd(8);
  o->background[3] = (uint8_t)(rnd(2) * 255);
  if (!rnd(4)) o->extract = (pd_rect){rnd(9), rnd(9), 1 + rnd(40), 1 + rnd(40)};
  o->alpha = (int)rnd(3);
  o->rgb8 = (int)rnd(2);
  o->keep_icc = !rnd(5);
  o->strict = (int)rnd(2);
  o->threads = 1 + (int)rnd(3);
  o->max_pixels = 4000000;
  if (rnd(3)) return;
  o->overlays = v;
  o->noverlays = 1;
  v->data = d;
  v->len = n;
  v->opacity = rnd(101) / 100.0;
  v->gravity = (int)rnd(9);
  v->placed = (int)rnd(2);
  v->left = (int32_t)rnd(300) - 150;
  v->top = (int32_t)rnd(300) - 150;
  if (rnd(2)) return;
  for (int i = 0; i < 8; i++) at[i] = rnd(400) - 100.0;
  v->centers = at;
  v->ncenters = 1 + rnd(4);
  v->width = 1 + rnd(100);
  v->height = 1 + rnd(100);
  v->rotate = rnd(360);
}

int main(int argc, char **argv) {
  if (argc < 4) return 2;
  double end = now() + atof(argv[1]);
  s = 88172645463325252ull * (uint64_t)(1 + atoi(argv[2]));
  long ok = 0, bad = 0;
  size_t nf = (size_t)argc - 3;
  uint8_t **d = (uint8_t **)calloc(nf, sizeof(*d));
  size_t *n = (size_t *)calloc(nf, sizeof(*n));
  for (size_t i = 0; i < nf; i++) d[i] = slurp(argv[i + 3], &n[i]);
  while (now() < end) {
    size_t i = rnd((uint32_t)nf);
    if (!n[i]) continue;
    /* an exact-size copy lets the sanitizer see any read past the end */
    uint8_t *m = (uint8_t *)malloc(n[i] + 512);
    memcpy(m, d[i], n[i]);
    size_t len = mutate(m, n[i], n[i] + 512);
    uint8_t *x = (uint8_t *)malloc(len);
    memcpy(x, m, len);
    free(m);
    double t0 = now();
    pd_image out;
    int err;
    alarm(20);
    if (strstr(argv[i + 3], ".ttf")) {
      pd_text t = {0};
      t.text = "\xE1\xBB\x8C\x6C\xE1\xBB\x8D\xCC\x81run AVATAR \xC2\xA9 fi";
      t.font = x;
      t.font_len = len;
      t.size = 1 + rnd(80);
      err = pd_draw_text(&t, &out);
    } else {
      pd_ops o;
      pd_overlay v;
      pd_info info;
      random_ops(&o, &v, x, len);
      pd_probe(x, len, &info);
      err = pd_render(x, len, &o, &out);
    }
    if (err) {
      bad++;
    } else {
      ok++;
      pd_image_free(&out);
    }
    if (now() - t0 > 2) printf("slow %.1fs %s\n", now() - t0, argv[i + 3]);
    free(x);
  }
  printf("fuzz_render: %ld rendered, %ld rejected\n", ok, bad);
  for (size_t i = 0; i < nf; i++) free(d[i]);
  free(d);
  free(n);
  return 0;
}

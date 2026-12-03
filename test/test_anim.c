/* Animation tests: frame decode vs magick -coalesce, round trips. */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT "test/out/anim/"

static int g_fail, g_pass;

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

static int sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int sh(const char *fmt, ...) {
  char cmd[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(cmd, sizeof(cmd), fmt, ap);
  va_end(ap);
  return system(cmd);
}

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

static int load_rgba(const char *path, pd_image *img) {
  size_t n;
  uint8_t *d = read_file(path, &n);
  if (!d) return -1;
  pd_image t;
  int err = pd_decode(d, n, &t);
  free(d);
  if (err) return err;
  err = pd_image_convert(&t, 4, 8, img);
  pd_image_free(&t);
  return err;
}

/* Max channel error; fully transparent pixels match whatever their rgb. */
static int rgba_diff(const uint8_t *a, const uint8_t *b, size_t npix) {
  int m = 0;
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *p = a + i * 4, *q = b + i * 4;
    if (!p[3] && !q[3]) continue;
    for (int c = 0; c < 4; c++) {
      int d = abs(p[c] - q[c]);
      if (d > m) m = d;
    }
  }
  return m;
}

static int count_frames(const char *path) {
  char cmd[1024];
  snprintf(cmd, sizeof(cmd), "magick identify '%s' 2>/dev/null | wc -l", path);
  FILE *p = popen(cmd, "r");
  int k = 0;
  if (p) {
    if (fscanf(p, "%d", &k) != 1) k = 0;
    pclose(p);
  }
  return k;
}

static void delays_cs(const char *path, int *cs, int max) {
  char cmd[1024];
  snprintf(cmd, sizeof(cmd), "magick identify -format '%%T\\n' '%s'", path);
  FILE *p = popen(cmd, "r");
  for (int i = 0; i < max; i++) cs[i] = -1;
  if (!p) return;
  for (int i = 0; i < max && fscanf(p, "%d", &cs[i]) == 1; i++) {
  }
  pclose(p);
}

/* Decodes with pied and compares each composited frame with magick's. */
static void cmp_coalesce(const char *file, int tol, int check_delay) {
  size_t n;
  uint8_t *d = read_file(file, &n);
  if (!d) {
    check(0, "%s: missing", file);
    return;
  }
  pd_anim a;
  int err = pd_decode_anim(d, n, &a);
  free(d);
  if (err) {
    check(0, "%s: decode err=%d", file, err);
    return;
  }
  int want = count_frames(file);
  check((int)a.count == want, "%s: %u frames (magick %d)", file, a.count,
        want);
  sh("rm -f " OUT "co-*.pam; magick '%s' -alpha set -coalesce PAM:" OUT "co-%%d.pam",
     file);
  int worst = 0, bad = 0;
  int cs[256];
  delays_cs(file, cs, 256);
  for (uint32_t i = 0; i < a.count && i < (uint32_t)want; i++) {
    char path[512];
    snprintf(path, sizeof(path), OUT "co-%u.pam", i);
    pd_image ref;
    if (load_rgba(path, &ref)) {
      bad = 1;
      break;
    }
    if (ref.width != a.width || ref.height != a.height) {
      bad = 1;
      pd_image_free(&ref);
      break;
    }
    int m = rgba_diff(a.frames[i].image.pixels, ref.pixels,
                      (size_t)a.width * a.height);
    if (m > worst) worst = m;
    if (check_delay && i < 256 && cs[i] >= 0 &&
        a.frames[i].duration != (uint32_t)cs[i] * 10)
      bad = 1;
    pd_image_free(&ref);
  }
  check(!bad && worst <= tol, "%s: %ux%u frames match coalesce (maxdiff %d)",
        file, a.width, a.height, worst);
  pd_anim_free(&a);
}

static uint32_t rng_state = 12345;
static uint32_t rng(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}

/* Flips random bytes; run under ASan to catch out-of-bounds reads. */
static void fuzz(const char *file, int iters) {
  size_t n;
  uint8_t *d = read_file(file, &n);
  if (!d || !n) {
    check(0, "fuzz %s: missing", file);
    free(d);
    return;
  }
  uint8_t *m = (uint8_t *)malloc(n);
  int ok = 0;
  for (int it = 0; it < iters; it++) {
    memcpy(m, d, n);
    int flips = 1 + (int)(rng() % 8);
    for (int k = 0; k < flips; k++) m[rng() % n] = (uint8_t)rng();
    size_t len = rng() % 4 ? n : rng() % n;
    pd_anim a;
    if (!pd_decode_anim(m, len, &a)) {
      ok++;
      pd_anim_free(&a);
    }
  }
  check(1, "fuzz %s: %d iterations, %d decoded", file, iters, ok);
  free(m);
  free(d);
}

static void make_inputs(void) {
  sh("mkdir -p " OUT);
  sh("magick -delay 20 -dispose none -size 80x60 xc:skyblue -dispose previous "
     "\\( -size 20x20 xc:red -set page +10+10 \\) "
     "\\( -size 20x20 xc:green -set page +30+20 \\) "
     "\\( -size 30x10 xc:blue -set page +45+45 \\) "
     "-loop 3 " OUT "a_prev.gif");
  sh("magick -delay 7 -dispose background -size 64x48 xc:none "
     "-fill red -draw 'circle 20,20 30,20' "
     "\\( -size 64x48 xc:none -fill blue -draw 'rectangle 30,10 60,40' \\) "
     "\\( -size 64x48 xc:none -fill green -draw 'circle 40,30 50,30' \\) "
     "-loop 0 " OUT "a_bg.gif");
  sh("magick rose: \\( rose: -rotate 20 \\) \\( rose: -rotate 40 \\) "
     "\\( rose: -flop \\) -background none -gravity center -extent 90x90 "
     "-set delay 5 -layers optimize " OUT "a_opt.gif");
  sh("magick rose: \\( rose: -negate \\) -interlace GIF -set delay 3 "
     OUT "a_il.gif");
}

static void gif_decode_tests(void) {
  static const char *files[] = {
      OUT "a_prev.gif", OUT "a_bg.gif", OUT "a_opt.gif", OUT "a_il.gif",
      "test/out/formats/o_anim_lct.gif", "test/out/formats/o_anim_opt.gif",
      "test/out/formats/m_anim_lct.gif",
      "test/out/formats/m_photo.gif"};
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    cmp_coalesce(files[i], 0, 1);
  size_t n;
  uint8_t *d = read_file(OUT "a_prev.gif", &n);
  pd_anim a;
  if (d && !pd_decode_anim(d, n, &a)) {
    check(a.loop == 3, "gif magick -loop 3 reads as 3 plays (%u)", a.loop);
    pd_anim_free(&a);
  }
  if (d) {
    int ok = 1;
    for (size_t cut = 13; cut < n; cut += 7) {
      int err = pd_decode_anim(d, cut, &a);
      if (!err) {
        if (!a.count) ok = 0;
        pd_anim_free(&a);
      }
    }
    check(ok, "gif truncations never return zero frames");
  }
  free(d);
  /* magick keeps frame one here; browsers restore the empty canvas */
  d = read_file("test/out/formats/o_dispose.gif", &n);
  if (d && !pd_decode_anim(d, n, &a)) {
    const uint8_t *f1 = a.frames[1].image.pixels;
    check(a.count == 3 && !f1[3] && f1[(10 * a.width + 10) * 4 + 3] == 255,
          "gif restore-previous on frame one clears to transparent");
    pd_anim_free(&a);
  }
  free(d);
  d = read_file(OUT "a_bg.gif", &n);
  if (d && !pd_decode_anim(d, n, &a)) {
    check(a.loop == 0, "gif NETSCAPE loop 0 reads as forever (%u)", a.loop);
    pd_anim_free(&a);
  }
  free(d);
}

static void dump(const char *file) {
  size_t n;
  uint8_t *d = read_file(file, &n);
  pd_anim a;
  int err = d ? pd_decode_anim(d, n, &a) : -1;
  free(d);
  printf("%s: err=%d %ux%u frames=%u loop=%u\n", file, err, a.width,
         a.height, err ? 0 : a.count, err ? 0 : a.loop);
  if (err) return;
  for (uint32_t i = 0; i < a.count; i++) {
    char path[512];
    pd_buf b = {0};
    snprintf(path, sizeof(path), OUT "pd-%u.pam", i);
    if (!pd_pnm_encode(&a.frames[i].image, NULL, &b))
      write_file(path, b.p, b.n);
    pd_buf_free(&b);
    printf("  frame %u: %u ms\n", i, a.frames[i].duration);
  }
  pd_anim_free(&a);
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "dump")) {
    dump(argv[2]);
    return 0;
  }
  if (argc < 2 || !strcmp(argv[1], "gif")) {
    make_inputs();
    gif_decode_tests();
    fuzz(OUT "a_opt.gif", 3000);
    fuzz(OUT "a_prev.gif", 3000);
  }
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail != 0;
}

/* Animation tests: frame decode vs magick -coalesce, round trips. */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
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

/* PSNR over rgb of pixels either side shows; alpha must match exactly. */
static double rgba_psnr(const uint8_t *a, const uint8_t *b, size_t npix) {
  double se = 0;
  size_t cnt = 0;
  for (size_t i = 0; i < npix; i++) {
    const uint8_t *p = a + i * 4, *q = b + i * 4;
    if (p[3] != q[3]) return 0;
    if (!p[3]) continue;
    for (int c = 0; c < 3; c++) se += (p[c] - q[c]) * (p[c] - q[c]);
    cnt += 3;
  }
  if (!cnt || se == 0) return 99;
  return 10 * log10(255.0 * 255.0 * cnt / se);
}

static int file_exists(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f) fclose(f);
  return f != NULL;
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

/* WebP uses ffmpeg: magick paints the canvas opaque, browsers do not. */
static void cmp_coalesce(const char *file, double min_psnr, int ff) {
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
  sh("rm -f " OUT "co-*.pam");
  if (ff)
    sh("ffmpeg -v error -i '%s' -fps_mode passthrough -pix_fmt rgba "
       "-start_number 0 " OUT "co-%%d.pam",
       file);
  else
    sh("magick '%s' -alpha set -coalesce PAM:" OUT "co-%%d.pam", file);
  int want = 0;
  for (;; want++) {
    char path[512];
    snprintf(path, sizeof(path), OUT "co-%d.pam", want);
    if (!file_exists(path)) break;
  }
  check((int)a.count == want, "%s: %u frames (%s %d)", file, a.count,
        ff ? "ffmpeg" : "magick", want);
  int worst = 0, bad = 0;
  double low = 99;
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
    size_t np = (size_t)a.width * a.height;
    pd_image mine;
    if (pd_image_convert(&a.frames[i].image, 4, 8, &mine)) {
      bad = 1;
      pd_image_free(&ref);
      break;
    }
    int m = rgba_diff(mine.pixels, ref.pixels, np);
    double ps = rgba_psnr(mine.pixels, ref.pixels, np);
    pd_image_free(&mine);
    if (m > worst) worst = m;
    if (ps < low) low = ps;
    if (!ff && i < 256 && cs[i] >= 0 &&
        a.frames[i].duration != (uint32_t)cs[i] * 10)
      bad = 1;
    pd_image_free(&ref);
  }
  check(!bad && (min_psnr ? low >= min_psnr : !worst),
        "%s: %ux%u frames match (maxdiff %d, psnr %.1f)", file, a.width,
        a.height, worst, low);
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

static void make_webp_inputs(void) {
  sh("gif2webp -quiet -lossy -q 70 " OUT "a_opt.gif -o " OUT
     "w_opt_lossy.webp");
  sh("gif2webp -quiet " OUT "a_opt.gif -o " OUT "w_opt_ll.webp");
  sh("gif2webp -quiet -mixed " OUT "a_bg.gif -o " OUT "w_bg_mixed.webp");
  sh("gif2webp -quiet -loop_compatibility " OUT "a_prev.gif -o "
     OUT "w_prev.webp");
  sh("magick rose: -alpha set -channel A -fx 'i/w' +channel PNG32:"
     OUT "f0.png && magick rose: -flop -alpha set -channel A -fx 'j/h' "
     "+channel PNG32:" OUT "f1.png && magick rose: -negate PNG32:" OUT
     "f2.png");
  sh("img2webp -loop 2 -d 40 -lossless " OUT "f0.png -lossy -q 60 "
     OUT "f1.png -d 90 " OUT "f2.png -o " OUT
     "w_img2webp.webp >/dev/null 2>&1");
  sh("img2webp -min_size -d 25 " OUT "f0.png " OUT "f1.png " OUT
     "f0.png -o " OUT "w_minsize.webp");
}

static void webp_decode_tests(void) {
  /* ffmpeg's lossy yuv to rgb differs from libwebp's: compare by PSNR */
  static const struct {
    const char *file;
    double psnr;
  } files[] = {{OUT "w_opt_lossy.webp", 30}, {OUT "w_opt_ll.webp", 0},
               {OUT "w_bg_mixed.webp", 30},  {OUT "w_prev.webp", 0},
               {OUT "w_img2webp.webp", 30},  {OUT "w_minsize.webp", 0}};
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    cmp_coalesce(files[i].file, files[i].psnr, 1);
  for (int k = 1; k <= 3; k++) {
    char cmd[512], dw[256], fr[256];
    snprintf(fr, sizeof(fr), OUT "fr%d.webp", k);
    snprintf(dw, sizeof(dw), OUT "fr%d.dw.pam", k);
    snprintf(cmd, sizeof(cmd),
             "webpmux -get frame %d " OUT
             "w_img2webp.webp -o %s >/dev/null 2>&1 && "
             "dwebp -quiet %s -pam -o %s",
             k, fr, fr, dw);
    pd_image ref;
    size_t fn;
    uint8_t *fd = NULL;
    pd_anim fa;
    if (sh("%s", cmd) || load_rgba(dw, &ref)) {
      check(0, "webp frame %d: dwebp reference missing", k);
      continue;
    }
    fd = read_file(OUT "w_img2webp.webp", &fn);
    if (fd && !pd_decode_anim(fd, fn, &fa)) {
      int m = rgba_diff(fa.frames[k - 1].image.pixels, ref.pixels,
                        (size_t)ref.width * ref.height);
      check(m == 0, "webp frame %d matches dwebp exactly (maxdiff %d)", k, m);
      pd_anim_free(&fa);
    }
    free(fd);
    pd_image_free(&ref);
  }
  size_t n;
  uint8_t *d = read_file(OUT "w_img2webp.webp", &n);
  pd_anim a;
  if (d && !pd_decode_anim(d, n, &a)) {
    check(a.loop == 2 && a.count == 3 && a.frames[0].duration == 40 &&
              a.frames[2].duration == 90,
          "webp loop and durations (loop %u, %u ms, %u ms)", a.loop,
          a.frames[0].duration, a.count > 2 ? a.frames[2].duration : 0);
    pd_anim_free(&a);
  }
  free(d);
}

static void apng_tests(void) {
  sh("cd " OUT " && ffmpeg -v error -y -i a_opt.gif -plays 2 -f apng ff_opt.png"
     " && ffmpeg -v error -y -i a_bg.gif -f apng ff_bg.png && magick "
     "a_prev.gif APNG:im_prev.png && magick a_bg.gif APNG:im_bg.png");
  static const char *files[] = {OUT "ff_opt.png", OUT "ff_bg.png",
                                OUT "im_prev.png", OUT "im_bg.png",
                                "test/out/png/anim.png"};
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    cmp_coalesce(files[i], 0, 1);
  size_t n;
  uint8_t *d = read_file(OUT "ff_opt.png", &n);
  pd_anim a;
  if (d && !pd_decode_anim(d, n, &a)) {
    check(a.loop == 2 && a.frames[0].duration == 50,
          "apng plays and delay (loop %u, %u ms)", a.loop,
          a.frames[0].duration);
    pd_anim_free(&a);
  }
  free(d);
  fuzz(OUT "ff_opt.png", 2000);
  fuzz(OUT "im_prev.png", 2000);
}

static void gif_decode_tests(void) {
  static const char *files[] = {
      OUT "a_prev.gif", OUT "a_bg.gif", OUT "a_opt.gif", OUT "a_il.gif",
      "test/out/formats/o_anim_lct.gif", "test/out/formats/o_anim_opt.gif",
      "test/out/formats/m_anim_lct.gif",
      "test/out/formats/m_photo.gif"};
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    cmp_coalesce(files[i], 0, 0);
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

static void binarize(uint8_t *p, size_t npix) {
  for (size_t i = 0; i < npix; i++, p += 4)
    if (p[3] < 128)
      memset(p, 0, 4);
    else
      p[3] = 255;
}

/* Source frames (repeats folded; GIF cuts alpha at 128) vs re-decoded. */
static void roundtrip(const char *src, const char *name, pd_format fmt,
                      double min_psnr, const pd_options *o) {
  const int gif = fmt == PD_FMT_GIF;
  const char *ext = gif ? "gif" : fmt == PD_FMT_PNG ? "png" : "webp";
  size_t n;
  uint8_t *d = read_file(src, &n);
  pd_anim a, b;
  if (!d || pd_decode_anim(d, n, &a)) {
    check(0, "%s rt %s: cannot read source", ext, name);
    free(d);
    return;
  }
  free(d);
  uint8_t *enc;
  size_t elen;
  int err = pd_encode_anim(&a, fmt, o, &enc, &elen);
  if (err || pd_decode_anim(enc, elen, &b)) {
    check(0, "%s rt %s: encode err=%d", ext, name, err);
    pd_anim_free(&a);
    if (!err) pd_free(enc);
    return;
  }
  char path[512];
  snprintf(path, sizeof(path), OUT "rt_%s.%s", name, ext);
  write_file(path, enc, elen);
  pd_free(enc);
  size_t np = (size_t)a.width * a.height;
  uint8_t *prev = (uint8_t *)malloc(np * 4), *cur = (uint8_t *)malloc(np * 4);
  int worst = 0, bad = b.width != a.width || b.height != a.height;
  double low = 99, still_low = 99;
  uint32_t j = 0, ta = 0, tb = 0;
  for (uint32_t i = 0; i < a.count && !bad; i++) {
    pd_image t;
    pd_image_convert(&a.frames[i].image, 4, 8, &t);
    memcpy(cur, t.pixels, np * 4);
    pd_image_free(&t);
    if (gif) binarize(cur, np);
    ta += gif ? (a.frames[i].duration + 5) / 10 : a.frames[i].duration;
    if (i && !memcmp(cur, prev, np * 4)) continue;
    if (i) j++;
    if (j >= b.count) {
      bad = 1;
      break;
    }
    pd_image got;
    if (pd_image_convert(&b.frames[j].image, 4, 8, &got)) {
      bad = 1;
      break;
    }
    int m = rgba_diff(cur, got.pixels, np);
    double ps = rgba_psnr(cur, got.pixels, np);
    pd_image_free(&got);
    if (m > worst) worst = m;
    if (ps < low) low = ps;
    if (!gif && min_psnr) {
      pd_image still = {a.width, a.height, 4, 8, cur, NULL, 0}, back;
      uint8_t *e;
      size_t el;
      if (!pd_encode(&still, fmt, o, &e, &el)) {
        if (!pd_decode(e, el, &back)) {
          pd_image t;
          if (!pd_image_convert(&back, 4, 8, &t)) {
            double sp = rgba_psnr(cur, t.pixels, np);
            if (sp < still_low) still_low = sp;
            pd_image_free(&t);
          }
          pd_image_free(&back);
        }
        pd_free(e);
      }
    }
    memcpy(prev, cur, np * 4);
  }
  for (uint32_t k = 0; k < b.count; k++)
    tb += b.frames[k].duration / (gif ? 10 : 1);
  bad |= j + 1 != b.count || ta != tb || a.loop != b.loop;
  /* lossy WebP frames should match encoding each frame as a still */
  double floor = gif ? min_psnr : still_low - 1;
  check(!bad && (min_psnr ? low >= floor : !worst),
        "%s rt %s: %u -> %u frames, %zu bytes (maxdiff %d, psnr %.1f, "
        "floor %.1f)",
        ext, name, a.count, b.count, elen, worst, low, floor);
  free(prev);
  free(cur);
  pd_anim_free(&a);
  pd_anim_free(&b);
  if (gif || !min_psnr) cmp_coalesce(path, 0, !gif);
}

static void synth_anim(void) {
  pd_anim a;
  memset(&a, 0, sizeof(a));
  a.width = 40;
  a.height = 30;
  a.loop = 5;
  uint8_t *c = (uint8_t *)calloc(40 * 30, 4);
  for (int f = 0; f < 6; f++) {
    memset(c, 0, 40 * 30 * 4);
    int k = f == 3 ? 2 : f;
    if (f != 4)
      for (int y = 5; y < 15; y++)
        for (int x = 4 * k; x < 4 * k + 10; x++) {
          uint8_t *p = c + (y * 40 + x) * 4;
          p[0] = (uint8_t)(60 * k);
          p[1] = 200;
          p[2] = (uint8_t)(x * 6);
          p[3] = 255;
        }
    pd_anim_push(&a, c, 30 + 10 * (uint32_t)f);
  }
  uint8_t *out;
  size_t len;
  if (!pd_encode_anim(&a, PD_FMT_GIF, NULL, &out, &len)) {
    write_file(OUT "s_move.gif", out, len);
    pd_free(out);
  }
  free(c);
  pd_anim_free(&a);
}

static void encode_tests(void) {
  synth_anim();
  static const struct {
    const char *src, *name;
    double psnr; /* GIF quantizes sources over 256 colors */
  } t[] = {{OUT "s_move.gif", "s_move", 0},
           {OUT "a_opt.gif", "a_opt", 0},
           {OUT "a_bg.gif", "a_bg", 0},
           {OUT "a_prev.gif", "a_prev", 0},
           {OUT "w_minsize.webp", "w_minsize", 30},
           {OUT "w_opt_lossy.webp", "w_opt_lossy", 28},
           {"test/out/formats/o_anim_opt.gif", "o_anim_opt", 0}};
  pd_options ll, lossy;
  pd_options_default(&ll);
  pd_options_default(&lossy);
  ll.lossless = 1;
  lossy.quality = 75;
  for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
    char nm[64];
    roundtrip(t[i].src, t[i].name, PD_FMT_GIF, t[i].psnr, NULL);
    snprintf(nm, sizeof(nm), "%s_apng", t[i].name);
    roundtrip(t[i].src, nm, PD_FMT_PNG, 0, NULL);
    snprintf(nm, sizeof(nm), "%s_ll", t[i].name);
    roundtrip(t[i].src, nm, PD_FMT_WEBP, 0, &ll);
    snprintf(nm, sizeof(nm), "%s_q75", t[i].name);
    roundtrip(t[i].src, nm, PD_FMT_WEBP, 30, &lossy);
  }
  ll.effort = 9;
  roundtrip(OUT "w_minsize.webp", "w_minsize_e9", PD_FMT_WEBP, 0, &ll);
  /* per-frame JPEG noise over a still background, as in screen captures */
  if (!sh("for i in 0 1 2 3 4 5; do magick " OUT "f2.png -resize 400%% -fill "
          "red -draw \"circle $((40+i*30)),60 $((55+i*30)),60\" -quality 70 "
          "JPG:- | magick - PNG24:" OUT "vn-$i.png; done && img2webp "
          "-lossless -d 80 " OUT "vn-?.png -o " OUT "noisy.webp >/dev/null "
          "2>&1")) {
    pd_options q40;
    pd_options_default(&q40);
    q40.quality = 40;
    roundtrip(OUT "noisy.webp", "noisy_q90", PD_FMT_GIF, 34, NULL);
    roundtrip(OUT "noisy.webp", "noisy_q40", PD_FMT_GIF, 34, &q40);
  }
}

/* Decodes x and y as animations and compares every frame. */
static int same_frames(const uint8_t *x, size_t xn, const uint8_t *y,
                       size_t yn, uint32_t *count, int *maxdiff) {
  pd_anim a, b;
  if (pd_decode_anim(x, xn, &a)) return 0;
  if (pd_decode_anim(y, yn, &b)) {
    pd_anim_free(&a);
    return 0;
  }
  int ok = a.count == b.count && a.width == b.width && a.height == b.height;
  *count = b.count;
  *maxdiff = 0;
  for (uint32_t i = 0; ok && i < a.count; i++) {
    pd_image p, q;
    pd_image_convert(&a.frames[i].image, 4, 8, &p);
    pd_image_convert(&b.frames[i].image, 4, 8, &q);
    int m = rgba_diff(p.pixels, q.pixels, (size_t)a.width * a.height);
    if (m > *maxdiff) *maxdiff = m;
    ok &= a.frames[i].duration == b.frames[i].duration;
    pd_image_free(&p);
    pd_image_free(&q);
  }
  ok &= a.loop == b.loop;
  pd_anim_free(&a);
  pd_anim_free(&b);
  return ok;
}

static void api_tests(void) {
  static const struct {
    const char *file;
    pd_format to;
    uint32_t frames;
  } conv[] = {{OUT "a_opt.gif", PD_FMT_WEBP, 4},
              {OUT "a_opt.gif", PD_FMT_PNG, 4},
              {OUT "ff_opt.png", PD_FMT_GIF, 4},
              {OUT "ff_opt.png", PD_FMT_WEBP, 4},
              {OUT "w_opt_lossy.webp", PD_FMT_GIF, 4},
              {OUT "w_img2webp.webp", PD_FMT_WEBP, 3},
              {OUT "a_prev.gif", PD_FMT_JPEG, 1}};
  for (size_t i = 0; i < sizeof(conv) / sizeof(conv[0]); i++) {
    size_t n, on;
    uint8_t *d = read_file(conv[i].file, &n), *o;
    pd_anim a;
    int err = d ? pd_convert(d, n, conv[i].to, NULL, &o, &on) : -1;
    uint32_t got = 0;
    if (!err && !pd_decode_anim(o, on, &a)) {
      got = a.count;
      pd_anim_free(&a);
    }
    if (!err) pd_free(o);
    check(got == conv[i].frames, "convert %s to %s keeps %u frames (%u)",
          conv[i].file, pd_format_name(conv[i].to), conv[i].frames, got);
    free(d);
  }
  static const char *opt[] = {OUT "w_opt_ll.webp", OUT "fr1.webp",
                              OUT "w_minsize.webp", OUT "w_opt_lossy.webp"};
  for (size_t i = 0; i < sizeof(opt) / sizeof(opt[0]); i++) {
    size_t n, on;
    uint8_t *d = read_file(opt[i], &n), *o;
    int err = d ? pd_optimize(d, n, NULL, &o, &on) : -1;
    uint32_t cnt = 0;
    int m = -1, lossy = strstr(opt[i], "lossy") != NULL;
    int same = !err && same_frames(d, n, o, on, &cnt, &m);
    check(same && (lossy || !m) && on <= n,
          "optimize %s: %zu -> %zu bytes, %u frames, maxdiff %d", opt[i], n,
          err ? 0 : on, cnt, m);
    if (!err) pd_free(o);
    free(d);
  }
}

int main(int argc, char **argv) {
  if (argc >= 4 && !strcmp(argv[1], "cmp")) {
    pd_image x, y;
    if (load_rgba(argv[2], &x) || load_rgba(argv[3], &y)) return 2;
    int m = x.width == y.width && x.height == y.height
                ? rgba_diff(x.pixels, y.pixels, (size_t)x.width * x.height)
                : -1;
    printf("maxdiff %d psnr %.2f\n", m,
           m < 0 ? 0 : rgba_psnr(x.pixels, y.pixels,
                                 (size_t)x.width * x.height));
    pd_image_free(&x);
    pd_image_free(&y);
    return 0;
  }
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
  if (argc < 2 || !strcmp(argv[1], "apng")) apng_tests();
  if (argc < 2 || !strcmp(argv[1], "enc")) encode_tests();
  if (argc < 2 || !strcmp(argv[1], "api")) api_tests();
  if (argc < 2 || !strcmp(argv[1], "webp")) {
    make_webp_inputs();
    webp_decode_tests();
    fuzz(OUT "w_img2webp.webp", 2000);
    fuzz(OUT "w_opt_lossy.webp", 2000);
  }
  printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail != 0;
}

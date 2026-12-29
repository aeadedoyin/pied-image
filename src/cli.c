#include "internal.h"
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

static int read_file(const char *path, uint8_t **data, size_t *len) {
  FILE *f = strcmp(path, "-") ? fopen(path, "rb") : stdin;
  if (!f) return PD_ERR_IO;
  pd_buf b = {0};
  uint8_t tmp[1 << 16];
  size_t k;
  while ((k = fread(tmp, 1, sizeof(tmp), f)) > 0)
    if (pd_buf_put(&b, tmp, k)) {
      pd_buf_free(&b);
      if (f != stdin) fclose(f);
      return PD_ERR_NOMEM;
    }
  int bad = ferror(f);
  if (f != stdin) fclose(f);
  if (bad) {
    pd_buf_free(&b);
    return PD_ERR_IO;
  }
  *data = b.p;
  *len = b.n;
  return PD_OK;
}

static int write_file(const char *path, const uint8_t *d, size_t n) {
  if (!strcmp(path, "-")) return fwrite(d, 1, n, stdout) == n ? 0 : PD_ERR_IO;
  char tmp[4200];
  if (snprintf(tmp, sizeof(tmp), "%s.pied-tmp", path) >= (int)sizeof(tmp))
    return PD_ERR_ARG;
  FILE *f = fopen(tmp, "wb");
  if (!f) return PD_ERR_IO;
  int ok = fwrite(d, 1, n, f) == n;
  ok &= fclose(f) == 0;
  /* temp file plus atomic swap: a failed write never clobbers the input */
  if (!ok || rename(tmp, path)) {
    remove(tmp);
    return PD_ERR_IO;
  }
  return PD_OK;
}

static const char *ext_of(const char *p) {
  const char *dot = strrchr(p, '.'), *slash = strrchr(p, '/');
  return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static const char *base_of(const char *p) {
  const char *s = strrchr(p, '/');
  return s ? s + 1 : p;
}

static void usage(void) {
  fprintf(stderr,
          "pied %s: zero-dependency image codec\n\n"
          "usage:\n"
          "  pied info <file>...\n"
          "  pied optimize <file>... [-o DIR | --in-place]\n"
          "  pied convert <in> <out>\n"
          "  pied convert <in>... --to FORMAT [-o DIR]\n"
          "  pied bench <file>...\n\n"
          "options:\n"
          "  -e, --effort N     0..9 compression effort (default 6)\n"
          "  -q, --quality N    1..100 for lossy formats (default 90)\n"
          "  -j, --threads N    worker threads (default: all cores)\n"
          "  --lossless         lossless where the format allows (webp, avif)\n"
          "  --baseline         baseline jpeg (default is progressive)\n"
          "  --subsample N      jpeg/avif chroma: 444, 422, 420\n"
          "  --strip            drop metadata\n\n"
          "formats: png jpeg webp avif gif bmp tga pnm qoi tiff ico icns pied\n"
          "decode only: heic heif jxl svg\n",
          PD_VERSION);
}

enum { M_OPTIMIZE, M_CONVERT, M_INFO, M_BENCH };

typedef struct {
  const char *in;
  char out[4096];
  int mode;
  pd_format to;
  size_t in_len, out_len;
  double ms;
  int err;
  pd_format fmt;
  uint32_t w, h, ch, depth, frames;
} job;

typedef struct {
  job *jobs;
  pd_options opt;
} batch;

static void run_job(void *vctx, int i) {
  batch *b = (batch *)vctx;
  job *j = &b->jobs[i];
  uint8_t *d = NULL, *o = NULL;
  size_t n = 0, on = 0;
  if ((j->err = read_file(j->in, &d, &n))) return;
  j->in_len = n;
  j->fmt = pd_detect(d, n);
  double t0 = now();
  if (j->mode == M_INFO) {
    pd_anim a;
    if (!(j->err = pd_decode_anim(d, n, &a))) {
      j->w = a.width;
      j->h = a.height;
      j->ch = a.frames[0].image.channels;
      j->depth = a.frames[0].image.depth;
      j->frames = a.count;
      pd_anim_free(&a);
    }
  } else if (j->mode == M_OPTIMIZE) {
    j->err = pd_optimize(d, n, &b->opt, &o, &on);
  } else {
    j->err = pd_convert(d, n, j->to, &b->opt, &o, &on);
  }
  j->ms = (now() - t0) * 1e3;
  free(d);
  if (!j->err && o) {
    j->out_len = on;
    j->err = write_file(j->out, o, on);
  }
  pd_free(o);
}

static int bench_file(const char *path, const pd_options *opt) {
  uint8_t *d;
  size_t n;
  int err = read_file(path, &d, &n);
  if (err) return err;
  pd_image img;
  double t0 = now();
  err = pd_decode(d, n, &img);
  double td = now() - t0;
  if (err) {
    free(d);
    return err;
  }
  double mp = (double)img.width * img.height / 1e6;
  printf("%s: %s %ux%u ch%u d%u, decode %.1f ms (%.1f MP/s)\n", path,
         pd_format_name(pd_detect(d, n)), img.width, img.height,
         img.channels, img.depth, td * 1e3, mp / td);
  static const pd_format fmts[] = {PD_FMT_PNG, PD_FMT_PIED, PD_FMT_WEBP,
                                   PD_FMT_JPEG, PD_FMT_QOI};
  for (size_t k = 0; k < sizeof(fmts) / sizeof(fmts[0]); k++) {
    uint8_t *o;
    size_t on;
    t0 = now();
    int e = pd_encode(&img, fmts[k], opt, &o, &on);
    double te = now() - t0;
    if (e) {
      printf("  %-5s encode: %s\n", pd_format_name(fmts[k]), pd_strerror(e));
      continue;
    }
    pd_image back;
    t0 = now();
    e = pd_decode(o, on, &back);
    double tb = now() - t0;
    printf("  %-5s %10zu bytes %6.3f bpp  enc %8.1f ms  dec %7.1f ms\n",
           pd_format_name(fmts[k]), on, 8.0 * on / (mp * 1e6), te * 1e3,
           tb * 1e3);
    if (!e) pd_image_free(&back);
    pd_free(o);
  }
  pd_image_free(&img);
  free(d);
  return PD_OK;
}

static int is_dir(const char *p) {
  struct stat st;
  return !stat(p, &st) && S_ISDIR(st.st_mode);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    usage();
    return 2;
  }
  const char *cmd = argv[1];
  int mode;
  if (!strcmp(cmd, "optimize") || !strcmp(cmd, "opt")) mode = M_OPTIMIZE;
  else if (!strcmp(cmd, "convert")) mode = M_CONVERT;
  else if (!strcmp(cmd, "info")) mode = M_INFO;
  else if (!strcmp(cmd, "bench")) mode = M_BENCH;
  else if (!strcmp(cmd, "--version") || !strcmp(cmd, "-v")) {
    printf("%s\n", PD_VERSION);
    return 0;
  } else {
    usage();
    return 2;
  }
  batch b;
  pd_options_default(&b.opt);
  const char *outdir = NULL, *to = NULL;
  int inplace = 0, nin = 0;
  const char **ins = (const char **)calloc((size_t)argc, sizeof(char *));
  if (!ins) return 1;
  for (int i = 2; i < argc; i++) {
    const char *a = argv[i];
    const char *v = i + 1 < argc ? argv[i + 1] : NULL;
#define TAKE(s, l) ((!strcmp(a, s) || !strcmp(a, l)) && v && ++i)
    if (TAKE("-e", "--effort")) b.opt.effort = atoi(v);
    else if (TAKE("-q", "--quality")) b.opt.quality = atoi(v);
    else if (TAKE("-j", "--threads")) b.opt.threads = atoi(v);
    else if (TAKE("-o", "--out")) outdir = v;
    else if (TAKE("-f", "--to")) to = v;
    else if (TAKE("-s", "--subsample")) b.opt.subsample = atoi(v);
    else if (!strcmp(a, "--lossless")) b.opt.lossless = 1;
    else if (!strcmp(a, "--progressive")) b.opt.progressive = 1;
    else if (!strcmp(a, "--baseline")) b.opt.progressive = -1;
    else if (!strcmp(a, "--strip")) b.opt.strip = 1;
    else if (!strcmp(a, "--in-place")) inplace = 1;
    else if (a[0] == '-' && a[1]) {
      fprintf(stderr, "unknown option %s\n", a);
      return 2;
    } else ins[nin++] = a;
#undef TAKE
  }
  if (!nin) {
    usage();
    return 2;
  }
  if (mode == M_BENCH) {
    int rc = 0;
    for (int i = 0; i < nin; i++)
      if (bench_file(ins[i], &b.opt)) {
        fprintf(stderr, "%s: failed\n", ins[i]);
        rc = 1;
      }
    return rc;
  }
  const char *single_out = NULL;
  if (mode == M_CONVERT && !to && nin == 2 && !outdir) {
    single_out = ins[1];
    to = ext_of(single_out);
    nin = 1;
  } else if (mode == M_CONVERT && !to) {
    fprintf(stderr, "convert needs <in> <out> or --to FORMAT\n");
    return 2;
  }
  pd_format tofmt = to ? pd_format_from_name(to) : PD_FMT_UNKNOWN;
  if (mode == M_CONVERT && tofmt == PD_FMT_UNKNOWN) {
    fprintf(stderr, "unknown output format '%s'\n", to);
    return 2;
  }
  if (mode == M_OPTIMIZE && !inplace && !outdir) {
    fprintf(stderr, "optimize needs -o DIR or --in-place\n");
    return 2;
  }
  if (outdir && !is_dir(outdir) && mkdir(outdir, 0755)) {
    fprintf(stderr, "cannot create %s\n", outdir);
    return 1;
  }
  job *jobs = (job *)calloc((size_t)nin, sizeof(job));
  if (!jobs) return 1;
  for (int i = 0; i < nin; i++) {
    job *j = &jobs[i];
    j->in = ins[i];
    j->mode = mode;
    j->to = tofmt;
    if (single_out) {
      snprintf(j->out, sizeof(j->out), "%s", single_out);
    } else if (mode == M_CONVERT) {
      const char *bn = base_of(ins[i]);
      const char *e = ext_of(bn);
      int stem = *e ? (int)(e - bn - 1) : (int)strlen(bn);
      snprintf(j->out, sizeof(j->out), "%s%s%.*s.%s", outdir ? outdir : ".",
               "/", stem, bn, to);
    } else if (mode == M_OPTIMIZE) {
      if (inplace)
        snprintf(j->out, sizeof(j->out), "%s", ins[i]);
      else
        snprintf(j->out, sizeof(j->out), "%s/%s", outdir, base_of(ins[i]));
    }
  }
  int ncpu = b.opt.threads > 0 ? b.opt.threads : pd_cpu_count();
  int outer = nin < ncpu ? nin : ncpu;
  b.opt.threads = (ncpu + outer - 1) / outer;
  b.jobs = jobs;
  double t0 = now();
  pd_parallel_for(nin, outer, run_job, &b);
  double total = now() - t0;
  int rc = 0;
  size_t sin = 0, sout = 0;
  for (int i = 0; i < nin; i++) {
    job *j = &jobs[i];
    if (j->err) {
      fprintf(stderr, "%s: %s\n", j->in, pd_strerror(j->err));
      rc = 1;
      continue;
    }
    if (mode == M_INFO) {
      printf("%s: %s %ux%u, %u channel%s, %u-bit, %zu bytes", j->in,
             pd_format_name(j->fmt), j->w, j->h, j->ch, j->ch > 1 ? "s" : "",
             j->depth, j->in_len);
      if (j->frames > 1) printf(", %u frames", j->frames);
      printf("\n");
      continue;
    }
    sin += j->in_len;
    sout += j->out_len;
    printf("%s -> %s  %zu -> %zu bytes (%+.1f%%)  %.0f ms\n", j->in, j->out,
           j->in_len, j->out_len,
           j->in_len ? 100.0 * ((double)j->out_len - j->in_len) / j->in_len : 0,
           j->ms);
  }
  if (mode != M_INFO && nin > 1)
    printf("total: %d files, %zu -> %zu bytes (%+.1f%%) in %.2f s\n", nin, sin,
           sout, sin ? 100.0 * ((double)sout - sin) / sin : 0, total);
  free(jobs);
  free(ins);
  return rc;
}

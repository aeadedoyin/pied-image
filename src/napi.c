/* Node-API is a stable C ABI in Node and Bun: these replace node_api.h */
#include "internal.h"
#include <stdbool.h>
#include <stdio.h>

typedef struct napi_env__ *napi_env;
typedef struct napi_value__ *napi_value;
typedef struct napi_ref__ *napi_ref;
typedef struct napi_callback_info__ *napi_callback_info;
typedef struct napi_deferred__ *napi_deferred;
typedef struct napi_async_work__ *napi_async_work;
typedef napi_value (*napi_callback)(napi_env, napi_callback_info);
typedef void (*napi_finalize)(napi_env, void *, void *);
typedef void (*napi_async_execute_callback)(napi_env, void *);
typedef void (*napi_async_complete_callback)(napi_env, int, void *);

enum { NAPI_NUMBER = 3, NAPI_BOOLEAN = 2, NAPI_STRING = 4, NAPI_OBJECT = 6 };

extern int napi_get_cb_info(napi_env, napi_callback_info, size_t *,
                            napi_value *, napi_value *, void **);
extern int napi_create_function(napi_env, const char *, size_t, napi_callback,
                                void *, napi_value *);
extern int napi_set_named_property(napi_env, napi_value, const char *,
                                   napi_value);
extern int napi_get_named_property(napi_env, napi_value, const char *,
                                   napi_value *);
extern int napi_has_named_property(napi_env, napi_value, const char *,
                                   bool *);
extern int napi_typeof(napi_env, napi_value, int *);
extern int napi_get_value_int32(napi_env, napi_value, int32_t *);
extern int napi_get_value_uint32(napi_env, napi_value, uint32_t *);
extern int napi_get_value_bool(napi_env, napi_value, bool *);
extern int napi_get_value_string_utf8(napi_env, napi_value, char *, size_t,
                                      size_t *);
extern int napi_get_value_double(napi_env, napi_value, double *);
extern int napi_create_uint32(napi_env, uint32_t, napi_value *);
extern int napi_get_boolean(napi_env, bool, napi_value *);
extern int napi_create_string_utf8(napi_env, const char *, size_t,
                                   napi_value *);
extern int napi_create_object(napi_env, napi_value *);
extern int napi_create_array_with_length(napi_env, size_t, napi_value *);
extern int napi_set_element(napi_env, napi_value, uint32_t, napi_value);
extern int napi_get_element(napi_env, napi_value, uint32_t, napi_value *);
extern int napi_get_array_length(napi_env, napi_value, uint32_t *);
extern int napi_is_array(napi_env, napi_value, bool *);
extern int napi_is_typedarray(napi_env, napi_value, bool *);
extern int napi_get_typedarray_info(napi_env, napi_value, int *, size_t *,
                                    void **, napi_value *, size_t *);
extern int napi_create_buffer_copy(napi_env, size_t, const void *, void **,
                                   napi_value *);
extern int napi_create_external_buffer(napi_env, size_t, void *,
                                       napi_finalize, void *, napi_value *);
extern int napi_throw_error(napi_env, const char *, const char *);
extern int napi_create_error(napi_env, napi_value, napi_value, napi_value *);
extern int napi_create_promise(napi_env, napi_deferred *, napi_value *);
extern int napi_resolve_deferred(napi_env, napi_deferred, napi_value);
extern int napi_reject_deferred(napi_env, napi_deferred, napi_value);
extern int napi_create_async_work(napi_env, napi_value, napi_value,
                                  napi_async_execute_callback,
                                  napi_async_complete_callback, void *,
                                  napi_async_work *);
extern int napi_queue_async_work(napi_env, napi_async_work);
extern int napi_delete_async_work(napi_env, napi_async_work);
extern int napi_create_reference(napi_env, napi_value, uint32_t, napi_ref *);
extern int napi_delete_reference(napi_env, napi_ref);
extern int napi_get_undefined(napi_env, napi_value *);

enum {
  OP_DECODE,
  OP_ENCODE,
  OP_CONVERT,
  OP_OPTIMIZE,
  OP_DECODE_ANIM,
  OP_ENCODE_ANIM,
  OP_RENDER,
  OP_TEXT
};

static int get_bytes(napi_env env, napi_value v, const uint8_t **p,
                     size_t *n) {
  bool is = false;
  if (napi_is_typedarray(env, v, &is) || !is) return 0;
  int type;
  void *data;
  napi_value ab;
  size_t off;
  if (napi_get_typedarray_info(env, v, &type, n, &data, &ab, &off)) return 0;
  if (type != 1 && type != 2) return 0;
  *p = (const uint8_t *)data;
  return 1;
}

static int get_int(napi_env env, napi_value obj, const char *k, int *out) {
  bool has = false;
  napi_value v;
  int t;
  if (napi_has_named_property(env, obj, k, &has) || !has) return 0;
  if (napi_get_named_property(env, obj, k, &v) || napi_typeof(env, v, &t))
    return 0;
  if (t == NAPI_NUMBER) {
    int32_t i;
    if (!napi_get_value_int32(env, v, &i)) *out = i;
    return 1;
  }
  if (t == NAPI_BOOLEAN) {
    bool b;
    if (!napi_get_value_bool(env, v, &b)) *out = b;
    return 1;
  }
  return 0;
}

static void read_opts(napi_env env, napi_value v, pd_options *o) {
  pd_options_default(o);
  int t;
  if (!v || napi_typeof(env, v, &t) || t != NAPI_OBJECT) return;
  get_int(env, v, "effort", &o->effort);
  get_int(env, v, "quality", &o->quality);
  get_int(env, v, "threads", &o->threads);
  get_int(env, v, "lossless", &o->lossless);
  get_int(env, v, "strip", &o->strip);
  if (get_int(env, v, "progressive", &o->progressive) && !o->progressive)
    o->progressive = -1;
  get_int(env, v, "subsample", &o->subsample);
  get_int(env, v, "palette", &o->palette);
}

static pd_format read_fmt(napi_env env, napi_value v) {
  char s[32];
  size_t n;
  int t;
  if (!v || napi_typeof(env, v, &t) || t != NAPI_STRING) return PD_FMT_UNKNOWN;
  if (napi_get_value_string_utf8(env, v, s, sizeof(s), &n)) return PD_FMT_UNKNOWN;
  return pd_format_from_name(s);
}

static void free_cb(napi_env env, void *data, void *hint) {
  (void)env;
  (void)hint;
  free(data);
}

static napi_value give_buffer(napi_env env, uint8_t *p, size_t n) {
  napi_value out = NULL;
  if (!p || !n) {
    void *dst;
    napi_create_buffer_copy(env, 0, "", &dst, &out);
    free(p);
    return out;
  }
  if (napi_create_external_buffer(env, n, p, free_cb, NULL, &out)) {
    void *dst;
    napi_create_buffer_copy(env, n, p, &dst, &out);
    free(p);
  }
  return out;
}

/* data holds n bytes, encoded or raw; the object takes them over */
static napi_value sized_object(napi_env env, pd_image *img, size_t n) {
  napi_value o, v;
  napi_create_object(env, &o);
  napi_create_uint32(env, img->width, &v);
  napi_set_named_property(env, o, "width", v);
  napi_create_uint32(env, img->height, &v);
  napi_set_named_property(env, o, "height", v);
  napi_create_uint32(env, img->channels, &v);
  napi_set_named_property(env, o, "channels", v);
  napi_create_uint32(env, img->depth, &v);
  napi_set_named_property(env, o, "depth", v);
  napi_set_named_property(env, o, "data", give_buffer(env, img->pixels, n));
  img->pixels = NULL;
  if (img->icc_len) {
    napi_set_named_property(env, o, "icc",
                            give_buffer(env, img->icc, img->icc_len));
    img->icc = NULL;
  }
  pd_image_free(img);
  return o;
}

static napi_value image_object(napi_env env, pd_image *img) {
  return sized_object(env, img, pd_image_stride(img) * img->height);
}

static napi_value anim_object(napi_env env, pd_anim *a) {
  napi_value o, v, frames;
  napi_create_object(env, &o);
  napi_create_uint32(env, a->width, &v);
  napi_set_named_property(env, o, "width", v);
  napi_create_uint32(env, a->height, &v);
  napi_set_named_property(env, o, "height", v);
  napi_create_uint32(env, a->loop, &v);
  napi_set_named_property(env, o, "loop", v);
  if (a->icc_len) {
    napi_set_named_property(env, o, "icc",
                            give_buffer(env, a->icc, a->icc_len));
    a->icc = NULL;
    a->icc_len = 0;
  }
  napi_create_array_with_length(env, a->count, &frames);
  for (uint32_t i = 0; i < a->count; i++) {
    napi_value f = image_object(env, &a->frames[i].image);
    napi_create_uint32(env, a->frames[i].duration, &v);
    napi_set_named_property(env, f, "duration", v);
    napi_set_element(env, frames, i, f);
  }
  napi_set_named_property(env, o, "frames", frames);
  pd_anim_free(a);
  return o;
}

static int read_image(napi_env env, napi_value v, pd_image *img) {
  memset(img, 0, sizeof(*img));
  int t;
  if (napi_typeof(env, v, &t) || t != NAPI_OBJECT) return PD_ERR_ARG;
  int w = 0, h = 0, ch = 0, depth = 8;
  get_int(env, v, "width", &w);
  get_int(env, v, "height", &h);
  get_int(env, v, "channels", &ch);
  get_int(env, v, "depth", &depth);
  napi_value data;
  const uint8_t *p;
  size_t n;
  if (napi_get_named_property(env, v, "data", &data) ||
      !get_bytes(env, data, &p, &n))
    return PD_ERR_ARG;
  if (w <= 0 || h <= 0 || ch < 1 || ch > 4 || (depth != 8 && depth != 16))
    return PD_ERR_ARG;
  if ((uint64_t)w * h * ch * (depth / 8) != n) return PD_ERR_ARG;
  img->width = (uint32_t)w;
  img->height = (uint32_t)h;
  img->channels = (uint32_t)ch;
  img->depth = (uint32_t)depth;
  img->pixels = (uint8_t *)p;
  return PD_OK;
}

/* Frames borrow the JS buffers; free only a->frames afterwards. */
static int read_anim(napi_env env, napi_value v, pd_anim *a) {
  memset(a, 0, sizeof(*a));
  napi_value frames, f;
  bool isarr = false;
  uint32_t n = 0;
  int t;
  if (napi_typeof(env, v, &t) || t != NAPI_OBJECT ||
      napi_get_named_property(env, v, "frames", &frames) ||
      napi_is_array(env, frames, &isarr) || !isarr ||
      napi_get_array_length(env, frames, &n) || !n)
    return PD_ERR_ARG;
  a->frames = (pd_frame *)calloc(n, sizeof(pd_frame));
  if (!a->frames) return PD_ERR_NOMEM;
  a->count = n;
  for (uint32_t i = 0; i < n; i++) {
    int dur = 100;
    if (napi_get_element(env, frames, i, &f) ||
        read_image(env, f, &a->frames[i].image))
      return PD_ERR_ARG;
    get_int(env, f, "duration", &dur);
    a->frames[i].duration = dur < 0 ? 0 : (uint32_t)dur;
  }
  int w = (int)a->frames[0].image.width, h = (int)a->frames[0].image.height;
  int loop = 0;
  get_int(env, v, "width", &w);
  get_int(env, v, "height", &h);
  get_int(env, v, "loop", &loop);
  a->width = (uint32_t)w;
  a->height = (uint32_t)h;
  a->loop = loop < 0 ? 0 : (uint32_t)loop;
  for (uint32_t i = 0; i < n; i++)
    if (a->frames[i].image.width != a->width ||
        a->frames[i].image.height != a->height)
      return PD_ERR_ARG;
  napi_value icc;
  bool has = false;
  const uint8_t *p;
  size_t len;
  if (!napi_has_named_property(env, v, "icc", &has) && has &&
      !napi_get_named_property(env, v, "icc", &icc) &&
      get_bytes(env, icc, &p, &len)) {
    a->icc = (uint8_t *)p;
    a->icc_len = len;
  }
  return PD_OK;
}

static int get_obj(napi_env env, napi_value v, const char *k,
                   napi_value *out) {
  bool has = false;
  int t;
  return !napi_has_named_property(env, v, k, &has) && has &&
         !napi_get_named_property(env, v, k, out) &&
         !napi_typeof(env, *out, &t) && t == NAPI_OBJECT;
}

static double get_num(napi_env env, napi_value v, const char *k, double def) {
  napi_value x;
  bool has = false;
  double d;
  if (napi_has_named_property(env, v, k, &has) || !has ||
      napi_get_named_property(env, v, k, &x) ||
      napi_get_value_double(env, x, &d))
    return def;
  return d;
}

static void get_u32(napi_env env, napi_value v, const char *k, uint32_t *out) {
  double d = get_num(env, v, k, 0);
  *out = d > 0 && d < 4294967295.0 ? (uint32_t)d : 0;
}

static void get_rect(napi_env env, napi_value v, const char *k, pd_rect *r) {
  napi_value o;
  if (!get_obj(env, v, k, &o)) return;
  get_u32(env, o, "x", &r->x);
  get_u32(env, o, "y", &r->y);
  get_u32(env, o, "width", &r->width);
  get_u32(env, o, "height", &r->height);
}

static int read_overlay(napi_env env, napi_value v, pd_overlay *o,
                        pd_image *img) {
  napi_value in, at;
  if (!get_obj(env, v, "input", &in)) return PD_ERR_ARG;
  if (!get_bytes(env, in, &o->data, &o->len)) {
    if (read_image(env, in, img)) return PD_ERR_ARG;
    o->image = img;
  }
  o->opacity = get_num(env, v, "opacity", 1);
  get_int(env, v, "gravity", &o->gravity);
  get_int(env, v, "placed", &o->placed);
  o->left = (int32_t)get_num(env, v, "left", 0);
  o->top = (int32_t)get_num(env, v, "top", 0);
  o->width = get_num(env, v, "width", 0);
  o->height = get_num(env, v, "height", 0);
  o->rotate = get_num(env, v, "rotate", 0);
  if (get_obj(env, v, "centers", &at)) {
    enum { FLOAT64 = 8 };
    int type;
    size_t n, off;
    void *data;
    napi_value ab;
    bool is = false;
    if (napi_is_typedarray(env, at, &is) || !is ||
        napi_get_typedarray_info(env, at, &type, &n, &data, &ab, &off) ||
        type != FLOAT64)
      return PD_ERR_ARG;
    o->centers = (const double *)data;
    o->ncenters = (uint32_t)(n / 2);
  }
  return PD_OK;
}

typedef struct {
  pd_ops ops;
  pd_overlay *over;
  pd_image *imgs;
} render_t;

static void render_free(render_t *r) {
  free(r->over);
  free(r->imgs);
  r->over = NULL;
  r->imgs = NULL;
}

/* overlay buffers stay owned by the options object */
static int read_render(napi_env env, napi_value v, render_t *r) {
  int t;
  pd_ops *o = &r->ops;
  memset(r, 0, sizeof(*r));
  o->background[3] = 255;
  o->strict = 1;
  if (!v || napi_typeof(env, v, &t) || t != NAPI_OBJECT) return PD_OK;
  get_int(env, v, "autoOrient", &o->auto_orient);
  get_rect(env, v, "crop", &o->crop);
  get_u32(env, v, "width", &o->width);
  get_u32(env, v, "height", &o->height);
  get_int(env, v, "fit", &o->fit);
  get_int(env, v, "gravity", &o->gravity);
  get_int(env, v, "kernel", &o->kernel);
  get_int(env, v, "noEnlarge", &o->no_enlarge);
  get_int(env, v, "noReduce", &o->no_reduce);
  get_rect(env, v, "extract", &o->extract);
  get_int(env, v, "alpha", &o->alpha);
  get_int(env, v, "rgb8", &o->rgb8);
  get_int(env, v, "keepIcc", &o->keep_icc);
  get_int(env, v, "strict", &o->strict);
  double mp = get_num(env, v, "maxPixels", 0);
  o->max_pixels = mp > 0 && mp < 1e15 ? (uint64_t)mp : 0;
  napi_value a, e;
  const uint8_t *bg;
  size_t n;
  if (get_obj(env, v, "background", &a) && get_bytes(env, a, &bg, &n) && n == 4)
    memcpy(o->background, bg, 4);
  bool isarr = false;
  uint32_t k = 0;
  if (!get_obj(env, v, "overlays", &a) || napi_is_array(env, a, &isarr) ||
      !isarr || napi_get_array_length(env, a, &k) || !k)
    return PD_OK;
  r->over = (pd_overlay *)calloc(k, sizeof(pd_overlay));
  r->imgs = (pd_image *)calloc(k, sizeof(pd_image));
  int err = r->over && r->imgs ? PD_OK : PD_ERR_NOMEM;
  for (uint32_t i = 0; i < k && !err; i++)
    err = napi_get_element(env, a, i, &e) ||
                  read_overlay(env, e, &r->over[i], &r->imgs[i])
              ? PD_ERR_ARG
              : PD_OK;
  if (err) render_free(r);
  o->overlays = r->over;
  o->noverlays = k;
  return err;
}

/* copies the string, so nothing has to stay referenced but the font */
static int read_text(napi_env env, napi_value v, pd_text *t) {
  napi_value x;
  size_t n = 0;
  memset(t, 0, sizeof(*t));
  if (napi_get_named_property(env, v, "text", &x) ||
      napi_get_value_string_utf8(env, x, NULL, 0, &n))
    return PD_ERR_ARG;
  char *s = (char *)malloc(n + 1);
  if (!s) return PD_ERR_NOMEM;
  napi_get_value_string_utf8(env, x, s, n + 1, &n);
  t->text = s;
  t->size = get_num(env, v, "size", 64);
  t->color[3] = 255;
  const uint8_t *c;
  if (get_obj(env, v, "color", &x) && get_bytes(env, x, &c, &n) && n == 4)
    memcpy(t->color, c, 4);
  t->bold = 1;
  get_int(env, v, "bold", &t->bold);
  int serif = 0, mono = 0;
  get_int(env, v, "serif", &serif);
  get_int(env, v, "mono", &mono);
  t->family = mono ? "mono" : serif ? "serif" : NULL;
  if (get_obj(env, v, "font", &x)) get_bytes(env, x, &t->font, &t->font_len);
  return PD_OK;
}

typedef struct {
  napi_ref ref;
  const uint8_t *in;
  size_t inlen;
  pd_image src;
  uint8_t *out;
  size_t outlen;
  pd_image img;
  pd_anim anim;
  pd_text text;
  int err;
} item;

static void item_free(int op, item *it) {
  free(it->out);
  it->out = NULL;
  free((char *)(uintptr_t)it->text.text);
  it->text.text = NULL;
  pd_image_free(&it->img);
  if (op == OP_ENCODE_ANIM) free(it->anim.frames);
  else pd_anim_free(&it->anim);
  memset(&it->anim, 0, sizeof(it->anim));
}

typedef struct {
  napi_async_work work;
  napi_deferred def;
  int op, single, n;
  pd_format fmt;
  pd_options opt;
  render_t render;
  napi_ref opt_ref;
  item *items;
} ajob;

static void run_render(ajob *j, item *it) {
  pd_ops o = j->render.ops;
  o.threads = j->opt.threads;
  it->err = it->in ? pd_render(it->in, it->inlen, &o, &it->img)
                   : pd_render_image(&it->src, &o, &it->img);
  if (it->err || j->fmt == PD_FMT_UNKNOWN) return;
  it->err = pd_encode(&it->img, j->fmt, &j->opt, &it->out, &it->outlen);
  free(it->img.pixels);
  it->img.pixels = NULL;
}

static void run_item(void *ctx, int i) {
  ajob *j = (ajob *)ctx;
  item *it = &j->items[i];
  switch (j->op) {
  case OP_DECODE:
    it->err = pd_decode(it->in, it->inlen, &it->img);
    break;
  case OP_ENCODE:
    it->err = pd_encode(&it->src, j->fmt, &j->opt, &it->out, &it->outlen);
    break;
  case OP_CONVERT:
    it->err = pd_convert(it->in, it->inlen, j->fmt, &j->opt, &it->out,
                         &it->outlen);
    break;
  case OP_DECODE_ANIM:
    it->err = pd_decode_anim(it->in, it->inlen, &it->anim);
    break;
  case OP_ENCODE_ANIM:
    it->err = pd_encode_anim(&it->anim, j->fmt, &j->opt, &it->out,
                             &it->outlen);
    break;
  case OP_RENDER:
    run_render(j, it);
    break;
  case OP_TEXT:
    it->err = pd_draw_text(&it->text, &it->img);
    break;
  default:
    it->err = pd_optimize(it->in, it->inlen, &j->opt, &it->out, &it->outlen);
  }
}

static void exec_cb(napi_env env, void *data) {
  (void)env;
  ajob *j = (ajob *)data;
  int ncpu = j->opt.threads > 0 ? j->opt.threads : pd_cpu_count();
  int outer = j->n < ncpu ? j->n : ncpu;
  if (outer < 1) outer = 1;
  pd_options saved = j->opt;
  j->opt.threads = (ncpu + outer - 1) / outer;
  pd_parallel_for(j->n, outer, run_item, j);
  j->opt.threads = saved.threads;
}

static napi_value make_error(napi_env env, int err, int index) {
  char msg[128];
  if (index >= 0)
    snprintf(msg, sizeof(msg), "pied: item %d: %s", index, pd_strerror(err));
  else
    snprintf(msg, sizeof(msg), "pied: %s", pd_strerror(err));
  napi_value m, e;
  napi_create_string_utf8(env, msg, strlen(msg), &m);
  napi_create_error(env, NULL, m, &e);
  return e;
}

static napi_value item_result(napi_env env, ajob *j, item *it) {
  if (j->op == OP_DECODE || j->op == OP_TEXT)
    return image_object(env, &it->img);
  if (j->op == OP_RENDER) {
    if (!it->out) return image_object(env, &it->img);
    it->img.pixels = it->out;
    it->out = NULL;
    return sized_object(env, &it->img, it->outlen);
  }
  if (j->op == OP_DECODE_ANIM) return anim_object(env, &it->anim);
  napi_value b = give_buffer(env, it->out, it->outlen);
  it->out = NULL;
  return b;
}

static void done_cb(napi_env env, int status, void *data) {
  (void)status;
  ajob *j = (ajob *)data;
  if (j->single) {
    item *it = &j->items[0];
    if (it->err)
      napi_reject_deferred(env, j->def, make_error(env, it->err, -1));
    else
      napi_resolve_deferred(env, j->def, item_result(env, j, it));
  } else {
    napi_value arr;
    napi_create_array_with_length(env, (size_t)j->n, &arr);
    for (int i = 0; i < j->n; i++) {
      item *it = &j->items[i];
      napi_set_element(env, arr, (uint32_t)i,
                       it->err ? make_error(env, it->err, i)
                               : item_result(env, j, it));
    }
    napi_resolve_deferred(env, j->def, arr);
  }
  for (int i = 0; i < j->n; i++) {
    if (j->items[i].ref) napi_delete_reference(env, j->items[i].ref);
    item_free(j->op, &j->items[i]);
  }
  if (j->opt_ref) napi_delete_reference(env, j->opt_ref);
  render_free(&j->render);
  napi_delete_async_work(env, j->work);
  free(j->items);
  free(j);
}

static int read_input(napi_env env, int op, napi_value v, item *it) {
  if (op == OP_ENCODE) return !read_image(env, v, &it->src);
  if (op == OP_ENCODE_ANIM) return !read_anim(env, v, &it->anim);
  if (op == OP_TEXT) return !read_text(env, v, &it->text);
  if (op == OP_RENDER && !read_image(env, v, &it->src)) return 1;
  return get_bytes(env, v, &it->in, &it->inlen);
}

/* run(op, inputs, format, options) -> Promise */
static napi_value js_run(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {0};
  napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
  int32_t op = OP_OPTIMIZE;
  if (argc < 2 || napi_get_value_int32(env, argv[0], &op)) {
    napi_throw_error(env, NULL, "pied: run(op, inputs, format, options)");
    return NULL;
  }
  ajob *j = (ajob *)calloc(1, sizeof(ajob));
  if (!j) {
    napi_throw_error(env, NULL, "pied: out of memory");
    return NULL;
  }
  j->op = op;
  j->fmt = argc > 2 ? read_fmt(env, argv[2]) : PD_FMT_UNKNOWN;
  read_opts(env, argc > 3 ? argv[3] : NULL, &j->opt);
  bool isarr = false;
  napi_is_array(env, argv[1], &isarr);
  uint32_t n = 1;
  if (isarr) napi_get_array_length(env, argv[1], &n);
  j->single = !isarr;
  j->n = (int)n;
  j->items = (item *)calloc(n ? n : 1, sizeof(item));
  if (!j->items) {
    free(j);
    napi_throw_error(env, NULL, "pied: out of memory");
    return NULL;
  }
  int needs_fmt = op == OP_ENCODE || op == OP_CONVERT || op == OP_ENCODE_ANIM;
  if (needs_fmt && j->fmt == PD_FMT_UNKNOWN) {
    free(j->items);
    free(j);
    napi_throw_error(env, NULL, "pied: unknown output format");
    return NULL;
  }
  if (op == OP_RENDER && argc > 3) {
    int e = read_render(env, argv[3], &j->render);
    if (e || napi_create_reference(env, argv[3], 1, &j->opt_ref)) {
      render_free(&j->render);
      free(j->items);
      free(j);
      napi_throw_error(env, NULL, "pied: bad render options");
      return NULL;
    }
  }
  for (uint32_t i = 0; i < n; i++) {
    napi_value v = argv[1];
    if (isarr) napi_get_element(env, argv[1], i, &v);
    item *it = &j->items[i];
    napi_value keep = v;
    int ok = read_input(env, op, v, it);
    if (ok && it->src.pixels)
      ok = !napi_get_named_property(env, v, "data", &keep);
    if (ok) ok = !napi_create_reference(env, keep, 1, &it->ref);
    if (!ok) {
      for (uint32_t k = 0; k <= i; k++) {
        if (j->items[k].ref) napi_delete_reference(env, j->items[k].ref);
        item_free(op, &j->items[k]);
      }
      render_free(&j->render);
      free(j->items);
      free(j);
      napi_throw_error(env, NULL,
                       op == OP_ENCODE
                           ? "pied: expected {width,height,channels,depth,data}"
                       : op == OP_ENCODE_ANIM
                           ? "pied: expected {frames: [image...]} of one size"
                           : "pied: expected a Buffer or Uint8Array");
      return NULL;
    }
  }
  napi_value promise, name;
  napi_create_promise(env, &j->def, &promise);
  napi_create_string_utf8(env, "pied", 4, &name);
  napi_create_async_work(env, NULL, name, exec_cb, done_cb, j, &j->work);
  napi_queue_async_work(env, j->work);
  return promise;
}

/* runSync(op, input, format, options) */
static napi_value js_run_sync(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {0};
  napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
  int32_t op = OP_OPTIMIZE;
  if (argc < 2 || napi_get_value_int32(env, argv[0], &op)) {
    napi_throw_error(env, NULL, "pied: runSync(op, input, format, options)");
    return NULL;
  }
  ajob j;
  item it;
  memset(&j, 0, sizeof(j));
  memset(&it, 0, sizeof(it));
  j.op = op;
  j.n = 1;
  j.items = &it;
  j.fmt = argc > 2 ? read_fmt(env, argv[2]) : PD_FMT_UNKNOWN;
  read_opts(env, argc > 3 ? argv[3] : NULL, &j.opt);
  int ok = read_input(env, op, argv[1], &it);
  if (ok && op == OP_RENDER)
    ok = !read_render(env, argc > 3 ? argv[3] : NULL, &j.render);
  int needs_fmt = op == OP_ENCODE || op == OP_CONVERT || op == OP_ENCODE_ANIM;
  const char *bad = !ok ? "pied: bad input"
                    : needs_fmt && j.fmt == PD_FMT_UNKNOWN
                        ? "pied: unknown output format"
                        : NULL;
  if (bad) {
    render_free(&j.render);
    item_free(op, &it);
    napi_throw_error(env, NULL, bad);
    return NULL;
  }
  run_item(&j, 0);
  render_free(&j.render);
  if (it.err) {
    char msg[96];
    snprintf(msg, sizeof(msg), "pied: %s", pd_strerror(it.err));
    item_free(op, &it);
    napi_throw_error(env, NULL, msg);
    return NULL;
  }
  napi_value res = item_result(env, &j, &it);
  item_free(op, &it);
  return res;
}

static napi_value js_detect(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1] = {0}, out;
  napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
  const uint8_t *p;
  size_t n;
  const char *name = argc && get_bytes(env, argv[0], &p, &n)
                         ? pd_format_name(pd_detect(p, n))
                         : "unknown";
  napi_create_string_utf8(env, name, strlen(name), &out);
  return out;
}

static napi_value js_probe(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1] = {0}, o, v;
  napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
  const uint8_t *p;
  size_t n;
  pd_info f;
  int err = argc && get_bytes(env, argv[0], &p, &n) ? pd_probe(p, n, &f)
                                                    : PD_ERR_ARG;
  if (err) {
    char msg[96];
    snprintf(msg, sizeof(msg), "pied: %s", pd_strerror(err));
    napi_throw_error(env, NULL, msg);
    return NULL;
  }
  napi_create_object(env, &o);
  const char *name = pd_format_name(f.format);
  napi_create_string_utf8(env, name, strlen(name), &v);
  napi_set_named_property(env, o, "format", v);
  const struct {
    const char *k;
    uint32_t v;
  } nums[] = {{"width", f.width},       {"height", f.height},
              {"channels", f.channels}, {"depth", f.depth},
              {"pages", f.pages},
              {"orientation", (uint32_t)f.orientation}};
  for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++) {
    napi_create_uint32(env, nums[i].v, &v);
    napi_set_named_property(env, o, nums[i].k, v);
  }
  napi_get_boolean(env, f.has_alpha != 0, &v);
  napi_set_named_property(env, o, "hasAlpha", v);
  napi_get_boolean(env, f.has_icc != 0, &v);
  napi_set_named_property(env, o, "hasIcc", v);
  return o;
}

static napi_value js_concurrency(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1] = {0}, out;
  int32_t n;
  napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
  if (argc && !napi_get_value_int32(env, argv[0], &n)) pd_set_concurrency(n);
  napi_create_uint32(env, (uint32_t)pd_cpu_count(), &out);
  return out;
}

static void add_fn(napi_env env, napi_value exports, const char *name,
                   napi_callback cb) {
  napi_value f;
  napi_create_function(env, name, strlen(name), cb, NULL, &f);
  napi_set_named_property(env, exports, name, f);
}

__attribute__((visibility("default"))) napi_value
napi_register_module_v1(napi_env env, napi_value exports) {
  add_fn(env, exports, "run", js_run);
  add_fn(env, exports, "runSync", js_run_sync);
  add_fn(env, exports, "detect", js_detect);
  add_fn(env, exports, "probe", js_probe);
  add_fn(env, exports, "concurrency", js_concurrency);
  napi_value v;
  napi_create_string_utf8(env, PD_VERSION, strlen(PD_VERSION), &v);
  napi_set_named_property(env, exports, "version", v);
  napi_create_uint32(env, (uint32_t)pd_cpu_count(), &v);
  napi_set_named_property(env, exports, "cpus", v);
  return exports;
}

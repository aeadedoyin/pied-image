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
extern int napi_create_uint32(napi_env, uint32_t, napi_value *);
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
  OP_ENCODE_ANIM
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

static napi_value image_object(napi_env env, pd_image *img) {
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
  size_t n = pd_image_stride(img) * img->height;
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

typedef struct {
  napi_ref ref;
  const uint8_t *in;
  size_t inlen;
  pd_image src;
  uint8_t *out;
  size_t outlen;
  pd_image img;
  pd_anim anim;
  int err;
} item;

static void item_free(int op, item *it) {
  free(it->out);
  it->out = NULL;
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
  item *items;
} ajob;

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
  if (j->op == OP_DECODE) return image_object(env, &it->img);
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
  napi_delete_async_work(env, j->work);
  free(j->items);
  free(j);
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
  for (uint32_t i = 0; i < n; i++) {
    napi_value v = argv[1];
    if (isarr) napi_get_element(env, argv[1], i, &v);
    item *it = &j->items[i];
    int ok;
    if (op == OP_ENCODE) {
      napi_value data;
      ok = !read_image(env, v, &it->src) &&
           !napi_get_named_property(env, v, "data", &data) &&
           !napi_create_reference(env, data, 1, &it->ref);
    } else if (op == OP_ENCODE_ANIM) {
      ok = !read_anim(env, v, &it->anim) &&
           !napi_create_reference(env, v, 1, &it->ref);
    } else {
      ok = get_bytes(env, v, &it->in, &it->inlen) &&
           !napi_create_reference(env, v, 1, &it->ref);
    }
    if (!ok) {
      for (uint32_t k = 0; k <= i; k++) {
        if (j->items[k].ref) napi_delete_reference(env, j->items[k].ref);
        item_free(op, &j->items[k]);
      }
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
  int ok = op == OP_ENCODE        ? !read_image(env, argv[1], &it.src)
           : op == OP_ENCODE_ANIM ? !read_anim(env, argv[1], &it.anim)
                                  : get_bytes(env, argv[1], &it.in, &it.inlen);
  int needs_fmt = op == OP_ENCODE || op == OP_CONVERT || op == OP_ENCODE_ANIM;
  const char *bad = !ok ? "pied: bad input"
                    : needs_fmt && j.fmt == PD_FMT_UNKNOWN
                        ? "pied: unknown output format"
                        : NULL;
  if (bad) {
    item_free(op, &it);
    napi_throw_error(env, NULL, bad);
    return NULL;
  }
  run_item(&j, 0);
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
  napi_value v;
  napi_create_string_utf8(env, PD_VERSION, strlen(PD_VERSION), &v);
  napi_set_named_property(env, exports, "version", v);
  napi_create_uint32(env, (uint32_t)pd_cpu_count(), &v);
  napi_set_named_property(env, exports, "cpus", v);
  return exports;
}

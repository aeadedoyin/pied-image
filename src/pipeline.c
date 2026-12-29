#include "internal.h"

typedef struct {
  uint32_t w, h;            /* oriented input after the first crop */
  uint32_t fw, fh;          /* full resized size */
  uint32_t x, y, cw, ch;    /* part of it that is kept */
  uint32_t ew, eh, ex, ey;  /* padded canvas, 0 when not padding */
} plan_t;

static double dmin(double a, double b) { return a < b ? a : b; }

static uint32_t scaled(uint32_t v, double shrink) {
  double s = v * (1 / shrink) + 0.5;
  return s < 1 ? 1 : s > 4e9 ? 4000000000u : (uint32_t)s;
}

/* same rounding as libvips, so sizes match what sharp produced */
static int plan_size(const pd_ops *o, uint32_t w, uint32_t h, plan_t *p) {
  memset(p, 0, sizeof(*p));
  p->w = w;
  p->h = h;
  double hs = 1, vs = 1;
  int fit = o->fit;
  if (fit < 0 || fit > PD_FIT_OUTSIDE || o->gravity < 0 ||
      o->gravity > PD_GRAVITY_NORTHWEST)
    return PD_ERR_ARG;
  if (o->width) hs = (double)w / o->width;
  if (o->height) vs = (double)h / o->height;
  if (o->width && o->height) {
    int least = fit == PD_FIT_COVER || fit == PD_FIT_OUTSIDE;
    if (fit != PD_FIT_FILL) hs = vs = (hs < vs) == least ? hs : vs;
  } else if (fit != PD_FIT_FILL) {
    if (o->width) vs = hs;
    else hs = vs;
  }
  if (o->no_enlarge) {
    if (hs < 1) hs = 1;
    if (vs < 1) vs = 1;
  }
  if (o->no_reduce) {
    if (hs > 1) hs = 1;
    if (vs > 1) vs = 1;
  }
  p->fw = scaled(w, dmin(hs, w));
  p->fh = scaled(h, dmin(vs, h));
  p->cw = p->fw;
  p->ch = p->fh;
  if (o->width && o->height && fit == PD_FIT_COVER) {
    int64_t x, y;
    if (p->cw > o->width) p->cw = o->width;
    if (p->ch > o->height) p->ch = o->height;
    pd_gravity_offset(o->gravity, p->fw, p->fh, p->cw, p->ch, &x, &y);
    p->x = (uint32_t)x;
    p->y = (uint32_t)y;
  }
  if ((o->width || o->height) && fit == PD_FIT_CONTAIN) {
    int64_t x, y;
    p->ew = p->cw > o->width ? p->cw : o->width;
    p->eh = p->ch > o->height ? p->ch : o->height;
    pd_gravity_offset(o->gravity, (int64_t)p->ew - (o->gravity ? 0 : 1),
                      (int64_t)p->eh - (o->gravity ? 0 : 1), p->cw, p->ch, &x,
                      &y);
    p->ex = (uint32_t)(x < 0 ? 0 : x);
    p->ey = (uint32_t)(y < 0 ? 0 : y);
  }
  if (p->fw > PD_MAX_DIM || p->fh > PD_MAX_DIM ||
      (uint64_t)p->cw * p->ch > (1u << 28) ||
      (uint64_t)p->ew * p->eh > (1u << 28))
    return PD_ERR_LIMIT;
  const pd_rect *q = &o->extract;
  if (!q->width) return PD_OK;
  uint32_t lw = p->ew ? p->ew : p->cw, lh = p->ew ? p->eh : p->ch;
  if (!q->height || q->x > lw || q->width > lw - q->x || q->y > lh ||
      q->height > lh - q->y)
    return PD_ERR_ARG;
  if (!p->ew) {
    p->x += q->x;
    p->y += q->y;
    p->cw = q->width;
    p->ch = q->height;
  }
  return PD_OK;
}

/* a rect in displayed space to the same area of the stored w x h image */
static void unorient(int o, uint32_t w, uint32_t h, uint32_t *x, uint32_t *y,
                     uint32_t *rw, uint32_t *rh) {
  if (o >= 5) {
    uint32_t t = *x;
    *x = *y;
    *y = t;
    t = *rw;
    *rw = *rh;
    *rh = t;
  }
  if (o == 2 || o == 3 || o == 7 || o == 8) *x = w - *x - *rw;
  if (o == 3 || o == 4 || o == 6 || o == 7) *y = h - *y - *rh;
}

static void swap_images(pd_image *a, pd_image *b) {
  pd_image t = *a;
  *a = *b;
  *b = t;
  pd_image_free(b);
}

static int reshape(pd_image *im, uint32_t ch, uint32_t depth) {
  if (im->channels == ch && im->depth == depth) return PD_OK;
  pd_image t;
  int err = pd_image_convert(im, ch, depth, &t);
  if (!err) swap_images(im, &t);
  return err;
}

static int pad(pd_image *im, const plan_t *p, const uint8_t bg[4]) {
  int err = PD_OK;
  if (im->channels < 3 || (im->channels == 3 && bg[3] != 255))
    err = reshape(im, im->channels == 2 || bg[3] != 255 ? 4 : 3, im->depth);
  pd_image t;
  if (!err) err = pd_image_alloc(&t, p->ew, p->eh, im->channels, im->depth);
  if (err) return err;
  uint32_t ch = im->channels;
  size_t n = (size_t)p->ew * p->eh, s = pd_image_stride(im);
  if (im->depth == 16) {
    uint16_t *q = (uint16_t *)(void *)t.pixels;
    for (size_t i = 0; i < n; i++)
      for (uint32_t k = 0; k < ch; k++) q[i * ch + k] = (uint16_t)(bg[k] * 257);
  } else {
    for (size_t i = 0; i < n; i++) memcpy(t.pixels + i * ch, bg, ch);
  }
  for (uint32_t y = 0; y < im->height; y++)
    memcpy(t.pixels + (p->ey + (size_t)y) * pd_image_stride(&t) +
               p->ex * (size_t)ch * (im->depth / 8),
           im->pixels + y * s, s);
  t.icc = im->icc;
  t.icc_len = im->icc_len;
  im->icc = NULL;
  swap_images(im, &t);
  return PD_OK;
}

typedef struct {
  const pd_image *src;
  pd_image own; /* backs src unless it was borrowed */
  int orient, cmyk, scale; /* src is 1/scale of the stored size */
  uint32_t w, h; /* stored size at full scale */
} input_t;

static int run(input_t *in, const pd_ops *o, pd_image *out) {
  pd_image cur;
  memset(&cur, 0, sizeof(cur));
  int turned = in->orient >= 5;
  uint32_t ow = turned ? in->h : in->w, oh = turned ? in->w : in->h;
  pd_rect c = o->crop;
  if (!c.width) c = (pd_rect){0, 0, ow, oh};
  if (!c.height || c.x > ow || c.width > ow - c.x || c.y > oh ||
      c.height > oh - c.y)
    return PD_ERR_ARG;
  plan_t p;
  int err = plan_size(o, c.width, c.height, &p);
  if (err) return err;

  pd_window w;
  uint32_t sx = c.x, sy = c.y, sw = c.width, sh = c.height;
  unorient(in->orient, in->w, in->h, &sx, &sy, &sw, &sh);
  w.fw = turned ? p.fh : p.fw;
  w.fh = turned ? p.fw : p.fh;
  w.x0 = p.x;
  w.y0 = p.y;
  w.cw = p.cw;
  w.ch = p.ch;
  unorient(in->orient, w.fw, w.fh, &w.x0, &w.y0, &w.cw, &w.ch);

  /* color conversion runs on whichever side of the resize is smaller */
  int early = in->cmyk || (uint64_t)w.fw * w.fh > (uint64_t)sw * sh;
  int convert = !o->keep_icc || in->cmyk;
  const pd_image *src = in->src;
  if (early && convert && (src->icc_len || in->cmyk)) {
    if (src != &in->own) {
      if ((err = pd_image_convert(src, src->channels, src->depth, &in->own)))
        return err;
      src = in->src = &in->own;
    }
    if ((err = pd_to_srgb(&in->own, in->cmyk, o->threads))) return err;
  }
  pd_image part;
  memset(&part, 0, sizeof(part));
  if (sw != in->w || sh != in->h) {
    if (w.fw == sw && w.fh == sh) {
      err = pd_image_crop(src, sx + w.x0, sy + w.y0, w.cw, w.ch, &cur);
    } else {
      err = pd_image_crop(src, sx, sy, sw, sh, &part);
      src = &part;
    }
  }
  if (!err && !cur.pixels) {
    int whole = src == in->src;
    w.x = w.y = 0;
    w.w = whole ? (double)in->w / in->scale : sw;
    w.h = whole ? (double)in->h / in->scale : sh;
    err = pd_resample(src, &w, o->kernel, o->threads, &cur);
  }
  pd_image_free(&part);
  /* the decoded frame is usually the largest buffer: let it go early */
  pd_image_free(&in->own);
  if (!err && in->orient > 1) {
    pd_image t;
    err = pd_image_orient(&cur, in->orient, &t);
    if (!err) swap_images(&cur, &t);
  }
  if (!err && convert && cur.icc_len) err = pd_to_srgb(&cur, 0, o->threads);
  if (!err && p.ew) {
    err = pad(&cur, &p, o->background);
    if (!err && o->extract.width) {
      pd_image t;
      err = pd_image_crop(&cur, o->extract.x, o->extract.y, o->extract.width,
                          o->extract.height, &t);
      if (!err) swap_images(&cur, &t);
    }
  }
  if (!err && o->noverlays) {
    int a = cur.channels == 2 || cur.channels == 4;
    err = reshape(&cur, a ? 4 : 3, 8);
    for (uint32_t i = 0; i < o->noverlays && !err; i++)
      err = pd_draw_overlay(&cur, &o->overlays[i], o);
  }
  if (!err && o->alpha == PD_ALPHA_ADD)
    err = reshape(&cur, cur.channels <= 2 ? 2 : 4, cur.depth);
  if (!err && o->alpha == PD_ALPHA_DROP)
    err = reshape(&cur, cur.channels <= 2 ? 1 : 3, cur.depth);
  if (!err && o->rgb8)
    err = reshape(&cur, cur.channels == 2 || cur.channels == 4 ? 4 : 3, 8);
  if (err) pd_image_free(&cur);
  else *out = cur;
  return err;
}

int pd_render_image(const pd_image *img, const pd_ops *o, pd_image *out) {
  pd_ops none;
  if (!img || !img->pixels || !out) return PD_ERR_ARG;
  memset(out, 0, sizeof(*out));
  memset(&none, 0, sizeof(none));
  input_t in;
  memset(&in, 0, sizeof(in));
  in.src = img;
  in.orient = in.scale = 1;
  in.w = img->width;
  in.h = img->height;
  int err = run(&in, o ? o : &none, out);
  pd_image_free(&in.own);
  return err;
}

/* how far a jpeg can shrink while decoding and leave the resize real work */
static int jpeg_scale(const pd_ops *o, uint32_t w, uint32_t h) {
  plan_t p;
  pd_ops q = *o;
  memset(&q.extract, 0, sizeof(q.extract));
  if (o->crop.width || o->kernel == PD_KERNEL_NEAREST ||
      plan_size(&q, w, h, &p))
    return 1;
  double r = dmin((double)w / p.fw, (double)h / p.fh);
  return r >= 12 ? 8 : r >= 6 ? 4 : r >= 3 ? 2 : 1;
}

int pd_render(const uint8_t *d, size_t n, const pd_ops *o, pd_image *out) {
  pd_ops none;
  if (!d || !out) return PD_ERR_ARG;
  memset(out, 0, sizeof(*out));
  memset(&none, 0, sizeof(none));
  if (!o) o = &none;
  pd_info f;
  int err = pd_probe(d, n, &f);
  if (err) return err;
  if ((uint64_t)f.width * f.height >
      (o->max_pixels ? o->max_pixels : PD_MAX_PIXELS))
    return PD_ERR_LIMIT;
  input_t in;
  memset(&in, 0, sizeof(in));
  in.src = &in.own;
  in.scale = 1;
  in.orient = o->auto_orient ? f.orientation : 1;
  in.w = f.width;
  in.h = f.height;
  if (f.format == PD_FMT_JPEG) {
    int turned = in.orient >= 5;
    pd_jpeg_params j = {1, 1, 0, 0};
    j.scale = jpeg_scale(o, turned ? f.height : f.width,
                         turned ? f.width : f.height);
    err = pd_jpeg_decode_ex(d, n, &j, &in.own);
    in.cmyk = j.cmyk;
    in.scale = j.scale;
    if (!err && o->strict && j.truncated) err = PD_ERR_CORRUPT;
  } else if (f.format == PD_FMT_SVG && !o->crop.width) {
    /* vectors are drawn at the final size instead of being scaled */
    plan_t p;
    err = plan_size(o, f.width, f.height, &p);
    if (!err && (uint64_t)p.fw * p.fh <= (1u << 26)) {
      err = pd_svg_render(d, n, p.fw, p.fh, &in.own);
      if (!err) {
        pd_ops q = *o;
        q.width = q.height = 0;
        if (o->width && o->height &&
            (o->fit == PD_FIT_COVER || o->fit == PD_FIT_CONTAIN)) {
          q.width = o->width;
          q.height = o->height;
          q.no_enlarge = q.no_reduce = 1;
        }
        in.w = p.fw;
        in.h = p.fh;
        err = run(&in, &q, out);
        pd_image_free(&in.own);
        return err;
      }
    } else if (!err) {
      err = pd_decode(d, n, &in.own);
    }
  } else {
    err = pd_decode(d, n, &in.own);
    if (!err) {
      in.w = in.own.width;
      in.h = in.own.height;
    }
  }
  if (!err) err = run(&in, o, out);
  pd_image_free(&in.own);
  return err;
}

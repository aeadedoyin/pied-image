#include "av1.h"
#include "hevc.h"
#include "internal.h"
#include <math.h>

#define FCC(a, b, c, d)                                                      \
  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 |          \
   (uint32_t)(d))

typedef struct {
  uint32_t type;
  size_t pay, end; /* payload [pay, end) */
} box_t;

/* returns 1 when a box was read, 0 at the end, -1 on corruption */
static int box_next(const uint8_t *d, size_t *pos, size_t end, box_t *b) {
  size_t p = *pos;
  if (p >= end || end - p < 8) return 0;
  uint64_t sz = pd_rd_be32(d + p);
  size_t hdr = 8;
  b->type = pd_rd_be32(d + p + 4);
  if (sz == 1) {
    if (end - p < 16) return -1;
    sz = (uint64_t)pd_rd_be32(d + p + 8) << 32 | pd_rd_be32(d + p + 12);
    hdr = 16;
  } else if (sz == 0) {
    sz = end - p;
  }
  if (sz < hdr || sz > end - p) return -1;
  b->pay = p + hdr;
  b->end = p + (size_t)sz;
  if (b->type == FCC('u', 'u', 'i', 'd')) {
    if (b->end - b->pay < 16) return -1;
    b->pay += 16;
  }
  *pos = b->end;
  return 1;
}

typedef struct {
  const uint8_t *d;
  size_t n, pos;
  int err;
} rd_t;

static uint64_t rdn(rd_t *r, int bytes) {
  if (bytes == 0) return 0;
  if (r->pos > r->n || r->n - r->pos < (size_t)bytes) {
    r->err = 1;
    r->pos = r->n;
    return 0;
  }
  uint64_t v = 0;
  for (int i = 0; i < bytes; i++) v = v << 8 | r->d[r->pos++];
  return v;
}

typedef struct {
  uint32_t id, type;
  int has_loc, cm;
  size_t ext0, next;
  size_t as0, nas;
} item_t;

typedef struct {
  uint64_t off, len;
} ext_t;

typedef struct {
  uint32_t type;
  const uint8_t *p;
  size_t n;
} prop_t;

typedef struct {
  uint32_t type, from;
  size_t to0, nto;
} ref_t;

typedef struct {
  uint32_t item;
  uint16_t prop;
} assoc_t;

typedef struct {
  const uint8_t *d;
  size_t n;
  uint32_t primary;
  const uint8_t *idat;
  size_t idat_n;
  item_t *items;
  size_t nitems, capitems;
  ext_t *ext;
  size_t next, capext;
  prop_t *props;
  size_t nprops, capprops;
  ref_t *refs;
  size_t nrefs, caprefs;
  uint32_t *to;
  size_t nto, capto;
  assoc_t *as;
  size_t nas, capas;
} heif_t;

static int grow(void **p, size_t *cap, size_t need, size_t el) {
  if (need <= *cap) return PD_OK;
  size_t nc = *cap ? *cap * 2 : 16;
  while (nc < need) nc *= 2;
  if (nc > SIZE_MAX / el) return PD_ERR_NOMEM;
  void *q = realloc(*p, nc * el);
  if (!q) return PD_ERR_NOMEM;
  *p = q;
  *cap = nc;
  return PD_OK;
}

#define GROW(h, arr, cnt, cap)                                               \
  grow((void **)&(h)->arr, &(h)->cap, (h)->cnt + 1, sizeof(*(h)->arr))

static void heif_free(heif_t *h) {
  free(h->items);
  free(h->ext);
  free(h->props);
  free(h->refs);
  free(h->to);
  free(h->as);
}

static item_t *find_item(heif_t *h, uint32_t id) {
  size_t lo = 0, hi = h->nitems;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (h->items[mid].id < id)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < h->nitems && h->items[lo].id == id ? &h->items[lo] : NULL;
}

static int cmp_item(const void *a, const void *b) {
  uint32_t x = ((const item_t *)a)->id, y = ((const item_t *)b)->id;
  return x < y ? -1 : x > y;
}

static int parse_iinf(heif_t *h, const uint8_t *d, box_t *bx) {
  size_t pos = bx->pay;
  if (bx->end - pos < 4) return PD_ERR_CORRUPT;
  int v = d[pos];
  pos += 4 + (v == 0 ? 2 : 4);
  if (pos > bx->end) return PD_ERR_CORRUPT;
  box_t b;
  int r;
  while ((r = box_next(d, &pos, bx->end, &b)) > 0) {
    if (b.type != FCC('i', 'n', 'f', 'e')) continue;
    rd_t q = {d, b.end, b.pay, 0};
    int ver = (int)rdn(&q, 1);
    rdn(&q, 3);
    if (ver < 2) continue;
    item_t it;
    memset(&it, 0, sizeof(it));
    it.id = (uint32_t)rdn(&q, ver == 2 ? 2 : 4);
    rdn(&q, 2);
    it.type = (uint32_t)rdn(&q, 4);
    if (q.err) return PD_ERR_CORRUPT;
    if (GROW(h, items, nitems, capitems)) return PD_ERR_NOMEM;
    h->items[h->nitems++] = it;
  }
  return r < 0 ? PD_ERR_CORRUPT : PD_OK;
}

static int parse_iloc(heif_t *h, const uint8_t *d, box_t *bx) {
  rd_t q = {d, bx->end, bx->pay, 0};
  int ver = (int)rdn(&q, 1);
  rdn(&q, 3);
  if (ver > 2) return PD_ERR_UNSUPPORTED;
  int a = (int)rdn(&q, 1), b = (int)rdn(&q, 1);
  int osz = a >> 4, lsz = a & 15, bsz = b >> 4, isz = ver ? b & 15 : 0;
  if ((osz && osz != 4 && osz != 8) || (lsz && lsz != 4 && lsz != 8) ||
      (bsz && bsz != 4 && bsz != 8) || (isz && isz != 4 && isz != 8))
    return PD_ERR_CORRUPT;
  uint32_t cnt = (uint32_t)rdn(&q, ver < 2 ? 2 : 4);
  for (uint32_t i = 0; i < cnt && !q.err; i++) {
    uint32_t id = (uint32_t)rdn(&q, ver < 2 ? 2 : 4);
    int cm = ver ? (int)(rdn(&q, 2) & 15) : 0;
    uint32_t dref = (uint32_t)rdn(&q, 2);
    uint64_t base = rdn(&q, bsz);
    uint32_t ne = (uint32_t)rdn(&q, 2);
    item_t *it = find_item(h, id);
    size_t e0 = h->next;
    for (uint32_t k = 0; k < ne && !q.err; k++) {
      if (isz) rdn(&q, isz);
      ext_t e;
      e.off = rdn(&q, osz);
      e.len = rdn(&q, lsz);
      if (e.off > UINT64_MAX - base) return PD_ERR_CORRUPT;
      e.off += base;
      if (grow((void **)&h->ext, &h->capext, h->next + 1, sizeof(ext_t)))
        return PD_ERR_NOMEM;
      h->ext[h->next++] = e;
    }
    if (it && !it->has_loc && !dref) {
      it->has_loc = 1;
      it->cm = cm;
      it->ext0 = e0;
      it->next = h->next - e0;
    }
  }
  return q.err ? PD_ERR_CORRUPT : PD_OK;
}

static int parse_iref(heif_t *h, const uint8_t *d, box_t *bx) {
  if (bx->end - bx->pay < 4) return PD_ERR_CORRUPT;
  int ver = d[bx->pay];
  size_t pos = bx->pay + 4;
  box_t b;
  int r;
  int w = ver ? 4 : 2;
  while ((r = box_next(d, &pos, bx->end, &b)) > 0) {
    rd_t q = {d, b.end, b.pay, 0};
    ref_t rf;
    rf.type = b.type;
    rf.from = (uint32_t)rdn(&q, w);
    uint32_t n = (uint32_t)rdn(&q, 2);
    if (q.err) return PD_ERR_CORRUPT;
    rf.to0 = h->nto;
    for (uint32_t i = 0; i < n; i++) {
      uint32_t t = (uint32_t)rdn(&q, w);
      if (q.err) return PD_ERR_CORRUPT;
      if (grow((void **)&h->to, &h->capto, h->nto + 1, sizeof(uint32_t)))
        return PD_ERR_NOMEM;
      h->to[h->nto++] = t;
    }
    rf.nto = n;
    if (GROW(h, refs, nrefs, caprefs)) return PD_ERR_NOMEM;
    h->refs[h->nrefs++] = rf;
  }
  return r < 0 ? PD_ERR_CORRUPT : PD_OK;
}

static int parse_iprp(heif_t *h, const uint8_t *d, box_t *bx) {
  size_t pos = bx->pay;
  box_t b;
  int r;
  while ((r = box_next(d, &pos, bx->end, &b)) > 0) {
    if (b.type == FCC('i', 'p', 'c', 'o')) {
      size_t p2 = b.pay;
      box_t c;
      int r2;
      while ((r2 = box_next(d, &p2, b.end, &c)) > 0) {
        if (GROW(h, props, nprops, capprops)) return PD_ERR_NOMEM;
        prop_t pr = {c.type, d + c.pay, c.end - c.pay};
        h->props[h->nprops++] = pr;
      }
      if (r2 < 0) return PD_ERR_CORRUPT;
    } else if (b.type == FCC('i', 'p', 'm', 'a')) {
      rd_t q = {d, b.end, b.pay, 0};
      int ver = (int)rdn(&q, 1);
      int flags = (int)rdn(&q, 3);
      uint32_t cnt = (uint32_t)rdn(&q, 4);
      for (uint32_t i = 0; i < cnt && !q.err; i++) {
        uint32_t id = (uint32_t)rdn(&q, ver < 1 ? 2 : 4);
        int na = (int)rdn(&q, 1);
        for (int k = 0; k < na && !q.err; k++) {
          uint32_t v = (uint32_t)rdn(&q, (flags & 1) ? 2 : 1);
          uint16_t idx = (uint16_t)((flags & 1) ? v & 0x7fff : v & 0x7f);
          if (GROW(h, as, nas, capas)) return PD_ERR_NOMEM;
          assoc_t a = {id, idx};
          h->as[h->nas++] = a;
        }
      }
      if (q.err) return PD_ERR_CORRUPT;
    }
  }
  return r < 0 ? PD_ERR_CORRUPT : PD_OK;
}

static int heif_parse(heif_t *h, const uint8_t *d, size_t n) {
  memset(h, 0, sizeof(*h));
  h->d = d;
  h->n = n;
  size_t pos = 0;
  box_t b, meta = {0};
  int r, have_meta = 0, have_ftyp = 0;
  while ((r = box_next(d, &pos, n, &b)) > 0) {
    if (b.type == FCC('f', 't', 'y', 'p')) have_ftyp = 1;
    if (b.type == FCC('m', 'e', 't', 'a') && !have_meta) {
      meta = b;
      have_meta = 1;
    }
  }
  if (!have_ftyp || !have_meta) return PD_ERR_CORRUPT;
  if (meta.end - meta.pay < 4) return PD_ERR_CORRUPT;
  /* children of meta: iinf must be read before iloc and ipma */
  box_t kids[16];
  int nk = 0, pass;
  pos = meta.pay + 4;
  while ((r = box_next(d, &pos, meta.end, &b)) > 0 && nk < 16) kids[nk++] = b;
  if (r < 0) return PD_ERR_CORRUPT;
  int e = PD_OK;
  for (pass = 0; pass < 2 && !e; pass++) {
    for (int i = 0; i < nk && !e; i++) {
      box_t *k = &kids[i];
      if (pass == 0) {
        if (k->type == FCC('i', 'i', 'n', 'f')) e = parse_iinf(h, d, k);
        if (k->type == FCC('p', 'i', 't', 'm')) {
          rd_t q = {d, k->end, k->pay, 0};
          int ver = (int)rdn(&q, 1);
          rdn(&q, 3);
          h->primary = (uint32_t)rdn(&q, ver ? 4 : 2);
          if (q.err) e = PD_ERR_CORRUPT;
        }
        if (k->type == FCC('i', 'd', 'a', 't')) {
          h->idat = d + k->pay;
          h->idat_n = k->end - k->pay;
        }
      } else {
        if (k->type == FCC('i', 'l', 'o', 'c')) e = parse_iloc(h, d, k);
        if (k->type == FCC('i', 'r', 'e', 'f')) e = parse_iref(h, d, k);
        if (k->type == FCC('i', 'p', 'r', 'p')) e = parse_iprp(h, d, k);
      }
    }
    if (pass == 0 && !e && h->nitems)
      qsort(h->items, h->nitems, sizeof(item_t), cmp_item);
  }
  if (e) return e;
  /* ipma lists each item once, so its associations are contiguous */
  size_t i = 0;
  while (i < h->nas) {
    size_t j = i;
    while (j < h->nas && h->as[j].item == h->as[i].item) j++;
    item_t *it = find_item(h, h->as[i].item);
    if (it && !it->nas) {
      it->as0 = i;
      it->nas = j - i;
    }
    i = j;
  }
  return PD_OK;
}

static const prop_t *item_prop(heif_t *h, const item_t *it, uint32_t type,
                               size_t *order) {
  for (size_t i = 0; i < it->nas; i++) {
    uint16_t pi = h->as[it->as0 + i].prop;
    if (pi == 0 || pi > h->nprops) continue;
    if (h->props[pi - 1].type == type) {
      if (order) *order = i;
      return &h->props[pi - 1];
    }
  }
  return NULL;
}

/* item payload; *own is set when a copy had to be made */
static int item_data(heif_t *h, const item_t *it, const uint8_t **p,
                     size_t *n, uint8_t **own) {
  *own = NULL;
  if (!it->has_loc) return PD_ERR_CORRUPT;
  const uint8_t *src;
  size_t srcn;
  if (it->cm == 0) {
    src = h->d;
    srcn = h->n;
  } else if (it->cm == 1) {
    if (!h->idat) return PD_ERR_CORRUPT;
    src = h->idat;
    srcn = h->idat_n;
  } else {
    return PD_ERR_UNSUPPORTED;
  }
  uint64_t total = 0;
  for (size_t i = 0; i < it->next; i++) {
    ext_t e = h->ext[it->ext0 + i];
    if (e.off > srcn) return PD_ERR_CORRUPT;
    uint64_t len = e.len ? e.len : srcn - e.off;
    if (len > srcn - e.off) return PD_ERR_CORRUPT;
    total += len;
  }
  if (it->next == 1) {
    ext_t e = h->ext[it->ext0];
    *p = src + e.off;
    *n = (size_t)total;
    return PD_OK;
  }
  if (total > SIZE_MAX / 2) return PD_ERR_LIMIT;
  uint8_t *buf = (uint8_t *)malloc(total ? (size_t)total : 1);
  if (!buf) return PD_ERR_NOMEM;
  size_t o = 0;
  for (size_t i = 0; i < it->next; i++) {
    ext_t e = h->ext[it->ext0 + i];
    size_t len = (size_t)(e.len ? e.len : srcn - e.off);
    memcpy(buf + o, src + e.off, len);
    o += len;
  }
  *p = buf;
  *n = o;
  *own = buf;
  return PD_OK;
}

static const ref_t *find_ref(heif_t *h, uint32_t type, uint32_t from) {
  for (size_t i = 0; i < h->nrefs; i++)
    if (h->refs[i].type == type && h->refs[i].from == from) return &h->refs[i];
  return NULL;
}

static int hvcc_nals(const prop_t *c, hevc_nal **nals, int *cnt, int *cap,
                     int *lensz) {
  if (c->n < 23) return PD_ERR_CORRUPT;
  *lensz = (c->p[21] & 3) + 1;
  if (*lensz == 3) return PD_ERR_CORRUPT;
  rd_t q = {c->p, c->n, 22, 0};
  int na = (int)rdn(&q, 1);
  for (int i = 0; i < na && !q.err; i++) {
    rdn(&q, 1);
    int nn = (int)rdn(&q, 2);
    for (int k = 0; k < nn && !q.err; k++) {
      size_t len = (size_t)rdn(&q, 2);
      if (q.err || len > q.n - q.pos) return PD_ERR_CORRUPT;
      if (*cnt == *cap) {
        size_t c2 = (size_t)*cap;
        if (grow((void **)nals, &c2, c2 + 1, sizeof(hevc_nal)))
          return PD_ERR_NOMEM;
        *cap = (int)c2;
      }
      (*nals)[*cnt].p = q.d + q.pos;
      (*nals)[*cnt].n = len;
      (*cnt)++;
      q.pos += len;
    }
  }
  return q.err ? PD_ERR_CORRUPT : PD_OK;
}

static int decode_hevc_item(heif_t *h, const item_t *it, hevc_picture *pic) {
  const prop_t *c = item_prop(h, it, FCC('h', 'v', 'c', 'C'), NULL);
  if (!c) return PD_ERR_CORRUPT;
  hevc_nal *nals = NULL;
  int cnt = 0, cap = 0, lensz = 4;
  int e = hvcc_nals(c, &nals, &cnt, &cap, &lensz);
  const uint8_t *p = NULL;
  size_t n = 0;
  uint8_t *own = NULL;
  if (!e) e = item_data(h, it, &p, &n, &own);
  size_t pos = 0;
  while (!e && pos < n) {
    if (n - pos < (size_t)lensz) {
      e = PD_ERR_CORRUPT;
      break;
    }
    size_t len = 0;
    for (int i = 0; i < lensz; i++) len = len << 8 | p[pos + (size_t)i];
    pos += (size_t)lensz;
    if (len > n - pos) {
      e = PD_ERR_CORRUPT;
      break;
    }
    if (cnt == cap) {
      size_t c2 = (size_t)cap;
      if (grow((void **)&nals, &c2, c2 + 1, sizeof(hevc_nal))) {
        e = PD_ERR_NOMEM;
        break;
      }
      cap = (int)c2;
    }
    nals[cnt].p = p + pos;
    nals[cnt].n = len;
    cnt++;
    pos += len;
  }
  if (!e) e = pd_hevc_decode(nals, cnt, pic);
  free(nals);
  free(own);
  return e;
}

static int decode_av1_item(heif_t *h, const item_t *it, hevc_picture *pic) {
  const prop_t *c = item_prop(h, it, FCC('a', 'v', '1', 'C'), NULL);
  if (!c || c->n < 4) return PD_ERR_CORRUPT;
  const uint8_t *p = NULL;
  size_t n = 0;
  uint8_t *own = NULL;
  int e = item_data(h, it, &p, &n, &own);
  if (!e) e = pd_av1_decode(c->p + 4, c->n - 4, p, n, pic);
  free(own);
  return e;
}

typedef int (*coded_fn)(heif_t *h, const item_t *it, hevc_picture *pic);

static const struct {
  uint32_t type;
  coded_fn fn;
} codecs[] = {
    {FCC('h', 'v', 'c', '1'), decode_hevc_item},
    {FCC('h', 'e', 'v', '1'), decode_hevc_item},
    {FCC('a', 'v', '0', '1'), decode_av1_item},
};

static int is_coded(uint32_t type) {
  for (size_t i = 0; i < sizeof(codecs) / sizeof(codecs[0]); i++)
    if (codecs[i].type == type) return 1;
  return 0;
}

static int decode_coded(heif_t *h, const item_t *it, hevc_picture *pic) {
  for (size_t i = 0; i < sizeof(codecs) / sizeof(codecs[0]); i++)
    if (codecs[i].type == it->type)
      return codecs[i].fn ? codecs[i].fn(h, it, pic) : PD_ERR_UNSUPPORTED;
  return PD_ERR_UNSUPPORTED;
}

typedef struct {
  int nclx, matrix, full;
} colour_t;

typedef struct sink sink_t;
struct sink {
  pd_image *img;
  colour_t col;
  int alpha; /* 1: write luma into the last channel only */
  int err;
};

static void matrix_k(int m, double *kr, double *kb) {
  switch (m) {
  case 1: *kr = 0.2126; *kb = 0.0722; break;
  case 4: *kr = 0.30; *kb = 0.11; break;
  case 7: *kr = 0.212; *kb = 0.087; break;
  case 9: case 10: *kr = 0.2627; *kb = 0.0593; break;
  default: *kr = 0.299; *kb = 0.114; break;
  }
}

static void put_colour(sink_t *s, const hevc_picture *pic, int ox, int oy) {
  pd_image *img = s->img;
  if (ox >= (int)img->width || oy >= (int)img->height) return;
  int w = pic->width, h = pic->height;
  if (ox + w > (int)img->width) w = (int)img->width - ox;
  if (oy + h > (int)img->height) h = (int)img->height - oy;
  int ch = (int)img->channels;
  int out16 = img->depth == 16;
  int64_t omax = out16 ? 65535 : 255;

  if (s->alpha) {
    int bd = pic->bit_depth;
    int64_t imax = (1 << bd) - 1;
    for (int y = 0; y < h; y++) {
      const uint16_t *yp = pic->plane[0] + (size_t)y * pic->stride[0];
      size_t base = ((size_t)(oy + y) * img->width + (size_t)ox) * (size_t)ch +
                    (size_t)(ch - 1);
      for (int x = 0; x < w; x++) {
        int64_t v = (yp[x] * omax + imax / 2) / imax;
        if (out16)
          ((uint16_t *)img->pixels)[base + (size_t)x * ch] = (uint16_t)v;
        else
          img->pixels[base + (size_t)x * ch] = (uint8_t)v;
      }
    }
    return;
  }

  int bdy = pic->bit_depth, bdc = pic->bit_depth_chroma;
  colour_t col = s->col;
  if (!col.nclx) {
    col.matrix = pic->vui_colour ? pic->matrix : 2;
    col.full = pic->vui_range ? pic->full_range : 1;
  }
  double ymax = (1 << bdy) - 1, cmax = (1 << bdc) - 1;
  double ys, cs, yoff, coff = (double)(1 << (bdc - 1));
  if (col.full) {
    ys = (double)omax / ymax;
    cs = (double)omax / cmax;
    yoff = 0;
  } else {
    ys = (double)omax / (219.0 * (1 << (bdy - 8)));
    cs = (double)omax / (224.0 * (1 << (bdc - 8)));
    yoff = 16.0 * (1 << (bdy - 8));
  }
  /* Q16 coefficients: out = ky*Y + kb*Cb + kr*Cr + k0 */
  double kr, kb;
  matrix_k(col.matrix, &kr, &kb);
  double kg = 1.0 - kr - kb;
  double cb[3] = {0, -2 * kb * (1 - kb) / kg, 2 * (1 - kb)};
  double cr[3] = {2 * (1 - kr), -2 * kr * (1 - kr) / kg, 0};
  int64_t ky[3], kcb[3], kcr[3], k0[3];
  if (col.matrix == 0 && pic->chroma_format) {
    /* GBR: Y carries G, Cb carries B, Cr carries R */
    int64_t f = llround((double)omax / ymax * 65536);
    for (int i = 0; i < 3; i++) {
      ky[i] = i == 1 ? f : 0;
      kcb[i] = i == 2 ? f : 0;
      kcr[i] = i == 0 ? f : 0;
      k0[i] = 32768;
    }
  } else {
    for (int i = 0; i < 3; i++) {
      ky[i] = llround(ys * 65536);
      kcb[i] = llround(cs * cb[i] * 65536);
      kcr[i] = llround(cs * cr[i] * 65536);
      k0[i] = llround(-ys * yoff * 65536 -
                      (cs * cb[i] + cs * cr[i]) * coff * 65536) +
              32768;
    }
  }
  int shw = pic->chroma_format == 1 || pic->chroma_format == 2;
  int shh = pic->chroma_format == 1;
  for (int y = 0; y < h; y++) {
    const uint16_t *yp = pic->plane[0] + (size_t)y * pic->stride[0];
    size_t base = ((size_t)(oy + y) * img->width + (size_t)ox) * (size_t)ch;
    uint8_t *o8 = img->pixels + base;
    uint16_t *o16 = (uint16_t *)img->pixels + base;
    if (!pic->chroma_format) {
      for (int x = 0; x < w; x++) {
        int64_t v = ky[0] * yp[x] - llround(ys * yoff * 65536) + 32768;
        v = v < 0 ? 0 : v >> 16;
        if (v > omax) v = omax;
        if (out16)
          o16[(size_t)x * ch] = (uint16_t)v;
        else
          o8[(size_t)x * ch] = (uint8_t)v;
      }
      continue;
    }
    const uint16_t *cbp = pic->plane[1] + (size_t)(y >> shh) * pic->stride[1];
    const uint16_t *crp = pic->plane[2] + (size_t)(y >> shh) * pic->stride[2];
    for (int x = 0; x < w; x++) {
      int64_t Y = yp[x], Cb = cbp[x >> shw], Cr = crp[x >> shw];
      for (int i = 0; i < 3; i++) {
        int64_t v = ky[i] * Y + kcb[i] * Cb + kcr[i] * Cr + k0[i];
        v = v < 0 ? 0 : v >> 16;
        if (v > omax) v = omax;
        if (out16)
          o16[(size_t)x * ch + i] = (uint16_t)v;
        else
          o8[(size_t)x * ch + i] = (uint8_t)v;
      }
    }
  }
}

typedef struct {
  heif_t *h;
  const uint32_t *tiles;
  int cols, tw, th;
  sink_t *sink;
  int *err;
  int depth, fmt;
} grid_job;

static int pic_check(const hevc_picture *pic, int depth, int fmt) {
  if (pic->bit_depth != depth || pic->chroma_format != fmt) return 0;
  if (fmt && pic->bit_depth_chroma != depth) return 0;
  return 1;
}

static void grid_task(void *ctx, int i) {
  grid_job *j = (grid_job *)ctx;
  item_t *it = find_item(j->h, j->tiles[i]);
  hevc_picture pic;
  int e = it ? decode_coded(j->h, it, &pic) : PD_ERR_CORRUPT;
  if (e) {
    j->err[i] = e;
    return;
  }
  if (pic.width != j->tw || pic.height != j->th ||
      !pic_check(&pic, j->depth, j->fmt)) {
    j->err[i] = PD_ERR_CORRUPT;
  } else {
    put_colour(j->sink, &pic, (i % j->cols) * j->tw, (i / j->cols) * j->th);
  }
  pd_hevc_picture_free(&pic);
}

static int ispe_of(heif_t *h, const item_t *it, uint32_t *w, uint32_t *hh) {
  const prop_t *p = item_prop(h, it, FCC('i', 's', 'p', 'e'), NULL);
  if (!p || p->n < 12) return 0;
  *w = pd_rd_be32(p->p + 4);
  *hh = pd_rd_be32(p->p + 8);
  return *w && *hh;
}

/* format of a coded item, from its configuration box */
static int coded_format(heif_t *h, const item_t *it, int *depth, int *fmt) {
  if (it->type == FCC('a', 'v', '0', '1')) {
    const prop_t *a = item_prop(h, it, FCC('a', 'v', '1', 'C'), NULL);
    if (!a || a->n < 4) return PD_ERR_CORRUPT;
    int hbd = a->p[2] >> 6 & 1, twelve = a->p[2] >> 5 & 1;
    *depth = hbd ? (twelve ? 12 : 10) : 8;
    if (a->p[2] & 0x10)
      *fmt = 0;
    else
      *fmt = (a->p[2] & 8) ? ((a->p[2] & 4) ? 1 : 2) : 3;
    return PD_OK;
  }
  const prop_t *c = item_prop(h, it, FCC('h', 'v', 'c', 'C'), NULL);
  if (!c) return PD_ERR_CORRUPT;
  if (c->n < 23) return PD_ERR_CORRUPT;
  *fmt = c->p[16] & 3;
  *depth = (c->p[17] & 7) + 8;
  return PD_OK;
}

typedef struct {
  uint32_t w, h;
  int depth, fmt;
  int grid;
  int rows, cols;
  const uint32_t *tiles;
} layout_t;

static int item_layout(heif_t *h, const item_t *it, layout_t *L) {
  memset(L, 0, sizeof(*L));
  if (it->type == FCC('g', 'r', 'i', 'd')) {
    const uint8_t *p;
    size_t n;
    uint8_t *own;
    int e = item_data(h, it, &p, &n, &own);
    if (e) return e;
    rd_t q = {p, n, 0, 0};
    int ver = (int)rdn(&q, 1), flags = (int)rdn(&q, 1);
    L->rows = (int)rdn(&q, 1) + 1;
    L->cols = (int)rdn(&q, 1) + 1;
    int fl = (flags & 1) ? 4 : 2;
    L->w = (uint32_t)rdn(&q, fl);
    L->h = (uint32_t)rdn(&q, fl);
    free(own);
    if (q.err || ver != 0) return PD_ERR_CORRUPT;
    const ref_t *r = find_ref(h, FCC('d', 'i', 'm', 'g'), it->id);
    if (!r || r->nto != (size_t)L->rows * L->cols) return PD_ERR_CORRUPT;
    L->tiles = h->to + r->to0;
    item_t *t0 = find_item(h, L->tiles[0]);
    if (!t0) return PD_ERR_CORRUPT;
    if (!is_coded(t0->type)) return PD_ERR_UNSUPPORTED;
    e = coded_format(h, t0, &L->depth, &L->fmt);
    if (e) return e;
    L->grid = 1;
  } else {
    if (!is_coded(it->type)) return PD_ERR_UNSUPPORTED;
    int e = coded_format(h, it, &L->depth, &L->fmt);
    if (e) return e;
    if (!ispe_of(h, it, &L->w, &L->h)) L->w = L->h = 0;
  }
  if (L->depth > 12) return PD_ERR_UNSUPPORTED;
  return PD_OK;
}

typedef struct {
  sink_t *s;
  const hevc_picture *pic;
  int rows;
} colour_job;

static void colour_task(void *ctx, int i) {
  colour_job *j = (colour_job *)ctx;
  hevc_picture sub = *j->pic;
  int y0 = i * j->rows, sh = sub.chroma_format == 1;
  sub.height = sub.height - y0 < j->rows ? sub.height - y0 : j->rows;
  for (int c = 0; c < 3; c++)
    if (sub.plane[c])
      sub.plane[c] += (size_t)(c && sh ? y0 >> 1 : y0) * sub.stride[c];
  put_colour(j->s, &sub, 0, y0);
}

/* the sink is sized from L, so L->w/h must equal its dimensions */
static int render_item(heif_t *h, const item_t *it, const layout_t *L,
                       sink_t *s) {
  if (!L->grid) {
    hevc_picture pic;
    int e = decode_coded(h, it, &pic);
    if (e) return e;
    if (!pic_check(&pic, L->depth, L->fmt) ||
        pic.width != (int)s->img->width || pic.height != (int)s->img->height)
      e = PD_ERR_CORRUPT;
    else {
      colour_job j = {s, &pic, 64};
      pd_parallel_for((pic.height + 63) / 64, 0, colour_task, &j);
    }
    pd_hevc_picture_free(&pic);
    return e;
  }
  uint32_t tw, th;
  item_t *t0 = find_item(h, L->tiles[0]);
  if (!t0 || !ispe_of(h, t0, &tw, &th)) return PD_ERR_CORRUPT;
  if ((uint64_t)tw * L->cols < L->w || (uint64_t)th * L->rows < L->h ||
      (uint64_t)tw * (L->cols - 1) >= L->w ||
      (uint64_t)th * (L->rows - 1) >= L->h)
    return PD_ERR_CORRUPT;
  int nt = L->rows * L->cols;
  int *err = (int *)calloc((size_t)nt, sizeof(int));
  if (!err) return PD_ERR_NOMEM;
  grid_job j = {h, L->tiles, L->cols, (int)tw, (int)th, s, err, L->depth,
                L->fmt};
  pd_parallel_for(nt, 0, grid_task, &j);
  int e = PD_OK;
  for (int i = 0; i < nt && !e; i++) e = err[i];
  free(err);
  return e;
}

static int img_rotate(pd_image *img, int quarter) {
  if (!quarter) return PD_OK;
  uint32_t w = img->width, h = img->height;
  size_t bpp = (size_t)img->channels * (img->depth / 8);
  pd_image o;
  int e = quarter == 2 ? pd_image_alloc(&o, w, h, img->channels, img->depth)
                       : pd_image_alloc(&o, h, w, img->channels, img->depth);
  if (e) return e;
  for (uint32_t y = 0; y < o.height; y++) {
    for (uint32_t x = 0; x < o.width; x++) {
      uint32_t sx, sy;
      if (quarter == 1) {
        sx = w - 1 - y;
        sy = x;
      } else if (quarter == 2) {
        sx = w - 1 - x;
        sy = h - 1 - y;
      } else {
        sx = y;
        sy = h - 1 - x;
      }
      memcpy(o.pixels + ((size_t)y * o.width + x) * bpp,
             img->pixels + ((size_t)sy * w + sx) * bpp, bpp);
    }
  }
  free(img->pixels);
  img->pixels = o.pixels;
  img->width = o.width;
  img->height = o.height;
  return PD_OK;
}

static void img_mirror(pd_image *img, int axis) {
  size_t bpp = (size_t)img->channels * (img->depth / 8);
  size_t stride = bpp * img->width;
  uint8_t tmp[8];
  if (axis == 0) {
    for (uint32_t y = 0; y < img->height; y++) {
      uint8_t *r = img->pixels + y * stride;
      for (uint32_t x = 0; x < img->width / 2; x++) {
        uint8_t *a = r + x * bpp, *b = r + (img->width - 1 - x) * bpp;
        memcpy(tmp, a, bpp);
        memcpy(a, b, bpp);
        memcpy(b, tmp, bpp);
      }
    }
  } else {
    for (uint32_t y = 0; y < img->height / 2; y++) {
      uint8_t *a = img->pixels + y * stride;
      uint8_t *b = img->pixels + (img->height - 1 - y) * stride;
      for (size_t i = 0; i < stride; i++) {
        uint8_t t = a[i];
        a[i] = b[i];
        b[i] = t;
      }
    }
  }
}

static int img_crop(pd_image *img, uint32_t x0, uint32_t y0, uint32_t w,
                    uint32_t h) {
  if (x0 == 0 && y0 == 0 && w == img->width && h == img->height)
    return PD_OK;
  size_t bpp = (size_t)img->channels * (img->depth / 8);
  pd_image o;
  int e = pd_image_alloc(&o, w, h, img->channels, img->depth);
  if (e) return e;
  for (uint32_t y = 0; y < h; y++)
    memcpy(o.pixels + (size_t)y * w * bpp,
           img->pixels + ((size_t)(y0 + y) * img->width + x0) * bpp,
           (size_t)w * bpp);
  free(img->pixels);
  img->pixels = o.pixels;
  img->width = w;
  img->height = h;
  return PD_OK;
}

static int apply_clap(pd_image *img, const prop_t *p) {
  if (p->n < 32) return PD_ERR_CORRUPT;
  double v[8];
  for (int i = 0; i < 8; i++) {
    uint32_t u = pd_rd_be32(p->p + 4 * i);
    v[i] = (i == 4 || i == 6) ? (double)(int32_t)u : (double)u;
  }
  if (v[1] == 0 || v[3] == 0 || v[5] == 0 || v[7] == 0) return PD_ERR_CORRUPT;
  double cw = v[0] / v[1], chh = v[2] / v[3];
  double ho = v[4] / v[5], vo = v[6] / v[7];
  double left = ho + (img->width - 1) / 2.0 - (cw - 1) / 2.0;
  double top = vo + (img->height - 1) / 2.0 - (chh - 1) / 2.0;
  /* libheif rounds the left edge down and the top edge half up */
  double l = floor(left), t = floor(top + 0.5);
  double wr = floor(cw + 0.5), hr = floor(chh + 0.5);
  if (!(l >= 0 && t >= 0 && wr >= 1 && hr >= 1 &&
        l + wr <= img->width && t + hr <= img->height))
    return PD_ERR_CORRUPT;
  return img_crop(img, (uint32_t)l, (uint32_t)t, (uint32_t)wr, (uint32_t)hr);
}

static int apply_transforms(heif_t *h, const item_t *it, pd_image *img) {
  for (size_t i = 0; i < it->nas; i++) {
    uint16_t pi = h->as[it->as0 + i].prop;
    if (pi == 0 || pi > h->nprops) continue;
    const prop_t *p = &h->props[pi - 1];
    int e = PD_OK;
    if (p->type == FCC('i', 'r', 'o', 't') && p->n >= 1) {
      e = img_rotate(img, p->p[0] & 3);
    } else if (p->type == FCC('i', 'm', 'i', 'r') && p->n >= 1) {
      /* axis 0 flips top to bottom, matching libheif and Apple */
      img_mirror(img, !(p->p[0] & 1));
    } else if (p->type == FCC('c', 'l', 'a', 'p')) {
      e = apply_clap(img, p);
    }
    if (e) return e;
  }
  return PD_OK;
}

static int is_alpha_aux(heif_t *h, const item_t *it) {
  const prop_t *p = item_prop(h, it, FCC('a', 'u', 'x', 'C'), NULL);
  if (!p || p->n < 5) return 0;
  const char *s = (const char *)p->p + 4;
  size_t n = p->n - 4;
  static const char *urns[] = {"urn:mpeg:hevc:2015:auxid:1",
                               "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha"};
  for (int i = 0; i < 2; i++) {
    size_t l = strlen(urns[i]);
    if (n >= l && memcmp(s, urns[i], l) == 0 && (n == l || s[l] == 0))
      return 1;
  }
  return 0;
}

static item_t *find_alpha(heif_t *h, uint32_t primary) {
  for (size_t i = 0; i < h->nrefs; i++) {
    const ref_t *r = &h->refs[i];
    if (r->type != FCC('a', 'u', 'x', 'l')) continue;
    for (size_t k = 0; k < r->nto; k++) {
      if (h->to[r->to0 + k] != primary) continue;
      item_t *a = find_item(h, r->from);
      if (a && is_alpha_aux(h, a)) return a;
    }
  }
  return NULL;
}

static int decode_alpha(heif_t *h, item_t *a, pd_image *img) {
  layout_t L;
  int e = item_layout(h, a, &L);
  if (e) return e;
  if (L.w == 0) L.w = img->width, L.h = img->height;
  pd_image tmp;
  e = pd_image_alloc(&tmp, L.w, L.h, 1, img->depth);
  if (e) return e;
  sink_t s = {&tmp, {0, 0, 1}, 1, 0};
  e = render_item(h, a, &L, &s);
  if (!e) {
    uint32_t ch = img->channels;
    size_t bps = img->depth / 8;
    for (uint32_t y = 0; y < img->height; y++) {
      uint32_t sy = (uint32_t)((uint64_t)y * L.h / img->height);
      for (uint32_t x = 0; x < img->width; x++) {
        uint32_t sx = (uint32_t)((uint64_t)x * L.w / img->width);
        memcpy(img->pixels + (((size_t)y * img->width + x) * ch + ch - 1) * bps,
               tmp.pixels + ((size_t)sy * L.w + sx) * bps, bps);
      }
    }
  }
  pd_image_free(&tmp);
  return e;
}

static int child(const uint8_t *d, size_t pay, size_t end, uint32_t type,
                 box_t *out) {
  box_t b;
  size_t pos = pay;
  int r;
  while ((r = box_next(d, &pos, end, &b)) > 0)
    if (b.type == type) {
      *out = b;
      return 1;
    }
  return 0;
}

/* AVIF sequences may omit meta; the still image is then track 1 frame 0 */
static int decode_track(const uint8_t *d, size_t n, pd_image *out) {
  box_t moov, trak, b;
  size_t pos = 0;
  int r;
  if (!child(d, 0, n, FCC('m', 'o', 'o', 'v'), &moov)) return PD_ERR_CORRUPT;
  pos = moov.pay;
  while ((r = box_next(d, &pos, moov.end, &trak)) > 0) {
    box_t mdia, hdlr, minf, stbl, stsd, stsz, stco, cfg, colr;
    if (trak.type != FCC('t', 'r', 'a', 'k') ||
        !child(d, trak.pay, trak.end, FCC('m', 'd', 'i', 'a'), &mdia) ||
        !child(d, mdia.pay, mdia.end, FCC('h', 'd', 'l', 'r'), &hdlr) ||
        hdlr.end - hdlr.pay < 12)
      continue;
    uint32_t ht = pd_rd_be32(d + hdlr.pay + 8);
    if (ht != FCC('p', 'i', 'c', 't') && ht != FCC('v', 'i', 'd', 'e'))
      continue;
    if (!child(d, mdia.pay, mdia.end, FCC('m', 'i', 'n', 'f'), &minf) ||
        !child(d, minf.pay, minf.end, FCC('s', 't', 'b', 'l'), &stbl) ||
        !child(d, stbl.pay, stbl.end, FCC('s', 't', 's', 'd'), &stsd) ||
        !child(d, stbl.pay, stbl.end, FCC('s', 't', 's', 'z'), &stsz) ||
        stsd.end - stsd.pay < 8 || stsz.end - stsz.pay < 12)
      return PD_ERR_CORRUPT;
    int co64 = 0;
    if (!child(d, stbl.pay, stbl.end, FCC('s', 't', 'c', 'o'), &stco)) {
      if (!child(d, stbl.pay, stbl.end, FCC('c', 'o', '6', '4'), &stco))
        return PD_ERR_CORRUPT;
      co64 = 1;
    }
    size_t sp = stsd.pay + 8;
    if (box_next(d, &sp, stsd.end, &b) <= 0) return PD_ERR_CORRUPT;
    if (b.type != FCC('a', 'v', '0', '1')) return PD_ERR_UNSUPPORTED;
    if (b.end - b.pay < 78 ||
        !child(d, b.pay + 78, b.end, FCC('a', 'v', '1', 'C'), &cfg) ||
        cfg.end - cfg.pay < 4)
      return PD_ERR_CORRUPT;
    colour_t col = {0, 2, 1};
    if (child(d, b.pay + 78, b.end, FCC('c', 'o', 'l', 'r'), &colr) &&
        colr.end - colr.pay >= 11 &&
        pd_rd_be32(d + colr.pay) == FCC('n', 'c', 'l', 'x')) {
      col.nclx = 1;
      col.matrix = (int)pd_rd_be16(d + colr.pay + 8);
      col.full = d[colr.pay + 10] >> 7;
    }
    size_t ssz = pd_rd_be32(d + stsz.pay + 4);
    if (!ssz) {
      if (stsz.end - stsz.pay < 16) return PD_ERR_CORRUPT;
      ssz = pd_rd_be32(d + stsz.pay + 12);
    }
    if (stco.end - stco.pay < (size_t)(co64 ? 16 : 12)) return PD_ERR_CORRUPT;
    uint64_t off = co64 ? (uint64_t)pd_rd_be32(d + stco.pay + 8) << 32 |
                              pd_rd_be32(d + stco.pay + 12)
                        : pd_rd_be32(d + stco.pay + 8);
    if (off > n || ssz > n - off) return PD_ERR_CORRUPT;
    hevc_picture pic;
    int e = pd_av1_decode(d + cfg.pay + 4, cfg.end - cfg.pay - 4,
                          d + off, ssz, &pic);
    if (e) return e;
    if ((uint64_t)pic.width * (uint64_t)pic.height > PD_MAX_PIXELS)
      e = PD_ERR_LIMIT;
    if (!e)
      e = pd_image_alloc(out, (uint32_t)pic.width, (uint32_t)pic.height,
                         pic.chroma_format ? 3 : 1, pic.bit_depth > 8 ? 16 : 8);
    if (!e) {
      sink_t s = {out, col, 0, 0};
      put_colour(&s, &pic, 0, 0);
    }
    pd_hevc_picture_free(&pic);
    return e;
  }
  return r < 0 ? PD_ERR_CORRUPT : PD_ERR_UNSUPPORTED;
}

int pd_heif_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  heif_t h;
  int e = heif_parse(&h, d, n);
  if (e == PD_ERR_CORRUPT && !h.nitems) {
    box_t mo;
    if (child(d, 0, n, FCC('m', 'o', 'o', 'v'), &mo)) {
      heif_free(&h);
      e = decode_track(d, n, out);
      if (e) pd_image_free(out);
      return e;
    }
  }
  item_t *it = e ? NULL : find_item(&h, h.primary);
  if (!e && !it) e = PD_ERR_CORRUPT;
  layout_t L;
  if (!e) e = item_layout(&h, it, &L);
  if (!e && (!L.w || !L.h)) {
    /* no ispe: learn the size by decoding */
    hevc_picture pic;
    e = decode_coded(&h, it, &pic);
    if (!e) {
      L.w = (uint32_t)pic.width;
      L.h = (uint32_t)pic.height;
      pd_hevc_picture_free(&pic);
    }
  }
  if (!e && (L.w > PD_MAX_DIM || L.h > PD_MAX_DIM ||
             (uint64_t)L.w * L.h > PD_MAX_PIXELS))
    e = PD_ERR_LIMIT;
  item_t *alpha = NULL;
  if (!e) {
    alpha = find_alpha(&h, it->id);
    if (alpha) {
      layout_t la;
      if (item_layout(&h, alpha, &la)) alpha = NULL;
    }
    uint32_t ch = (L.fmt ? 3 : 1) + (alpha ? 1 : 0);
    e = pd_image_alloc(out, L.w, L.h, ch, L.depth > 8 ? 16 : 8);
  }
  if (!e) {
    colour_t col = {0, 2, 1};
    const uint8_t *icc = NULL;
    size_t icc_n = 0;
    for (size_t i = 0; i < it->nas; i++) {
      uint16_t pi = h.as[it->as0 + i].prop;
      if (pi == 0 || pi > h.nprops) continue;
      const prop_t *p = &h.props[pi - 1];
      if (p->type != FCC('c', 'o', 'l', 'r') || p->n < 4) continue;
      uint32_t ct = pd_rd_be32(p->p);
      if (ct == FCC('n', 'c', 'l', 'x') && p->n >= 11 && !col.nclx) {
        col.nclx = 1;
        col.matrix = (int)pd_rd_be16(p->p + 8);
        col.full = p->p[10] >> 7;
      } else if ((ct == FCC('p', 'r', 'o', 'f') ||
                  ct == FCC('r', 'I', 'C', 'C')) && !icc) {
        icc = p->p + 4;
        icc_n = p->n - 4;
      }
    }
    sink_t s = {out, col, 0, 0};
    e = render_item(&h, it, &L, &s);
    if (!e && alpha) e = decode_alpha(&h, alpha, out);
    if (!e && icc_n) e = pd_image_set_icc(out, icc, icc_n);
  }
  if (!e) e = apply_transforms(&h, it, out);
  heif_free(&h);
  if (e) pd_image_free(out);
  return e;
}

int pd_heif_probe(const uint8_t *d, size_t n, pd_info *info) {
  heif_t h;
  int e = heif_parse(&h, d, n);
  item_t *it = e ? NULL : find_item(&h, h.primary);
  layout_t L;
  if (!e && !it) e = PD_ERR_CORRUPT;
  if (!e) e = item_layout(&h, it, &L);
  if (!e && (!L.w || !L.h)) e = PD_ERR_UNSUPPORTED;
  if (!e) {
    info->has_alpha = find_alpha(&h, it->id) != NULL;
    info->channels = (L.fmt ? 3u : 1u) + (uint32_t)info->has_alpha;
    info->depth = L.depth > 8 ? 16 : 8;
    uint32_t w = L.w, hh = L.h;
    for (size_t i = 0; i < it->nas; i++) {
      uint16_t pi = h.as[it->as0 + i].prop;
      if (pi == 0 || pi > h.nprops) continue;
      const prop_t *p = &h.props[pi - 1];
      if (p->type == FCC('c', 'o', 'l', 'r') && p->n >= 4) {
        uint32_t ct = pd_rd_be32(p->p);
        if (ct == FCC('p', 'r', 'o', 'f') || ct == FCC('r', 'I', 'C', 'C'))
          info->has_icc = 1;
      }
      if (p->type == FCC('i', 'r', 'o', 't') && p->n && (p->p[0] & 1)) {
        uint32_t t = w;
        w = hh;
        hh = t;
      }
      if (p->type == FCC('c', 'l', 'a', 'p') && p->n >= 32) {
        double wd = pd_rd_be32(p->p + 4), hd = pd_rd_be32(p->p + 12);
        double wr = wd > 0 ? floor(pd_rd_be32(p->p) / wd + 0.5) : 0;
        double hr = hd > 0 ? floor(pd_rd_be32(p->p + 8) / hd + 0.5) : 0;
        if (wr >= 1 && wr <= w) w = (uint32_t)wr;
        if (hr >= 1 && hr <= hh) hh = (uint32_t)hr;
      }
    }
    info->width = w;
    info->height = hh;
  }
  heif_free(&h);
  return e;
}

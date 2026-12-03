#include "internal.h"
#include <math.h>

static const uint8_t png_sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

#define T4(a, b, c, d)                                                       \
  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 |          \
   (uint32_t)(d))
#define C_IHDR T4('I', 'H', 'D', 'R')
#define C_PLTE T4('P', 'L', 'T', 'E')
#define C_IDAT T4('I', 'D', 'A', 'T')
#define C_IEND T4('I', 'E', 'N', 'D')
#define C_tRNS T4('t', 'R', 'N', 'S')
#define C_iCCP T4('i', 'C', 'C', 'P')
#define C_sRGB T4('s', 'R', 'G', 'B')
#define C_gAMA T4('g', 'A', 'M', 'A')
#define C_cHRM T4('c', 'H', 'R', 'M')
#define C_acTL T4('a', 'c', 'T', 'L')
#define C_fcTL T4('f', 'c', 'T', 'L')
#define C_fdAT T4('f', 'd', 'A', 'T')
#define C_bKGD T4('b', 'K', 'G', 'D')
#define C_sBIT T4('s', 'B', 'I', 'T')
#define C_hIST T4('h', 'I', 'S', 'T')
#define C_sPLT T4('s', 'P', 'L', 'T')

typedef struct {
  uint32_t w, h;
  int bd, ct, il;
  int nplte, ntrns;
  uint8_t plte[256 * 3];
  uint8_t trns[256];
  int has_key;
  uint16_t key[3];
  const uint8_t *iccp;
  uint32_t iccp_len;
  int apng;
  pd_buf idat;
} png_info;

static int ct_channels(int ct) {
  switch (ct) {
  case 0: return 1;
  case 2: return 3;
  case 3: return 1;
  case 4: return 2;
  case 6: return 4;
  }
  return 0;
}

static int valid_depth(int ct, int bd) {
  switch (ct) {
  case 0: return bd == 1 || bd == 2 || bd == 4 || bd == 8 || bd == 16;
  case 3: return bd == 1 || bd == 2 || bd == 4 || bd == 8;
  case 2: case 4: case 6: return bd == 8 || bd == 16;
  }
  return 0;
}

static size_t row_bytes(uint32_t w, int ct, int bd) {
  return ((size_t)w * ct_channels(ct) * bd + 7) / 8;
}

static int parse_png(const uint8_t *d, size_t n, png_info *pi) {
  memset(pi, 0, sizeof(*pi));
  if (n < 8 || memcmp(d, png_sig, 8)) return PD_ERR_CORRUPT;
  size_t p = 8;
  int seen_ihdr = 0, seen_idat = 0;
  while (p + 12 <= n) {
    uint32_t len = pd_rd_be32(d + p), type = pd_rd_be32(d + p + 4);
    if (len > n - p - 12) {
      if (seen_idat) break;
      return PD_ERR_CORRUPT;
    }
    const uint8_t *c = d + p + 8;
    if (!seen_ihdr && type != C_IHDR) return PD_ERR_CORRUPT;
    if (type == C_IHDR) {
      if (len < 13 || seen_ihdr) return PD_ERR_CORRUPT;
      pi->w = pd_rd_be32(c);
      pi->h = pd_rd_be32(c + 4);
      pi->bd = c[8];
      pi->ct = c[9];
      pi->il = c[12];
      if (!pi->w || !pi->h || !valid_depth(pi->ct, pi->bd) || c[10] ||
          c[11] || pi->il > 1)
        return PD_ERR_CORRUPT;
      if (pi->w > PD_MAX_DIM || pi->h > PD_MAX_DIM ||
          (uint64_t)pi->w * pi->h > PD_MAX_PIXELS)
        return PD_ERR_LIMIT;
      seen_ihdr = 1;
    } else if (type == C_PLTE) {
      if (len % 3 || len > 768) return PD_ERR_CORRUPT;
      pi->nplte = (int)(len / 3);
      memcpy(pi->plte, c, len);
    } else if (type == C_tRNS) {
      if (pi->ct == 3) {
        pi->ntrns = (int)(len > 256 ? 256 : len);
        memcpy(pi->trns, c, (size_t)pi->ntrns);
      } else if (pi->ct == 0 && len >= 2) {
        pi->has_key = 1;
        pi->key[0] = (uint16_t)pd_rd_be16(c);
      } else if (pi->ct == 2 && len >= 6) {
        pi->has_key = 1;
        for (int i = 0; i < 3; i++) pi->key[i] = (uint16_t)pd_rd_be16(c + 2 * i);
      }
    } else if (type == C_iCCP) {
      pi->iccp = c;
      pi->iccp_len = len;
    } else if (type == C_acTL) {
      pi->apng = 1;
    } else if (type == C_IDAT) {
      seen_idat = 1;
      if (pd_buf_put(&pi->idat, c, len)) return PD_ERR_NOMEM;
    } else if (type == C_IEND) {
      break;
    }
    p += 12 + (size_t)len;
  }
  if (!seen_ihdr || !seen_idat) return PD_ERR_CORRUPT;
  if (pi->ct == 3 && !pi->nplte) return PD_ERR_CORRUPT;
  return PD_OK;
}

PD_INLINE uint8_t paeth(int a, int b, int c) {
  int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
  if (pa <= pb && pa <= pc) return (uint8_t)a;
  return (uint8_t)(pb <= pc ? b : c);
}

static int unfilter_row(int f, uint8_t *cur, const uint8_t *prev, size_t n,
                        int bpp) {
  size_t i;
  switch (f) {
  case 0: break;
  case 1:
    for (i = (size_t)bpp; i < n; i++) cur[i] = (uint8_t)(cur[i] + cur[i - bpp]);
    break;
  case 2:
    for (i = 0; i < n; i++) cur[i] = (uint8_t)(cur[i] + prev[i]);
    break;
  case 3:
    for (i = 0; i < (size_t)bpp && i < n; i++)
      cur[i] = (uint8_t)(cur[i] + (prev[i] >> 1));
    for (; i < n; i++)
      cur[i] = (uint8_t)(cur[i] + ((cur[i - bpp] + prev[i]) >> 1));
    break;
  case 4:
    for (i = 0; i < (size_t)bpp && i < n; i++)
      cur[i] = (uint8_t)(cur[i] + prev[i]);
    for (; i < n; i++)
      cur[i] = (uint8_t)(cur[i] + paeth(cur[i - bpp], prev[i], prev[i - bpp]));
    break;
  default: return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

PD_INLINE uint32_t get_sample(const uint8_t *row, size_t idx, int bd) {
  switch (bd) {
  case 8: return row[idx];
  case 16: return (uint32_t)row[2 * idx] << 8 | row[2 * idx + 1];
  case 4: return (row[idx >> 1] >> (4 - 4 * (idx & 1))) & 15;
  case 2: return (row[idx >> 2] >> (6 - 2 * (idx & 3))) & 3;
  default: return (row[idx >> 3] >> (7 - (idx & 7))) & 1;
  }
}

static void expand_row(const png_info *pi, const uint8_t *row, uint32_t w,
                       pd_image *img, uint32_t y, uint32_t x0, uint32_t dx) {
  const uint32_t oc = img->channels;
  const int scale = pi->bd == 1 ? 255 : pi->bd == 2 ? 85 : pi->bd == 4 ? 17 : 1;
  const int ich = ct_channels(pi->ct);
  for (uint32_t i = 0; i < w; i++) {
    size_t x = x0 + (size_t)i * dx;
    size_t o = ((size_t)y * img->width + x) * oc;
    uint32_t v[4] = {0, 0, 0, 0};
    for (int c = 0; c < ich; c++)
      v[c] = get_sample(row, (size_t)i * ich + c, pi->bd);
    uint32_t px[4];
    int n = 0;
    if (pi->ct == 3) {
      uint32_t k = v[0];
      if ((int)k < pi->nplte) {
        px[0] = pi->plte[3 * k];
        px[1] = pi->plte[3 * k + 1];
        px[2] = pi->plte[3 * k + 2];
      } else {
        px[0] = px[1] = px[2] = 0;
      }
      px[3] = (int)k < pi->ntrns ? pi->trns[k] : 255;
      n = 4;
    } else if (pi->ct == 0) {
      px[0] = v[0] * scale;
      px[1] = (pi->has_key && v[0] == pi->key[0]) ? 0 : (pi->bd == 16 ? 65535 : 255);
      n = 2;
    } else if (pi->ct == 2) {
      px[0] = v[0];
      px[1] = v[1];
      px[2] = v[2];
      px[3] = (pi->has_key && v[0] == pi->key[0] && v[1] == pi->key[1] &&
               v[2] == pi->key[2])
                  ? 0
                  : (pi->bd == 16 ? 65535 : 255);
      n = 4;
    } else {
      for (int c = 0; c < ich; c++) px[c] = v[c];
      n = ich;
    }
    (void)n;
    if (img->depth == 16) {
      uint16_t *d = (uint16_t *)img->pixels + o;
      for (uint32_t c = 0; c < oc; c++) d[c] = (uint16_t)px[c];
    } else {
      uint8_t *d = img->pixels + o;
      for (uint32_t c = 0; c < oc; c++) d[c] = (uint8_t)px[c];
    }
  }
}

/* Inflated iCCP payload; nonzero when absent or damaged. */
static int png_icc(const png_info *pi, pd_buf *icc) {
  if (!pi->iccp) return 1;
  const uint8_t *c = pi->iccp, *e = pi->iccp + pi->iccp_len;
  while (c < e && *c) c++;
  if (c + 2 > e || c[1] != 0) return 1;
  return pd_inflate(c + 2, (size_t)(e - c - 2), icc, 1);
}

static int decode_info(png_info *pi, pd_image *img) {
  int outc, outd = pi->bd == 16 ? 16 : 8;
  switch (pi->ct) {
  case 0: outc = pi->has_key ? 2 : 1; break;
  case 2: outc = pi->has_key ? 4 : 3; break;
  case 3: outc = pi->ntrns ? 4 : 3; break;
  default: outc = ct_channels(pi->ct);
  }
  int err = pd_image_alloc(img, pi->w, pi->h, (uint32_t)outc, (uint32_t)outd);
  if (err) return err;
  const int ich = ct_channels(pi->ct);
  const int fbpp = (ich * pi->bd + 7) / 8;
  static const uint8_t ax0[7] = {0, 4, 0, 2, 0, 1, 0},
                       ay0[7] = {0, 0, 4, 0, 2, 0, 1},
                       adx[7] = {8, 8, 4, 4, 2, 2, 1},
                       ady[7] = {8, 8, 8, 4, 4, 2, 2};
  size_t expect = 0;
  for (int pass = 0; pass < (pi->il ? 7 : 1); pass++) {
    uint32_t pw = pi->w, ph = pi->h;
    if (pi->il) {
      pw = (pi->w - ax0[pass] + adx[pass] - 1) / adx[pass];
      ph = (pi->h - ay0[pass] + ady[pass] - 1) / ady[pass];
      if (pi->w <= ax0[pass]) pw = 0;
      if (pi->h <= ay0[pass]) ph = 0;
    }
    if (pw && ph) expect += (size_t)ph * (1 + row_bytes(pw, pi->ct, pi->bd));
  }
  pd_buf raw = {0};
  if (pd_buf_grow(&raw, expect + 64)) {
    pd_image_free(img);
    return PD_ERR_NOMEM;
  }
  err = pd_inflate(pi->idat.p, pi->idat.n, &raw, 1);
  if (!err && raw.n < expect) err = PD_ERR_CORRUPT;
  if (err) {
    pd_buf_free(&raw);
    pd_image_free(img);
    return err;
  }
  size_t maxrb = row_bytes(pi->w, pi->ct, pi->bd);
  uint8_t *zero = (uint8_t *)calloc(maxrb + 8, 1);
  if (!zero) {
    pd_buf_free(&raw);
    pd_image_free(img);
    return PD_ERR_NOMEM;
  }
  const int direct = !pi->il && pi->ct != 3 && pi->bd >= 8 && !pi->has_key;
  uint8_t *src = raw.p;
  for (int pass = 0; pass < (pi->il ? 7 : 1) && !err; pass++) {
    uint32_t pw = pi->w, ph = pi->h, x0 = 0, y0 = 0, dx = 1, dy = 1;
    if (pi->il) {
      x0 = ax0[pass]; y0 = ay0[pass]; dx = adx[pass]; dy = ady[pass];
      pw = pi->w > x0 ? (pi->w - x0 + dx - 1) / dx : 0;
      ph = pi->h > y0 ? (pi->h - y0 + dy - 1) / dy : 0;
    }
    if (!pw || !ph) continue;
    size_t rb = row_bytes(pw, pi->ct, pi->bd);
    const uint8_t *prev = zero;
    for (uint32_t r = 0; r < ph; r++) {
      int f = src[0];
      uint8_t *cur = src + 1;
      if (direct) {
        uint8_t *dst = img->pixels + (size_t)r * rb;
        memcpy(dst, cur, rb);
        cur = dst;
      }
      if ((err = unfilter_row(f, cur, prev, rb, fbpp))) break;
      if (!direct) expand_row(pi, cur, pw, img, y0 + r * dy, x0, dx);
      prev = cur;
      src += 1 + rb;
    }
  }
  if (!err && direct && pi->bd == 16) {
    uint16_t *p16 = (uint16_t *)img->pixels;
    size_t ns = (size_t)pi->w * pi->h * ich;
    for (size_t i = 0; i < ns; i++) {
      uint8_t *b = (uint8_t *)(p16 + i);
      p16[i] = (uint16_t)(b[0] << 8 | b[1]);
    }
  }
  free(zero);
  pd_buf_free(&raw);
  if (err) {
    pd_image_free(img);
    return err;
  }
  pd_buf icc = {0};
  if (!png_icc(pi, &icc)) pd_image_set_icc(img, icc.p, icc.n);
  pd_buf_free(&icc);
  return PD_OK;
}

int pd_png_decode(const uint8_t *d, size_t n, pd_image *out) {
  png_info pi;
  int err = parse_png(d, n, &pi);
  if (!err) err = decode_info(&pi, out);
  pd_buf_free(&pi.idat);
  return err;
}

typedef struct {
  int ct, bd;
  int npal, ntrns;
  uint8_t pal[256 * 3];
  uint8_t trns[256];
  int has_key;
  uint16_t key[3];
  uint32_t argb[256];
} png_repr;

PD_INLINE void fetch(const pd_image *img, size_t i, uint32_t v[4]) {
  const uint32_t ch = img->channels;
  uint32_t s[4] = {0, 0, 0, 0};
  if (img->depth == 16) {
    const uint16_t *p = (const uint16_t *)img->pixels + i * ch;
    for (uint32_t c = 0; c < ch; c++) s[c] = p[c];
  } else {
    const uint8_t *p = img->pixels + i * ch;
    for (uint32_t c = 0; c < ch; c++) s[c] = p[c];
  }
  uint32_t mx = img->depth == 16 ? 65535 : 255;
  if (ch <= 2) {
    v[0] = v[1] = v[2] = s[0];
    v[3] = ch == 2 ? s[1] : mx;
  } else {
    v[0] = s[0];
    v[1] = s[1];
    v[2] = s[2];
    v[3] = ch == 4 ? s[3] : mx;
  }
}

typedef struct {
  uint32_t key[1024];
  int16_t idx[1024];
} cmap;

static void cmap_init(cmap *m) { memset(m->idx, 0xff, sizeof(m->idx)); }

static int cmap_find(const cmap *m, uint32_t k) {
  uint32_t h = (k * 2654435761u) >> 22;
  while (m->idx[h] >= 0) {
    if (m->key[h] == k) return m->idx[h];
    h = (h + 1) & 1023;
  }
  return -1;
}

static void cmap_set(cmap *m, uint32_t k, int v) {
  uint32_t h = (k * 2654435761u) >> 22;
  while (m->idx[h] >= 0 && m->key[h] != k) h = (h + 1) & 1023;
  m->key[h] = k;
  m->idx[h] = (int16_t)v;
}

PD_INLINE uint32_t argb8(const pd_image *img, const uint32_t v[4]) {
  if (img->depth == 16)
    return (v[3] >> 8) << 24 | (v[0] >> 8) << 16 | (v[1] >> 8) << 8 | (v[2] >> 8);
  return v[3] << 24 | v[0] << 16 | v[1] << 8 | v[2];
}

typedef struct {
  uint32_t c;
  uint32_t freq;
  int lum;
} palent;

static int pal_cmp_freq(const void *a, const void *b) {
  const palent *x = (const palent *)a, *y = (const palent *)b;
  int xa = (x->c >> 24) == 255, ya = (y->c >> 24) == 255;
  if (xa != ya) return xa - ya;
  if (x->freq != y->freq) return x->freq > y->freq ? -1 : 1;
  return x->c < y->c ? -1 : x->c > y->c;
}

static int pal_cmp_lum(const void *a, const void *b) {
  const palent *x = (const palent *)a, *y = (const palent *)b;
  int xa = (x->c >> 24) == 255, ya = (y->c >> 24) == 255;
  if (xa != ya) return xa - ya;
  if (x->lum != y->lum) return x->lum - y->lum;
  return x->c < y->c ? -1 : x->c > y->c;
}

/* chain colors that sit next to each other so filtered indices stay small */
static void adjacency_order(const pd_image *img, const cmap *m, palent *e,
                            int n) {
  uint32_t *co = (uint32_t *)calloc((size_t)n * n, sizeof(uint32_t));
  int16_t *row = (int16_t *)malloc(sizeof(int16_t) * 2 * img->width);
  if (!co || !row) {
    free(co);
    free(row);
    return;
  }
  const uint32_t w = img->width;
  for (uint32_t y = 0; y < img->height; y++) {
    int16_t *cur = row + (y & 1) * w, *up = row + (~y & 1) * w;
    for (uint32_t x = 0; x < w; x++) {
      uint32_t v[4];
      fetch(img, (size_t)y * w + x, v);
      int k = cmap_find(m, argb8(img, v));
      cur[x] = (int16_t)k;
      if (x && cur[x - 1] != k) {
        co[k * n + cur[x - 1]]++;
        co[cur[x - 1] * n + k]++;
      }
      if (y && up[x] != k) {
        co[k * n + up[x]]++;
        co[up[x] * n + k]++;
      }
    }
  }
  int seq[512], lo = 256, hi = 256;
  uint8_t used[256] = {0};
  uint32_t bv = 0;
  int ba = 0, bb = 1;
  for (int i = 0; i < n; i++)
    for (int j = i + 1; j < n; j++)
      if (co[i * n + j] > bv) {
        bv = co[i * n + j];
        ba = i;
        bb = j;
      }
  seq[hi++] = ba;
  seq[hi++] = bb;
  used[ba] = used[bb] = 1;
  uint64_t delta[256];
  for (int k = 0; k < n; k++)
    delta[k] = (uint64_t)co[k * n + ba] + co[k * n + bb];
  while (hi - lo < n) {
    int bk = -1;
    for (int k = 0; k < n; k++)
      if (!used[k] && (bk < 0 || delta[k] > delta[bk])) bk = k;
    int64_t side = 0, len = hi - lo;
    for (int t = 0; t < len; t++)
      side += (len - 1 - 2 * t) * (int64_t)co[bk * n + seq[lo + t]];
    if (side > 0) seq[--lo] = bk;
    else seq[hi++] = bk;
    used[bk] = 1;
    for (int k = 0; k < n; k++) delta[k] += co[k * n + bk];
  }
  palent t[256];
  for (int i = 0; i < n; i++) t[i] = e[seq[lo + i]];
  memcpy(e, t, sizeof(palent) * (size_t)n);
  free(co);
  free(row);
}

static void make_palette(const pd_image *img, const pd_image_info *info,
                         int order, png_repr *r) {
  palent e[256];
  cmap m;
  cmap_init(&m);
  int n = info->ncolors;
  for (int i = 0; i < n; i++) {
    e[i].c = info->palette[i];
    e[i].freq = 0;
    uint32_t c = e[i].c;
    e[i].lum = (int)(((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 +
                     (c & 255) * 114);
    cmap_set(&m, c, i);
  }
  size_t np = (size_t)img->width * img->height;
  size_t step = np > 1000000 ? np / 1000000 : 1;
  for (size_t i = 0; i < np; i += step) {
    uint32_t v[4];
    fetch(img, i, v);
    int k = cmap_find(&m, argb8(img, v));
    if (k >= 0) e[k].freq++;
  }
  if (order == 2)
    adjacency_order(img, &m, e, n);
  else
    qsort(e, (size_t)n, sizeof(palent), order ? pal_cmp_lum : pal_cmp_freq);
  r->ct = 3;
  r->npal = n;
  r->ntrns = 0;
  for (int i = 0; i < n; i++) {
    uint32_t c = e[i].c;
    r->argb[i] = c;
    r->pal[3 * i] = (uint8_t)(c >> 16);
    r->pal[3 * i + 1] = (uint8_t)(c >> 8);
    r->pal[3 * i + 2] = (uint8_t)c;
    r->trns[i] = (uint8_t)(c >> 24);
    if ((c >> 24) != 255) r->ntrns = i + 1;
  }
  r->bd = n <= 2 ? 1 : n <= 4 ? 2 : n <= 16 ? 4 : 8;
}

static int gray_bits(const pd_image *img) {
  if (img->depth == 16) return 16;
  int ok4 = 1, ok2 = 1, ok1 = 1;
  size_t np = (size_t)img->width * img->height;
  for (size_t i = 0; i < np && ok4; i++) {
    uint32_t v[4];
    fetch(img, i, v);
    uint32_t g = v[0];
    if (g % 17) ok4 = 0;
    if (g % 85) ok2 = 0;
    if (g != 0 && g != 255) ok1 = 0;
  }
  return ok1 ? 1 : ok2 ? 2 : ok4 ? 4 : 8;
}

/* color key: all transparent pixels share one rgb no opaque pixel uses */
static int find_key(const pd_image *img, uint16_t key[3]) {
  size_t np = (size_t)img->width * img->height;
  int have = 0;
  uint32_t kv[3] = {0, 0, 0};
  for (size_t i = 0; i < np; i++) {
    uint32_t v[4];
    fetch(img, i, v);
    if (v[3] == 0) {
      if (!have) {
        kv[0] = v[0]; kv[1] = v[1]; kv[2] = v[2];
        have = 1;
      } else if (v[0] != kv[0] || v[1] != kv[1] || v[2] != kv[2]) {
        return 0;
      }
    }
  }
  if (!have) return 0;
  for (size_t i = 0; i < np; i++) {
    uint32_t v[4];
    fetch(img, i, v);
    if (v[3] && v[0] == kv[0] && v[1] == kv[1] && v[2] == kv[2]) return 0;
  }
  key[0] = (uint16_t)kv[0];
  key[1] = (uint16_t)kv[1];
  key[2] = (uint16_t)kv[2];
  return 1;
}

static int make_rows(const pd_image *img, const png_repr *r, uint8_t **out,
                     size_t *rbout) {
  size_t rb = row_bytes(img->width, r->ct, r->bd);
  uint8_t *buf = (uint8_t *)calloc(rb * img->height + 1, 1);
  if (!buf) return PD_ERR_NOMEM;
  const int from16 = img->depth == 16;
  const uint32_t w = img->width;
  cmap m;
  if (r->ct == 3) {
    cmap_init(&m);
    for (int i = 0; i < r->npal; i++) cmap_set(&m, r->argb[i], i);
  }
  if (r->bd == 8 && !from16 && (uint32_t)ct_channels(r->ct) == img->channels &&
      r->ct != 3) {
    memcpy(buf, img->pixels, rb * img->height);
    *out = buf;
    *rbout = rb;
    return PD_OK;
  }
  for (uint32_t y = 0; y < img->height; y++) {
    uint8_t *row = buf + (size_t)y * rb;
    for (uint32_t x = 0; x < w; x++) {
      uint32_t v[4];
      size_t i = (size_t)y * w + x;
      fetch(img, i, v);
      if (r->bd <= 8 && from16)
        for (int c = 0; c < 4; c++) v[c] >>= 8;
      switch (r->ct) {
      case 3: {
        int k = cmap_find(&m, argb8(img, v) | 0);
        if (k < 0) k = 0;
        if (r->bd == 8) row[x] = (uint8_t)k;
        else {
          int ppb = 8 / r->bd;
          row[x / ppb] |= (uint8_t)(k << (8 - r->bd * (int)(x % ppb + 1)));
        }
        break;
      }
      case 0: {
        uint32_t g = v[0];
        if (r->bd == 16) {
          row[2 * x] = (uint8_t)(g >> 8);
          row[2 * x + 1] = (uint8_t)g;
        } else if (r->bd == 8) {
          row[x] = (uint8_t)g;
        } else {
          uint32_t q = g / (255u / ((1u << r->bd) - 1));
          int ppb = 8 / r->bd;
          row[x / ppb] |= (uint8_t)(q << (8 - r->bd * (int)(x % ppb + 1)));
        }
        break;
      }
      default: {
        int nc = ct_channels(r->ct);
        uint32_t s[4];
        if (r->ct == 4) {
          s[0] = v[0];
          s[1] = v[3];
        } else {
          s[0] = v[0]; s[1] = v[1]; s[2] = v[2]; s[3] = v[3];
        }
        if (r->bd == 16) {
          for (int c = 0; c < nc; c++) {
            row[(x * nc + c) * 2] = (uint8_t)(s[c] >> 8);
            row[(x * nc + c) * 2 + 1] = (uint8_t)s[c];
          }
        } else {
          for (int c = 0; c < nc; c++) row[x * nc + c] = (uint8_t)s[c];
        }
      }
      }
    }
  }
  *out = buf;
  *rbout = rb;
  return PD_OK;
}

enum { F_NONE, F_SUB, F_UP, F_AVG, F_PAETH, F_MINSUM, F_ENTROPY, F_ACCUM, F_N };

static void filter_row(int f, const uint8_t *cur, const uint8_t *prev,
                       size_t n, int bpp, uint8_t *out) {
  size_t i;
  switch (f) {
  case 0: memcpy(out, cur, n); break;
  case 1:
    for (i = 0; i < (size_t)bpp && i < n; i++) out[i] = cur[i];
    for (; i < n; i++) out[i] = (uint8_t)(cur[i] - cur[i - bpp]);
    break;
  case 2:
    for (i = 0; i < n; i++) out[i] = (uint8_t)(cur[i] - prev[i]);
    break;
  case 3:
    for (i = 0; i < (size_t)bpp && i < n; i++)
      out[i] = (uint8_t)(cur[i] - (prev[i] >> 1));
    for (; i < n; i++)
      out[i] = (uint8_t)(cur[i] - ((cur[i - bpp] + prev[i]) >> 1));
    break;
  default:
    for (i = 0; i < (size_t)bpp && i < n; i++)
      out[i] = (uint8_t)(cur[i] - prev[i]);
    for (; i < n; i++)
      out[i] = (uint8_t)(cur[i] - paeth(cur[i - bpp], prev[i], prev[i - bpp]));
  }
}

static double row_entropy(const uint8_t *p, size_t n) {
  uint32_t h[256] = {0};
  for (size_t i = 0; i < n; i++) h[p[i]]++;
  double e = 0;
  for (int i = 0; i < 256; i++)
    if (h[i]) e -= h[i] * pd_log2((double)h[i] / n);
  return e;
}

static uint64_t row_minsum(const uint8_t *p, size_t n) {
  uint64_t s = 0;
  for (size_t i = 0; i < n; i++) s += (uint64_t)abs((int8_t)p[i]);
  return s;
}

static int apply_filter(const uint8_t *rows, size_t rb, uint32_t y0,
                        uint32_t y1, int bpp, int strat, uint8_t *out) {
  uint8_t *tmp = (uint8_t *)malloc(rb * 5 + 1);
  uint8_t *zero = (uint8_t *)calloc(rb + 1, 1);
  if (!tmp || !zero) {
    free(tmp);
    free(zero);
    return PD_ERR_NOMEM;
  }
  double acc[256];
  double acc_total = 0;
  for (int i = 0; i < 256; i++) acc[i] = 0;
  for (uint32_t y = y0; y < y1; y++) {
    const uint8_t *cur = rows + (size_t)y * rb;
    const uint8_t *prev = y ? cur - rb : zero;
    uint8_t *o = out + (size_t)(y - y0) * (rb + 1);
    int f = strat;
    if (strat >= F_MINSUM) {
      for (int k = 0; k < 5; k++) filter_row(k, cur, prev, rb, bpp, tmp + k * rb);
      double best = 1e300;
      f = 0;
      for (int k = 0; k < 5; k++) {
        const uint8_t *t = tmp + k * rb;
        double c;
        if (strat == F_MINSUM) {
          c = (double)row_minsum(t, rb);
        } else if (strat == F_ENTROPY) {
          c = row_entropy(t, rb);
        } else {
          double lt = pd_log2(acc_total + 256);
          c = 0;
          uint32_t h[256] = {0};
          for (size_t i = 0; i < rb; i++) h[t[i]]++;
          for (int b = 0; b < 256; b++)
            if (h[b]) c += h[b] * (lt - pd_log2(acc[b] + 1));
        }
        if (c < best) {
          best = c;
          f = k;
        }
      }
      o[0] = (uint8_t)f;
      memcpy(o + 1, tmp + f * rb, rb);
      if (strat == F_ACCUM) {
        for (size_t i = 0; i < rb; i++) acc[o[1 + i]] += 1;
        acc_total += (double)rb;
        if (acc_total > 1 << 20) {
          for (int b = 0; b < 256; b++) acc[b] *= 0.5;
          acc_total *= 0.5;
        }
      }
    } else {
      o[0] = (uint8_t)f;
      filter_row(f, cur, prev, rb, bpp, o + 1);
    }
  }
  free(tmp);
  free(zero);
  return PD_OK;
}

typedef struct {
  png_repr repr;
  uint8_t *rows;
  size_t rb;
} repr_slot;

typedef struct {
  int slot, strat;
  size_t size;
  pd_buf z;
  int err;
} trial;

typedef struct {
  const pd_image *img;
  repr_slot *slots;
  trial *trials;
  int deflate_effort;
  int sample;
  int threads_inner;
  int keep;
} trial_ctx;

static int slot_bpp(const repr_slot *s) {
  int b = (ct_channels(s->repr.ct) * s->repr.bd + 7) / 8;
  return b < 1 ? 1 : b;
}

static void run_trial(void *vctx, int i) {
  trial_ctx *c = (trial_ctx *)vctx;
  trial *t = &c->trials[i];
  repr_slot *s = &c->slots[t->slot];
  uint32_t h = c->img->height;
  size_t rb1 = s->rb + 1;
  pd_buf z = {0};
  if (c->sample && h >= 64) {
    uint32_t stripes = 8, sh = h / 32;
    uint8_t *f = (uint8_t *)malloc(rb1 * sh * stripes);
    if (!f) {
      t->err = PD_ERR_NOMEM;
      return;
    }
    for (uint32_t k = 0; k < stripes; k++) {
      uint32_t y0 = (uint32_t)((uint64_t)h * (2 * k + 1) / (2 * stripes));
      if (y0 + sh > h) y0 = h - sh;
      apply_filter(s->rows, s->rb, y0, y0 + sh, slot_bpp(s), t->strat,
                   f + (size_t)k * sh * rb1);
    }
    t->err = pd_deflate_mt(f, rb1 * sh * stripes, c->deflate_effort, 1, 1, &z);
    free(f);
    t->size = z.n * 4;
    pd_buf_free(&z);
    return;
  }
  uint8_t *f = (uint8_t *)malloc(rb1 * h);
  if (!f) {
    t->err = PD_ERR_NOMEM;
    return;
  }
  apply_filter(s->rows, s->rb, 0, h, slot_bpp(s), t->strat, f);
  t->err = pd_deflate_mt(f, rb1 * h, c->deflate_effort, 1, c->threads_inner, &z);
  free(f);
  t->size = z.n;
  if (c->keep && !t->err)
    t->z = z;
  else
    pd_buf_free(&z);
}

typedef struct {
  uint32_t type;
  const uint8_t *data;
  uint32_t len;
} extra_chunk;

static int put_chunk(pd_buf *o, uint32_t type, const uint8_t *d, size_t len) {
  if (len > 0x7fffffffu) return PD_ERR_LIMIT;
  uint8_t hdr[8];
  hdr[0] = (uint8_t)(len >> 24);
  hdr[1] = (uint8_t)(len >> 16);
  hdr[2] = (uint8_t)(len >> 8);
  hdr[3] = (uint8_t)len;
  hdr[4] = (uint8_t)(type >> 24);
  hdr[5] = (uint8_t)(type >> 16);
  hdr[6] = (uint8_t)(type >> 8);
  hdr[7] = (uint8_t)type;
  if (pd_buf_put(o, hdr, 8) || pd_buf_put(o, d, len)) return PD_ERR_NOMEM;
  uint32_t crc = pd_crc32(0, hdr + 4, 4);
  crc = pd_crc32(crc, d, len);
  return pd_buf_be32(o, crc);
}

static int write_png(const pd_image *img, const png_repr *r, const pd_buf *z,
                     const extra_chunk *ex, int nex, pd_buf *out) {
  int err = pd_buf_put(out, png_sig, 8);
  uint8_t ihdr[13];
  ihdr[0] = (uint8_t)(img->width >> 24);
  ihdr[1] = (uint8_t)(img->width >> 16);
  ihdr[2] = (uint8_t)(img->width >> 8);
  ihdr[3] = (uint8_t)img->width;
  ihdr[4] = (uint8_t)(img->height >> 24);
  ihdr[5] = (uint8_t)(img->height >> 16);
  ihdr[6] = (uint8_t)(img->height >> 8);
  ihdr[7] = (uint8_t)img->height;
  ihdr[8] = (uint8_t)r->bd;
  ihdr[9] = (uint8_t)r->ct;
  ihdr[10] = ihdr[11] = ihdr[12] = 0;
  if (!err) err = put_chunk(out, C_IHDR, ihdr, 13);
  for (int i = 0; i < nex && !err; i++) {
    uint32_t t = ex[i].type;
    if (t == C_iCCP || t == C_sRGB || t == C_gAMA || t == C_cHRM)
      err = put_chunk(out, t, ex[i].data, ex[i].len);
  }
  if (!err && r->ct == 3) {
    err = put_chunk(out, C_PLTE, r->pal, (size_t)r->npal * 3);
    if (!err && r->ntrns) err = put_chunk(out, C_tRNS, r->trns, (size_t)r->ntrns);
  }
  if (!err && r->has_key) {
    uint8_t k[6];
    for (int i = 0; i < 3; i++) {
      k[2 * i] = (uint8_t)(r->key[i] >> 8);
      k[2 * i + 1] = (uint8_t)r->key[i];
    }
    err = put_chunk(out, C_tRNS, k, r->ct == 0 ? 2 : 6);
  }
  for (int i = 0; i < nex && !err; i++) {
    uint32_t t = ex[i].type;
    if (!(t == C_iCCP || t == C_sRGB || t == C_gAMA || t == C_cHRM))
      err = put_chunk(out, t, ex[i].data, ex[i].len);
  }
  if (!err) err = put_chunk(out, C_IDAT, z->p, z->n);
  if (!err) err = put_chunk(out, C_IEND, NULL, 0);
  return err;
}

static int add_repr(repr_slot *slots, int *n, const pd_image *img,
                    const png_repr *r) {
  if (*n >= 8) return PD_OK;
  repr_slot *s = &slots[*n];
  s->repr = *r;
  int err = make_rows(img, &s->repr, &s->rows, &s->rb);
  if (err) return err;
  (*n)++;
  return PD_OK;
}

typedef struct {
  int trial_effort, final_effort, finalists;
  int nstrat;
  int strats[F_N];
} png_plan;

static png_plan plan_for(int effort, int lowbits) {
  png_plan p;
  memset(&p, 0, sizeof(p));
  if (effort < 0) effort = 0;
  if (effort > 9) effort = 9;
  static const int te[10] = {0, 0, 0, 2, 2, 3, 3, 4, 5, 6};
  static const int fe[10] = {1, 3, 5, 5, 6, 6, 6, 8, 9, 9};
  static const int fin[10] = {1, 1, 1, 1, 1, 2, 2, 2, 3, 4};
  p.trial_effort = te[effort];
  p.final_effort = fe[effort];
  p.finalists = fin[effort];
  if (effort <= 2) {
    p.nstrat = 1;
    p.strats[0] = lowbits ? F_NONE : F_MINSUM;
  } else if (effort <= 3) {
    p.nstrat = 2;
    p.strats[0] = F_NONE;
    p.strats[1] = F_MINSUM;
  } else {
    p.nstrat = F_N;
    for (int i = 0; i < F_N; i++) p.strats[i] = i;
  }
  return p;
}

static int trial_cmp(const void *a, const void *b) {
  const trial *x = (const trial *)a, *y = (const trial *)b;
  return x->size < y->size ? -1 : x->size > y->size;
}

static int png_encode_ex(const pd_image *img, const pd_options *o,
                         const extra_chunk *ex, int nex, pd_buf *out) {
  pd_options def;
  if (!o) {
    pd_options_default(&def);
    o = &def;
  }
  pd_image_info info;
  pd_image_analyze(img, &info);
  int depth8 = img->depth == 8 || info.depth8_exact;
  int alpha = info.has_alpha;

  repr_slot slots[8];
  int nslots = 0, err = PD_OK;
  png_repr r;
  memset(&r, 0, sizeof(r));

  int lowbits;
  if (info.ncolors <= 256) {
    make_palette(img, &info, 0, &r);
    if ((err = add_repr(slots, &nslots, img, &r))) goto done;
    if (o->effort >= 4 && info.ncolors > 2) {
      make_palette(img, &info, 1, &r);
      if ((err = add_repr(slots, &nslots, img, &r))) goto done;
      make_palette(img, &info, 2, &r);
      if ((err = add_repr(slots, &nslots, img, &r))) goto done;
    }
  }
  if (o->effort >= 3 || nslots == 0) {
    memset(&r, 0, sizeof(r));
    r.bd = depth8 ? 8 : 16;
    int keyed = alpha && info.binary_alpha && find_key(img, r.key);
    if (info.is_gray) {
      r.ct = !alpha || keyed ? 0 : 4;
      if (!alpha && r.bd == 8) r.bd = gray_bits(img);
    } else {
      r.ct = !alpha || keyed ? 2 : 6;
    }
    r.has_key = keyed;
    if (keyed && r.bd == 8 && img->depth == 16)
      for (int i = 0; i < 3; i++) r.key[i] >>= 8;
    if ((err = add_repr(slots, &nslots, img, &r))) goto done;
  }

  lowbits = slots[0].repr.ct == 3 || slots[0].repr.bd < 8;
  png_plan plan = plan_for(o->effort, lowbits);
  int threads = o->threads > 0 ? o->threads : pd_cpu_count();
  int ntr = nslots * plan.nstrat;
  trial *tr = (trial *)calloc((size_t)ntr, sizeof(trial));
  if (!tr) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (int s = 0, k = 0; s < nslots; s++)
    for (int j = 0; j < plan.nstrat; j++, k++) {
      tr[k].slot = s;
      tr[k].strat = plan.strats[j];
    }
  size_t raw = (slots[0].rb + 1) * img->height;
  trial_ctx tc = {img, slots, tr, plan.trial_effort, raw > (4u << 20), 1, 0};
  if (ntr > 1) {
    pd_parallel_for(ntr, threads, run_trial, &tc);
    for (int k = 0; k < ntr; k++)
      if (tr[k].err) err = tr[k].err;
    if (err) {
      free(tr);
      goto done;
    }
    qsort(tr, (size_t)ntr, sizeof(trial), trial_cmp);
  }
  int nf = plan.finalists < ntr ? plan.finalists : ntr;
  for (int k = 0; k < nf; k++) tr[k].size = 0;
  trial_ctx fc = {img, slots, tr, plan.final_effort, 0, 1, 1};
  if (raw < (2u << 20) && nf > 1) {
    pd_parallel_for(nf, threads, run_trial, &fc);
  } else {
    fc.threads_inner = threads;
    for (int k = 0; k < nf; k++) run_trial(&fc, k);
  }
  int best = -1;
  for (int k = 0; k < nf; k++) {
    if (tr[k].err) err = tr[k].err;
    else if (best < 0 || tr[k].size < tr[best].size) best = k;
  }
  if (!err && best >= 0)
    err = write_png(img, &slots[tr[best].slot].repr, &tr[best].z, ex, nex, out);
  for (int k = 0; k < nf; k++) pd_buf_free(&tr[k].z);
  free(tr);
done:
  for (int s = 0; s < nslots; s++) free(slots[s].rows);
  return err;
}

int pd_png_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  extra_chunk ex[1];
  int nex = 0;
  pd_buf iccp = {0};
  int strip = o ? o->strip : 0;
  if (img->icc_len && !strip) {
    static const uint8_t name[] = "ICC Profile";
    if (pd_buf_put(&iccp, name, sizeof(name)) || pd_buf_u8(&iccp, 0) ||
        pd_deflate(img->icc, img->icc_len, 9, 1, &iccp)) {
      pd_buf_free(&iccp);
      return PD_ERR_NOMEM;
    }
    ex[0].type = C_iCCP;
    ex[0].data = iccp.p;
    ex[0].len = (uint32_t)iccp.n;
    nex = 1;
  }
  int err = png_encode_ex(img, o, ex, nex, out);
  pd_buf_free(&iccp);
  return err;
}

static int keep_chunk(uint32_t t, int strip);

typedef struct {
  const uint8_t *z;
  size_t zn;
  uint32_t w, h;
  int ct, bd, effort, strat;
  uint8_t *rows;
  size_t rb;
  pd_buf out;
  int err;
} frame_job;

static void frame_trial(void *ctx, int i) {
  frame_job *f = (frame_job *)ctx;
  frame_job *t = f + 1 + i;
  int bpp = (ct_channels(f->ct) * f->bd + 7) / 8;
  if (bpp < 1) bpp = 1;
  uint8_t *fb = (uint8_t *)malloc((f->rb + 1) * f->h);
  if (!fb) {
    t->err = PD_ERR_NOMEM;
    return;
  }
  apply_filter(f->rows, f->rb, 0, f->h, bpp, t->strat, fb);
  t->err = pd_deflate_mt(fb, (f->rb + 1) * f->h, f->effort, 1, 1, &t->out);
  free(fb);
}

/* keeps the original stream when refiltering does not shrink it */
static int recompress_frame(const uint8_t *z, size_t zn, uint32_t w,
                            uint32_t h, int ct, int bd, const pd_options *o,
                            pd_buf *res) {
  size_t rb = row_bytes(w, ct, bd);
  pd_buf raw = {0};
  int err = pd_inflate(z, zn, &raw, 1);
  if (!err && raw.n < (rb + 1) * h) err = PD_ERR_CORRUPT;
  if (err) {
    pd_buf_free(&raw);
    return err;
  }
  int bpp = (ct_channels(ct) * bd + 7) / 8;
  if (bpp < 1) bpp = 1;
  uint8_t *rows = (uint8_t *)malloc(rb * h + 1);
  uint8_t *zero = (uint8_t *)calloc(rb + 1, 1);
  if (!rows || !zero) err = PD_ERR_NOMEM;
  for (uint32_t y = 0; y < h && !err; y++) {
    uint8_t *cur = rows + (size_t)y * rb;
    memcpy(cur, raw.p + (size_t)y * (rb + 1) + 1, rb);
    err = unfilter_row(raw.p[(size_t)y * (rb + 1)], cur,
                       y ? cur - rb : zero, rb, bpp);
  }
  pd_buf_free(&raw);
  free(zero);
  png_plan plan = plan_for(o->effort, ct == 3 || bd < 8);
  frame_job jobs[1 + F_N];
  memset(jobs, 0, sizeof(jobs));
  jobs[0].w = w;
  jobs[0].h = h;
  jobs[0].ct = ct;
  jobs[0].bd = bd;
  jobs[0].rows = rows;
  jobs[0].rb = rb;
  jobs[0].effort = plan.final_effort;
  for (int i = 0; i < plan.nstrat; i++) jobs[1 + i].strat = plan.strats[i];
  if (!err) pd_parallel_for(plan.nstrat, o->threads, frame_trial, jobs);
  int best = -1;
  for (int i = 0; i < plan.nstrat && !err; i++) {
    if (jobs[1 + i].err) err = jobs[1 + i].err;
    else if (best < 0 || jobs[1 + i].out.n < jobs[1 + best].out.n) best = i;
  }
  if (!err) {
    if (best >= 0 && jobs[1 + best].out.n < zn)
      err = pd_buf_put(res, jobs[1 + best].out.p, jobs[1 + best].out.n);
    else
      err = pd_buf_put(res, z, zn);
  }
  for (int i = 0; i < plan.nstrat; i++) pd_buf_free(&jobs[1 + i].out);
  free(rows);
  return err;
}

static int apng_optimize(const uint8_t *d, size_t n, const png_info *pi,
                         const pd_options *o, pd_buf *out) {
  int err = pd_buf_put(out, png_sig, 8);
  uint32_t seq = 0, fw = pi->w, fh = pi->h;
  pd_buf stream = {0}, tmp = {0};
  size_t p = 8;
  while (p + 12 <= n && !err) {
    uint32_t len = pd_rd_be32(d + p), type = pd_rd_be32(d + p + 4);
    if (len > n - p - 12) break;
    const uint8_t *c = d + p + 8;
    if (type == C_IDAT || type == C_fdAT) {
      stream.n = 0;
      uint32_t t = type;
      while (p + 12 <= n && !err) {
        len = pd_rd_be32(d + p);
        if (pd_rd_be32(d + p + 4) != t || len > n - p - 12) break;
        c = d + p + 8;
        if (t == C_fdAT) {
          if (len < 4) err = PD_ERR_CORRUPT;
          else err = pd_buf_put(&stream, c + 4, len - 4);
        } else {
          err = pd_buf_put(&stream, c, len);
        }
        p += 12 + (size_t)len;
      }
      if (err) break;
      tmp.n = 0;
      uint32_t w = t == C_IDAT ? pi->w : fw, h = t == C_IDAT ? pi->h : fh;
      if (t == C_fdAT) err = pd_buf_be32(&tmp, seq++);
      if (!err)
        err = recompress_frame(stream.p, stream.n, w, h, pi->ct, pi->bd, o,
                               &tmp);
      if (!err) err = put_chunk(out, t, tmp.p, tmp.n);
      continue;
    }
    if (type == C_fcTL) {
      if (len < 26) {
        err = PD_ERR_CORRUPT;
        break;
      }
      fw = pd_rd_be32(c + 4);
      fh = pd_rd_be32(c + 8);
      if (!fw || !fh || fw > pi->w || fh > pi->h) {
        err = PD_ERR_CORRUPT;
        break;
      }
      tmp.n = 0;
      err = pd_buf_be32(&tmp, seq++);
      if (!err) err = pd_buf_put(&tmp, c + 4, len - 4);
      if (!err) err = put_chunk(out, type, tmp.p, tmp.n);
    } else if (type == C_IHDR || type == C_PLTE || type == C_tRNS ||
               type == C_acTL || type == C_IEND || type == C_bKGD ||
               type == C_sBIT || type == C_hIST ||
               keep_chunk(type, o->strip)) {
      err = put_chunk(out, type, c, len);
    }
    p += 12 + (size_t)len;
    if (type == C_IEND) break;
  }
  pd_buf_free(&stream);
  pd_buf_free(&tmp);
  return err;
}

static int keep_chunk(uint32_t t, int strip) {
  if (t == C_IHDR || t == C_PLTE || t == C_IDAT || t == C_IEND || t == C_tRNS)
    return 0;
  if (t == C_bKGD || t == C_sBIT || t == C_hIST || t == C_sPLT) return 0;
  if (t == C_iCCP || t == C_sRGB || t == C_gAMA || t == C_cHRM) return 1;
  return !strip;
}

int pd_png_optimize(const uint8_t *d, size_t n, const pd_options *o,
                    pd_buf *out) {
  png_info pi;
  int err = parse_png(d, n, &pi);
  if (err) {
    pd_buf_free(&pi.idat);
    return err;
  }
  if (pi.apng) {
    pd_buf_free(&pi.idat);
    pd_options def;
    if (!o) {
      pd_options_default(&def);
      o = &def;
    }
    if (pi.il) return pd_buf_put(out, d, n);
    pd_buf tmp = {0};
    err = apng_optimize(d, n, &pi, o, &tmp);
    if (!err && tmp.n < n) err = pd_buf_put(out, tmp.p, tmp.n);
    else if (!err) err = pd_buf_put(out, d, n);
    pd_buf_free(&tmp);
    return err;
  }
  pd_image img;
  err = decode_info(&pi, &img);
  pd_buf_free(&pi.idat);
  if (err) return err;
  extra_chunk ex[64];
  int nex = 0;
  int strip = o ? o->strip : 0;
  for (size_t p = 8; p + 12 <= n && nex < 64;) {
    uint32_t len = pd_rd_be32(d + p), type = pd_rd_be32(d + p + 4);
    if (len > n - p - 12 || type == C_IEND) break;
    if (keep_chunk(type, strip)) {
      ex[nex].type = type;
      ex[nex].data = d + p + 8;
      ex[nex].len = len;
      nex++;
    }
    p += 12 + (size_t)len;
  }
  pd_buf tmp = {0};
  err = png_encode_ex(&img, o, ex, nex, &tmp);
  pd_image_free(&img);
  if (err) {
    pd_buf_free(&tmp);
    return err;
  }
  if (tmp.n < n) {
    err = pd_buf_put(out, tmp.p, tmp.n);
  } else {
    err = pd_buf_put(out, d, n);
  }
  pd_buf_free(&tmp);
  return err;
}

/* Non-premultiplied src-over, rounded; exact at alpha 0 and 255. */
static void blend_over(uint8_t *d, const uint8_t *s) {
  uint32_t sa = s[3], da = d[3];
  if (sa == 255 || !da) {
    if (sa) memcpy(d, s, 4);
    else memset(d, 0, 4);
    return;
  }
  if (!sa) return;
  uint32_t dfa = da * (255 - sa), a255 = sa * 255 + dfa;
  for (int c = 0; c < 3; c++)
    d[c] = (uint8_t)((s[c] * sa * 255 + d[c] * dfa + a255 / 2) / a255);
  d[3] = (uint8_t)((a255 + 127) / 255);
}

typedef struct {
  uint32_t r[4]; /* x, y, w, h */
  uint32_t ms;
  int dispose, blend;
} apng_fctl;

static int read_fctl(const uint8_t *c, uint32_t len, const png_info *pi,
                     apng_fctl *f) {
  if (len < 26) return PD_ERR_CORRUPT;
  f->r[2] = pd_rd_be32(c + 4);
  f->r[3] = pd_rd_be32(c + 8);
  f->r[0] = pd_rd_be32(c + 12);
  f->r[1] = pd_rd_be32(c + 16);
  uint32_t num = pd_rd_be16(c + 20), den = pd_rd_be16(c + 22);
  if (!den) den = 100;
  f->ms = (num * 1000 + den / 2) / den;
  f->dispose = c[24];
  f->blend = c[25];
  if (!f->r[2] || !f->r[3] || f->dispose > 2 || f->blend > 1 ||
      (uint64_t)f->r[0] + f->r[2] > pi->w ||
      (uint64_t)f->r[1] + f->r[3] > pi->h)
    return PD_ERR_CORRUPT;
  return PD_OK;
}

/* Decodes one frame's zlib data and composites it onto canvas. */
static int apng_draw(const png_info *pi, const apng_fctl *f, pd_buf *z,
                     uint8_t *canvas) {
  png_info fi = *pi;
  fi.w = f->r[2];
  fi.h = f->r[3];
  fi.iccp = NULL;
  fi.idat = *z;
  pd_image img, rgba;
  int err = decode_info(&fi, &img);
  if (err) return err;
  err = pd_image_convert(&img, 4, 8, &rgba);
  pd_image_free(&img);
  if (err) return err;
  for (uint32_t y = 0; y < f->r[3]; y++) {
    uint8_t *d = canvas + ((size_t)(f->r[1] + y) * pi->w + f->r[0]) * 4;
    const uint8_t *s = rgba.pixels + (size_t)y * f->r[2] * 4;
    if (!f->blend)
      memcpy(d, s, (size_t)f->r[2] * 4);
    else
      for (uint32_t x = 0; x < f->r[2]; x++) blend_over(d + x * 4, s + x * 4);
  }
  pd_image_free(&rgba);
  return PD_OK;
}

static void apng_clear(uint8_t *canvas, uint32_t cw, const uint32_t *r) {
  for (uint32_t y = 0; y < r[3]; y++)
    memset(canvas + ((size_t)(r[1] + y) * cw + r[0]) * 4, 0,
           (size_t)r[2] * 4);
}

typedef struct {
  const png_info *pi;
  uint8_t *canvas, *saved;
  apng_fctl prev;
  int nprev;
} apng_dec;

/* Returns 1 for a damaged frame, which ends the animation early. */
static int apng_flush(apng_dec *g, apng_fctl *f, pd_buf *z, pd_anim *a) {
  size_t bytes = (size_t)g->pi->w * g->pi->h * 4;
  if (g->nprev && g->prev.dispose == 1)
    apng_clear(g->canvas, g->pi->w, g->prev.r);
  if (g->nprev && g->prev.dispose == 2) memcpy(g->canvas, g->saved, bytes);
  if (f->dispose == 2 && !a->count) f->dispose = 1;
  if (f->dispose == 2) {
    if (!g->saved && !(g->saved = (uint8_t *)malloc(bytes)))
      return PD_ERR_NOMEM;
    memcpy(g->saved, g->canvas, bytes);
  }
  int err = apng_draw(g->pi, f, z, g->canvas);
  if (err) return err == PD_ERR_NOMEM ? err : 1;
  g->prev = *f;
  g->nprev = 1;
  return pd_anim_push(a, g->canvas, f->ms);
}

/* Frames before a damaged one are kept, like the GIF and WebP decoders. */
int pd_png_decode_anim(const uint8_t *d, size_t n, pd_anim *out) {
  memset(out, 0, sizeof(*out));
  png_info pi;
  int err = parse_png(d, n, &pi);
  if (err || !pi.apng) {
    pd_image img;
    if (!err) err = decode_info(&pi, &img);
    pd_buf_free(&pi.idat);
    return err ? err : pd_anim_from_image(out, &img);
  }
  pd_buf_free(&pi.idat);
  apng_dec g;
  memset(&g, 0, sizeof(g));
  g.pi = &pi;
  if (!(g.canvas = (uint8_t *)calloc((size_t)pi.w * pi.h, 4)))
    return PD_ERR_NOMEM;
  out->width = pi.w;
  out->height = pi.h;
  pd_buf z = {0};
  apng_fctl cur;
  int have = 0;
  for (size_t p = 8; !err && p + 12 <= n;) {
    uint32_t len = pd_rd_be32(d + p), type = pd_rd_be32(d + p + 4);
    if (len > n - p - 12) break;
    const uint8_t *c = d + p + 8;
    p += 12 + (size_t)len;
    if (type == C_acTL && len >= 8) {
      out->loop = pd_rd_be32(c + 4);
    } else if (have && type == C_fdAT && len >= 4) {
      err = pd_buf_put(&z, c + 4, len - 4);
    } else if (have && type == C_IDAT && !out->count) {
      err = pd_buf_put(&z, c, len);
    } else if (type == C_fcTL || type == C_IEND) {
      if (have && z.n && (err = apng_flush(&g, &cur, &z, out))) break;
      z.n = 0;
      have = type == C_fcTL && !read_fctl(c, len, &pi, &cur);
      if (!have) break;
    }
  }
  if (!err && have && z.n) err = apng_flush(&g, &cur, &z, out);
  if (err == 1) err = PD_OK;
  pd_buf_free(&z);
  free(g.canvas);
  free(g.saved);
  if (!err && !out->count) err = PD_ERR_CORRUPT;
  pd_buf icc = {0};
  if (!err && !png_icc(&pi, &icc) && icc.n) {
    out->icc = icc.p;
    out->icc_len = icc.n;
    icc.p = NULL;
  }
  pd_buf_free(&icc);
  if (err) pd_anim_free(out);
  return err;
}

typedef struct {
  uint32_t r[4]; /* x, y, w, h */
  uint32_t ms;
  int blend;
  uint8_t *rgba;
  pd_buf z;
  int err;
} apng_frame;

typedef struct {
  apng_frame *f;
  const png_repr *repr;
  int effort, threads;
} apng_ctx;

/* The still encoder's filter trials, run on one frame's rect. */
static void apng_compress(void *vctx, int i) {
  apng_ctx *c = (apng_ctx *)vctx;
  apng_frame *f = &c->f[i];
  pd_image view = {f->r[2], f->r[3], 4, 8, f->rgba, NULL, 0};
  repr_slot slot;
  slot.repr = *c->repr;
  if ((f->err = make_rows(&view, &slot.repr, &slot.rows, &slot.rb))) return;
  png_plan plan = plan_for(c->effort, slot.repr.ct == 3 || slot.repr.bd < 8);
  trial tr[F_N];
  memset(tr, 0, sizeof(tr));
  for (int k = 0; k < plan.nstrat; k++) tr[k].strat = plan.strats[k];
  trial_ctx tc = {&view, &slot, tr, plan.trial_effort, 0, 1, 0};
  int best = 0;
  if (plan.nstrat > 1) {
    for (int k = 0; k < plan.nstrat; k++) run_trial(&tc, k);
    for (int k = 0; k < plan.nstrat; k++) {
      if (tr[k].err) f->err = tr[k].err;
      if (tr[k].size < tr[best].size) best = k;
    }
  }
  if (!f->err) {
    trial_ctx fc = {&view, &slot, tr, plan.final_effort, 0, c->threads, 1};
    run_trial(&fc, best);
    f->err = tr[best].err;
    f->z = tr[best].z;
  }
  free(slot.rows);
}

static int put_fctl(pd_buf *o, uint32_t *seq, const apng_frame *f) {
  uint8_t b[26];
  uint32_t v[5] = {(*seq)++, f->r[2], f->r[3], f->r[0], f->r[1]};
  for (int k = 0; k < 5; k++) {
    b[k * 4] = (uint8_t)(v[k] >> 24);
    b[k * 4 + 1] = (uint8_t)(v[k] >> 16);
    b[k * 4 + 2] = (uint8_t)(v[k] >> 8);
    b[k * 4 + 3] = (uint8_t)v[k];
  }
  b[20] = (uint8_t)(f->ms >> 8);
  b[21] = (uint8_t)f->ms;
  b[22] = 1000 >> 8;
  b[23] = 1000 & 255;
  b[24] = 0;
  b[25] = (uint8_t)f->blend;
  return put_chunk(o, C_fcTL, b, 26);
}

static int write_apng(const pd_anim *a, const png_repr *r, apng_frame *fr,
                      int nfr, const pd_options *o, pd_buf *out) {
  uint8_t ihdr[13] = {0}, actl[8];
  pd_buf tmp = {0};
  for (int k = 0; k < 4; k++) {
    ihdr[k] = (uint8_t)(a->width >> (24 - 8 * k));
    ihdr[4 + k] = (uint8_t)(a->height >> (24 - 8 * k));
    actl[k] = (uint8_t)((uint32_t)nfr >> (24 - 8 * k));
    actl[4 + k] = (uint8_t)(a->loop >> (24 - 8 * k));
  }
  ihdr[8] = (uint8_t)r->bd;
  ihdr[9] = (uint8_t)r->ct;
  int err = pd_buf_put(out, png_sig, 8);
  if (!err) err = put_chunk(out, C_IHDR, ihdr, 13);
  if (!err && a->icc_len && !o->strip) {
    static const uint8_t name[] = "ICC Profile";
    if (pd_buf_put(&tmp, name, sizeof(name)) || pd_buf_u8(&tmp, 0) ||
        pd_deflate(a->icc, a->icc_len, 9, 1, &tmp))
      err = PD_ERR_NOMEM;
    if (!err) err = put_chunk(out, C_iCCP, tmp.p, tmp.n);
  }
  if (!err) err = put_chunk(out, C_acTL, actl, 8);
  if (!err && r->ct == 3) {
    err = put_chunk(out, C_PLTE, r->pal, (size_t)r->npal * 3);
    if (!err && r->ntrns)
      err = put_chunk(out, C_tRNS, r->trns, (size_t)r->ntrns);
  }
  uint32_t seq = 0;
  for (int i = 0; i < nfr && !err; i++) {
    err = put_fctl(out, &seq, &fr[i]);
    if (err) break;
    if (!i) {
      err = put_chunk(out, C_IDAT, fr[i].z.p, fr[i].z.n);
      continue;
    }
    tmp.n = 0;
    if (pd_buf_be32(&tmp, seq++) || pd_buf_put(&tmp, fr[i].z.p, fr[i].z.n))
      err = PD_ERR_NOMEM;
    else
      err = put_chunk(out, C_fdAT, tmp.p, tmp.n);
  }
  if (!err) err = put_chunk(out, C_IEND, NULL, 0);
  pd_buf_free(&tmp);
  return err;
}

/* One color type and palette must serve every frame, so it is chosen from
 * the pixels of all frame rects together. */
static void apng_repr(const apng_frame *fr, int nfr, png_repr *r,
                      uint8_t *all, size_t total) {
  size_t k = 0;
  for (int i = 0; i < nfr; i++) {
    size_t n = (size_t)fr[i].r[2] * fr[i].r[3] * 4;
    memcpy(all + k, fr[i].rgba, n);
    k += n;
  }
  pd_image view = {1, (uint32_t)total, 4, 8, all, NULL, 0};
  pd_image_info info;
  pd_image_analyze(&view, &info);
  memset(r, 0, sizeof(*r));
  if (info.ncolors <= 256) {
    make_palette(&view, &info, 0, r);
    /* ffmpeg 9 misdraws sub-byte palette frames that do not fill the canvas */
    r->bd = 8;
    return;
  }
  r->bd = 8;
  if (info.is_gray)
    r->ct = info.has_alpha ? 4 : 0;
  else
    r->ct = info.has_alpha ? 6 : 2;
}

static void zero_clear(uint8_t *px, size_t npix) {
  for (size_t i = 0; i < npix; i++, px += 4)
    if (!px[3]) memset(px, 0, 4);
}

int pd_png_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out) {
  if (!a->count || !a->width || !a->height) return PD_ERR_ARG;
  pd_options dflt;
  pd_options_default(&dflt);
  if (!o) o = &dflt;
  uint32_t cw = a->width, ch = a->height;
  size_t npix = (size_t)cw * ch, total = 0;
  apng_frame *fr = (apng_frame *)calloc(a->count, sizeof(apng_frame));
  uint8_t *shown = (uint8_t *)calloc(npix, 4);
  uint8_t *cur = (uint8_t *)malloc(npix * 4), *all = NULL;
  int nfr = 0, err = PD_OK;
  if (!fr || !shown || !cur) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (uint32_t i = 0; i < a->count; i++) {
    pd_image tmp;
    const uint8_t *px;
    if ((err = pd_anim_rgba(a, i, &tmp, &px))) goto done;
    memcpy(cur, px, npix * 4);
    pd_image_free(&tmp);
    zero_clear(cur, npix);
    uint32_t ms = a->frames[i].duration > 65535 ? 65535
                                                : a->frames[i].duration;
    apng_frame *prev = nfr ? &fr[nfr - 1] : NULL;
    if (prev && prev->ms + ms <= 65535 && !memcmp(cur, shown, npix * 4)) {
      prev->ms += ms;
      continue;
    }
    apng_frame *f = &fr[nfr++];
    uint32_t x0 = 0, y0 = 0, x1 = cw - 1, y1 = ch - 1;
    if (prev) {
      x0 = cw;
      y0 = ch;
      x1 = y1 = 0;
      for (uint32_t y = 0; y < ch; y++)
        for (uint32_t x = 0; x < cw; x++) {
          size_t k = ((size_t)y * cw + x) * 4;
          if (!memcmp(cur + k, shown + k, 4)) continue;
          if (x < x0) x0 = x;
          if (x > x1) x1 = x;
          if (y < y0) y0 = y;
          y1 = y;
        }
      if (x0 > x1) x0 = x1 = y0 = y1 = 0;
    }
    f->r[0] = x0;
    f->r[1] = y0;
    f->r[2] = x1 - x0 + 1;
    f->r[3] = y1 - y0 + 1;
    f->ms = ms;
    size_t n = (size_t)f->r[2] * f->r[3];
    if (!(f->rgba = (uint8_t *)malloc(n * 4))) {
      err = PD_ERR_NOMEM;
      goto done;
    }
    int can_blend = prev != NULL;
    for (uint32_t y = 0; y < f->r[3]; y++)
      for (uint32_t x = 0; x < f->r[2]; x++) {
        size_t k = ((size_t)(y0 + y) * cw + x0 + x) * 4;
        memcpy(f->rgba + ((size_t)y * f->r[2] + x) * 4, cur + k, 4);
        if (memcmp(cur + k, shown + k, 4) && cur[k + 3] != 255)
          can_blend = 0;
      }
    if (can_blend) {
      f->blend = 1;
      for (uint32_t y = 0; y < f->r[3]; y++)
        for (uint32_t x = 0; x < f->r[2]; x++) {
          size_t k = ((size_t)(y0 + y) * cw + x0 + x) * 4;
          if (!memcmp(cur + k, shown + k, 4))
            memset(f->rgba + ((size_t)y * f->r[2] + x) * 4, 0, 4);
        }
    }
    total += n;
    uint8_t *t = shown;
    shown = cur;
    cur = t;
  }
  if (nfr == 1) {
    pd_image one = {cw, ch, 4, 8, fr[0].rgba, a->icc, a->icc_len};
    err = pd_png_encode(&one, o, out);
    goto done;
  }
  png_repr r;
  if (!(all = (uint8_t *)malloc(total * 4))) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  apng_repr(fr, nfr, &r, all, total);
  apng_ctx ctx = {fr, &r, o->effort, 1};
  pd_parallel_for(nfr, o->threads, apng_compress, &ctx);
  for (int i = 0; i < nfr && !err; i++) err = fr[i].err;
  if (!err) err = write_apng(a, &r, fr, nfr, o, out);
done:
  for (int i = 0; fr && i < nfr; i++) {
    free(fr[i].rgba);
    pd_buf_free(&fr[i].z);
  }
  free(fr);
  free(shown);
  free(cur);
  free(all);
  return err;
}

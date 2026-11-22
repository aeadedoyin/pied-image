#include "internal.h"
#include <stdio.h>

typedef struct {
  const uint8_t *p, *end;
} pnm_rd;

static int pnm_space(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
         c == '\f';
}

static void pnm_skip(pnm_rd *r) {
  while (r->p < r->end) {
    if (*r->p == '#') {
      while (r->p < r->end && *r->p != '\n' && *r->p != '\r') r->p++;
    } else if (pnm_space(*r->p)) {
      r->p++;
    } else {
      break;
    }
  }
}

static int pnm_uint(pnm_rd *r, uint32_t *v) {
  pnm_skip(r);
  if (r->p >= r->end || *r->p < '0' || *r->p > '9') return -1;
  uint64_t x = 0;
  while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
    x = x * 10 + (uint64_t)(*r->p++ - '0');
    if (x > 0xffffffffu) return -1;
  }
  *v = (uint32_t)x;
  return 0;
}

enum { TT_GRAY, TT_GRAYA, TT_RGB, TT_RGBA, TT_CMYK, TT_CMYKA, TT_BW, TT_BWA };

static int pam_header(pnm_rd *r, uint32_t *w, uint32_t *h, uint32_t *depth,
                      uint32_t *maxval, int *tt) {
  int have_tt = 0, got = 0;
  *tt = -1;
  for (;;) {
    while (r->p < r->end && pnm_space(*r->p)) r->p++;
    if (r->p >= r->end) return -1;
    if (*r->p == '#') {
      while (r->p < r->end && *r->p != '\n') r->p++;
      continue;
    }
    const uint8_t *k = r->p;
    while (r->p < r->end && !pnm_space(*r->p)) r->p++;
    size_t kl = (size_t)(r->p - k);
#define KEY(s) (kl == sizeof(s) - 1 && !memcmp(k, s, kl))
    if (KEY("ENDHDR")) {
      while (r->p < r->end && *r->p != '\n') r->p++;
      if (r->p >= r->end) return -1;
      r->p++;
      break;
    } else if (KEY("WIDTH")) {
      if (pnm_uint(r, w)) return -1;
      got |= 1;
    } else if (KEY("HEIGHT")) {
      if (pnm_uint(r, h)) return -1;
      got |= 2;
    } else if (KEY("DEPTH")) {
      if (pnm_uint(r, depth)) return -1;
      got |= 4;
    } else if (KEY("MAXVAL")) {
      if (pnm_uint(r, maxval)) return -1;
      got |= 8;
    } else if (KEY("TUPLTYPE")) {
      while (r->p < r->end && (*r->p == ' ' || *r->p == '\t')) r->p++;
      const uint8_t *v = r->p;
      while (r->p < r->end && *r->p != '\n' && *r->p != '\r') r->p++;
      const uint8_t *ve = r->p;
      while (ve > v && pnm_space(ve[-1])) ve--;
      kl = (size_t)(ve - v);
      k = v;
      if (have_tt) continue;
      have_tt = 1;
      if (KEY("GRAYSCALE")) *tt = TT_GRAY;
      else if (KEY("GRAYSCALE_ALPHA")) *tt = TT_GRAYA;
      else if (KEY("RGB")) *tt = TT_RGB;
      else if (KEY("RGB_ALPHA")) *tt = TT_RGBA;
      else if (KEY("CMYK")) *tt = TT_CMYK;
      else if (KEY("CMYK_ALPHA")) *tt = TT_CMYKA;
      else if (KEY("BLACKANDWHITE")) *tt = TT_BW;
      else if (KEY("BLACKANDWHITE_ALPHA")) *tt = TT_BWA;
      else have_tt = 0;
    } else {
      while (r->p < r->end && *r->p != '\n') r->p++;
    }
#undef KEY
  }
  if ((got & 15) != 15 || !*depth || *depth > 16) return -1;
  if (*tt < 0) {
    static const int by_depth[5] = {0, TT_GRAY, TT_GRAYA, TT_RGB, TT_RGBA};
    *tt = *depth <= 4 ? by_depth[*depth] : TT_RGBA;
  }
  static const uint32_t need[8] = {1, 2, 3, 4, 4, 5, 1, 2};
  if (*depth < need[*tt]) return -1;
  return 0;
}

static uint32_t pnm_scale(uint32_t v, uint32_t maxval, uint32_t omax) {
  if (v >= maxval) return omax;
  return (uint32_t)(((uint64_t)v * omax * 2 + maxval) / (2 * (uint64_t)maxval));
}

int pd_pnm_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 3 || d[0] != 'P' || d[1] < '1' || d[1] > '7') return PD_ERR_CORRUPT;
  int kind = d[1] - '0';
  pnm_rd r = {d + 2, d + n};
  uint32_t w = 0, h = 0, depth = 1, maxval = 1;
  int tt = TT_GRAY;
  if (kind == 7) {
    if (pam_header(&r, &w, &h, &depth, &maxval, &tt)) return PD_ERR_CORRUPT;
  } else {
    if (pnm_uint(&r, &w) || pnm_uint(&r, &h)) return PD_ERR_CORRUPT;
    if (kind != 1 && kind != 4 && pnm_uint(&r, &maxval)) return PD_ERR_CORRUPT;
    if (r.p >= r.end) return PD_ERR_CORRUPT;
    if (kind >= 4) {
      if (!pnm_space(*r.p)) return PD_ERR_CORRUPT;
      r.p++;
    }
    depth = (kind == 3 || kind == 6) ? 3 : 1;
    tt = depth == 3 ? TT_RGB : (kind == 1 || kind == 4) ? TT_BW : TT_GRAY;
  }
  if (!w || !h || !maxval || maxval > 65535) return PD_ERR_CORRUPT;

  size_t avail = (size_t)(r.end - r.p);
  uint64_t nsamp = (uint64_t)w * h * depth;
  int ascii = kind <= 3;
  uint32_t bps = maxval > 255 ? 2 : 1;
  if (kind == 4) {
    if ((uint64_t)((w + 7) / 8) * h > avail) return PD_ERR_CORRUPT;
  } else if (kind == 1) {
    if (nsamp > avail) return PD_ERR_CORRUPT;
  } else if (ascii) {
    if (nsamp > avail / 2 + 1) return PD_ERR_CORRUPT;
  } else if (nsamp * bps > avail) {
    return PD_ERR_CORRUPT;
  }

  static const uint32_t out_ch[8] = {1, 2, 3, 4, 3, 4, 1, 2};
  uint32_t och = out_ch[tt];
  uint32_t odepth = maxval > 255 ? 16 : 8;
  uint32_t omax = odepth == 16 ? 65535 : 255;
  int err = pd_image_alloc(out, w, h, och, odepth);
  if (err) return err;
  uint8_t *o8 = out->pixels;
  uint16_t *o16 = (uint16_t *)out->pixels;
  size_t npix = (size_t)w * h;

  if (kind == 4) {
    size_t rb = (w + 7) / 8;
    for (uint32_t y = 0; y < h; y++) {
      const uint8_t *row = r.p + (size_t)y * rb;
      for (uint32_t x = 0; x < w; x++)
        o8[(size_t)y * w + x] = (row[x >> 3] >> (7 - (x & 7)) & 1) ? 0 : 255;
    }
    return PD_OK;
  }
  if (kind == 1) {
    for (size_t i = 0; i < npix; i++) {
      pnm_skip(&r);
      if (r.p >= r.end || (*r.p != '0' && *r.p != '1')) goto corrupt;
      o8[i] = *r.p++ == '1' ? 0 : 255;
    }
    return PD_OK;
  }

  if (!ascii && och == depth && tt != TT_CMYK && tt != TT_CMYKA &&
      maxval == omax) {
    size_t ns = npix * och;
    if (odepth == 8) {
      memcpy(o8, r.p, ns);
    } else {
      for (size_t i = 0; i < ns; i++)
        o16[i] = (uint16_t)(r.p[2 * i] << 8 | r.p[2 * i + 1]);
    }
    return PD_OK;
  }
  uint32_t s[16];
  for (size_t i = 0; i < npix; i++) {
    for (uint32_t c = 0; c < depth; c++) {
      uint32_t v;
      if (ascii) {
        if (pnm_uint(&r, &v)) goto corrupt;
      } else if (bps == 2) {
        v = pd_rd_be16(r.p);
        r.p += 2;
      } else {
        v = *r.p++;
      }
      s[c] = v;
    }
    uint32_t px[4];
    switch (tt) {
    case TT_CMYK:
    case TT_CMYKA: {
      for (int c = 0; c < 3; c++) {
        uint64_t ic = maxval - (s[c] < maxval ? s[c] : maxval);
        uint64_t ik = maxval - (s[3] < maxval ? s[3] : maxval);
        px[c] = (uint32_t)((ic * ik + maxval / 2) / maxval);
      }
      px[3] = tt == TT_CMYKA ? s[4] : maxval;
      break;
    }
    default:
      for (uint32_t c = 0; c < och; c++) px[c] = s[c];
    }
    for (uint32_t c = 0; c < och; c++) {
      uint32_t v = maxval == omax ? (px[c] > omax ? omax : px[c])
                                  : pnm_scale(px[c], maxval, omax);
      if (odepth == 16)
        o16[i * och + c] = (uint16_t)v;
      else
        o8[i * och + c] = (uint8_t)v;
    }
  }
  return PD_OK;
corrupt:
  pd_image_free(out);
  return PD_ERR_CORRUPT;
}

int pd_pnm_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  (void)o;
  char hdr[160];
  int hl;
  uint32_t ch = img->channels, maxval = img->depth == 16 ? 65535 : 255;
  if (ch == 1 || ch == 3) {
    hl = snprintf(hdr, sizeof(hdr), "P%c\n%u %u\n%u\n", ch == 1 ? '5' : '6',
                  img->width, img->height, maxval);
  } else {
    hl = snprintf(hdr, sizeof(hdr),
                  "P7\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL %u\n"
                  "TUPLTYPE %s\nENDHDR\n",
                  img->width, img->height, ch, maxval,
                  ch == 2 ? "GRAYSCALE_ALPHA" : "RGB_ALPHA");
  }
  if (hl <= 0) return PD_ERR_ARG;
  size_t ns = (size_t)img->width * img->height * ch;
  size_t bytes = ns * (img->depth / 8);
  if (pd_buf_grow(out, (size_t)hl + bytes)) return PD_ERR_NOMEM;
  memcpy(out->p + out->n, hdr, (size_t)hl);
  out->n += (size_t)hl;
  if (img->depth == 16) {
    const uint16_t *s = (const uint16_t *)img->pixels;
    uint8_t *w = out->p + out->n;
    for (size_t i = 0; i < ns; i++) {
      w[2 * i] = (uint8_t)(s[i] >> 8);
      w[2 * i + 1] = (uint8_t)s[i];
    }
  } else {
    memcpy(out->p + out->n, img->pixels, bytes);
  }
  out->n += bytes;
  return PD_OK;
}

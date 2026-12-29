#ifndef PD_JXL_H
#define PD_JXL_H

#include "internal.h"

/* bit reader, LSB first */
typedef struct jx_br {
  const uint8_t *start, *p, *end;
  uint64_t buf;
  int nb;
  size_t over; /* zero bytes fed past the end */
} jx_br;

void jx_br_init(jx_br *br, const uint8_t *d, size_t n);
void jx_refill(jx_br *br);
PD_INLINE uint32_t jx_peek(jx_br *br, int n) {
  if (br->nb < n) jx_refill(br);
  return (uint32_t)(br->buf & ((1ull << n) - 1));
}
PD_INLINE void jx_skip(jx_br *br, int n) {
  br->buf >>= n;
  br->nb -= n;
}
PD_INLINE uint32_t jx_bits(jx_br *br, int n) {
  if (!n) return 0;
  uint32_t v = jx_peek(br, n);
  jx_skip(br, n);
  return v;
}
size_t jx_br_pos(const jx_br *br);
int jx_br_bad(const jx_br *br);
uint32_t jx_u32(jx_br *br, const uint32_t *d);
uint64_t jx_u64(jx_br *br);
float jx_f16(jx_br *br, int *err);
uint32_t jx_enum(jx_br *br);
void jx_zpad(jx_br *br);

PD_INLINE int32_t jx_unpack_signed(uint32_t u) {
  return (u & 1) ? -(int32_t)((u >> 1) + 1) : (int32_t)(u >> 1);
}

/* entropy coding */
typedef struct {
  uint8_t split, msb, lsb;
} jx_hcfg;

typedef struct {
  uint16_t cut, right, off;
} jx_alias;

typedef struct {
  uint16_t *tab;  /* root table: sym << 4 | len, len 0 means long */
  uint16_t *syms; /* symbols sorted by code */
  uint16_t first[16], count[16], offs[16];
  int root, single;
} jx_huff;

typedef struct jx_code {
  uint32_t nctx, nclust;
  uint8_t *map;
  jx_hcfg *cfg;
  int prefix, log_alpha;
  uint16_t *freq;
  jx_alias *alias;
  jx_huff *huff;
  int lz;
  uint32_t lz_min_sym, lz_min_len;
  jx_hcfg lz_cfg;
} jx_code;

typedef struct {
  const jx_code *c;
  uint32_t state;
  uint32_t *win;
  uint32_t ncopy, copy_pos, ndec, dist_mult;
  int err;
} jx_dec;

int jx_code_read(jx_br *br, uint32_t nctx, jx_code *c, int nested);
void jx_code_free(jx_code *c);
int jx_dec_init(jx_dec *d, const jx_code *c, jx_br *br);
void jx_dec_free(jx_dec *d);
uint32_t jx_dec_uint(jx_dec *d, jx_br *br, uint32_t ctx);
int jx_dec_end(jx_dec *d);
int jx_read_perm(jx_br *br, uint32_t size, uint32_t skip, uint32_t *perm);
int jx_perm_dec(jx_dec *d, jx_br *br, uint32_t size, uint32_t skip,
                uint32_t *perm);
int jx_ctx_map_read(jx_br *br, uint32_t n, uint8_t *map, uint32_t *ncl,
                    int nested);
#define JX_BO(n, o) (0x80000000u | (uint32_t)(n) << 24 | (uint32_t)(o))

/* modular images */
typedef struct {
  uint32_t w, h;
  int hs, vs;
  int32_t *p;
} jx_chan;

typedef struct {
  uint8_t id; /* 0 rct, 1 palette, 2 squeeze */
  uint32_t begin, num, ncol, ndelta, pred, rct;
  uint32_t nsq;
  struct jx_sq {
    uint8_t hor, inplace;
    uint32_t begin, num;
  } *sq;
} jx_xf;

typedef struct {
  uint32_t p1, p2, p3[5], w[4];
} jx_wph;

typedef struct {
  int32_t prop, val;
  uint32_t a, b; /* children, or ctx and predictor for a leaf */
  int32_t off, mul;
} jx_node;

typedef struct {
  jx_node *n;
  uint32_t nn, nleaf;
} jx_tree;

typedef struct {
  uint32_t nch, nmeta;
  jx_chan *ch;
  uint32_t nxf;
  jx_xf *xf;
  jx_wph wp;
  int bitdepth;
} jx_mimg;

void jx_mimg_free(jx_mimg *m);
int jx_tree_read(jx_br *br, jx_tree *t, jx_code *c, size_t limit);
void jx_tree_free(jx_tree *t);
/* stops before the first non-meta channel larger than maxdim (0: none) */
int jx_mod_stream(jx_br *br, jx_mimg *m, uint32_t sid, const jx_tree *gt,
                  const jx_code *gc, uint32_t maxdim, uint32_t *stop);
int jx_mod_undo(jx_mimg *m, uint32_t upto);

PD_INLINE int jx_floorlog2(uint32_t v) { return 31 - __builtin_clz(v); }
PD_INLINE int jx_ceillog2(uint32_t v) {
  return v <= 1 ? 0 : 32 - __builtin_clz(v - 1);
}


typedef struct {
  uint32_t type, bits, exp_bits, shift, assoc, cfa;
  float spot[4];
} jx_ec;

typedef struct {
  uint32_t xsize, ysize;
  int orientation;
  int have_preview, have_anim, timecodes;
  uint32_t prev_w, prev_h, tps_num, tps_den, loops;
  uint32_t bits, exp_bits;
  uint32_t nec;
  jx_ec *ec;
  int xyb, want_icc, cspace, white, prim, tf, intent;
  uint32_t gamma;
  int32_t wxy[2], pxy[6];
  float intensity, min_nits, linear_below;
  int rel_to_max;
  float opsin[9], obias[3], qbias[4];
  float up2[15], up4[55], up8[210];
  int has_up8;
  uint8_t *icc;
  size_t icc_len;
} jx_meta;

typedef struct {
  uint32_t mode, alpha, clamp, source;
} jx_blend;

typedef struct {
  int type, modular, ycbcr;
  uint64_t flags;
  uint32_t jup[3], ups, ec_ups[256];
  uint32_t gshift, xqm, bqm;
  uint32_t npass, nds, shift[12], ds[4], lastp[4];
  uint32_t lf_level;
  int crop;
  int32_t x0, y0;
  uint32_t w, h;
  jx_blend bl, ecbl[256];
  uint32_t duration, timecode;
  int is_last;
  uint32_t save_ref;
  int save_before_ct;
  int gab, gab_custom;
  float gab_w[6];
  uint32_t epf_iters;
  float epf_sharp[8], epf_chan[3], epf_qmul, epf_s0, epf_s2, epf_border,
      epf_mod_sigma;
  /* derived */
  uint32_t cw, ch;   /* coded size after upsampling division */
  uint32_t gdim, gx, gy, ngroups, lgx, lgy, nlf;
} jx_frame;

int jx_icc_unpack(const uint8_t *enc, size_t n, pd_buf *out);
int jx_color_setup(jx_meta *m);

typedef struct jx_vd jx_vd;
int jx_vd_new(jx_vd **v, const jx_meta *m, const jx_frame *f,
              const float *lfq);
void jx_vd_free(jx_vd *v);
int jx_vd_lfglobal(jx_vd *v, jx_br *br);
int jx_vd_lfgroup(jx_vd *v, jx_br *br, uint32_t lg, int part,
                  const jx_tree *gt, const jx_code *gc);
int jx_vd_hfglobal(jx_vd *v, jx_br *br, const jx_tree *gt, const jx_code *gc);
/* takes the DC planes from an earlier LF frame */
int jx_vd_set_lf(jx_vd *v, const float *p, uint32_t w, uint32_t h);
int jx_vd_group(jx_vd *v, jx_br *br, uint32_t pass, uint32_t g);
/* writes 3 planes of cw * ch, before filters and color conversion */
void jx_vd_finish(const jx_vd *v, float *const *planes, int threads);
/* gaborish and EPF on 3 planes; vd is NULL for modular frames */
int jx_filters(const jx_vd *v, const jx_frame *f, float *const *planes,
               int threads);
int jx_to_rgb(const jx_meta *m, const jx_frame *f, float *const *p, size_t n,
              int threads);

#define JX_NOISE 1
#define JX_PATCHES 2
#define JX_SPLINES 16
#define JX_LFFRAME 32
#define JX_SKIP_ALF 128

#endif

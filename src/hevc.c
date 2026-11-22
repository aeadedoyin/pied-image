#include "hevc.h"
#include "internal.h"

#define MAXT 64
#define HEVC_MAX_DIM 16384

typedef struct {
  const uint8_t *p;
  size_t n, pos; /* pos in bits */
  int err;
} bitrd;

static uint32_t rb1(bitrd *b) {
  if (b->pos >= b->n * 8) {
    b->err = 1;
    return 0;
  }
  uint32_t v = (b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
  b->pos++;
  return v;
}

static uint32_t rbn(bitrd *b, int k) {
  uint32_t v = 0;
  for (int i = 0; i < k; i++) v = (v << 1) | rb1(b);
  return v;
}

static void rbskip(bitrd *b, size_t k) {
  b->pos += k;
  if (b->pos > b->n * 8) {
    b->pos = b->n * 8;
    b->err = 1;
  }
}

static uint32_t rue(bitrd *b) {
  int z = 0;
  while (!rb1(b)) {
    if (b->err || ++z > 31) {
      b->err = 1;
      return 0;
    }
  }
  if (!z) return 0;
  uint64_t v = ((uint64_t)1 << z) - 1 + rbn(b, z);
  if (v > 0x7fffffffu) {
    b->err = 1;
    return 0;
  }
  return (uint32_t)v;
}

static int32_t rse(bitrd *b) {
  uint32_t k = rue(b);
  return (k & 1) ? (int32_t)((k + 1) >> 1) : -(int32_t)(k >> 1);
}

typedef struct {
  int nneg, npos;
  int32_t d0[16], d1[16];
} strps_t;

typedef struct {
  uint8_t l[4][6][64];
  uint8_t dc[4][6];
} sclist_t;

typedef struct {
  int valid;
  int chroma_format_idc, cat;
  int width, height;
  int conf[4]; /* left right top bottom, luma samples */
  int bdy, bdc;
  int log2_poc;
  int log2_min_cb, log2_ctb, log2_min_tb, log2_max_tb;
  int th_depth_intra;
  int sl_enabled;
  sclist_t sl;
  int sao;
  int pcm, pcm_bdy, pcm_bdc, log2_min_pcm, log2_max_pcm, pcm_lf_disabled;
  int num_strps;
  strps_t rps[65];
  int lt_present, num_lt_sps;
  int tmvp, strong_smooth;
  int rot, tsctx, irdpcm, nosmooth, rice;
  int vui_colour, primaries, transfer, matrix, vui_range, full_range;
} sps_t;

typedef struct {
  int valid, sps_id;
  int dep_slices, output_flag, extra_bits, sdh, cabac_init_present;
  int init_qp;
  int constrained_intra, ts_enabled;
  int cuqpd_enabled, diff_cuqpd_depth;
  int cb_off, cr_off, slice_chroma_off;
  int bypass_enabled;
  int tiles, wpp;
  int ncols, nrows, uniform;
  int colw[MAXT], rowh[MAXT];
  int lf_tiles, lf_slices;
  int dbk_override, dbk_disabled, beta, tc;
  int sl_present;
  sclist_t sl;
  int lists_mod, merge_level, hdr_ext;
  int log2_max_ts;
  int sao_scale_y, sao_scale_c;
  int ccp, cqp_list, cqp_depth, cqp_len;
  int cqp_cb[6], cqp_cr[6];
} pps_t;

typedef struct {
  int dependent, addr, slice_addr;
  int type;
  int sao_y, sao_c;
  int qp, cb_off, cr_off;
  int dbk_disabled, beta, tc;
  int lf_slices;
  int cu_cqp;
} shdr_t;

typedef struct {
  int8_t type[3], band[3], eo[3];
  int16_t off[3][4];
} sao_t;

enum {
  C_SAO_MERGE = 0,
  C_SAO_TYPE = 1,
  C_SPLIT_CU = 2,
  C_BYPASS = 5,
  C_PART = 6,
  C_PREV_INTRA = 7,
  C_CHROMA_MODE = 8,
  C_SPLIT_TF = 9,
  C_CBF_L = 12,
  C_CBF_C = 14,
  C_QPD = 19,
  C_TSKIP = 21,
  C_LASTX = 23,
  C_LASTY = 41,
  C_CSBF = 59,
  C_SIG = 63,
  C_G1 = 107,
  C_G2 = 131,
  C_CQP_FLAG = 137,
  C_CQP_IDX = 138,
  C_CCP_ABS = 139,
  C_CCP_SIGN = 147,
  NCTX = 149,
  NSTATE = NCTX + 4 /* contexts plus the four StatCoeff counters */
};

static const uint8_t ctx_init_i[NCTX] = {
    153, 200, 139, 141, 157, 154, 184, 184, 63,  153, 138, 138, 111, 141,
    94,  138, 182, 154, 154, 154, 154, 139, 139,
    /* last x */
    110, 110, 124, 125, 140, 153, 125, 127, 140, 109, 111, 143, 127, 111,
    79, 108, 123, 63,
    /* last y */
    110, 110, 124, 125, 140, 153, 125, 127, 140, 109, 111, 143, 127, 111,
    79, 108, 123, 63,
    /* csbf */
    91, 171, 134, 141,
    /* sig */
    111, 111, 125, 110, 110, 94, 124, 108, 124, 107, 125, 141, 179, 153,
    125, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 140,
    139, 182, 182, 152, 136, 152, 136, 153, 136, 139, 111, 136, 139, 111,
    141, 111,
    /* greater1 */
    140, 92, 137, 138, 140, 152, 138, 139, 153, 74, 149, 92, 139, 107, 122,
    152, 140, 179, 166, 182, 140, 227, 122, 197,
    /* greater2 */
    138, 153, 136, 167, 152, 152,
    /* chroma qp offset, cross-component prediction */
    154, 154, 154, 154, 154, 154, 154, 154, 154, 154, 154, 154};

static const uint8_t lps_tab[64][4] = {
    {128, 176, 208, 240}, {128, 167, 197, 227}, {128, 158, 187, 216},
    {123, 150, 178, 205}, {116, 142, 169, 195}, {111, 135, 160, 185},
    {105, 128, 152, 175}, {100, 122, 144, 166}, {95, 116, 137, 158},
    {90, 110, 130, 150},  {85, 104, 123, 142},  {81, 99, 117, 135},
    {77, 94, 111, 128},   {73, 89, 105, 122},   {69, 85, 100, 116},
    {66, 80, 95, 110},    {62, 76, 90, 104},    {59, 72, 86, 99},
    {56, 69, 81, 94},     {53, 65, 77, 89},     {51, 62, 73, 85},
    {48, 59, 69, 80},     {46, 56, 66, 76},     {43, 53, 63, 72},
    {41, 50, 59, 69},     {39, 48, 56, 65},     {37, 45, 54, 62},
    {35, 43, 51, 59},     {33, 41, 48, 56},     {32, 39, 46, 53},
    {30, 37, 43, 50},     {29, 35, 41, 48},     {27, 33, 39, 45},
    {26, 31, 37, 43},     {24, 30, 35, 41},     {23, 28, 33, 39},
    {22, 27, 32, 37},     {21, 26, 30, 35},     {20, 24, 29, 33},
    {19, 23, 27, 31},     {18, 22, 26, 30},     {17, 21, 25, 28},
    {16, 20, 23, 27},     {15, 19, 22, 25},     {14, 18, 21, 24},
    {14, 17, 20, 23},     {13, 16, 19, 22},     {12, 15, 18, 21},
    {12, 14, 17, 20},     {11, 14, 16, 19},     {11, 13, 15, 18},
    {10, 12, 15, 17},     {10, 12, 14, 16},     {9, 11, 13, 15},
    {9, 11, 12, 14},      {8, 10, 12, 14},      {8, 9, 11, 13},
    {7, 9, 11, 12},       {7, 9, 10, 12},       {7, 8, 10, 11},
    {6, 8, 9, 11},        {6, 7, 9, 10},        {6, 7, 8, 9},
    {2, 2, 2, 2}};

static const uint8_t lps_next[64] = {
    0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9,  11, 11, 12,
    13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
    24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
    33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63};

static const uint8_t renorm_tab[32] = {6, 5, 4, 4, 3, 3, 3, 3, 2, 2, 2,
                                       2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1,
                                       1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

typedef struct {
  const uint8_t *start, *p, *end;
  uint64_t v;
  int bits; /* lookahead bits held below the 9-bit offset window */
  uint32_t range;
} cabac_t;

static void cabac_refill(cabac_t *c) {
  while (c->bits < 24) {
    uint32_t byte = c->p < c->end ? *c->p : 0;
    c->p++;
    c->v = (c->v << 8) | byte;
    c->bits += 8;
  }
}

static void cabac_start(cabac_t *c, const uint8_t *p, const uint8_t *end) {
  c->start = c->p = p;
  c->end = end;
  c->v = 0;
  c->bits = -9;
  c->range = 510;
  cabac_refill(c);
}

/* byte offset just past the bits consumed by the spec decoder */
static size_t cabac_pos(const cabac_t *c) {
  int64_t bits = (int64_t)(c->p - c->start) * 8 - c->bits;
  return (size_t)((bits + 7) >> 3);
}

PD_INLINE int dec_bin(cabac_t *c, uint8_t *st) {
  int s = *st >> 1, mps = *st & 1, bin;
  uint32_t lps = lps_tab[s][(c->range >> 6) & 3];
  c->range -= lps;
  uint64_t sr = (uint64_t)c->range << c->bits;
  if (c->v < sr) {
    bin = mps;
    *st = (uint8_t)(((s < 62 ? s + 1 : s) << 1) | mps);
    if (c->range < 256) {
      c->range <<= 1;
      c->bits--;
    }
  } else {
    c->v -= sr;
    int n = renorm_tab[lps >> 3];
    c->range = lps << n;
    c->bits -= n;
    bin = !mps;
    if (s == 0) mps = !mps;
    *st = (uint8_t)((lps_next[s] << 1) | mps);
  }
  if (c->bits < 0) cabac_refill(c);
  return bin;
}

PD_INLINE int dec_bypass(cabac_t *c) {
  c->bits--;
  if (c->bits < 0) cabac_refill(c);
  uint64_t sr = (uint64_t)c->range << c->bits;
  if (c->v >= sr) {
    c->v -= sr;
    return 1;
  }
  return 0;
}

static uint32_t dec_bypass_n(cabac_t *c, int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; i++) v = (v << 1) | (uint32_t)dec_bypass(c);
  return v;
}

static int dec_term(cabac_t *c) {
  c->range -= 2;
  uint64_t sr = (uint64_t)c->range << c->bits;
  if (c->v >= sr) return 1;
  if (c->range < 256) {
    c->range <<= 1;
    c->bits--;
    if (c->bits < 0) cabac_refill(c);
  }
  return 0;
}

static void ctx_init(uint8_t *ctx, int qp) {
  if (qp < 0) qp = 0;
  if (qp > 51) qp = 51;
  for (int i = 0; i < NCTX; i++) {
    int iv = ctx_init_i[i];
    int m = (iv >> 4) * 5 - 45, n = ((iv & 15) << 3) - 16;
    int pre = ((m * qp) >> 4) + n;
    if (pre < 1) pre = 1;
    if (pre > 126) pre = 126;
    int mps = pre > 63;
    int st = mps ? pre - 64 : 63 - pre;
    ctx[i] = (uint8_t)(st << 1 | mps);
  }
  memset(ctx + NCTX, 0, NSTATE - NSTATE);
}

typedef struct {
  sps_t sps[16];
  pps_t pps[64];
  const sps_t *s;
  const pps_t *p;
  sps_t sact; /* copies: later parameter sets may reuse the ids */
  pps_t pact;
  int pps_id;
  int started;

  uint16_t *pl[3];
  int pw[3], ph[3];
  int ncomp, shw, shh, cat;
  int W, H, w4, h4;
  int log2ctb, ctbsz, ctbw, ctbh, nctb;
  int *rs2ts, *ts2rs, *tileid;
  int colbd[MAXT + 1], rowbd[MAXT + 1];
  int32_t *zs;
  uint8_t *ipm, *ctd, *nof, *bsv, *bsh;
  int8_t *qpm;
  int32_t *ctb_sh, *ctb_saddr;
  sao_t *sao;
  shdr_t *sh;
  int nsh, capsh;
  int any_dbk, any_sao;

  uint8_t sf[4][3][1024];
  uint8_t sc4[3][16][2];  /* 4x4 scans: diag, hor, ver */
  uint8_t sc2[3][4][2];   /* 2x2 */
  uint8_t sc8d[64][2];    /* 8x8 diag */
  uint8_t scd[4][64][2];  /* diag scan for 1,2,4,8 */
  int8_t t32[32][32];

  cabac_t cab;
  uint8_t ctx[NSTATE], wpp_ctx[NSTATE], ds_ctx[NSTATE];
  int cqp_coded, cqp_cb, cqp_cr;
  const shdr_t *cur;
  int cur_sh;
  int ctb_rs, ctb_ts;
  int qpy, qpy_pred, last_qpy, first_qg;
  int qg_x, qg_y;
  int cuqpd_coded, cuqpd_val;
  int log2_qg;
  int bypass;
  int qp_bd_y, qp_bd_c;
  int err;
  int32_t coef[32 * 32];
  int32_t res[32 * 32], resy[32 * 32];
  int32_t tmp[32 * 32];
} hdec;

static const uint8_t intra_def[64] = {
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18,
    17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
    24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31,
    29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115};
static const uint8_t inter_def[64] = {
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18,
    18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
    24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28,
    28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91};

static void sl_default_one(sclist_t *s, int size, int m) {
  if (size == 0) {
    memset(s->l[0][m], 16, 16);
  } else {
    memcpy(s->l[size][m], m < 3 ? intra_def : inter_def, 64);
  }
  s->dc[size][m] = 16;
}

static void sl_default(sclist_t *s) {
  for (int size = 0; size < 4; size++)
    for (int m = 0; m < 6; m++) sl_default_one(s, size, m);
}

static int parse_sl(bitrd *b, sclist_t *s) {
  for (int size = 0; size < 4; size++) {
    for (int m = 0; m < 6; m += (size == 3) ? 3 : 1) {
      int num = size == 0 ? 16 : 64;
      if (!rb1(b)) {
        uint32_t delta = rue(b);
        if (size == 3) delta *= 3;
        if (delta > (uint32_t)m) return PD_ERR_CORRUPT;
        if (!delta) {
          sl_default_one(s, size, m);
        } else {
          int r = m - (int)delta;
          memcpy(s->l[size][m], s->l[size][r], 64);
          s->dc[size][m] = s->dc[size][r];
        }
      } else {
        int next = 8;
        if (size > 1) {
          int dc = rse(b);
          if (dc < -7 || dc > 247) return PD_ERR_CORRUPT;
          next = dc + 8;
          s->dc[size][m] = (uint8_t)next;
        }
        for (int i = 0; i < num; i++) {
          int dl = rse(b);
          if (dl < -128 || dl > 127) return PD_ERR_CORRUPT;
          next = (next + dl + 256) % 256;
          s->l[size][m][i] = (uint8_t)next;
        }
        if (size <= 1) s->dc[size][m] = s->l[size][m][0];
      }
      if (b->err) return PD_ERR_CORRUPT;
    }
  }
  /* 32x32 chroma lists (4:4:4) reuse the 16x16 ones */
  for (int m = 1; m < 6; m++) {
    if (m == 3) continue;
    memcpy(s->l[3][m], s->l[2][m], 64);
    s->dc[3][m] = s->dc[2][m];
  }
  return PD_OK;
}

static void parse_ptl(bitrd *b, int maxsub) {
  rbskip(b, 88);
  rbskip(b, 8);
  int pp[8] = {0}, lp[8] = {0};
  for (int i = 0; i < maxsub; i++) {
    pp[i] = (int)rb1(b);
    lp[i] = (int)rb1(b);
  }
  if (maxsub > 0)
    for (int i = maxsub; i < 8; i++) rbskip(b, 2);
  for (int i = 0; i < maxsub; i++) {
    if (pp[i]) rbskip(b, 88);
    if (lp[i]) rbskip(b, 8);
  }
}

static int parse_strps(bitrd *b, strps_t *sets, int idx, int nsets) {
  strps_t *r = &sets[idx];
  int inter = idx ? (int)rb1(b) : 0;
  if (inter) {
    int didx = 1;
    if (idx == nsets) didx = (int)rue(b) + 1;
    if (didx > idx) return PD_ERR_CORRUPT;
    const strps_t *ref = &sets[idx - didx];
    int sign = (int)rb1(b);
    uint32_t abs = rue(b) + 1;
    if (abs > 32768) return PD_ERR_CORRUPT;
    int drps = sign ? -(int)abs : (int)abs;
    int nref = ref->nneg + ref->npos;
    uint8_t use[33];
    for (int j = 0; j <= nref; j++) {
      int used = (int)rb1(b);
      use[j] = used ? 1 : (uint8_t)rb1(b);
    }
    int32_t d0[40], d1[40];
    int i = 0;
    for (int j = ref->npos - 1; j >= 0; j--) {
      int dp = ref->d1[j] + drps;
      if (dp < 0 && use[ref->nneg + j]) d0[i++] = dp;
    }
    if (drps < 0 && use[nref]) d0[i++] = drps;
    for (int j = 0; j < ref->nneg; j++) {
      int dp = ref->d0[j] + drps;
      if (dp < 0 && use[j]) d0[i++] = dp;
    }
    int nn = i;
    i = 0;
    for (int j = ref->nneg - 1; j >= 0; j--) {
      int dp = ref->d0[j] + drps;
      if (dp > 0 && use[j]) d1[i++] = dp;
    }
    if (drps > 0 && use[nref]) d1[i++] = drps;
    for (int j = 0; j < ref->npos; j++) {
      int dp = ref->d1[j] + drps;
      if (dp > 0 && use[ref->nneg + j]) d1[i++] = dp;
    }
    if (nn > 16 || i > 16) return PD_ERR_CORRUPT;
    r->nneg = nn;
    r->npos = i;
    memcpy(r->d0, d0, sizeof(int32_t) * (size_t)nn);
    memcpy(r->d1, d1, sizeof(int32_t) * (size_t)i);
  } else {
    uint32_t nn = rue(b), np = rue(b);
    if (nn > 16 || np > 16) return PD_ERR_CORRUPT;
    r->nneg = (int)nn;
    r->npos = (int)np;
    int poc = 0;
    for (uint32_t i = 0; i < nn; i++) {
      poc -= (int)(rue(b) + 1);
      r->d0[i] = poc;
      rb1(b);
    }
    poc = 0;
    for (uint32_t i = 0; i < np; i++) {
      poc += (int)(rue(b) + 1);
      r->d1[i] = poc;
      rb1(b);
    }
  }
  return b->err ? PD_ERR_CORRUPT : PD_OK;
}

static void parse_sub_hrd(bitrd *b, int cnt, int subpic) {
  for (int i = 0; i < cnt; i++) {
    rue(b);
    rue(b);
    if (subpic) {
      rue(b);
      rue(b);
    }
    rb1(b);
  }
}

static int parse_hrd(bitrd *b, int maxsub) {
  int nal = 0, vcl = 0, subpic = 0;
  nal = (int)rb1(b);
  vcl = (int)rb1(b);
  if (nal || vcl) {
    subpic = (int)rb1(b);
    if (subpic) rbskip(b, 8 + 5 + 1 + 5);
    rbskip(b, 8);
    if (subpic) rbskip(b, 4);
    rbskip(b, 15);
  }
  for (int i = 0; i <= maxsub; i++) {
    int fixed_gen = (int)rb1(b), fixed_cvs = 1, low_delay = 0;
    if (!fixed_gen) fixed_cvs = (int)rb1(b);
    if (fixed_cvs)
      rue(b);
    else
      low_delay = (int)rb1(b);
    uint32_t cnt = 1;
    if (!low_delay) cnt = rue(b) + 1;
    if (cnt > 32) return PD_ERR_CORRUPT;
    if (nal) parse_sub_hrd(b, (int)cnt, subpic);
    if (vcl) parse_sub_hrd(b, (int)cnt, subpic);
    if (b->err) return PD_ERR_CORRUPT;
  }
  return PD_OK;
}

static int parse_vui(bitrd *b, sps_t *s, int maxsub) {
  if (rb1(b)) {
    if (rbn(b, 8) == 255) rbskip(b, 32);
  }
  if (rb1(b)) rb1(b);
  if (rb1(b)) {
    rbskip(b, 3);
    s->vui_range = 1;
    s->full_range = (int)rb1(b);
    if (rb1(b)) {
      s->vui_colour = 1;
      s->primaries = (int)rbn(b, 8);
      s->transfer = (int)rbn(b, 8);
      s->matrix = (int)rbn(b, 8);
    }
  }
  if (rb1(b)) {
    rue(b);
    rue(b);
  }
  rbskip(b, 3);
  if (rb1(b)) {
    rue(b);
    rue(b);
    rue(b);
    rue(b);
  }
  if (rb1(b)) {
    rbskip(b, 64);
    if (rb1(b)) rue(b);
    if (rb1(b) && parse_hrd(b, maxsub)) return PD_ERR_CORRUPT;
  }
  if (rb1(b)) {
    rbskip(b, 3);
    for (int i = 0; i < 5; i++) rue(b);
  }
  return b->err ? PD_ERR_CORRUPT : PD_OK;
}

static int ceil_log2(uint32_t v) {
  int r = 0;
  while ((1u << r) < v) r++;
  return r;
}

static int parse_sps(hdec *d, bitrd *b) {
  rbskip(b, 4);
  int maxsub = (int)rbn(b, 3);
  rb1(b);
  if (maxsub > 6) return PD_ERR_CORRUPT;
  parse_ptl(b, maxsub);
  uint32_t id = rue(b);
  if (id > 15 || b->err) return PD_ERR_CORRUPT;
  sps_t *s = &d->sps[id];
  memset(s, 0, sizeof(*s));
  s->chroma_format_idc = (int)rue(b);
  if (s->chroma_format_idc > 3) return PD_ERR_CORRUPT;
  if (s->chroma_format_idc == 3 && rb1(b)) return PD_ERR_UNSUPPORTED;
  s->cat = s->chroma_format_idc;
  uint32_t w = rue(b), h = rue(b);
  if (!w || !h || w > HEVC_MAX_DIM || h > HEVC_MAX_DIM) return PD_ERR_LIMIT;
  s->width = (int)w;
  s->height = (int)h;
  int subw = (s->cat == 1 || s->cat == 2) ? 2 : 1;
  int subh = s->cat == 1 ? 2 : 1;
  if (rb1(b)) {
    uint32_t c[4];
    for (int i = 0; i < 4; i++) c[i] = rue(b);
    if (c[0] > w || c[1] > w || c[2] > h || c[3] > h) return PD_ERR_CORRUPT;
    s->conf[0] = (int)c[0] * subw;
    s->conf[1] = (int)c[1] * subw;
    s->conf[2] = (int)c[2] * subh;
    s->conf[3] = (int)c[3] * subh;
    if (s->conf[0] + s->conf[1] >= s->width ||
        s->conf[2] + s->conf[3] >= s->height)
      return PD_ERR_CORRUPT;
  }
  uint32_t bdy = rue(b) + 8, bdc = rue(b) + 8;
  if (bdy > 12 || bdc > 12) return PD_ERR_UNSUPPORTED;
  s->bdy = (int)bdy;
  s->bdc = (int)bdc;
  uint32_t lp = rue(b) + 4;
  if (lp > 16) return PD_ERR_CORRUPT;
  s->log2_poc = (int)lp;
  int ordering = (int)rb1(b);
  for (int i = ordering ? 0 : maxsub; i <= maxsub; i++) {
    rue(b);
    rue(b);
    rue(b);
  }
  uint32_t mincb = rue(b) + 3, dcb = rue(b);
  uint32_t mintb = rue(b) + 2, dtb = rue(b);
  rue(b);
  uint32_t thi = rue(b);
  if (b->err) return PD_ERR_CORRUPT;
  if (mincb > 6 || dcb > 3 || mincb + dcb > 6 || mincb + dcb < 4)
    return PD_ERR_CORRUPT;
  if (mintb < 2 || mintb >= mincb || dtb > 3 || mintb + dtb > 5 ||
      mintb + dtb > mincb + dcb)
    return PD_ERR_CORRUPT;
  s->log2_min_cb = (int)mincb;
  s->log2_ctb = (int)(mincb + dcb);
  s->log2_min_tb = (int)mintb;
  s->log2_max_tb = (int)(mintb + dtb);
  if (thi > 4) return PD_ERR_CORRUPT;
  s->th_depth_intra = (int)thi;
  if ((w & ((1u << mincb) - 1)) || (h & ((1u << mincb) - 1)))
    return PD_ERR_CORRUPT;
  s->sl_enabled = (int)rb1(b);
  sl_default(&s->sl);
  if (s->sl_enabled && rb1(b)) {
    int e = parse_sl(b, &s->sl);
    if (e) return e;
  }
  rb1(b); /* amp */
  s->sao = (int)rb1(b);
  s->pcm = (int)rb1(b);
  if (s->pcm) {
    s->pcm_bdy = (int)rbn(b, 4) + 1;
    s->pcm_bdc = (int)rbn(b, 4) + 1;
    uint32_t mn = rue(b) + 3, df = rue(b);
    if (mn < 3 || mn > 5 || mn + df > 5) return PD_ERR_CORRUPT;
    s->log2_min_pcm = (int)mn;
    s->log2_max_pcm = (int)(mn + df);
    s->pcm_lf_disabled = (int)rb1(b);
    if (s->pcm_bdy > s->bdy || s->pcm_bdc > s->bdc) return PD_ERR_CORRUPT;
  }
  uint32_t nr = rue(b);
  if (nr > 64) return PD_ERR_CORRUPT;
  s->num_strps = (int)nr;
  for (int i = 0; i < (int)nr; i++) {
    int e = parse_strps(b, s->rps, i, (int)nr);
    if (e) return e;
  }
  s->lt_present = (int)rb1(b);
  if (s->lt_present) {
    uint32_t n = rue(b);
    if (n > 32) return PD_ERR_CORRUPT;
    s->num_lt_sps = (int)n;
    for (uint32_t i = 0; i < n; i++) {
      rbskip(b, (size_t)s->log2_poc);
      rb1(b);
    }
  }
  s->tmvp = (int)rb1(b);
  s->strong_smooth = (int)rb1(b);
  if (rb1(b)) {
    int e = parse_vui(b, s, maxsub);
    if (e) return e;
  }
  if (rb1(b)) {
    int range = (int)rb1(b), multi = (int)rb1(b), ext3d = (int)rb1(b);
    int scc = (int)rb1(b);
    rbn(b, 4);
    if (range) {
      int f[9];
      for (int i = 0; i < 9; i++) f[i] = (int)rb1(b);
      s->rot = f[0];
      s->tsctx = f[1];
      s->irdpcm = f[2];
      s->nosmooth = f[5];
      s->rice = f[7];
      /* extended precision and bypass alignment */
      if (f[4] || f[8]) return PD_ERR_UNSUPPORTED;
    }
    if (multi) rb1(b);
    if (ext3d || scc) return PD_ERR_UNSUPPORTED;
  }
  if (b->err) return PD_ERR_CORRUPT;
  s->valid = 1;
  return PD_OK;
}

static int parse_pps(hdec *d, bitrd *b) {
  uint32_t id = rue(b), sid = rue(b);
  if (id > 63 || sid > 15 || b->err) return PD_ERR_CORRUPT;
  pps_t *p = &d->pps[id];
  memset(p, 0, sizeof(*p));
  p->sps_id = (int)sid;
  p->dep_slices = (int)rb1(b);
  p->output_flag = (int)rb1(b);
  p->extra_bits = (int)rbn(b, 3);
  p->sdh = (int)rb1(b);
  p->cabac_init_present = (int)rb1(b);
  rue(b);
  rue(b);
  int iq = rse(b);
  if (iq < -(26 + 24) || iq > 25) return PD_ERR_CORRUPT;
  p->init_qp = 26 + iq;
  p->constrained_intra = (int)rb1(b);
  p->ts_enabled = (int)rb1(b);
  p->cuqpd_enabled = (int)rb1(b);
  if (p->cuqpd_enabled) {
    uint32_t v = rue(b);
    if (v > 3) return PD_ERR_CORRUPT;
    p->diff_cuqpd_depth = (int)v;
  }
  p->cb_off = rse(b);
  p->cr_off = rse(b);
  if (p->cb_off < -12 || p->cb_off > 12 || p->cr_off < -12 || p->cr_off > 12)
    return PD_ERR_CORRUPT;
  p->slice_chroma_off = (int)rb1(b);
  rb1(b);
  rb1(b);
  p->bypass_enabled = (int)rb1(b);
  p->tiles = (int)rb1(b);
  p->wpp = (int)rb1(b);
  p->ncols = p->nrows = 1;
  p->uniform = 1;
  if (p->tiles) {
    uint32_t nc = rue(b) + 1, nr = rue(b) + 1;
    if (nc > MAXT || nr > MAXT) return PD_ERR_UNSUPPORTED;
    p->ncols = (int)nc;
    p->nrows = (int)nr;
    p->uniform = (int)rb1(b);
    if (!p->uniform) {
      for (uint32_t i = 0; i + 1 < nc; i++) {
        uint32_t v = rue(b) + 1;
        if (v > 1024) return PD_ERR_CORRUPT;
        p->colw[i] = (int)v;
      }
      for (uint32_t i = 0; i + 1 < nr; i++) {
        uint32_t v = rue(b) + 1;
        if (v > 1024) return PD_ERR_CORRUPT;
        p->rowh[i] = (int)v;
      }
    }
    p->lf_tiles = (int)rb1(b);
  }
  p->lf_slices = (int)rb1(b);
  if (rb1(b)) {
    p->dbk_override = (int)rb1(b);
    p->dbk_disabled = (int)rb1(b);
    if (!p->dbk_disabled) {
      p->beta = rse(b);
      p->tc = rse(b);
      if (p->beta < -6 || p->beta > 6 || p->tc < -6 || p->tc > 6)
        return PD_ERR_CORRUPT;
    }
  }
  p->sl_present = (int)rb1(b);
  if (p->sl_present) {
    sl_default(&p->sl);
    int e = parse_sl(b, &p->sl);
    if (e) return e;
  }
  p->lists_mod = (int)rb1(b);
  p->merge_level = (int)rue(b);
  p->hdr_ext = (int)rb1(b);
  p->log2_max_ts = 2;
  if (rb1(b)) {
    int range = (int)rb1(b), multi = (int)rb1(b), ext3d = (int)rb1(b);
    int scc = (int)rb1(b);
    rbn(b, 4);
    if (range) {
      if (p->ts_enabled) {
        uint32_t v = rue(b) + 2;
        if (v > 5) return PD_ERR_CORRUPT;
        p->log2_max_ts = (int)v;
      }
      p->ccp = (int)rb1(b);
      p->cqp_list = (int)rb1(b);
      if (p->cqp_list) {
        uint32_t dep = rue(b), len = rue(b) + 1;
        if (dep > 3 || len > 6) return PD_ERR_CORRUPT;
        p->cqp_depth = (int)dep;
        p->cqp_len = (int)len;
        for (uint32_t i = 0; i < len; i++) {
          p->cqp_cb[i] = rse(b);
          p->cqp_cr[i] = rse(b);
          if (p->cqp_cb[i] < -12 || p->cqp_cb[i] > 12 || p->cqp_cr[i] < -12 ||
              p->cqp_cr[i] > 12)
            return PD_ERR_CORRUPT;
        }
      }
      uint32_t sy = rue(b), sc = rue(b);
      if (sy > 6 || sc > 6) return PD_ERR_CORRUPT;
      p->sao_scale_y = (int)sy;
      p->sao_scale_c = (int)sc;
    }
    (void)multi;
    if (ext3d || scc) return PD_ERR_UNSUPPORTED;
  }
  if (b->err) return PD_ERR_CORRUPT;
  p->valid = 1;
  return PD_OK;
}

static const uint8_t dct_c[33] = {64, 90, 90, 90, 89, 88, 87, 85, 83, 82, 80,
                                  78, 75, 73, 70, 67, 64, 61, 57, 54, 50, 46,
                                  43, 38, 36, 31, 25, 22, 18, 13, 9,  4,  0};

static void init_tables(hdec *d) {
  for (int k = 0; k < 32; k++) {
    for (int n = 0; n < 32; n++) {
      int v;
      if (k == 0) {
        v = 64;
      } else {
        int a = (k * (2 * n + 1)) & 127;
        if (a <= 32)
          v = dct_c[a];
        else if (a <= 64)
          v = -dct_c[64 - a];
        else if (a <= 96)
          v = -dct_c[a - 64];
        else
          v = dct_c[128 - a];
      }
      d->t32[k][n] = (int8_t)v;
    }
  }
  for (int l = 0; l < 4; l++) {
    int bs = 1 << l, i = 0, x = 0, y = 0;
    while (i < bs * bs) {
      while (y >= 0) {
        if (x < bs && y < bs) {
          d->scd[l][i][0] = (uint8_t)x;
          d->scd[l][i][1] = (uint8_t)y;
          i++;
        }
        y--;
        x++;
      }
      y = x;
      x = 0;
    }
  }
  memcpy(d->sc4[0], d->scd[2], 32);
  memcpy(d->sc2[0], d->scd[1], 8);
  memcpy(d->sc8d, d->scd[3], 128);
  for (int i = 0; i < 16; i++) {
    d->sc4[1][i][0] = (uint8_t)(i & 3);
    d->sc4[1][i][1] = (uint8_t)(i >> 2);
    d->sc4[2][i][0] = (uint8_t)(i >> 2);
    d->sc4[2][i][1] = (uint8_t)(i & 3);
  }
  for (int i = 0; i < 4; i++) {
    d->sc2[1][i][0] = (uint8_t)(i & 1);
    d->sc2[1][i][1] = (uint8_t)(i >> 1);
    d->sc2[2][i][0] = (uint8_t)(i >> 1);
    d->sc2[2][i][1] = (uint8_t)(i & 1);
  }
}

static void build_sf(hdec *d, const sclist_t *sl) {
  for (int m = 0; m < 3; m++) {
    for (int i = 0; i < 16; i++) {
      int x = d->scd[2][i][0], y = d->scd[2][i][1];
      d->sf[0][m][y * 4 + x] = sl->l[0][m][i];
    }
    for (int i = 0; i < 64; i++) {
      int x = d->scd[3][i][0], y = d->scd[3][i][1];
      d->sf[1][m][y * 8 + x] = sl->l[1][m][i];
      for (int j = 0; j < 2; j++)
        for (int k = 0; k < 2; k++)
          d->sf[2][m][(2 * y + j) * 16 + 2 * x + k] = sl->l[2][m][i];
      for (int j = 0; j < 4; j++)
        for (int k = 0; k < 4; k++)
          d->sf[3][m][(4 * y + j) * 32 + 4 * x + k] = sl->l[3][m][i];
    }
    d->sf[2][m][0] = sl->dc[2][m];
    d->sf[3][m][0] = sl->dc[3][m];
  }
}

static void free_pic(hdec *d) {
  for (int c = 0; c < 3; c++) {
    free(d->pl[c]);
    d->pl[c] = NULL;
  }
  free(d->rs2ts);
  free(d->ts2rs);
  free(d->tileid);
  free(d->zs);
  free(d->ipm);
  free(d->ctd);
  free(d->nof);
  free(d->bsv);
  free(d->bsh);
  free(d->qpm);
  free(d->ctb_sh);
  free(d->ctb_saddr);
  free(d->sao);
  free(d->sh);
  d->rs2ts = d->ts2rs = d->tileid = NULL;
  d->zs = NULL;
  d->ipm = d->ctd = d->nof = d->bsv = d->bsh = NULL;
  d->qpm = NULL;
  d->ctb_sh = d->ctb_saddr = NULL;
  d->sao = NULL;
  d->sh = NULL;
}

static int setup_pic(hdec *d) {
  const sps_t *s = d->s;
  const pps_t *p = d->p;
  d->W = s->width;
  d->H = s->height;
  d->cat = s->cat;
  d->ncomp = s->cat ? 3 : 1;
  d->shw = (s->cat == 1 || s->cat == 2) ? 1 : 0;
  d->shh = s->cat == 1 ? 1 : 0;
  d->log2ctb = s->log2_ctb;
  d->ctbsz = 1 << s->log2_ctb;
  d->ctbw = (d->W + d->ctbsz - 1) >> d->log2ctb;
  d->ctbh = (d->H + d->ctbsz - 1) >> d->log2ctb;
  d->nctb = d->ctbw * d->ctbh;
  d->w4 = d->W >> 2;
  d->h4 = d->H >> 2;
  d->qp_bd_y = 6 * (s->bdy - 8);
  d->qp_bd_c = 6 * (s->bdc - 8);
  if (p->ncols > d->ctbw || p->nrows > d->ctbh) return PD_ERR_CORRUPT;

  for (int c = 0; c < d->ncomp; c++) {
    d->pw[c] = c ? d->W >> d->shw : d->W;
    d->ph[c] = c ? d->H >> d->shh : d->H;
    d->pl[c] = (uint16_t *)calloc((size_t)d->pw[c] * d->ph[c], 2);
    if (!d->pl[c]) return PD_ERR_NOMEM;
  }
  size_t n4 = (size_t)d->w4 * d->h4, nc = (size_t)d->nctb;
  d->rs2ts = (int *)malloc(nc * sizeof(int));
  d->ts2rs = (int *)malloc(nc * sizeof(int));
  d->tileid = (int *)malloc(nc * sizeof(int));
  d->zs = (int32_t *)malloc(n4 * sizeof(int32_t));
  d->ipm = (uint8_t *)calloc(n4, 1);
  d->ctd = (uint8_t *)calloc(n4, 1);
  d->nof = (uint8_t *)calloc(n4, 1);
  d->bsv = (uint8_t *)calloc(n4, 1);
  d->bsh = (uint8_t *)calloc(n4, 1);
  d->qpm = (int8_t *)calloc(n4, 1);
  d->ctb_sh = (int32_t *)malloc(nc * sizeof(int32_t));
  d->ctb_saddr = (int32_t *)malloc(nc * sizeof(int32_t));
  d->sao = (sao_t *)calloc(nc, sizeof(sao_t));
  if (!d->rs2ts || !d->ts2rs || !d->tileid || !d->zs || !d->ipm || !d->ctd ||
      !d->nof || !d->bsv || !d->bsh || !d->qpm || !d->ctb_sh ||
      !d->ctb_saddr || !d->sao)
    return PD_ERR_NOMEM;
  for (size_t i = 0; i < nc; i++) d->ctb_sh[i] = d->ctb_saddr[i] = -1;

  /* tiles (6.5.1) */
  int colw[MAXT], rowh[MAXT];
  if (p->uniform) {
    for (int i = 0; i < p->ncols; i++)
      colw[i] = ((i + 1) * d->ctbw) / p->ncols - (i * d->ctbw) / p->ncols;
    for (int j = 0; j < p->nrows; j++)
      rowh[j] = ((j + 1) * d->ctbh) / p->nrows - (j * d->ctbh) / p->nrows;
  } else {
    int sum = 0;
    for (int i = 0; i + 1 < p->ncols; i++) sum += colw[i] = p->colw[i];
    if (sum >= d->ctbw) return PD_ERR_CORRUPT;
    colw[p->ncols - 1] = d->ctbw - sum;
    sum = 0;
    for (int j = 0; j + 1 < p->nrows; j++) sum += rowh[j] = p->rowh[j];
    if (sum >= d->ctbh) return PD_ERR_CORRUPT;
    rowh[p->nrows - 1] = d->ctbh - sum;
  }
  d->colbd[0] = d->rowbd[0] = 0;
  for (int i = 0; i < p->ncols; i++) d->colbd[i + 1] = d->colbd[i] + colw[i];
  for (int j = 0; j < p->nrows; j++) d->rowbd[j + 1] = d->rowbd[j] + rowh[j];
  for (int rs = 0; rs < d->nctb; rs++) {
    int tbx = rs % d->ctbw, tby = rs / d->ctbw, tx = 0, ty = 0;
    for (int i = 0; i < p->ncols; i++)
      if (tbx >= d->colbd[i]) tx = i;
    for (int j = 0; j < p->nrows; j++)
      if (tby >= d->rowbd[j]) ty = j;
    int v = 0;
    for (int i = 0; i < tx; i++) v += rowh[ty] * colw[i];
    for (int j = 0; j < ty; j++) v += d->ctbw * rowh[j];
    v += (tby - d->rowbd[ty]) * colw[tx] + tbx - d->colbd[tx];
    d->rs2ts[rs] = v;
    d->ts2rs[v] = rs;
  }
  for (int j = 0, t = 0; j < p->nrows; j++)
    for (int i = 0; i < p->ncols; i++, t++)
      for (int y = d->rowbd[j]; y < d->rowbd[j + 1]; y++)
        for (int x = d->colbd[i]; x < d->colbd[i + 1]; x++)
          d->tileid[d->rs2ts[y * d->ctbw + x]] = t;

  /* z-scan order at 4x4 granularity (6.5.2) */
  int sh = d->log2ctb - 2;
  for (int y = 0; y < d->h4; y++) {
    for (int x = 0; x < d->w4; x++) {
      int rs = (y >> sh) * d->ctbw + (x >> sh);
      int32_t v = d->rs2ts[rs] << (sh * 2);
      for (int i = 0; i < sh; i++) {
        int m = 1 << i;
        v += (m & x ? m * m : 0) + (m & y ? 2 * m * m : 0);
      }
      d->zs[y * d->w4 + x] = v;
    }
  }
  build_sf(d, p->sl_present ? &p->sl : &s->sl);
  return PD_OK;
}

/* 6.4.1: z-scan availability, luma coordinates */
static int avail(const hdec *d, int xc, int yc, int xn, int yn) {
  if (xn < 0 || yn < 0 || xn >= d->W || yn >= d->H) return 0;
  const int32_t *zs = d->zs;
  if (zs[(yn >> 2) * d->w4 + (xn >> 2)] > zs[(yc >> 2) * d->w4 + (xc >> 2)])
    return 0;
  int cn = (yn >> d->log2ctb) * d->ctbw + (xn >> d->log2ctb);
  int cc = (yc >> d->log2ctb) * d->ctbw + (xc >> d->log2ctb);
  if (d->ctb_saddr[cn] != d->ctb_saddr[cc] || d->ctb_saddr[cn] < 0) return 0;
  if (d->tileid[d->rs2ts[cn]] != d->tileid[d->rs2ts[cc]]) return 0;
  return 1;
}

static const int8_t intra_angle[35] = {
    0,   0,   32,  26,  21,  17,  13,  9,  5,  2,  0,  -2,
    -5,  -9,  -13, -17, -21, -26, -32, -26, -21, -17, -13, -9,
    -5,  -2,  0,   2,   5,   9,   13,  17, 21, 26, 32};
static const int16_t inv_angle[35] = {
    0,     0,    0,    0,    0,    0,    0,    0,    0,     0,    0,  -4096,
    -1638, -910, -630, -482, -390, -315, -256, -315, -390, -482, -630, -910,
    -1638, -4096};

static void intra_pred(hdec *d, int c, int x0, int y0, int log2, int mode) {
  int n = 1 << log2, n2 = 2 * n;
  int sx = c ? d->shw : 0, sy = c ? d->shh : 0;
  uint16_t *pl = d->pl[c];
  ptrdiff_t st = d->pw[c];
  int bd = c ? d->s->bdc : d->s->bdy;
  int xy = x0 << sx, yy = y0 << sy;
  /* index 0 is the corner, 1 + i is sample i along the edge */
  int L[129] = {0}, T[129], fL[129], fT[129];
  uint8_t aL[129], aT[129];
  int any = 0;
  int xl = (x0 - 1) * (1 << sx), yt = (y0 - 1) * (1 << sy);
  aL[0] = aT[0] = (uint8_t)avail(d, xy, yy, xl, yt);
  any |= aL[0];
  int uy = 4 >> sy, ux = 4 >> sx;
  for (int i = 0; i < n2; i += uy) {
    int a = avail(d, xy, yy, xl, (y0 + i) << sy);
    for (int k = 0; k < uy; k++) aL[1 + i + k] = (uint8_t)a;
    any |= a;
  }
  for (int i = 0; i < n2; i += ux) {
    int a = avail(d, xy, yy, (x0 + i) << sx, yt);
    for (int k = 0; k < ux; k++) aT[1 + i + k] = (uint8_t)a;
    any |= a;
  }
  if (!any) {
    int v = 1 << (bd - 1);
    for (int i = 0; i <= n2; i++) L[i] = T[i] = v;
  } else {
    if (aL[0]) L[0] = pl[(y0 - 1) * st + x0 - 1];
    for (int i = 0; i < n2; i++) {
      if (aL[1 + i]) L[1 + i] = pl[(y0 + i) * st + x0 - 1];
      if (aT[1 + i]) T[1 + i] = pl[(y0 - 1) * st + x0 + i];
    }
    /* 8.4.4.2.2 substitution: walk from bottom-left up, then right */
    if (!aL[n2]) {
      int v = 0, found = 0;
      for (int i = n2 - 1; i >= 0 && !found; i--)
        if (aL[i]) {
          v = L[i];
          found = 1;
        }
      for (int i = 1; i <= n2 && !found; i++)
        if (aT[i]) {
          v = T[i];
          found = 1;
        }
      L[n2] = v;
    }
    for (int i = n2 - 1; i >= 0; i--)
      if (!aL[i]) L[i] = L[i + 1];
    T[0] = L[0];
    for (int i = 1; i <= n2; i++)
      if (!aT[i]) T[i] = T[i - 1];
  }
  T[0] = L[0];

  const int *rl = L, *rt = T;
  if ((c == 0 || d->cat == 3) && mode != 1 && n != 4 && !d->s->nosmooth) {
    int dist = mode - 26 < 0 ? 26 - mode : mode - 26;
    int dh = mode - 10 < 0 ? 10 - mode : mode - 10;
    if (dh < dist) dist = dh;
    int thr = n == 8 ? 7 : n == 16 ? 1 : 0;
    if (dist > thr) {
      int bl = L[n2], tr = T[n2], cr = L[0];
      int dv = cr + bl - 2 * L[n], dhh = cr + tr - 2 * T[n];
      if (dv < 0) dv = -dv;
      if (dhh < 0) dhh = -dhh;
      if (d->s->strong_smooth && c == 0 && n == 32 &&
          dv < (1 << (bd - 5)) && dhh < (1 << (bd - 5))) {
        fL[0] = fT[0] = cr;
        for (int i = 0; i < 63; i++) {
          fL[1 + i] = ((63 - i) * cr + (i + 1) * bl + 32) >> 6;
          fT[1 + i] = ((63 - i) * cr + (i + 1) * tr + 32) >> 6;
        }
        fL[64] = bl;
        fT[64] = tr;
      } else {
        fL[0] = fT[0] = (L[1] + 2 * L[0] + T[1] + 2) >> 2;
        for (int i = 1; i < n2; i++) {
          fL[i] = (L[i + 1] + 2 * L[i] + L[i - 1] + 2) >> 2;
          fT[i] = (T[i + 1] + 2 * T[i] + T[i - 1] + 2) >> 2;
        }
        fL[n2] = L[n2];
        fT[n2] = T[n2];
      }
      rl = fL;
      rt = fT;
    }
  }

  uint16_t *dst = pl + (ptrdiff_t)y0 * st + x0;
  int maxv = (1 << bd) - 1;
  int edge = c == 0 && n < 32 && !(d->s->irdpcm && d->bypass);
  if (mode == 0) {
    for (int y = 0; y < n; y++)
      for (int x = 0; x < n; x++)
        dst[y * st + x] =
            (uint16_t)(((n - 1 - x) * rl[1 + y] + (x + 1) * rt[1 + n] +
                        (n - 1 - y) * rt[1 + x] + (y + 1) * rl[1 + n] + n) >>
                       (log2 + 1));
    return;
  }
  if (mode == 1) {
    int sum = n;
    for (int i = 0; i < n; i++) sum += rt[1 + i] + rl[1 + i];
    int dc = sum >> (log2 + 1);
    for (int y = 0; y < n; y++)
      for (int x = 0; x < n; x++) dst[y * st + x] = (uint16_t)dc;
    if (edge) {
      dst[0] = (uint16_t)((rl[1] + 2 * dc + rt[1] + 2) >> 2);
      for (int x = 1; x < n; x++)
        dst[x] = (uint16_t)((rt[1 + x] + 3 * dc + 2) >> 2);
      for (int y = 1; y < n; y++)
        dst[y * st] = (uint16_t)((rl[1 + y] + 3 * dc + 2) >> 2);
    }
    return;
  }
  int ang = intra_angle[mode];
  int refbuf[3 * 64 + 2];
  int *ref = refbuf + 64;
  const int *main_ = mode >= 18 ? rt : rl, *side = mode >= 18 ? rl : rt;
  for (int x = 0; x <= n; x++) ref[x] = main_[x];
  if (ang < 0) {
    int lo = (n * ang) >> 5;
    if (lo < -1)
      for (int x = lo; x <= -1; x++)
        ref[x] = side[(x * inv_angle[mode] + 128) >> 8];
  } else {
    for (int x = n + 1; x <= 2 * n; x++) ref[x] = main_[x];
  }
  if (mode >= 18) {
    for (int y = 0; y < n; y++) {
      int pos = (y + 1) * ang, idx = pos >> 5, f = pos & 31;
      uint16_t *row = dst + y * st;
      if (f) {
        for (int x = 0; x < n; x++)
          row[x] = (uint16_t)(((32 - f) * ref[x + idx + 1] +
                               f * ref[x + idx + 2] + 16) >> 5);
      } else {
        for (int x = 0; x < n; x++) row[x] = (uint16_t)ref[x + idx + 1];
      }
    }
    if (mode == 26 && edge) {
      for (int y = 0; y < n; y++) {
        int v = rt[1] + ((rl[1 + y] - rl[0]) >> 1);
        dst[y * st] = (uint16_t)(v < 0 ? 0 : v > maxv ? maxv : v);
      }
    }
  } else {
    for (int x = 0; x < n; x++) {
      int pos = (x + 1) * ang, idx = pos >> 5, f = pos & 31;
      if (f) {
        for (int y = 0; y < n; y++)
          dst[y * st + x] = (uint16_t)(((32 - f) * ref[y + idx + 1] +
                                        f * ref[y + idx + 2] + 16) >> 5);
      } else {
        for (int y = 0; y < n; y++)
          dst[y * st + x] = (uint16_t)ref[y + idx + 1];
      }
    }
    if (mode == 10 && edge) {
      for (int x = 0; x < n; x++) {
        int v = rl[1] + ((rt[1 + x] - rt[0]) >> 1);
        dst[x] = (uint16_t)(v < 0 ? 0 : v > maxv ? maxv : v);
      }
    }
  }
}

static void idct1(const hdec *d, const int32_t *src, int ss, int n, int lim,
                  int32_t *out) {
  if (n == 4) {
    int32_t c0 = src[0], c1 = lim > 1 ? src[ss] : 0;
    int32_t c2 = lim > 2 ? src[2 * ss] : 0, c3 = lim > 3 ? src[3 * ss] : 0;
    int32_t e0 = 64 * (c0 + c2), e1 = 64 * (c0 - c2);
    int32_t o0 = 83 * c1 + 36 * c3, o1 = 36 * c1 - 83 * c3;
    out[0] = e0 + o0;
    out[1] = e1 + o1;
    out[2] = e1 - o1;
    out[3] = e0 - o0;
    return;
  }
  int32_t e[16], o[16];
  int h = n >> 1, step = 32 / n;
  idct1(d, src, ss * 2, h, (lim + 1) >> 1, e);
  for (int i = 0; i < h; i++) {
    int32_t s = 0;
    for (int k = 1; k < lim; k += 2) s += src[k * ss] * d->t32[k * step][i];
    o[i] = s;
  }
  for (int i = 0; i < h; i++) {
    out[i] = e[i] + o[i];
    out[n - 1 - i] = e[i] - o[i];
  }
}

static void idst1(const int32_t *src, int ss, int32_t *out) {
  int32_t c0 = src[0], c1 = src[ss], c2 = src[2 * ss], c3 = src[3 * ss];
  out[0] = 29 * c0 + 74 * c1 + 84 * c2 + 55 * c3;
  out[1] = 55 * c0 + 74 * c1 - 29 * c2 - 84 * c3;
  out[2] = 74 * c0 - 74 * c2 + 74 * c3;
  out[3] = 84 * c0 - 74 * c1 + 55 * c2 - 29 * c3;
}

PD_INLINE int32_t clip16(int32_t v) {
  return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

/* coef holds dequantized d[y][x]; writes the residual to res */
static void transform_res(hdec *d, int32_t *res, int log2, int dst4, int maxx,
                          int maxy, int bd) {
  int n = 1 << log2;
  int32_t *cf = d->coef, *g = d->tmp;
  int bdshift = 20 - bd, rnd = 1 << (bdshift - 1);
  int32_t col[32], out[32];
  if (dst4) {
    for (int x = 0; x < 4; x++) {
      idst1(cf + x, 4, out);
      for (int y = 0; y < 4; y++) g[y * 4 + x] = clip16((out[y] + 64) >> 7);
    }
    for (int y = 0; y < 4; y++) {
      idst1(g + y * 4, 1, out);
      for (int x = 0; x < 4; x++) res[y * 4 + x] = (out[x] + rnd) >> bdshift;
    }
    return;
  }
  if (maxx == 0 && maxy == 0) {
    int32_t gv = clip16((64 * cf[0] + 64) >> 7);
    int32_t r = (64 * gv + rnd) >> bdshift;
    for (int i = 0; i < n * n; i++) res[i] = r;
    return;
  }
  for (int x = 0; x <= maxx; x++) {
    idct1(d, cf + x, n, n, maxy + 1, col);
    for (int y = 0; y < n; y++) g[y * n + x] = clip16((col[y] + 64) >> 7);
  }
  for (int y = 0; y < n; y++) {
    idct1(d, g + y * n, 1, n, maxx + 1, out);
    for (int x = 0; x < n; x++) res[y * n + x] = (out[x] + rnd) >> bdshift;
  }
}

static void add_res(uint16_t *dst, ptrdiff_t st, const int32_t *res, int n,
                    int maxv) {
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      int v = dst[y * st + x] + res[y * n + x];
      dst[y * st + x] = (uint16_t)(v < 0 ? 0 : v > maxv ? maxv : v);
    }
}

static const uint8_t ctx_idx_map[16] = {0, 1, 4, 5, 2, 3, 4, 5,
                                        6, 6, 8, 8, 7, 7, 8, 8};
static const int level_scale[6] = {40, 45, 51, 57, 64, 72};

static int chroma_qp_tab(int qpi) {
  static const uint8_t t[14] = {29, 30, 31, 32, 33, 33, 34,
                                34, 35, 35, 36, 36, 37, 37};
  if (qpi < 30) return qpi;
  if (qpi > 43) return qpi - 6;
  return t[qpi - 30];
}

static int chroma_qp(const hdec *d, int c) {
  int off = c == 1 ? d->p->cb_off + d->cur->cb_off + d->cqp_cb
                   : d->p->cr_off + d->cur->cr_off + d->cqp_cr;
  int qpi = d->qpy + off;
  if (qpi < -d->qp_bd_c) qpi = -d->qp_bd_c;
  if (qpi > 57) qpi = 57;
  int q = d->cat == 1 ? chroma_qp_tab(qpi) : (qpi < 51 ? qpi : 51);
  return q + d->qp_bd_c;
}

static uint32_t dec_rem(cabac_t *cb, int rice) {
  int pre = 0;
  while (pre < 32 && dec_bypass(cb)) pre++;
  if (pre <= 3) return ((uint32_t)pre << rice) + dec_bypass_n(cb, rice);
  int k = pre - 3 + rice;
  if (pre > 22) return 1u << 20;
  uint32_t base = ((1u << (pre - 3)) + 2) << rice;
  uint32_t suf = 0;
  for (int i = 0; i < k; i++) suf = (suf << 1) | (uint32_t)dec_bypass(cb);
  return base + suf;
}

static void residual(hdec *d, int log2, int c, int pmode) {
  cabac_t *cb = &d->cab;
  uint8_t *ctx = d->ctx;
  int n = 1 << log2;
  int ts = 0;
  if (d->p->ts_enabled && !d->bypass && log2 <= d->p->log2_max_ts)
    ts = dec_bin(cb, &ctx[C_TSKIP + (c ? 1 : 0)]);

  int cmax = (log2 << 1) - 1, off, shift;
  if (c == 0) {
    off = 3 * (log2 - 2) + ((log2 - 1) >> 2);
    shift = (log2 + 1) >> 2;
  } else {
    off = 15;
    shift = log2 - 2;
  }
  int px = 0, py = 0;
  while (px < cmax && dec_bin(cb, &ctx[C_LASTX + off + (px >> shift)])) px++;
  while (py < cmax && dec_bin(cb, &ctx[C_LASTY + off + (py >> shift)])) py++;
  int lx = px, ly = py;
  if (px > 3) {
    int k = (px >> 1) - 1;
    lx = (1 << k) * (2 + (px & 1)) + (int)dec_bypass_n(cb, k);
  }
  if (py > 3) {
    int k = (py >> 1) - 1;
    ly = (1 << k) * (2 + (py & 1)) + (int)dec_bypass_n(cb, k);
  }
  int scan = 0;
  if (log2 == 2 || (log2 == 3 && (c == 0 || d->cat == 3))) {
    if (pmode >= 6 && pmode <= 14)
      scan = 2;
    else if (pmode >= 22 && pmode <= 30)
      scan = 1;
  }
  if (scan == 2) {
    int t = lx;
    lx = ly;
    ly = t;
  }

  int lsb = log2 - 2, nsb = 1 << lsb;
  const uint8_t(*sbs)[2] = lsb == 3 ? d->sc8d
                         : lsb == 2 ? d->sc4[scan]
                         : lsb == 1 ? d->sc2[scan]
                                    : d->scd[0];
  const uint8_t(*ps)[2] = d->sc4[scan];
  int nsbt = nsb * nsb;
  int lastsb = 0, lastpos = 0;
  for (int i = 0; i < nsbt; i++)
    if (sbs[i][0] == (lx >> 2) && sbs[i][1] == (ly >> 2)) lastsb = i;
  for (int i = 0; i < 16; i++)
    if (ps[i][0] == (lx & 3) && ps[i][1] == (ly & 3)) lastpos = i;

  memset(d->coef, 0, sizeof(int32_t) * (size_t)(n * n));
  uint8_t csbf[64];
  memset(csbf, 0, sizeof(csbf));
  int c1 = 1, maxx = 0, maxy = 0;
  int tsb = ts || d->bypass;
  int rdpcm = d->s->irdpcm && tsb && (pmode == 10 || pmode == 26) ? pmode : 0;
  int sdh = d->p->sdh && !d->bypass && !rdpcm;
  int tsctx = d->s->tsctx && tsb;
  uint8_t *stat = d->s->rice ? &ctx[NCTX + (c == 0 ? 2 : 0) + tsb] : NULL;

  int qp = c == 0 ? d->qpy + d->qp_bd_y : chroma_qp(d, c);
  int bd = c ? d->s->bdc : d->s->bdy;
  int bdshift = bd + log2 - 5;
  int64_t qscale = (int64_t)level_scale[qp % 6] << (qp / 6);
  const uint8_t *sf = NULL;
  if (d->s->sl_enabled && !(ts && n > 4)) sf = d->sf[log2 - 2][c];

  for (int i = lastsb; i >= 0; i--) {
    int xs = sbs[i][0], ys = sbs[i][1];
    int infer_dc = 0, coded = 1;
    if (i < lastsb && i > 0) {
      int cc = 0;
      if (xs < nsb - 1) cc += csbf[ys * 8 + xs + 1];
      if (ys < nsb - 1) cc += csbf[(ys + 1) * 8 + xs];
      coded = dec_bin(cb, &ctx[C_CSBF + (cc ? 1 : 0) + (c ? 2 : 0)]);
      infer_dc = 1;
    }
    csbf[ys * 8 + xs] = (uint8_t)coded;
    int sigp[16], nsig = 0, start = 15;
    if (i == lastsb) {
      start = lastpos - 1;
      sigp[nsig++] = lastpos;
    }
    if (coded) {
      int prev = 0;
      if (xs < nsb - 1) prev += csbf[ys * 8 + xs + 1];
      if (ys < nsb - 1) prev += csbf[(ys + 1) * 8 + xs] << 1;
      for (int k = start; k >= 0; k--) {
        int xp = ps[k][0], yp = ps[k][1];
        if (k > 0 || !infer_dc) {
          int sig;
          if (tsctx) {
            sig = c ? 16 : 42;
          } else if (log2 == 2) {
            sig = ctx_idx_map[(yp << 2) + xp];
          } else if (xs == 0 && ys == 0 && xp == 0 && yp == 0) {
            sig = 0;
          } else {
            if (prev == 0)
              sig = (xp + yp == 0) ? 2 : (xp + yp < 3) ? 1 : 0;
            else if (prev == 1)
              sig = yp == 0 ? 2 : yp == 1 ? 1 : 0;
            else if (prev == 2)
              sig = xp == 0 ? 2 : xp == 1 ? 1 : 0;
            else
              sig = 2;
            if (c == 0) {
              if (xs || ys) sig += 3;
              sig += log2 == 3 ? (scan == 0 ? 9 : 15) : 21;
            } else {
              sig += log2 == 3 ? 9 : 12;
            }
          }
          if (c) sig += 27;
          if (dec_bin(cb, &ctx[C_SIG + sig])) {
            sigp[nsig++] = k;
            infer_dc = 0;
          }
        } else {
          sigp[nsig++] = 0;
        }
      }
    }
    if (!nsig) continue;

    int set = (i == 0 || c > 0) ? 0 : 2;
    if (i != lastsb && c1 == 0) set++;
    c1 = 1;
    int g1[16] = {0}, first_g1 = -1, g2 = 0;
    int ng = nsig < 8 ? nsig : 8;
    for (int k = 0; k < ng; k++) {
      int inc = set * 4 + (c1 < 3 ? c1 : 3) + (c ? 16 : 0);
      g1[k] = dec_bin(cb, &ctx[C_G1 + inc]);
      if (g1[k]) {
        if (first_g1 < 0) first_g1 = k;
        c1 = 0;
      } else if (c1 > 0) {
        c1++;
      }
    }
    if (first_g1 >= 0) g2 = dec_bin(cb, &ctx[C_G2 + set + (c ? 4 : 0)]);
    int hidden = sdh && (sigp[0] - sigp[nsig - 1] > 3);
    uint32_t signs = 0;
    int nsign = hidden ? nsig - 1 : nsig;
    for (int k = 0; k < nsign; k++)
      signs |= (uint32_t)dec_bypass(cb) << k;
    int rice = stat ? *stat / 4 : 0, sum = 0, first_rem = 1;
    for (int k = 0; k < nsig; k++) {
      int base = 1 + g1[k] + (k == first_g1 ? g2 : 0);
      int thr = k < 8 ? (k == first_g1 ? 3 : 2) : 1;
      int64_t a = base;
      if (base == thr) {
        uint32_t rem = dec_rem(cb, rice);
        if (stat && first_rem) {
          if (rem >= (3u << (*stat / 4)))
            (*stat)++;
          else if (2 * rem < (1u << (*stat / 4)) && *stat > 0)
            (*stat)--;
        }
        first_rem = 0;
        a = base + (int64_t)rem;
        if (a > 3 * (1 << rice) && (stat || rice < 4)) rice++;
      }
      if (a > 32768) a = 32768;
      int lvl = (int)a;
      if ((signs >> k) & 1) lvl = -lvl;
      if (hidden) {
        sum += (int)a;
        if (k == nsig - 1 && (sum & 1)) lvl = -lvl;
      }
      if (lvl > 32767) lvl = 32767;
      int xc = (xs << 2) + ps[sigp[k]][0], yc = (ys << 2) + ps[sigp[k]][1];
      int32_t v;
      if (d->bypass) {
        v = lvl;
      } else {
        int m = sf ? sf[yc * n + xc] : 16;
        int64_t t = (int64_t)lvl * m * qscale + ((int64_t)1 << (bdshift - 1));
        t >>= bdshift;
        v = t < -32768 ? -32768 : t > 32767 ? 32767 : (int32_t)t;
      }
      d->coef[yc * n + xc] = v;
      if (xc > maxx) maxx = xc;
      if (yc > maxy) maxy = yc;
    }
  }

  int32_t *res = d->res;
  if (d->bypass || ts) {
    int tsh = 20 - bd, rnd = 1 << (tsh - 1), tss = 5 + log2;
    int rot = d->s->rot && n == 4;
    for (int i = 0; i < n * n; i++) {
      int32_t r = d->coef[rot ? n * n - 1 - i : i];
      if (!d->bypass) r = (int32_t)(((int64_t)r * (1 << tss) + rnd) >> tsh);
      res[i] = r;
    }
    if (rdpcm == 10) {
      for (int y = 0; y < n; y++)
        for (int x = 1; x < n; x++) res[y * n + x] += res[y * n + x - 1];
    } else if (rdpcm == 26) {
      for (int y = 1; y < n; y++)
        for (int x = 0; x < n; x++) res[y * n + x] += res[(y - 1) * n + x];
    }
    return;
  }
  transform_res(d, res, log2, c == 0 && log2 == 2, maxx, maxy, bd);
}

static void set_map(uint8_t *m, int w4, int x0, int y0, int sz, uint8_t v) {
  int n = sz >> 2;
  if (n < 1) n = 1;
  for (int y = 0; y < n; y++)
    memset(m + (size_t)((y0 >> 2) + y) * w4 + (x0 >> 2), v, (size_t)n);
}

static void mark_edges(hdec *d, int x0, int y0, int sz) {
  if (d->cur->dbk_disabled) return;
  int n = sz >> 2;
  const int ctbm = d->ctbsz - 1;
  if ((x0 & 7) == 0 && x0 > 0) {
    int ok = 1;
    if ((x0 & ctbm) == 0) {
      int cc = (y0 >> d->log2ctb) * d->ctbw + (x0 >> d->log2ctb);
      int cl = cc - 1;
      if (!d->p->lf_tiles &&
          d->tileid[d->rs2ts[cc]] != d->tileid[d->rs2ts[cl]])
        ok = 0;
      if (!d->cur->lf_slices && d->ctb_saddr[cc] != d->ctb_saddr[cl]) ok = 0;
    }
    if (ok)
      for (int i = 0; i < n; i++)
        d->bsv[(size_t)((y0 >> 2) + i) * d->w4 + (x0 >> 2)] = 2;
  }
  if ((y0 & 7) == 0 && y0 > 0) {
    int ok = 1;
    if ((y0 & ctbm) == 0) {
      int cc = (y0 >> d->log2ctb) * d->ctbw + (x0 >> d->log2ctb);
      int ca = cc - d->ctbw;
      if (!d->p->lf_tiles &&
          d->tileid[d->rs2ts[cc]] != d->tileid[d->rs2ts[ca]])
        ok = 0;
      if (!d->cur->lf_slices && d->ctb_saddr[cc] != d->ctb_saddr[ca]) ok = 0;
    }
    if (ok)
      memset(d->bsh + (size_t)(y0 >> 2) * d->w4 + (x0 >> 2), 2, (size_t)n);
  }
}

static void set_qpy(hdec *d) {
  int r = 52 + d->qp_bd_y;
  int v = (d->qpy_pred + d->cuqpd_val + 52 + 2 * d->qp_bd_y) % r;
  d->qpy = v - d->qp_bd_y;
}

typedef struct {
  int x0, y0, log2;
  int nxn;
  int luma_mode[4];
  int chroma_mode[4]; /* final (mapped) chroma modes */
  int icpm[4];        /* intra_chroma_pred_mode syntax values */
} cu_t;

static int cu_luma_mode(const cu_t *cu, int x, int y) {
  if (!cu->nxn) return cu->luma_mode[0];
  int h = 1 << (cu->log2 - 1);
  int i = (x >= cu->x0 + h) + 2 * (y >= cu->y0 + h);
  return cu->luma_mode[i];
}

static int cu_chroma_mode(const hdec *d, const cu_t *cu, int x, int y) {
  if (!cu->nxn || d->cat != 3) return cu->chroma_mode[0];
  int h = 1 << (cu->log2 - 1);
  int i = (x >= cu->x0 + h) + 2 * (y >= cu->y0 + h);
  return cu->chroma_mode[i];
}

static int cu_chroma_icpm(const cu_t *cu, int x, int y) {
  if (!cu->nxn) return cu->icpm[0];
  int h = 1 << (cu->log2 - 1);
  return cu->icpm[(x >= cu->x0 + h) + 2 * (y >= cu->y0 + h)];
}

static void decode_qp_delta(hdec *d) {
  cabac_t *cb = &d->cab;
  int v = 0;
  if (dec_bin(cb, &d->ctx[C_QPD])) {
    v = 1;
    while (v < 5 && dec_bin(cb, &d->ctx[C_QPD + 1])) v++;
    if (v == 5) {
      int k = 0;
      while (k < 32 && dec_bypass(cb)) k++;
      if (k >= 32) {
        d->err = 1;
        k = 0;
      }
      v += (int)(((1u << k) - 1) + dec_bypass_n(cb, k));
    }
  }
  if (v && dec_bypass(cb)) v = -v;
  int lim = 26 + d->qp_bd_y / 2;
  if (v < -lim || v > lim - 1) {
    d->err = 1;
    v = 0;
  }
  d->cuqpd_coded = 1;
  d->cuqpd_val = v;
  set_qpy(d);
}

/* 7.3.8.12 cross_comp_pred: returns ResScaleVal */
static int cross_comp(hdec *d, int c) {
  int v = 0;
  while (v < 4 && dec_bin(&d->cab, &d->ctx[C_CCP_ABS + 4 * (c - 1) + v])) v++;
  if (!v) return 0;
  int r = 1 << (v - 1);
  return dec_bin(&d->cab, &d->ctx[C_CCP_SIGN + c - 1]) ? -r : r;
}

static void chroma_tu(hdec *d, const cu_t *cu, int xl, int yl, int log2c,
                      int cbf_cb, int cbf_cr, int ccp) {
  int xc = xl >> d->shw, yc = yl >> d->shh;
  int nc = 1 << log2c;
  int nblk = d->cat == 2 ? 2 : 1;
  int mode = cu_chroma_mode(d, cu, xl, yl);
  int maxv = (1 << d->s->bdc) - 1;
  for (int c = 1; c <= 2; c++) {
    int cbf = c == 1 ? cbf_cb : cbf_cr;
    int scale = ccp ? cross_comp(d, c) : 0;
    for (int t = 0; t < nblk; t++) {
      intra_pred(d, c, xc, yc + t * nc, log2c, mode);
      int coded = (cbf >> t) & 1;
      if (!coded && !scale) continue;
      if (coded)
        residual(d, log2c, c, mode);
      else
        memset(d->res, 0, sizeof(int32_t) * (size_t)(nc * nc));
      if (scale) {
        int by = d->s->bdy, bc = d->s->bdc;
        for (int i = 0; i < nc * nc; i++)
          d->res[i] += (scale * ((d->resy[i] * (1 << bc)) >> by)) >> 3;
      }
      add_res(d->pl[c] + (size_t)(yc + t * nc) * d->pw[c] + xc, d->pw[c],
              d->res, nc, maxv);
    }
  }
}

static int transform_tree(hdec *d, const cu_t *cu, int x0, int y0, int xb,
                          int yb, int log2, int depth, int blk, int pcb,
                          int pcr) {
  cabac_t *cb = &d->cab;
  const sps_t *s = d->s;
  int maxdepth = s->th_depth_intra + cu->nxn;
  int split;
  if (log2 <= s->log2_max_tb && log2 > s->log2_min_tb && depth < maxdepth &&
      !(cu->nxn && depth == 0))
    split = dec_bin(cb, &d->ctx[C_SPLIT_TF + 5 - log2]);
  else
    split = log2 > s->log2_max_tb || (cu->nxn && depth == 0);
  int cbf_cb = 0, cbf_cr = 0;
  if ((log2 > 2 && d->cat) || d->cat == 3) {
    int two = d->cat == 2 && (!split || log2 == 3);
    if (depth == 0 || pcb) {
      cbf_cb = dec_bin(cb, &d->ctx[C_CBF_C + depth]);
      if (two) cbf_cb |= dec_bin(cb, &d->ctx[C_CBF_C + depth]) << 1;
    }
    if (depth == 0 || pcr) {
      cbf_cr = dec_bin(cb, &d->ctx[C_CBF_C + depth]);
      if (two) cbf_cr |= dec_bin(cb, &d->ctx[C_CBF_C + depth]) << 1;
    }
  }
  if (d->err) return PD_ERR_CORRUPT;
  if (split) {
    int h = 1 << (log2 - 1);
    for (int i = 0; i < 4; i++) {
      int e = transform_tree(d, cu, x0 + (i & 1) * h, y0 + (i >> 1) * h, x0,
                             y0, log2 - 1, depth + 1, i, cbf_cb, cbf_cr);
      if (e) return e;
    }
    return PD_OK;
  }
  int cbf_l = dec_bin(cb, &d->ctx[C_CBF_L + (depth == 0 ? 1 : 0)]);
  int chroma4 = d->cat && d->cat != 3 && log2 == 2;
  int ccb = chroma4 ? pcb : cbf_cb, ccr = chroma4 ? pcr : cbf_cr;
  /* chroma flags of a 4x4 luma TU belong to the parent, coded at blk 3 */
  int cbf_c_any = (ccb | ccr) != 0;
  if (cbf_l || cbf_c_any) {
    if (d->p->cuqpd_enabled && !d->cuqpd_coded) decode_qp_delta(d);
    if (d->cur->cu_cqp && cbf_c_any && !d->bypass && !d->cqp_coded) {
      int f = dec_bin(cb, &d->ctx[C_CQP_FLAG]), idx = 0;
      if (f)
        while (idx < d->p->cqp_len - 1 && dec_bin(cb, &d->ctx[C_CQP_IDX]))
          idx++;
      d->cqp_cb = f ? d->p->cqp_cb[idx] : 0;
      d->cqp_cr = f ? d->p->cqp_cr[idx] : 0;
      d->cqp_coded = 1;
    }
    if (d->err) return PD_ERR_CORRUPT;
  }
  int lm = cu_luma_mode(cu, x0, y0);
  int n = 1 << log2;
  intra_pred(d, 0, x0, y0, log2, lm);
  int ccp = d->p->ccp && d->cat == 3 && cbf_l &&
            cu_chroma_icpm(cu, x0, y0) == 4;
  if (cbf_l) {
    residual(d, log2, 0, lm);
    add_res(d->pl[0] + (size_t)y0 * d->pw[0] + x0, d->pw[0], d->res, n,
            (1 << s->bdy) - 1);
    if (ccp) memcpy(d->resy, d->res, sizeof(int32_t) * (size_t)(n * n));
  }
  mark_edges(d, x0, y0, n);
  if (d->cat) {
    if (!chroma4) {
      int log2c = d->cat == 3 ? log2 : log2 - 1;
      chroma_tu(d, cu, x0, y0, log2c, cbf_cb, cbf_cr, ccp);
    } else if (blk == 3) {
      chroma_tu(d, cu, xb, yb, 2, pcb, pcr, 0);
    }
  }
  return d->err ? PD_ERR_CORRUPT : PD_OK;
}

static const uint8_t mode422[35] = {0,  1,  2,  2,  2,  2,  3,  5,  7,
                                    8,  10, 12, 13, 15, 17, 18, 19, 20,
                                    21, 22, 23, 23, 24, 24, 25, 25, 26,
                                    27, 27, 28, 28, 29, 29, 30, 31};

static int read_pcm(hdec *d, int x0, int y0, int log2) {
  const sps_t *s = d->s;
  size_t pos = cabac_pos(&d->cab);
  const uint8_t *base = d->cab.start;
  size_t avail_bytes = (size_t)(d->cab.end - base);
  int n = 1 << log2;
  size_t bits = (size_t)n * n * s->pcm_bdy;
  int ncw = 0, nch = 0;
  if (d->cat) {
    ncw = n >> d->shw;
    nch = n >> d->shh;
    bits += (size_t)2 * ncw * nch * s->pcm_bdc;
  }
  size_t bytes = (bits + 7) >> 3;
  if (pos > avail_bytes || bytes > avail_bytes - pos) return PD_ERR_CORRUPT;
  bitrd b = {base + pos, bytes, 0, 0};
  uint16_t *pl = d->pl[0];
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      pl[(size_t)(y0 + y) * d->pw[0] + x0 + x] =
          (uint16_t)(rbn(&b, s->pcm_bdy) << (s->bdy - s->pcm_bdy));
  for (int c = 1; c <= 2 && d->cat; c++) {
    int xc = x0 >> d->shw, yc = y0 >> d->shh;
    for (int y = 0; y < nch; y++)
      for (int x = 0; x < ncw; x++)
        d->pl[c][(size_t)(yc + y) * d->pw[c] + xc + x] =
            (uint16_t)(rbn(&b, s->pcm_bdc) << (s->bdc - s->pcm_bdc));
  }
  cabac_start(&d->cab, base + pos + bytes, d->cab.end);
  return PD_OK;
}

static int coding_unit(hdec *d, int x0, int y0, int log2) {
  cabac_t *cb = &d->cab;
  const sps_t *s = d->s;
  cu_t cu;
  memset(&cu, 0, sizeof(cu));
  cu.x0 = x0;
  cu.y0 = y0;
  cu.log2 = log2;
  int n = 1 << log2;

  int qm = (1 << d->log2_qg) - 1;
  if ((x0 & qm) == 0 && (y0 & qm) == 0) {
    /* first CU of a quantization group (8.6.1) */
    int prev = d->first_qg ? d->cur->qp : d->last_qpy;
    d->first_qg = 0;
    int ctbm = d->ctbsz - 1;
    int qa = (x0 & ctbm) ? d->qpm[(size_t)(y0 >> 2) * d->w4 + ((x0 - 1) >> 2)]
                         : prev;
    int qb = (y0 & ctbm) ? d->qpm[(size_t)((y0 - 1) >> 2) * d->w4 + (x0 >> 2)]
                         : prev;
    d->qpy_pred = (qa + qb + 1) >> 1;
  }
  set_qpy(d);

  d->bypass = 0;
  if (d->p->bypass_enabled) d->bypass = dec_bin(cb, &d->ctx[C_BYPASS]);
  int nxn = 0;
  if (log2 == s->log2_min_cb) nxn = !dec_bin(cb, &d->ctx[C_PART]);
  cu.nxn = nxn;
  int pcm = 0;
  if (!nxn && s->pcm && log2 >= s->log2_min_pcm && log2 <= s->log2_max_pcm)
    pcm = dec_term(cb);
  if (pcm) {
    int e = read_pcm(d, x0, y0, log2);
    if (e) return e;
    set_map(d->ipm, d->w4, x0, y0, n, 1);
    if (s->pcm_lf_disabled) set_map(d->nof, d->w4, x0, y0, n, 1);
    mark_edges(d, x0, y0, n);
  } else {
    int np = nxn ? 4 : 1, pb = nxn ? n >> 1 : n;
    int prev[4], idx[4];
    for (int i = 0; i < np; i++) prev[i] = dec_bin(cb, &d->ctx[C_PREV_INTRA]);
    for (int i = 0; i < np; i++) {
      if (prev[i]) {
        idx[i] = dec_bypass(cb);
        if (idx[i]) idx[i] += dec_bypass(cb);
      } else {
        idx[i] = (int)dec_bypass_n(cb, 5);
      }
    }
    for (int i = 0; i < np; i++) {
      int xp = x0 + (i & 1) * pb, yp = y0 + (i >> 1) * pb;
      int ca = 1, cbm = 1;
      if (avail(d, xp, yp, xp - 1, yp))
        ca = d->ipm[(size_t)(yp >> 2) * d->w4 + ((xp - 1) >> 2)];
      if (avail(d, xp, yp, xp, yp - 1) &&
          yp - 1 >= ((yp >> d->log2ctb) << d->log2ctb))
        cbm = d->ipm[(size_t)((yp - 1) >> 2) * d->w4 + (xp >> 2)];
      int l[3];
      if (ca == cbm) {
        if (ca < 2) {
          l[0] = 0;
          l[1] = 1;
          l[2] = 26;
        } else {
          l[0] = ca;
          l[1] = 2 + ((ca + 29) % 32);
          l[2] = 2 + ((ca - 2 + 1) % 32);
        }
      } else {
        l[0] = ca;
        l[1] = cbm;
        if (ca != 0 && cbm != 0)
          l[2] = 0;
        else if (ca != 1 && cbm != 1)
          l[2] = 1;
        else
          l[2] = 26;
      }
      int mode;
      if (prev[i]) {
        mode = l[idx[i]];
      } else {
        int t;
        if (l[0] > l[1]) { t = l[0]; l[0] = l[1]; l[1] = t; }
        if (l[0] > l[2]) { t = l[0]; l[0] = l[2]; l[2] = t; }
        if (l[1] > l[2]) { t = l[1]; l[1] = l[2]; l[2] = t; }
        mode = idx[i];
        for (int k = 0; k < 3; k++)
          if (mode >= l[k]) mode++;
      }
      cu.luma_mode[i] = mode;
      set_map(d->ipm, d->w4, xp, yp, pb, (uint8_t)mode);
    }
    if (d->cat) {
      int nc = d->cat == 3 ? np : 1;
      for (int i = 0; i < nc; i++) {
        int icpm = 4;
        if (dec_bin(cb, &d->ctx[C_CHROMA_MODE]))
          icpm = (int)dec_bypass_n(cb, 2);
        int x = cu.luma_mode[i], m;
        if (icpm == 4) {
          m = x;
        } else {
          static const int cand[4] = {0, 26, 10, 1};
          m = cand[icpm];
          if (m == x) m = 34;
        }
        if (d->cat == 2) m = mode422[m];
        cu.chroma_mode[i] = m;
        cu.icpm[i] = icpm;
      }
    }
    if (d->err) return PD_ERR_CORRUPT;
    int e = transform_tree(d, &cu, x0, y0, x0, y0, log2, 0, 0, 0, 0);
    if (e) return e;
  }
  if (d->bypass) set_map(d->nof, d->w4, x0, y0, n, 1);
  /* QpY of the CU, for prediction and deblocking */
  set_map((uint8_t *)d->qpm, d->w4, x0, y0, n, (uint8_t)(int8_t)d->qpy);
  d->last_qpy = d->qpy;
  return PD_OK;
}

static int coding_quadtree(hdec *d, int x0, int y0, int log2, int depth) {
  const sps_t *s = d->s;
  int n = 1 << log2;
  int split;
  if (x0 + n <= d->W && y0 + n <= d->H && log2 > s->log2_min_cb) {
    int inc = 0;
    if (avail(d, x0, y0, x0 - 1, y0) &&
        d->ctd[(size_t)(y0 >> 2) * d->w4 + ((x0 - 1) >> 2)] > depth)
      inc++;
    if (avail(d, x0, y0, x0, y0 - 1) &&
        d->ctd[(size_t)((y0 - 1) >> 2) * d->w4 + (x0 >> 2)] > depth)
      inc++;
    split = dec_bin(&d->cab, &d->ctx[C_SPLIT_CU + inc]);
  } else {
    split = log2 > s->log2_min_cb;
  }
  if (d->p->cuqpd_enabled && log2 >= d->log2_qg) {
    d->cuqpd_coded = 0;
    d->cuqpd_val = 0;
  }
  if (d->cur->cu_cqp && log2 >= d->log2ctb - d->p->cqp_depth)
    d->cqp_coded = 0;
  if (split) {
    int h = n >> 1;
    for (int i = 0; i < 4; i++) {
      int x = x0 + (i & 1) * h, y = y0 + (i >> 1) * h;
      if (x < d->W && y < d->H) {
        int e = coding_quadtree(d, x, y, log2 - 1, depth + 1);
        if (e) return e;
      }
    }
    return PD_OK;
  }
  set_map(d->ctd, d->w4, x0, y0, n, (uint8_t)depth);
  return coding_unit(d, x0, y0, log2);
}

static void parse_sao(hdec *d, int rx, int ry) {
  cabac_t *cb = &d->cab;
  sao_t *sp = &d->sao[d->ctb_rs];
  const shdr_t *sh = d->cur;
  int ml = 0, mu = 0;
  if (rx > 0) {
    int l = d->ctb_rs - 1;
    if (d->ctb_saddr[l] == sh->slice_addr &&
        d->tileid[d->ctb_ts] == d->tileid[d->rs2ts[l]])
      ml = dec_bin(cb, &d->ctx[C_SAO_MERGE]);
  }
  if (ry > 0 && !ml) {
    int u = d->ctb_rs - d->ctbw;
    if (d->ctb_saddr[u] == sh->slice_addr &&
        d->tileid[d->ctb_ts] == d->tileid[d->rs2ts[u]])
      mu = dec_bin(cb, &d->ctx[C_SAO_MERGE]);
  }
  if (ml) {
    *sp = d->sao[d->ctb_rs - 1];
    return;
  }
  if (mu) {
    *sp = d->sao[d->ctb_rs - d->ctbw];
    return;
  }
  memset(sp, 0, sizeof(*sp));
  int nc = d->cat ? 3 : 1;
  for (int c = 0; c < nc; c++) {
    if (!(c == 0 ? sh->sao_y : sh->sao_c)) continue;
    if (c == 2) {
      sp->type[2] = sp->type[1];
      sp->eo[2] = sp->eo[1];
    } else {
      int t = 0;
      if (dec_bin(cb, &d->ctx[C_SAO_TYPE])) t = dec_bypass(cb) ? 2 : 1;
      sp->type[c] = (int8_t)t;
    }
    if (!sp->type[c]) continue;
    int bd = c ? d->s->bdc : d->s->bdy;
    int cmax = (1 << ((bd < 10 ? bd : 10) - 5)) - 1;
    int scale = c ? d->p->sao_scale_c : d->p->sao_scale_y;
    int abs[4];
    for (int i = 0; i < 4; i++) {
      int v = 0;
      while (v < cmax && dec_bypass(cb)) v++;
      abs[i] = v;
    }
    if (sp->type[c] == 1) {
      for (int i = 0; i < 4; i++)
        if (abs[i] && dec_bypass(cb)) abs[i] = -abs[i];
      sp->band[c] = (int8_t)dec_bypass_n(cb, 5);
      for (int i = 0; i < 4; i++)
        sp->off[c][i] = (int16_t)(abs[i] * (1 << scale));
    } else {
      sp->off[c][0] = (int16_t)(abs[0] << scale);
      sp->off[c][1] = (int16_t)(abs[1] << scale);
      sp->off[c][2] = (int16_t)(-(abs[2] << scale));
      sp->off[c][3] = (int16_t)(-(abs[3] << scale));
      if (c == 0) sp->eo[0] = (int8_t)dec_bypass_n(cb, 2);
      if (c == 1) sp->eo[1] = (int8_t)dec_bypass_n(cb, 2);
    }
  }
}

typedef struct {
  const uint8_t *raw;
  size_t raw_n;
  uint8_t *rbsp;
  size_t n;
  size_t *epb; /* raw offsets of removed emulation prevention bytes */
  size_t nepb;
} nalbuf;

static int nal_unescape(const uint8_t *p, size_t n, nalbuf *o) {
  o->raw = p;
  o->raw_n = n;
  o->rbsp = (uint8_t *)malloc(n ? n : 1);
  o->epb = (size_t *)malloc(sizeof(size_t) * (n / 3 + 1));
  o->n = o->nepb = 0;
  if (!o->rbsp || !o->epb) return PD_ERR_NOMEM;
  int zeros = 0;
  for (size_t i = 0; i < n; i++) {
    if (zeros >= 2 && p[i] == 3) {
      o->epb[o->nepb++] = i;
      zeros = 0;
      continue;
    }
    o->rbsp[o->n++] = p[i];
    zeros = p[i] == 0 ? zeros + 1 : 0;
  }
  return PD_OK;
}

static void nal_free(nalbuf *o) {
  free(o->rbsp);
  free(o->epb);
}

static size_t rbsp_to_raw(const nalbuf *o, size_t r) {
  size_t raw = r;
  for (size_t i = 0; i < o->nepb && o->epb[i] <= raw; i++) raw++;
  return raw;
}

static size_t raw_to_rbsp(const nalbuf *o, size_t raw) {
  size_t k = 0;
  while (k < o->nepb && o->epb[k] < raw) k++;
  return raw - k;
}

static int wpp_row_start(const hdec *d, int rs) {
  int ts = d->rs2ts[rs];
  return rs % d->ctbw == 0 || d->tileid[ts] != d->tileid[d->rs2ts[rs - 1]];
}

static int tile_start(const hdec *d, int ts) {
  return ts == 0 || d->tileid[ts] != d->tileid[ts - 1];
}

static void wpp_sync(hdec *d, int rs) {
  int x0 = (rs % d->ctbw) << d->log2ctb, y0 = (rs / d->ctbw) << d->log2ctb;
  if (avail(d, x0, y0, x0 + d->ctbsz, y0 - d->ctbsz))
    memcpy(d->ctx, d->wpp_ctx, NSTATE);
  else
    ctx_init(d->ctx, d->cur->qp);
}

static int decode_slice(hdec *d, int nut, nalbuf *nb) {
  bitrd b = {nb->rbsp, nb->n, 16, 0};
  int first = (int)rb1(&b);
  if (nut >= 16 && nut <= 23) rb1(&b);
  uint32_t ppsid = rue(&b);
  if (ppsid > 63 || !d->pps[ppsid].valid || b.err) return PD_ERR_CORRUPT;
  if (!d->started) {
    if (!first) return PD_ERR_CORRUPT;
    d->pact = d->pps[ppsid];
    d->p = &d->pact;
    d->pps_id = (int)ppsid;
    if (!d->sps[d->p->sps_id].valid) return PD_ERR_CORRUPT;
    d->sact = d->sps[d->p->sps_id];
    d->s = &d->sact;
    int e = setup_pic(d);
    if (e) return e;
    d->started = 1;
  } else if ((int)ppsid != d->pps_id) {
    return PD_ERR_CORRUPT;
  }
  const sps_t *s = d->s;
  const pps_t *p = d->p;
  shdr_t h;
  memset(&h, 0, sizeof(h));
  if (!first) {
    if (p->dep_slices) h.dependent = (int)rb1(&b);
    uint32_t a = rbn(&b, ceil_log2((uint32_t)d->nctb));
    if (a >= (uint32_t)d->nctb) return PD_ERR_CORRUPT;
    h.addr = (int)a;
  }
  if (h.dependent) {
    if (!d->nsh) return PD_ERR_CORRUPT;
    shdr_t prev = d->sh[d->nsh - 1];
    prev.dependent = 1;
    prev.addr = h.addr;
    h = prev;
  } else {
    h.slice_addr = h.addr;
    rbskip(&b, (size_t)p->extra_bits);
    uint32_t t = rue(&b);
    if (t != 2) return PD_ERR_UNSUPPORTED;
    h.type = 2;
    if (p->output_flag) rb1(&b);
    if (nut != 19 && nut != 20) {
      rbskip(&b, (size_t)s->log2_poc);
      if (!rb1(&b)) {
        strps_t tmp[65];
        memcpy(tmp, s->rps, sizeof(strps_t) * (size_t)s->num_strps);
        int e = parse_strps(&b, tmp, s->num_strps, s->num_strps);
        if (e) return e;
      } else if (s->num_strps > 1) {
        rbskip(&b, (size_t)ceil_log2((uint32_t)s->num_strps));
      }
      if (s->lt_present) {
        uint32_t nlsps = 0, nlp;
        if (s->num_lt_sps > 0) nlsps = rue(&b);
        nlp = rue(&b);
        if (nlsps > (uint32_t)s->num_lt_sps || nlp > 32) return PD_ERR_CORRUPT;
        for (uint32_t i = 0; i < nlsps + nlp; i++) {
          if (i < nlsps) {
            if (s->num_lt_sps > 1)
              rbskip(&b, (size_t)ceil_log2((uint32_t)s->num_lt_sps));
          } else {
            rbskip(&b, (size_t)s->log2_poc);
            rb1(&b);
          }
          if (rb1(&b)) rue(&b);
        }
      }
      if (s->tmvp) rb1(&b);
    }
    if (s->sao) {
      h.sao_y = (int)rb1(&b);
      if (s->cat) h.sao_c = (int)rb1(&b);
    }
    int qd = rse(&b);
    h.qp = p->init_qp + qd;
    if (h.qp < -d->qp_bd_y || h.qp > 51) return PD_ERR_CORRUPT;
    if (p->slice_chroma_off) {
      h.cb_off = rse(&b);
      h.cr_off = rse(&b);
      if (h.cb_off < -12 || h.cb_off > 12 || h.cr_off < -12 || h.cr_off > 12)
        return PD_ERR_CORRUPT;
    }
    if (p->cqp_list) h.cu_cqp = (int)rb1(&b);
    int override = 0;
    if (p->dbk_override) override = (int)rb1(&b);
    h.dbk_disabled = p->dbk_disabled;
    h.beta = p->beta;
    h.tc = p->tc;
    if (override) {
      h.dbk_disabled = (int)rb1(&b);
      if (!h.dbk_disabled) {
        h.beta = rse(&b);
        h.tc = rse(&b);
        if (h.beta < -6 || h.beta > 6 || h.tc < -6 || h.tc > 6)
          return PD_ERR_CORRUPT;
      }
    }
    h.lf_slices = p->lf_slices;
    if (p->lf_slices && (h.sao_y || h.sao_c || !h.dbk_disabled))
      h.lf_slices = (int)rb1(&b);
  }
  size_t *entry = NULL;
  uint32_t nentry = 0;
  if (p->tiles || p->wpp) {
    nentry = rue(&b);
    if (nentry > (uint32_t)d->nctb) return PD_ERR_CORRUPT;
    if (nentry) {
      uint32_t len = rue(&b) + 1;
      if (len > 32) return PD_ERR_CORRUPT;
      entry = (size_t *)malloc(sizeof(size_t) * (nentry + 1));
      if (!entry) return PD_ERR_NOMEM;
      entry[0] = 0;
      for (uint32_t i = 0; i < nentry; i++)
        entry[i + 1] = entry[i] + rbn(&b, (int)len) + 1;
    }
  }
  if (p->hdr_ext) {
    uint32_t len = rue(&b);
    if (len > 256) {
      free(entry);
      return PD_ERR_CORRUPT;
    }
    rbskip(&b, (size_t)len * 8);
  }
  if (rb1(&b) != 1) b.err = 1;
  while (b.pos & 7) rb1(&b);
  if (b.err) {
    free(entry);
    return PD_ERR_CORRUPT;
  }
  size_t data_off = b.pos >> 3;
  /* entry points count emulation prevention bytes; map them */
  if (entry) {
    size_t raw0 = rbsp_to_raw(nb, data_off);
    for (uint32_t i = 0; i <= nentry; i++)
      entry[i] = raw_to_rbsp(nb, raw0 + entry[i]) - data_off;
  }
  if (d->nsh == d->capsh) {
    int nc = d->capsh ? d->capsh * 2 : 8;
    shdr_t *ns = (shdr_t *)realloc(d->sh, sizeof(shdr_t) * (size_t)nc);
    if (!ns) {
      free(entry);
      return PD_ERR_NOMEM;
    }
    d->sh = ns;
    d->capsh = nc;
  }
  d->sh[d->nsh] = h;
  d->cur_sh = d->nsh++;
  d->cur = &d->sh[d->cur_sh];
  if (!h.dbk_disabled) d->any_dbk = 1;
  if (h.sao_y || h.sao_c) d->any_sao = 1;
  d->log2_qg = d->log2ctb - p->diff_cuqpd_depth;

  const uint8_t *data = nb->rbsp + data_off, *end = nb->rbsp + nb->n;
  int rs = h.addr, ts = d->rs2ts[rs];
  if (d->ctb_saddr[rs] >= 0) {
    free(entry);
    return PD_ERR_CORRUPT;
  }
  cabac_start(&d->cab, data, end);
  if (tile_start(d, ts)) {
    ctx_init(d->ctx, h.qp);
  } else if (p->wpp && wpp_row_start(d, rs)) {
    d->ctb_saddr[rs] = h.slice_addr;
    wpp_sync(d, rs);
    d->ctb_saddr[rs] = -1;
  } else if (h.dependent) {
    memcpy(d->ctx, d->ds_ctx, NSTATE);
  } else {
    ctx_init(d->ctx, h.qp);
  }
  if (!h.dependent || tile_start(d, ts) || (p->wpp && wpp_row_start(d, rs)))
    d->first_qg = 1;
  if (!h.dependent) d->cqp_cb = d->cqp_cr = 0;
  uint32_t sub = 0;
  int ret = PD_OK;
  for (;;) {
    d->ctb_rs = rs;
    d->ctb_ts = ts;
    d->ctb_sh[rs] = d->cur_sh;
    d->ctb_saddr[rs] = h.slice_addr;
    int rx = rs % d->ctbw, ry = rs / d->ctbw;
    if (h.sao_y || h.sao_c) parse_sao(d, rx, ry);
    ret = coding_quadtree(d, rx << d->log2ctb, ry << d->log2ctb, d->log2ctb, 0);
    if (ret) break;
    if (d->err) {
      ret = PD_ERR_CORRUPT;
      break;
    }
    int eos = dec_term(&d->cab);
    if (p->wpp) {
      int tx = 0;
      for (int i = 0; i < p->ncols; i++)
        if (rx >= d->colbd[i]) tx = d->colbd[i];
      if (rx - tx == 1) memcpy(d->wpp_ctx, d->ctx, NSTATE);
    }
    if (eos) {
      if (p->dep_slices) memcpy(d->ds_ctx, d->ctx, NSTATE);
      break;
    }
    ts++;
    if (ts >= d->nctb) {
      ret = PD_ERR_CORRUPT;
      break;
    }
    rs = d->ts2rs[ts];
    if (d->ctb_saddr[rs] >= 0) {
      ret = PD_ERR_CORRUPT;
      break;
    }
    int nt = p->tiles && tile_start(d, ts);
    int nw = p->wpp && wpp_row_start(d, rs);
    if (nt || nw) {
      dec_term(&d->cab);
      sub++;
      size_t pos;
      if (entry && sub <= nentry)
        pos = entry[sub];
      else
        pos = (size_t)(d->cab.start - data) + cabac_pos(&d->cab);
      if (pos > (size_t)(end - data)) {
        ret = PD_ERR_CORRUPT;
        break;
      }
      cabac_start(&d->cab, data + pos, end);
      d->first_qg = 1;
      if (nt) {
        ctx_init(d->ctx, h.qp);
      } else {
        d->ctb_saddr[rs] = h.slice_addr;
        wpp_sync(d, rs);
      }
    }
  }
  free(entry);
  return ret;
}

static const uint8_t beta_tab[52] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  6,  7,
    8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22, 24, 26, 28, 30, 32,
    34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64};
static const uint8_t tc_tab[54] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,  4,
    4, 4, 5, 5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22, 24};

PD_INLINE int iabs(int v) { return v < 0 ? -v : v; }
PD_INLINE int clip3(int lo, int hi, int v) {
  return v < lo ? lo : v > hi ? hi : v;
}

/* p[-k*step] are P samples, p[k*step] Q; lines advance by lstep */
static void luma_edge(uint16_t *p, ptrdiff_t step, ptrdiff_t lstep, int beta,
                      int tc, int nofp, int nofq, int maxv) {
#define P(i, l) p[(l) * lstep - ((i) + 1) * step]
#define Q(i, l) p[(l) * lstep + (i) * step]
  int dp0 = iabs(P(2, 0) - 2 * P(1, 0) + P(0, 0));
  int dp3 = iabs(P(2, 3) - 2 * P(1, 3) + P(0, 3));
  int dq0 = iabs(Q(2, 0) - 2 * Q(1, 0) + Q(0, 0));
  int dq3 = iabs(Q(2, 3) - 2 * Q(1, 3) + Q(0, 3));
  int dpq0 = dp0 + dq0, dpq3 = dp3 + dq3;
  int dp = dp0 + dp3, dq = dq0 + dq3, dd = dpq0 + dpq3;
  if (dd >= beta) return;
  int s0 = 2 * dpq0 < (beta >> 2) &&
           iabs(P(3, 0) - P(0, 0)) + iabs(Q(0, 0) - Q(3, 0)) < (beta >> 3) &&
           iabs(P(0, 0) - Q(0, 0)) < ((5 * tc + 1) >> 1);
  int s3 = 2 * dpq3 < (beta >> 2) &&
           iabs(P(3, 3) - P(0, 3)) + iabs(Q(0, 3) - Q(3, 3)) < (beta >> 3) &&
           iabs(P(0, 3) - Q(0, 3)) < ((5 * tc + 1) >> 1);
  int dep = dp < ((beta + (beta >> 1)) >> 3);
  int deq = dq < ((beta + (beta >> 1)) >> 3);
  for (int l = 0; l < 4; l++) {
    int p0 = P(0, l), p1 = P(1, l), p2 = P(2, l), p3 = P(3, l);
    int q0 = Q(0, l), q1 = Q(1, l), q2 = Q(2, l), q3 = Q(3, l);
    if (s0 && s3) {
      int t2 = 2 * tc;
      if (!nofp) {
        int v0 = (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3;
        P(0, l) = (uint16_t)clip3(p0 - t2, p0 + t2, v0);
        int v1 = (p2 + p1 + p0 + q0 + 2) >> 2;
        P(1, l) = (uint16_t)clip3(p1 - t2, p1 + t2, v1);
        P(2, l) = (uint16_t)clip3(p2 - t2, p2 + t2,
                                  (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
      }
      if (!nofq) {
        int v0 = (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3;
        Q(0, l) = (uint16_t)clip3(q0 - t2, q0 + t2, v0);
        int v1 = (p0 + q0 + q1 + q2 + 2) >> 2;
        Q(1, l) = (uint16_t)clip3(q1 - t2, q1 + t2, v1);
        Q(2, l) = (uint16_t)clip3(q2 - t2, q2 + t2,
                                  (p0 + q0 + q1 + 3 * q2 + 2 * q3 + 4) >> 3);
      }
    } else {
      int delta = (9 * (q0 - p0) - 3 * (q1 - p1) + 8) >> 4;
      if (iabs(delta) >= tc * 10) continue;
      delta = clip3(-tc, tc, delta);
      if (!nofp) {
        P(0, l) = (uint16_t)clip3(0, maxv, p0 + delta);
        if (dep) {
          int dpv = clip3(-(tc >> 1), tc >> 1,
                          (((p2 + p0 + 1) >> 1) - p1 + delta) >> 1);
          P(1, l) = (uint16_t)clip3(0, maxv, p1 + dpv);
        }
      }
      if (!nofq) {
        Q(0, l) = (uint16_t)clip3(0, maxv, q0 - delta);
        if (deq) {
          int dqv = clip3(-(tc >> 1), tc >> 1,
                          (((q2 + q0 + 1) >> 1) - q1 - delta) >> 1);
          Q(1, l) = (uint16_t)clip3(0, maxv, q1 + dqv);
        }
      }
    }
  }
#undef P
#undef Q
}

static void chroma_edge(uint16_t *p, ptrdiff_t step, ptrdiff_t lstep, int nl,
                        int tc, int nofp, int nofq, int maxv) {
  for (int l = 0; l < nl; l++) {
    uint16_t *s = p + l * lstep;
    int p0 = s[-step], p1 = s[-2 * step], q0 = s[0], q1 = s[step];
    int delta = clip3(-tc, tc, ((((q0 - p0) * 4) + p1 - q1 + 4) >> 3));
    if (!nofp) s[-step] = (uint16_t)clip3(0, maxv, p0 + delta);
    if (!nofq) s[0] = (uint16_t)clip3(0, maxv, q0 - delta);
  }
}

static const shdr_t *slice_at(const hdec *d, int x, int y) {
  int ctb = (y >> d->log2ctb) * d->ctbw + (x >> d->log2ctb);
  int i = d->ctb_sh[ctb];
  return i >= 0 ? &d->sh[i] : NULL;
}

static void deblock_dir(hdec *d, int vert) {
  const uint8_t *bs = vert ? d->bsv : d->bsh;
  int maxy = (1 << d->s->bdy) - 1;
  int w4 = d->w4;
  for (int by = 0; by < d->h4; by++) {
    for (int bx = 0; bx < w4; bx++) {
      if (bs[(size_t)by * w4 + bx] != 2) continue;
      int x = bx * 4, y = by * 4;
      int pbx = vert ? bx - 1 : bx, pby = vert ? by : by - 1;
      int qq = d->qpm[(size_t)by * w4 + bx];
      int qp = d->qpm[(size_t)pby * w4 + pbx];
      const shdr_t *sh = slice_at(d, x, y);
      if (!sh) continue;
      int qpl = (qq + qp + 1) >> 1;
      int bq = clip3(0, 51, qpl + sh->beta * 2);
      int tq = clip3(0, 53, qpl + 2 + sh->tc * 2);
      int beta = beta_tab[bq] * (1 << (d->s->bdy - 8));
      int tc = tc_tab[tq] * (1 << (d->s->bdy - 8));
      if (!tc && !beta) continue;
      uint16_t *pp = d->pl[0] + (size_t)y * d->pw[0] + x;
      ptrdiff_t st = d->pw[0];
      luma_edge(pp, vert ? 1 : st, vert ? st : 1, beta, tc,
                d->nof[(size_t)pby * w4 + pbx], d->nof[(size_t)by * w4 + bx],
                maxy);
    }
  }
  if (!d->cat) return;
  int maxc = (1 << d->s->bdc) - 1;
  int sx = d->shw, sy = d->shh;
  for (int c = 1; c <= 2; c++) {
    int cw = d->pw[c], chh = d->ph[c];
    int off = c == 1 ? d->p->cb_off : d->p->cr_off;
    for (int yc = 0; yc < chh; yc += vert ? 4 : 8) {
      for (int xc = 0; xc < cw; xc += vert ? 8 : 4) {
        if (vert ? xc == 0 : yc == 0) continue;
        int xl = xc << sx, yl = yc << sy;
        int bx = xl >> 2, by = yl >> 2;
        if (bs[(size_t)by * w4 + bx] != 2) continue;
        int pbx = vert ? ((xl - 1) >> 2) : bx;
        int pby = vert ? by : ((yl - 1) >> 2);
        int qq = d->qpm[(size_t)by * w4 + bx];
        int qp = d->qpm[(size_t)pby * w4 + pbx];
        const shdr_t *sh = slice_at(d, xl, yl);
        if (!sh) continue;
        int qpi = ((qq + qp + 1) >> 1) + off;
        int qpc = d->cat == 1 ? chroma_qp_tab(qpi) : (qpi < 51 ? qpi : 51);
        int tq = clip3(0, 53, qpc + 2 + sh->tc * 2);
        int tc = tc_tab[tq] * (1 << (d->s->bdc - 8));
        if (!tc) continue;
        uint16_t *pp = d->pl[c] + (size_t)yc * cw + xc;
        int nl = 4;
        if (vert && yc + nl > chh) nl = chh - yc;
        if (!vert && xc + nl > cw) nl = cw - xc;
        chroma_edge(pp, vert ? 1 : cw, vert ? cw : 1, nl, tc,
                    d->nof[(size_t)pby * w4 + pbx],
                    d->nof[(size_t)by * w4 + bx], maxc);
      }
    }
  }
}

static int sao_apply(hdec *d) {
  uint16_t *src[3] = {NULL, NULL, NULL};
  int ret = PD_OK;
  for (int c = 0; c < d->ncomp; c++) {
    size_t n = (size_t)d->pw[c] * d->ph[c];
    src[c] = (uint16_t *)malloc(n * 2);
    if (!src[c]) {
      ret = PD_ERR_NOMEM;
      goto done;
    }
    memcpy(src[c], d->pl[c], n * 2);
  }
  static const int8_t hp[4][2] = {{-1, 1}, {0, 0}, {-1, 1}, {1, -1}};
  static const int8_t vp[4][2] = {{0, 0}, {-1, 1}, {-1, 1}, {-1, 1}};
  for (int rs = 0; rs < d->nctb; rs++) {
    const sao_t *sp = &d->sao[rs];
    if (d->ctb_sh[rs] < 0) continue;
    const shdr_t *sh = &d->sh[d->ctb_sh[rs]];
    int cx = rs % d->ctbw, cy = rs / d->ctbw;
    /* which neighbouring CTBs may be read */
    int ok[3][3];
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        int nx = cx + dx, ny = cy + dy, v = 1;
        if (nx < 0 || ny < 0 || nx >= d->ctbw || ny >= d->ctbh) {
          v = 0;
        } else {
          int nr = ny * d->ctbw + nx;
          if (d->ctb_sh[nr] < 0) {
            v = 0;
          } else {
            if (d->ctb_saddr[nr] != d->ctb_saddr[rs]) {
              if (d->rs2ts[nr] < d->rs2ts[rs])
                v = sh->lf_slices;
              else
                v = d->sh[d->ctb_sh[nr]].lf_slices;
            }
            if (!d->p->lf_tiles &&
                d->tileid[d->rs2ts[nr]] != d->tileid[d->rs2ts[rs]])
              v = 0;
          }
        }
        ok[dy + 1][dx + 1] = v;
      }
    for (int c = 0; c < d->ncomp; c++) {
      int type = sp->type[c];
      if (!type) continue;
      int sx = c ? d->shw : 0, sy = c ? d->shh : 0;
      int csz_w = d->ctbsz >> sx, csz_h = d->ctbsz >> sy;
      int x0 = cx * csz_w, y0 = cy * csz_h;
      int x1 = x0 + csz_w, y1 = y0 + csz_h;
      if (x1 > d->pw[c]) x1 = d->pw[c];
      if (y1 > d->ph[c]) y1 = d->ph[c];
      int bd = c ? d->s->bdc : d->s->bdy, maxv = (1 << bd) - 1;
      const uint16_t *s = src[c];
      uint16_t *o = d->pl[c];
      int w = d->pw[c];
      if (type == 1) {
        int table[32] = {0};
        for (int k = 0; k < 4; k++) table[(k + sp->band[c]) & 31] = k + 1;
        int shift = bd - 5;
        for (int y = y0; y < y1; y++)
          for (int x = x0; x < x1; x++) {
            if (d->nof[(size_t)((y << sy) >> 2) * d->w4 + ((x << sx) >> 2)])
              continue;
            int v = s[(size_t)y * w + x];
            int bi = table[v >> shift];
            if (bi)
              o[(size_t)y * w + x] =
                  (uint16_t)clip3(0, maxv, v + sp->off[c][bi - 1]);
          }
      } else {
        int eo = sp->eo[c];
        int ax = hp[eo][0], ay = vp[eo][0], bx = hp[eo][1], by = vp[eo][1];
        for (int y = y0; y < y1; y++) {
          for (int x = x0; x < x1; x++) {
            if (d->nof[(size_t)((y << sy) >> 2) * d->w4 + ((x << sx) >> 2)])
              continue;
            int xa = x + ax, ya = y + ay, xb = x + bx, yb = y + by;
            if (xa < 0 || ya < 0 || xa >= d->pw[c] || ya >= d->ph[c]) continue;
            if (xb < 0 || yb < 0 || xb >= d->pw[c] || yb >= d->ph[c]) continue;
            int ra = (ya < y0 ? 0 : ya >= y0 + csz_h ? 2 : 1);
            int ca = (xa < x0 ? 0 : xa >= x0 + csz_w ? 2 : 1);
            int rb = (yb < y0 ? 0 : yb >= y0 + csz_h ? 2 : 1);
            int cb2 = (xb < x0 ? 0 : xb >= x0 + csz_w ? 2 : 1);
            if (!ok[ra][ca] || !ok[rb][cb2]) continue;
            int v = s[(size_t)y * w + x];
            int va = s[(size_t)ya * w + xa], vb = s[(size_t)yb * w + xb];
            int e = 2 + (v > va) - (v < va) + (v > vb) - (v < vb);
            if (e == 2) continue;
            int idx = e < 2 ? e + 1 : e;
            o[(size_t)y * w + x] =
                (uint16_t)clip3(0, maxv, v + sp->off[c][idx - 1]);
          }
        }
      }
    }
  }
done:
  for (int c = 0; c < 3; c++) free(src[c]);
  return ret;
}

static int finish_pic(hdec *d, hevc_picture *out) {
  for (int i = 0; i < d->nctb; i++)
    if (d->ctb_sh[i] < 0) return PD_ERR_CORRUPT;
  if (d->any_dbk) {
    deblock_dir(d, 1);
    deblock_dir(d, 0);
  }
  if (d->any_sao) {
    int e = sao_apply(d);
    if (e) return e;
  }
  const sps_t *s = d->s;
  memset(out, 0, sizeof(*out));
  out->width = s->width - s->conf[0] - s->conf[1];
  out->height = s->height - s->conf[2] - s->conf[3];
  out->chroma_format = s->cat;
  out->bit_depth = s->bdy;
  out->bit_depth_chroma = s->bdc;
  for (int c = 0; c < d->ncomp; c++) {
    int sx = c ? d->shw : 0, sy = c ? d->shh : 0;
    out->stride[c] = (size_t)d->pw[c];
    out->plane[c] = d->pl[c] + (size_t)(s->conf[2] >> sy) * d->pw[c] +
                    (s->conf[0] >> sx);
  }
  if (s->cat) {
    out->cwidth = out->width >> d->shw;
    out->cheight = out->height >> d->shh;
  }
  out->coded_width = s->width;
  out->coded_height = s->height;
  out->crop_left = s->conf[0];
  out->crop_top = s->conf[2];
  out->vui_colour = s->vui_colour;
  out->primaries = s->primaries;
  out->transfer = s->transfer;
  out->matrix = s->matrix;
  out->vui_range = s->vui_range;
  out->full_range = s->full_range;
  return PD_OK;
}

int pd_hevc_decode(const hevc_nal *nals, int count, hevc_picture *out) {
  memset(out, 0, sizeof(*out));
  hdec *d = (hdec *)calloc(1, sizeof(hdec));
  if (!d) return PD_ERR_NOMEM;
  init_tables(d);
  int ret = PD_OK;
  for (int i = 0; i < count && ret == PD_OK; i++) {
    const uint8_t *p = nals[i].p;
    size_t n = nals[i].n;
    if (n < 2 || (p[0] & 0x80)) {
      ret = PD_ERR_CORRUPT;
      break;
    }
    int nut = (p[0] >> 1) & 63, layer = ((p[0] & 1) << 5) | (p[1] >> 3);
    if (layer) continue;
    if (nut > 21 && nut != 33 && nut != 34) continue;
    if (nut >= 10 && nut <= 15) continue;
    nalbuf nb;
    ret = nal_unescape(p, n, &nb);
    if (ret == PD_OK) {
      if (nut == 33) {
        bitrd b = {nb.rbsp, nb.n, 16, 0};
        ret = parse_sps(d, &b);
      } else if (nut == 34) {
        bitrd b = {nb.rbsp, nb.n, 16, 0};
        ret = parse_pps(d, &b);
      } else {
        if (nb.n < 3) {
          ret = PD_ERR_CORRUPT;
        } else if (d->started && (nb.rbsp[2] & 0x80)) {
          nal_free(&nb);
          break;
        } else {
          ret = decode_slice(d, nut, &nb);
        }
      }
    }
    nal_free(&nb);
  }
  if (ret == PD_OK && !d->started) ret = PD_ERR_CORRUPT;
  if (ret == PD_OK) ret = finish_pic(d, out);
  if (ret == PD_OK) {
    void **keep = (void **)calloc(3, sizeof(void *));
    if (!keep) {
      ret = PD_ERR_NOMEM;
    } else {
      for (int c = 0; c < 3; c++) {
        keep[c] = d->pl[c];
        d->pl[c] = NULL;
      }
      out->priv = keep;
    }
  }
  free_pic(d);
  free(d);
  if (ret) memset(out, 0, sizeof(*out));
  return ret;
}

void pd_hevc_picture_free(hevc_picture *pic) {
  if (!pic) return;
  void **keep = (void **)pic->priv;
  if (keep) {
    for (int c = 0; c < 3; c++) free(keep[c]);
    free(keep);
  }
  memset(pic, 0, sizeof(*pic));
}

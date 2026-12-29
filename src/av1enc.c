#include "av1.h"
#include "av1_int.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum {
  BLOCK_16X16 = 6,
  BLOCK_32X32 = 9,
  H_PRED = 2,
  D45_PRED = 3,
  D135_PRED = 4,
  D113_PRED = 5,
  D157_PRED = 6,
  D203_PRED = 7,
  PAETH_PRED = 12,
  ADST_DCT = 1,
  DCT_ADST = 2,
  ADST_ADST = 3
};

#define JMAX ((int64_t)1 << 62)
#define NCAND 80

static uint16_t g_bits[32769]; /* -log2(p / 32768) in 1/256 bit */
static float g_adst4[16]; /* orthonormal basis, [x * 4 + k] */
static uint8_t g_fwd1[16], g_fwd2[16];
static uint16_t g_sgr_a2[256];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void init_nets(void);

static void enc_tables(void) {
  for (int p = 1; p <= 32768; p++)
    g_bits[p] = (uint16_t)(256.0 * (15.0 - pd_log2((double)p)) + 0.5);
  g_bits[0] = g_bits[1];
  for (int k = 0; k < 4; k++) {
    int32_t T[4] = {0, 0, 0, 0};
    T[k] = 1 << 16;
    tx1d(T, 1, 2, 40, 0, 0);
    for (int x = 0; x < 4; x++)
      g_adst4[x * 4 + k] = (float)(T[x] / (65536.0 * 1.4142135623730951));
  }
  init_nets();
  for (int i = 0; i < 7; i++)
    g_fwd1[Tx_Type_Intra_Inv_Set1[i]] = (uint8_t)i;
  for (int i = 0; i < 5; i++)
    g_fwd2[Tx_Type_Intra_Inv_Set2[i]] = (uint8_t)i;
  for (int z = 0; z < 256; z++)
    g_sgr_a2[z] = (uint16_t)(z >= 255 ? 256
                             : z == 0 ? 1
                                      : ((z << 8) + (z / 2)) / (z + 1));
}

static inline int symcost(const uint16_t *cdf, int s, int n) {
  int hi = s == n - 1 ? 32768 : cdf[s], lo = s ? cdf[s - 1] : 0;
  return g_bits[hi > lo ? hi - lo : 1];
}

static int64_t isqrt64(int64_t v) {
  if (v <= 0)
    return 0;
  int64_t r = 0, b = (int64_t)1 << 62;
  while (b > v)
    b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else {
      r >>= 1;
    }
    b >>= 2;
  }
  return r;
}

typedef struct {
  uint16_t *pre; /* output bytes before carry propagation */
  size_t n, cap;
  uint64_t low;
  uint32_t rng;
  int cnt, err;
} ecw_t;

static void ecw_init(ecw_t *e) {
  memset(e, 0, sizeof(*e));
  e->rng = 0x8000;
  e->cnt = -9;
}

static void ecw_push(ecw_t *e, uint64_t v) {
  if (e->n == e->cap) {
    size_t cap = e->cap ? e->cap * 2 : 4096;
    uint16_t *p = (uint16_t *)realloc(e->pre, cap * sizeof(uint16_t));
    if (!p) {
      e->err = 1;
      return;
    }
    e->pre = p;
    e->cap = cap;
  }
  e->pre[e->n++] = (uint16_t)v;
}

static void ecw_norm(ecw_t *e, uint64_t low, uint32_t rng) {
  int d = 15 - flog2(rng), c = e->cnt, s = c + d;
  if (s >= 0) {
    c += 16;
    uint64_t m = ((uint64_t)1 << c) - 1;
    if (s >= 8) {
      ecw_push(e, low >> c);
      low &= m;
      c -= 8;
      m >>= 8;
    }
    ecw_push(e, low >> c);
    s = c + d - 24;
    low &= m;
  }
  e->low = low << d;
  e->rng = rng << d;
  e->cnt = s;
}

static void ecw_put(ecw_t *e, int s, const uint16_t *cdf, int n) {
  uint32_t r = e->rng, u, v;
  u = s ? ((r >> 8) * ((uint32_t)(32768 - cdf[s - 1]) >> 6) >> 1) +
              4 * (uint32_t)(n - s)
        : r;
  v = s < n - 1 ? ((r >> 8) * ((uint32_t)(32768 - cdf[s]) >> 6) >> 1) +
                      4 * (uint32_t)(n - s - 1)
                : 0;
  ecw_norm(e, e->low + (r - u), u - v);
}

static void ecw_done(ecw_t *e, pd_buf *out) {
  uint64_t m = 0x3FFF, en = ((e->low + m) & ~m) | (m + 1);
  int c = e->cnt, s = c + 10;
  if (s > 0) {
    uint64_t nm = ((uint64_t)1 << (c + 16)) - 1;
    do {
      ecw_push(e, en >> (c + 16));
      en &= nm;
      s -= 8;
      c -= 8;
      nm >>= 8;
    } while (s > 0);
  }
  if (e->err || pd_buf_grow(out, e->n)) {
    e->err = 1;
    return;
  }
  uint8_t *o = out->p + out->n;
  uint32_t carry = 0;
  for (size_t i = e->n; i-- > 0;) {
    carry += e->pre[i];
    o[i] = (uint8_t)carry;
    carry >>= 8;
  }
  out->n += e->n;
}

typedef struct {
  pd_buf *b;
  uint32_t acc;
  int nb, err;
} bw_t;

static void bw_put(bw_t *w, uint32_t v, int n) {
  while (n-- > 0) {
    w->acc = w->acc << 1 | ((v >> n) & 1);
    if (++w->nb == 8) {
      if (pd_buf_u8(w->b, (uint8_t)w->acc))
        w->err = 1;
      w->acc = 0;
      w->nb = 0;
    }
  }
}

static void bw_align(bw_t *w) {
  if (w->nb)
    bw_put(w, 0, 8 - w->nb);
}

static void bw_trailing(bw_t *w) {
  bw_put(w, 1, 1);
  bw_align(w);
}

static int put_leb128(pd_buf *b, size_t v) {
  do {
    uint8_t c = v & 0x7f;
    v >>= 7;
    if (pd_buf_u8(b, (uint8_t)(c | (v ? 0x80 : 0))))
      return PD_ERR_NOMEM;
  } while (v);
  return PD_OK;
}

static int put_obu(pd_buf *out, int type, const pd_buf *pay) {
  if (pd_buf_u8(out, (uint8_t)(type << 3 | 2)) || put_leb128(out, pay->n) ||
      pd_buf_put(out, pay->p, pay->n))
    return PD_ERR_NOMEM;
  return PD_OK;
}

typedef struct {
  uint16_t skip[3][2];
  uint16_t ym[5][5][13];
  uint16_t ang[8][7];
  uint16_t uvc[13][14], uvn[13][13];
  uint16_t cfls[8], cfla[6][16];
  uint16_t fi[22][2], fim[5];
  uint16_t tx8[3][2], txd[3][3][3];
  uint16_t txb[5][13][2];
  uint16_t itx1[2][13][7], itx2[3][13][5];
  uint16_t eob[7][2][2][11];
  uint16_t eobx[5][2][9][2];
  uint16_t cbe[5][2][4][3];
  uint16_t cb[5][2][42][4];
  uint16_t br[4][2][21][13];
  uint16_t dcs[2][3][2];
} cost_t;

static void fill_costs(cost_t *k, const cdf_t *c) {
#define FILL(dst, src, n)                                                      \
  for (int s_ = 0; s_ < (n); s_++)                                             \
    (dst)[s_] = (uint16_t)symcost(src, s_, n);
  for (int i = 0; i < 3; i++)
    FILL(k->skip[i], c->skip[i], 2);
  for (int i = 0; i < 5; i++)
    for (int j = 0; j < 5; j++)
      FILL(k->ym[i][j], c->yf[i][j], 13);
  for (int i = 0; i < 8; i++)
    FILL(k->ang[i], c->ang[i], 7);
  for (int i = 0; i < 13; i++) {
    FILL(k->uvc[i], c->uvc[i], 14);
    FILL(k->uvn[i], c->uvn[i], 13);
  }
  FILL(k->cfls, c->cfls, 8);
  for (int i = 0; i < 6; i++)
    FILL(k->cfla[i], c->cfla[i], 16);
  for (int i = 0; i < 22; i++)
    FILL(k->fi[i], c->fi[i], 2);
  FILL(k->fim, c->fim, 5);
  for (int i = 0; i < 3; i++) {
    FILL(k->tx8[i], c->tx8[i], 2);
    FILL(k->txd[0][i], c->tx16[i], 3);
    FILL(k->txd[1][i], c->tx32[i], 3);
    FILL(k->txd[2][i], c->tx64[i], 3);
  }
  for (int i = 0; i < 5; i++)
    for (int j = 0; j < 13; j++)
      FILL(k->txb[i][j], c->txb[i][j], 2);
  for (int i = 0; i < 13; i++) {
    for (int s = 0; s < 2; s++)
      FILL(k->itx1[s][i], c->itx1[s][i], 7);
    for (int s = 0; s < 3; s++)
      FILL(k->itx2[s][i], c->itx2[s][i], 5);
  }
  for (int pt = 0; pt < 2; pt++) {
    for (int ec = 0; ec < 2; ec++) {
      FILL(k->eob[0][pt][ec], c->eob16[pt][ec], 5);
      FILL(k->eob[1][pt][ec], c->eob32[pt][ec], 6);
      FILL(k->eob[2][pt][ec], c->eob64[pt][ec], 7);
      FILL(k->eob[3][pt][ec], c->eob128[pt][ec], 8);
      FILL(k->eob[4][pt][ec], c->eob256[pt][ec], 9);
      FILL(k->eob[5][pt][ec], c->eob512[pt], 10);
      FILL(k->eob[6][pt][ec], c->eob1024[pt], 11);
    }
    for (int z = 0; z < 5; z++) {
      for (int i = 0; i < 9; i++)
        FILL(k->eobx[z][pt][i], c->eobx[z][pt][i], 2);
      for (int i = 0; i < 4; i++)
        FILL(k->cbe[z][pt][i], c->cbe[z][pt][i], 3);
      for (int i = 0; i < 42; i++)
        FILL(k->cb[z][pt][i], c->cb[z][pt][i], 4);
    }
    for (int z = 0; z < 4; z++)
      for (int i = 0; i < 21; i++) {
        int s3 = symcost(c->br[z][pt][i], 3, 4);
        for (int j = 0; j < 13; j++)
          k->br[z][pt][i][j] =
              (uint16_t)((j / 3) * s3 +
                         (j < 12 ? symcost(c->br[z][pt][i], j % 3, 4) : s3));
      }
    for (int i = 0; i < 3; i++)
      FILL(k->dcs[pt][i], c->dcs[pt][i], 2);
  }
#undef FILL
}

typedef struct {
  uint8_t bs, skip, ymode, uvmode, txsz, use_fi, fi_mode, pal_n;
  int8_t ay, auv, cfl_u, cfl_v;
  uint8_t pal_uv;
  uint16_t pal[8], palu[8], palv[8];
} blk_t;

/* quantized levels of one plane of a block, transform blocks in order */
typedef struct {
  int n, nlv;
  int32_t *lv, *off;
  uint16_t *eob;
  uint8_t *type;
} txs_t;

typedef struct {
  uint8_t part;
  blk_t b;
  txs_t *st[3];
  blk_t hv[2][2]; /* halves of PARTITION_HORZ and PARTITION_VERT */
  txs_t *hvst[2][2][3];
} node_t;

/* everything a trial may change inside one block's area */
typedef struct {
  uint16_t *pix[3];
  uint8_t ctx[3][4][16];
  uint8_t bdec[3][34][34];
  uint8_t mi[10][16 * 16];
} snap_t;

typedef struct {
  int K, modes, deltas, txdepth, types, uvmodes, fi, minbs, cfl_refine;
  int cdef, lf, rect;
  int lr, lr_sets, lr_sizes, palfit;
} speed_t;

typedef struct aenc aenc_t;

typedef struct {
  aenc_t *E;
  speed_t sp;
  tile_t *t;  /* search state, mirrors the decoder */
  tile_t *wt; /* bitstream writer state */
  ecw_t *ec;  /* NULL while only tracking CDFs */
  int cdef_done;
  uint8_t *ctxbuf[2];
  cost_t k;
  node_t *nodes[5];
  txs_t *scr[5][3], *best[5][3];
  uint8_t *stmem; /* backs every txs_t of this tile */
  snap_t *snap[5][2];
  pd_buf log;
  size_t lpos;
  int16_t res[64 * 64];
  int32_t coef[32 * 32];
  int32_t lv[1024], lvb[1024];
  const int16_t *rin[3];
  int16_t *rcy, *rcu;
  int typesearch;
  int err;
} tenc_t;

struct aenc {
  dec_t d;
  const pd_av1_enc_cfg *cfg;
  speed_t sp;
  int w, h, np, ssx, ssy;
  int vw[3], vh[3];
  uint16_t *src[3];
  int qidx, lossless, threads, effort;
  int q[3][2];
  int64_t lam, lams;
  int wchroma;
  int ntiles;
  tenc_t *te;
  pd_buf tiles[MAXTILE * MAXTILE];
  int profile, level;
};

static int plane_bs(const dec_t *d, int bs, int plane) {
  return plane ? Subsampled_Size[bs][d->ssx][d->ssy] : bs;
}

static int tx_cls(int tt) {
  if (tt == V_DCT || tt == V_ADST || tt == V_FLIPADST)
    return TX_CLASS_VERT;
  if (tt == H_DCT || tt == H_ADST || tt == H_FLIPADST)
    return TX_CLASS_HORIZ;
  return TX_CLASS_2D;
}

static int intra_set(const dec_t *d, int txsz) {
  int sqr = Tx_Size_Sqr[txsz], up = Tx_Size_Sqr_Up[txsz];
  if (up >= TX_32X32)
    return TX_SET_DCTONLY;
  if (d->f.reduced_tx || sqr == TX_16X16)
    return TX_SET_INTRA_2;
  return TX_SET_INTRA_1;
}

static int uv_txsz(const dec_t *d, int bs) {
  int uv = Max_Tx_Size_Rect[plane_bs(d, bs, 1)];
  if (Tx_Width[uv] == 64 || Tx_Height[uv] == 64) {
    if (Tx_Width[uv] == 16)
      return TX_16X32;
    if (Tx_Height[uv] == 16)
      return TX_32X16;
    return TX_32X32;
  }
  return uv;
}

static int uv_type(const tile_t *t, int txsz) {
  if (t->lossless || Tx_Size_Sqr_Up[txsz] > TX_32X32)
    return DCT_DCT;
  int tt = Mode_To_Txfm[t->uvmode];
  return Tx_Type_In_Set_Intra[intra_set(t->d, txsz)][tt] ? tt : DCT_DCT;
}

static int is_dir(int m) { return m >= V_PRED && m <= D67_PRED; }

static int cfl_ok(const tile_t *t) {
  int bs = t->mi_size;
  if (t->lossless)
    return plane_bs(t->d, bs, 1) == BLOCK_4X4;
  return imax(BW(bs), BH(bs)) <= 32;
}

static int fi_ok(const tile_t *t) {
  return t->d->s.filter_intra && t->ymode == DC_PRED && !t->pal_y &&
         imax(BW(t->mi_size), BH(t->mi_size)) <= 32;
}

static int pal_ok(const tile_t *t) {
  int bs = t->mi_size;
  return t->d->f.sct && bs >= BLOCK_8X8 && BW(bs) <= 64 && BH(bs) <= 64;
}

static int pal_ctx(const tile_t *t) {
  const dec_t *d = t->d;
  int r = t->mi_row, c = t->mi_col;
  return (t->avail_u && MI(pal0, r - 1, c) > 0) +
         (t->avail_l && MI(pal0, r, c - 1) > 0);
}

/* sets the per-block fields the decoder derives in decode_block */
static void blk_setup(tile_t *t, int r, int c, int bs) {
  dec_t *d = t->d;
  t->mi_row = r;
  t->mi_col = c;
  t->mi_size = bs;
  int bw4 = Num_4x4_Blocks_Wide[bs], bh4 = Num_4x4_Blocks_High[bs];
  t->bw4 = bw4;
  t->bh4 = bh4;
  if (bh4 == 1 && d->ssy && (r & 1) == 0)
    t->has_chroma = 0;
  else if (bw4 == 1 && d->ssx && (c & 1) == 0)
    t->has_chroma = 0;
  else
    t->has_chroma = d->np > 1;
  t->avail_u = r - 1 >= t->r0;
  t->avail_l = c - 1 >= t->c0;
  t->avail_uc = t->avail_u;
  t->avail_lc = t->avail_l;
  if (t->has_chroma) {
    if (d->ssy && bh4 == 1)
      t->avail_uc = r - 2 >= t->r0;
    if (d->ssx && bw4 == 1)
      t->avail_lc = c - 2 >= t->c0;
  } else {
    t->avail_uc = t->avail_lc = 0;
  }
  t->skip = 0;
  t->seg_id = 0;
  t->lossless = d->f.lossless[0];
  t->is_inter = 0;
  t->use_ibc = 0;
  t->pal_y = t->pal_uv = 0;
  t->cur_q = d->f.base_q;
}

static void txb_ctx(const tile_t *t, int plane, int x4, int y4, int txsz,
                    int *ctxo, int *dco) {
  const dec_t *d = t->d;
  int w4 = Tx_Width[txsz] >> 2, h4 = Tx_Height[txsz] >> 2;
  int maxx4 = d->f.mi_cols, maxy4 = d->f.mi_rows;
  if (plane) {
    maxx4 >>= d->ssx;
    maxy4 >>= d->ssy;
  }
  const uint8_t *al = t->alvl[plane] + x4, *ad = t->adc[plane] + x4;
  const uint8_t *ll = t->llvl[plane], *ld = t->ldc[plane];
  int bs = plane_bs(d, t->mi_size, plane);
  int w = Tx_Width[txsz], h = Tx_Height[txsz], ctx;
  if (plane == 0) {
    int top = 0, left = 0;
    for (int k = 0; k < w4; k++)
      if (x4 + k < maxx4)
        top = imax(top, al[k]);
    for (int k = 0; k < h4; k++)
      if (y4 + k < maxy4)
        left = imax(left, ll[(y4 + k) & 31]);
    if (BW(bs) == w && BH(bs) == h)
      ctx = 0;
    else if (top == 0 && left == 0)
      ctx = 1;
    else if (top == 0 || left == 0)
      ctx = 2 + (imax(top, left) > 3);
    else if (imax(top, left) <= 3)
      ctx = 4;
    else if (imin(top, left) <= 3)
      ctx = 5;
    else
      ctx = 6;
  } else {
    int above = 0, left = 0;
    for (int k = 0; k < w4; k++)
      if (x4 + k < maxx4)
        above |= al[k] | ad[k];
    for (int k = 0; k < h4; k++)
      if (y4 + k < maxy4)
        left |= ll[(y4 + k) & 31] | ld[(y4 + k) & 31];
    ctx = 7 + (above != 0) + (left != 0);
    if (BW(bs) * BH(bs) > w * h)
      ctx += 3;
  }
  *ctxo = ctx;
  int ds = 0;
  for (int k = 0; k < w4; k++)
    if (x4 + k < maxx4)
      ds += ad[k] == 1 ? -1 : ad[k] == 2 ? 1 : 0;
  for (int k = 0; k < h4; k++)
    if (y4 + k < maxy4) {
      int s = ld[(y4 + k) & 31];
      ds += s == 1 ? -1 : s == 2 ? 1 : 0;
    }
  *dco = ds < 0 ? 1 : ds > 0 ? 2 : 0;
}

static void txb_ctx_set(tile_t *t, int plane, int x4, int y4, int txsz,
                        const int32_t *lv, int eob) {
  int cul = 0, dcc = 0;
  for (int i = 0; i < eob; i++) {
    cul += iabs(lv[i]);
    if (cul > 63)
      cul = 63;
  }
  if (eob && lv[0])
    dcc = lv[0] < 0 ? 1 : 2;
  int w4 = Tx_Width[txsz] >> 2, h4 = Tx_Height[txsz] >> 2;
  for (int i = 0; i < w4; i++) {
    t->alvl[plane][x4 + i] = (uint8_t)cul;
    t->adc[plane][x4 + i] = (uint8_t)dcc;
  }
  for (int i = 0; i < h4; i++) {
    t->llvl[plane][(y4 + i) & 31] = (uint8_t)cul;
    t->ldc[plane][(y4 + i) & 31] = (uint8_t)dcc;
  }
}

static int base_ctx(const uint8_t *lp, int ls, int cls, int pos, int row,
                    int col, int txsz) {
  int mag;
  if (cls == TX_CLASS_2D)
    mag = imin(lp[1], 3) + imin(lp[ls], 3) + imin(lp[ls + 1], 3) +
          imin(lp[2], 3) + imin(lp[2 * ls], 3);
  else if (cls == TX_CLASS_HORIZ)
    mag = imin(lp[1], 3) + imin(lp[ls], 3) + imin(lp[2], 3) + imin(lp[3], 3) +
          imin(lp[4], 3);
  else
    mag = imin(lp[1], 3) + imin(lp[ls], 3) + imin(lp[2 * ls], 3) +
          imin(lp[3 * ls], 3) + imin(lp[4 * ls], 3);
  int k = imin((mag + 1) >> 1, 4);
  if (cls == TX_CLASS_2D) {
    if (pos == 0)
      return 0;
    return k + Coeff_Base_Ctx_Offset[txsz][imin(row, 4)][imin(col, 4)];
  }
  int idx = cls == TX_CLASS_VERT ? row : col;
  return k + Coeff_Base_Pos_Ctx_Offset[imin(idx, 2)];
}

static int br_ctx(const uint8_t *lp, int ls, int cls, int pos, int row,
                  int col) {
  int mag = imin(lp[1], 15) + imin(lp[ls], 15);
  if (cls == TX_CLASS_2D)
    mag += imin(lp[ls + 1], 15);
  else if (cls == TX_CLASS_HORIZ)
    mag += imin(lp[2], 15);
  else
    mag += imin(lp[2 * ls], 15);
  mag = imin((mag + 1) >> 1, 6);
  if (pos == 0)
    return mag;
  if (cls == TX_CLASS_2D)
    return mag + ((row < 2 && col < 2) ? 7 : 14);
  if (cls == TX_CLASS_HORIZ)
    return mag + (col == 0 ? 7 : 14);
  return mag + (row == 0 ? 7 : 14);
}

static int last_ctx(int ci, int area) {
  return ci == 0 ? 0 : ci <= area / 8 ? 1 : ci <= area / 4 ? 2 : 3;
}

static int eob_pt(int eob) {
  return eob < 2 ? eob : flog2((uint32_t)eob - 1) + 2;
}

static int golomb_bits(int g) { return 2 * (flog2((uint32_t)g + 1) + 1) - 1; }

static void wsym(tenc_t *te, uint16_t *cdf, int s, int n) {
  if (te->ec)
    ecw_put(te->ec, s, cdf, n);
  int c = cdf[n];
  int rate = 3 + (c > 15) + (c > 31) + (n > 3 ? 2 : 1);
  for (int i = 0; i < n - 1; i++) {
    if (i >= s)
      cdf[i] = (uint16_t)(cdf[i] + ((32768 - cdf[i]) >> rate));
    else
      cdf[i] = (uint16_t)(cdf[i] - (cdf[i] >> rate));
  }
  cdf[n] = (uint16_t)(c + (c < 32));
}

static void wbit(tenc_t *te, int b) {
  static const uint16_t half[3] = {16384, 32768, 0};
  if (te->ec)
    ecw_put(te->ec, b, half, 2);
}

static void wlit(tenc_t *te, int v, int n) {
  for (int i = n - 1; i >= 0; i--)
    wbit(te, (v >> i) & 1);
}

static int32_t log_get(tenc_t *te) {
  const int32_t *p = (const int32_t *)te->log.p;
  return p[te->lpos++];
}

static void w_coeffs(tenc_t *te, int plane, int sx, int sy, int txsz,
                     int ptx, const int32_t *lv, int eob) {
  tile_t *t = te->wt;
  const dec_t *d = t->d;
  cdf_t *c = &t->cdf;
  int x4 = sx >> 2, y4 = sy >> 2;
  int szc = (Tx_Size_Sqr[txsz] + Tx_Size_Sqr_Up[txsz] + 1) >> 1;
  int pt = plane > 0, ctx, dctx;
  txb_ctx(t, plane, x4, y4, txsz, &ctx, &dctx);
  wsym(te, c->txb[szc][ctx], eob == 0, 2);
  if (eob) {
    if (plane == 0 && d->f.base_q > 0) {
      int set = intra_set(d, txsz), sq = Tx_Size_Sqr[txsz];
      int dir = t->use_fi ? Filter_Intra_Mode_To_Intra_Dir[t->fi_mode]
                          : t->ymode;
      if (set == TX_SET_INTRA_1)
        wsym(te, c->itx1[sq][dir], g_fwd1[ptx], 7);
      else if (set == TX_SET_INTRA_2)
        wsym(te, c->itx2[sq][dir], g_fwd2[ptx], 5);
    }
    int cls = tx_cls(ptx);
    const uint16_t *scan = get_scan(txsz, ptx);
    int ems = imin(Tx_Width_Log2[txsz], 5) + imin(Tx_Height_Log2[txsz], 5) - 4;
    int ec = cls == TX_CLASS_2D ? 0 : 1, ept = eob_pt(eob);
    switch (ems) {
    case 0:
      wsym(te, c->eob16[pt][ec], ept - 1, 5);
      break;
    case 1:
      wsym(te, c->eob32[pt][ec], ept - 1, 6);
      break;
    case 2:
      wsym(te, c->eob64[pt][ec], ept - 1, 7);
      break;
    case 3:
      wsym(te, c->eob128[pt][ec], ept - 1, 8);
      break;
    case 4:
      wsym(te, c->eob256[pt][ec], ept - 1, 9);
      break;
    case 5:
      wsym(te, c->eob512[pt], ept - 1, 10);
      break;
    default:
      wsym(te, c->eob1024[pt], ept - 1, 11);
      break;
    }
    if (ept >= 3) {
      int nb = ept - 2, rem = eob - ((1 << nb) + 1);
      wsym(te, c->eobx[szc][pt][ept - 3], (rem >> (nb - 1)) & 1, 2);
      for (int i = nb - 2; i >= 0; i--)
        wbit(te, (rem >> i) & 1);
    }
    int adj = Adjusted_Tx_Size[txsz], bwl = Tx_Width_Log2[adj];
    int width = 1 << bwl, height = Tx_Height[adj], ls = width + 4;
    uint8_t lev[36 * 36];
    memset(lev, 0, (size_t)((height + 4) * ls));
    int area = height << bwl;
    for (int ci = eob - 1; ci >= 0; ci--) {
      int pos = scan[ci], row = pos >> bwl, col = pos & (width - 1);
      uint8_t *lp = lev + row * ls + col;
      int level = imin(iabs(lv[ci]), 15);
      if (ci == eob - 1)
        wsym(te, c->cbe[szc][pt][last_ctx(ci, area)], imin(level, 3) - 1, 3);
      else
        wsym(te, c->cb[szc][pt][base_ctx(lp, ls, cls, pos, row, col, txsz)],
             imin(level, 3), 4);
      if (level > 2) {
        int kb = br_ctx(lp, ls, cls, pos, row, col);
        uint16_t *bc = c->br[imin(szc, 3)][pt][kb];
        int rem = level - 3;
        for (int idx = 0; idx < 4; idx++) {
          int s = imin(rem, 3);
          wsym(te, bc, s, 4);
          rem -= s;
          if (s < 3)
            break;
        }
      }
      *lp = (uint8_t)level;
    }
    for (int ci = 0; ci < eob; ci++) {
      int v = lv[ci], a = iabs(v);
      if (a) {
        if (ci == 0)
          wsym(te, c->dcs[pt][dctx], v < 0, 2);
        else
          wbit(te, v < 0);
      }
      if (a > 14) {
        uint32_t x = (uint32_t)(a - 15) + 1;
        int len = flog2(x) + 1;
        for (int i = 0; i < len - 1; i++)
          wbit(te, 0);
        wbit(te, 1);
        for (int i = len - 2; i >= 0; i--)
          wbit(te, (x >> i) & 1);
      }
    }
  }
  txb_ctx_set(t, plane, x4, y4, txsz, lv, eob);
}

/* palette block size in plane pl (0 luma, 1 chroma), as the decoder has it */
static void pal_dims(const tile_t *t, int pl, int *bw, int *bh, int *ow,
                     int *oh) {
  const dec_t *d = t->d;
  *bw = BW(t->mi_size);
  *bh = BH(t->mi_size);
  *oh = imin(*bh, (d->f.mi_rows - t->mi_row) * 4);
  *ow = imin(*bw, (d->f.mi_cols - t->mi_col) * 4);
  if (pl) {
    *bw >>= d->ssx;
    *bh >>= d->ssy;
    *ow >>= d->ssx;
    *oh >>= d->ssy;
    if (*bw < 4)
      *bw += 2, *ow += 2;
    if (*bh < 4)
      *bh += 2, *oh += 2;
  }
}

/* the source samples of the block in plane p */
static const uint16_t *pal_src(const aenc_t *E, const tile_t *t, int p) {
  int ssx = p ? E->d.ssx : 0, ssy = p ? E->d.ssy : 0;
  size_t st = (size_t)E->d.stride[p];
  return E->src[p] + (size_t)((t->mi_row * 4) >> ssy) * st +
         (size_t)((t->mi_col * 4) >> ssx);
}

/* the block's distinct colors (luma value, or U << 16 | V) with counts;
 * 0 when there are more than max */
static int pal_hist(const aenc_t *E, const tile_t *t, int pl, uint32_t *col,
                    int *cnt, int max) {
  int bw, bh, ow, oh, n = 0;
  pal_dims(t, pl, &bw, &bh, &ow, &oh);
  ow = imin(ow, E->vw[pl] - ((t->mi_col * 4) >> (pl ? E->d.ssx : 0)));
  oh = imin(oh, E->vh[pl] - ((t->mi_row * 4) >> (pl ? E->d.ssy : 0)));
  size_t st = (size_t)E->d.stride[pl];
  const uint16_t *s = pal_src(E, t, pl), *s2 = pl ? pal_src(E, t, 2) : NULL;
  for (int i = 0; i < oh; i++)
    for (int j = 0; j < ow; j++) {
      size_t o = (size_t)i * st + (size_t)j;
      uint32_t v = pl ? (uint32_t)s[o] << 16 | s2[o] : s[o];
      int k = 0;
      while (k < n && col[k] != v)
        k++;
      if (k == n) {
        if (n == max)
          return 0;
        col[n] = v;
        cnt[n++] = 0;
      }
      cnt[k]++;
    }
  return n;
}

static int pal_dist(uint32_t a, uint32_t b) {
  int du = (int)(a >> 16) - (int)(b >> 16);
  int dv = (int)(a & 0xffff) - (int)(b & 0xffff);
  return du * du + dv * dv;
}

static int pal_nearest(const uint32_t *c, int k, uint32_t v) {
  int bi = 0, bd = pal_dist(c[0], v);
  for (int i = 1; i < k; i++) {
    int d = pal_dist(c[i], v);
    if (d < bd) {
      bd = d;
      bi = i;
    }
  }
  return bi;
}

static void sort_u32(uint32_t *a, int n) {
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && a[j - 1] > a[j]; j--) {
      uint32_t x = a[j];
      a[j] = a[j - 1];
      a[j - 1] = x;
    }
}

/* k colors by Lloyd's iterations from quantile seeds; returns how many
 * stay distinct, sorted ascending */
static int pal_kmeans(const uint32_t *col, const int *cnt, int n, int k,
                      uint32_t *c) {
  uint32_t ord[64];
  int oc[64], tot = 0;
  memcpy(ord, col, sizeof(uint32_t) * (size_t)n);
  sort_u32(ord, n);
  for (int i = 0; i < n; i++) {
    int j = 0;
    while (col[j] != ord[i])
      j++;
    oc[i] = cnt[j];
    tot += cnt[j];
  }
  for (int j = 0, i = 0, acc = 0; j < k; j++) {
    int want = (2 * j + 1) * tot / (2 * k);
    while (i < n - 1 && acc + oc[i] <= want)
      acc += oc[i++];
    c[j] = ord[i];
  }
  for (int it = 0; it < 10; it++) {
    int64_t su[8] = {0}, sv[8] = {0}, sn[8] = {0};
    for (int i = 0; i < n; i++) {
      int a = pal_nearest(c, k, ord[i]);
      su[a] += (int64_t)(ord[i] >> 16) * oc[i];
      sv[a] += (int64_t)(ord[i] & 0xffff) * oc[i];
      sn[a] += oc[i];
    }
    int moved = 0;
    for (int j = 0; j < k; j++) {
      if (!sn[j])
        continue;
      uint32_t u = (uint32_t)((su[j] + sn[j] / 2) / sn[j]);
      uint32_t v = (uint32_t)((sv[j] + sn[j] / 2) / sn[j]);
      moved |= (u << 16 | v) != c[j];
      c[j] = u << 16 | v;
    }
    if (!moved)
      break;
  }
  sort_u32(c, k);
  int m = 0;
  for (int j = 0; j < k; j++)
    if (!m || c[j] != c[m - 1])
      c[m++] = c[j];
  return m;
}

/* palettes to try: the block's own colors when it has 2 to 8, else k-means
 * fits from 8 colors down when it has at most 64 */
static int pal_cands(const aenc_t *E, const tile_t *t, int pl, int fit,
                     uint32_t cand[7][8], int *csz) {
  uint32_t col[64];
  int cnt[64];
  int n = pal_hist(E, t, pl, col, cnt, fit ? 64 : 8);
  if (n < 2)
    return 0;
  if (n <= 8) {
    memcpy(cand[0], col, sizeof(uint32_t) * (size_t)n);
    sort_u32(cand[0], n);
    csz[0] = n;
    return 1;
  }
  int nc = 0;
  for (int k = 8; k >= 2; k--) {
    int m = pal_kmeans(col, cnt, n, k, cand[nc]);
    if (m >= 2 && (nc == 0 || m < csz[nc - 1]))
      csz[nc++] = m;
  }
  return nc;
}

/* the decoder's index map, rebuilt from the source as the nearest color;
 * chroma entries pair pal[1][k] with pal[2][k] */
static void pal_map(const aenc_t *E, tile_t *t, int pl, const uint16_t *pu,
                    const uint16_t *pv, int n) {
  int bw, bh, ow, oh;
  pal_dims(t, pl, &bw, &bh, &ow, &oh);
  size_t st = (size_t)E->d.stride[pl];
  const uint16_t *s = pal_src(E, t, pl), *s2 = pl ? pal_src(E, t, 2) : NULL;
  uint8_t *m = t->cmap[pl];
  uint32_t pk[8];
  for (int k = 0; k < n; k++)
    pk[k] = pl ? (uint32_t)pu[k] << 16 | pv[k] : pu[k];
  for (int i = 0; i < oh; i++)
    for (int j = 0; j < ow; j++) {
      size_t o = (size_t)i * st + (size_t)j;
      uint32_t v = pl ? (uint32_t)s[o] << 16 | s2[o] : s[o];
      m[i * 64 + j] = (uint8_t)pal_nearest(pk, n, v);
    }
  for (int i = 0; i < oh; i++)
    for (int j = ow; j < bw; j++)
      m[i * 64 + j] = m[i * 64 + ow - 1];
  for (int i = oh; i < bh; i++)
    memcpy(m + i * 64, m + (oh - 1) * 64, (size_t)bw);
  for (int k = 0; k < n; k++) {
    t->pal[pl][k] = pu[k];
    if (pl)
      t->pal[2][k] = pv[k];
  }
  if (pl)
    t->pal_uv = n;
  else
    t->pal_y = n;
}

/* codes or prices the color index map in the decoder's wavefront order */
static int pal_tokens(tenc_t *te, tile_t *t, int pl, int n, int write) {
  int bw, bh, ow, oh, r = 0;
  pal_dims(t, pl, &bw, &bh, &ow, &oh);
  const uint8_t *m = t->cmap[pl];
  uint16_t (*cdf)[9] = te->wt->cdf.pcol[pl][n - 2];
  int w = flog2((uint32_t)n) + 1, lim = (1 << w) - n, x = m[0];
  if (write) {
    if (x < lim) {
      wlit(te, x, w - 1);
    } else {
      wlit(te, (x + lim) >> 1, w - 1);
      wbit(te, (x + lim) & 1);
    }
  } else {
    r += 256 * (w - 1 + (x >= lim));
  }
  for (int i = 1; i < oh + ow - 1; i++)
    for (int j = imin(i, ow - 1); j >= imax(0, i - oh + 1); j--) {
      int rr = i - j;
      int sc[8] = {0}, ord[8] = {0, 1, 2, 3, 4, 5, 6, 7};
      if (j > 0)
        sc[m[rr * 64 + j - 1]] += 2;
      if (rr > 0 && j > 0)
        sc[m[(rr - 1) * 64 + j - 1]] += 1;
      if (rr > 0)
        sc[m[(rr - 1) * 64 + j]] += 2;
      for (int a = 0; a < 3; a++) {
        int ms = sc[a], mi = a;
        for (int b = a + 1; b < n; b++)
          if (sc[b] > ms)
            ms = sc[b], mi = b;
        if (mi != a) {
          int mo = ord[mi];
          for (int k = mi; k > a; k--) {
            sc[k] = sc[k - 1];
            ord[k] = ord[k - 1];
          }
          sc[a] = ms;
          ord[a] = mo;
        }
      }
      static const int8_t pcc[9] = {-1, -1, 0, -1, -1, 4, 3, 2, 1};
      int hash = sc[0] + 2 * sc[1] + 2 * sc[2];
      int ctx = pcc[hash], v = m[rr * 64 + j], sym = 0;
      while (ord[sym] != v)
        sym++;
      if (write)
        wsym(te, cdf[ctx], sym, n);
      else
        r += symcost(cdf[ctx], sym, n);
    }
  return r;
}

static int pal_cache(tile_t *t, int pl, uint16_t *cache) {
  dec_t *d = t->d;
  int r = t->mi_row, c = t->mi_col, an = 0, ln = 0;
  const uint8_t *ps = pl ? d->pal1 : d->pal0;
  if ((r * 4) % 64)
    an = ps[(size_t)(r - 1) * (size_t)d->ms + (size_t)c];
  if (t->avail_l)
    ln = ps[(size_t)r * (size_t)d->ms + (size_t)c - 1];
  const uint16_t *ac = t->apal[c][pl], *lc = t->lpal[r & 31][pl];
  int ai = 0, li = 0, n = 0;
  while (ai < an && li < ln) {
    int a = ac[ai], l = lc[li];
    if (l < a) {
      if (n == 0 || l != cache[n - 1])
        cache[n++] = (uint16_t)l;
      li++;
    } else {
      if (n == 0 || a != cache[n - 1])
        cache[n++] = (uint16_t)a;
      ai++;
      if (l == a)
        li++;
    }
  }
  for (; ai < an; ai++)
    if (n == 0 || ac[ai] != cache[n - 1])
      cache[n++] = ac[ai];
  for (; li < ln; li++)
    if (n == 0 || lc[li] != cache[n - 1])
      cache[n++] = lc[li];
  return n;
}

/* inverse of the decoder's read_palette_colors; returns the bits, and
 * writes them when te is set (no cache when t is NULL) */
static int w_pal_colors(tenc_t *te, tile_t *t, int bd, int pl,
                        const uint16_t *pal, int n) {
  uint16_t cache[16];
  int cn = t ? pal_cache(t, pl, cache) : 0, used = 0, rem[8], nr = 0;
  int bits0 = 0, one = pl == 0;
  uint8_t take[8] = {0};
  for (int i = 0; i < cn && used < n; i++) {
    int k = 0;
    while (k < n && (pal[k] != cache[i] || take[k]))
      k++;
    if (te)
      wbit(te, k < n);
    bits0++;
    if (k < n) {
      take[k] = 1;
      used++;
    }
  }
  for (int k = 0; k < n; k++)
    if (!take[k])
      rem[nr++] = pal[k];
  if (!nr)
    return bits0;
  if (te)
    wlit(te, rem[0], bd);
  bits0 += bd;
  if (nr == 1)
    return bits0;
  int top = (1 << bd) - one;
  for (int b2 = 0; b2 < 4; b2++) {
    int bits = bd - 3 + b2, ok = 1;
    for (int i = 1; i < nr && ok; i++) {
      if (rem[i] - rem[i - 1] - one >= (1 << bits))
        ok = 0;
      bits = imin(bits, clog2(top - rem[i]));
    }
    if (!ok && b2 < 3)
      continue;
    if (te)
      wlit(te, b2, 2);
    bits0 += 2;
    bits = bd - 3 + b2;
    for (int i = 1; i < nr; i++) {
      if (te)
        wlit(te, rem[i] - rem[i - 1] - one, bits);
      bits0 += bits;
      bits = imin(bits, clog2(top - rem[i]));
    }
    break;
  }
  return bits0;
}

/* V colors raw, or as wrapped signed deltas when that is shorter */
static int w_pal_v(tenc_t *te, int bd, const uint16_t *v, int n) {
  int mx = 1 << bd, dv[8], best = -1, bb = 0;
  for (int i = 1; i < n; i++) {
    int x = v[i] - v[i - 1];
    if (x > mx / 2)
      x -= mx;
    else if (x < -mx / 2)
      x += mx;
    dv[i] = x;
  }
  int raw = 1 + n * bd;
  for (int b2 = 0; b2 < 4 && n > 1; b2++) {
    int bits = bd - 4 + b2, ok = 1, cost = 1 + 2 + bd;
    for (int i = 1; i < n && ok; i++) {
      if (iabs(dv[i]) >= (1 << bits))
        ok = 0;
      cost += bits + (dv[i] != 0);
    }
    if (ok && (best < 0 || cost < best)) {
      best = cost;
      bb = b2;
    }
  }
  if (best < 0 || best >= raw) {
    if (te) {
      wbit(te, 0);
      for (int i = 0; i < n; i++)
        wlit(te, v[i], bd);
    }
    return raw;
  }
  if (te) {
    int bits = bd - 4 + bb;
    wbit(te, 1);
    wlit(te, bb, 2);
    wlit(te, v[0], bd);
    for (int i = 1; i < n; i++) {
      wlit(te, iabs(dv[i]), bits);
      if (dv[i])
        wbit(te, dv[i] < 0);
    }
  }
  return best;
}

static void w_block(tenc_t *te, int r, int c, int bs) {
  tile_t *t = te->wt;
  dec_t *d = t->d;
  fh_t *f = &d->f;
  cdf_t *cd = &t->cdf;
  blk_setup(t, r, c, bs);
  blk_t b;
  b.bs = (uint8_t)log_get(te);
  b.skip = (uint8_t)log_get(te);
  b.ymode = (uint8_t)log_get(te);
  b.ay = (int8_t)log_get(te);
  b.uvmode = (uint8_t)log_get(te);
  b.auv = (int8_t)log_get(te);
  b.cfl_u = (int8_t)log_get(te);
  b.cfl_v = (int8_t)log_get(te);
  b.use_fi = (uint8_t)log_get(te);
  b.fi_mode = (uint8_t)log_get(te);
  b.txsz = (uint8_t)log_get(te);
  b.pal_n = (uint8_t)log_get(te);
  for (int i = 0; i < b.pal_n; i++)
    b.pal[i] = (uint16_t)log_get(te);
  b.pal_uv = (uint8_t)log_get(te);
  for (int i = 0; i < b.pal_uv; i++) {
    b.palu[i] = (uint16_t)log_get(te);
    b.palv[i] = (uint16_t)log_get(te);
  }
  t->pal_y = b.pal_n;
  t->pal_uv = b.pal_uv;
  t->ymode = b.ymode;
  t->uvmode = b.uvmode;
  t->use_fi = b.use_fi;
  t->fi_mode = b.fi_mode;
  int ctx = (t->avail_u ? MI(skip, r - 1, c) : 0) +
            (t->avail_l ? MI(skip, r, c - 1) : 0);
  wsym(te, cd->skip[ctx], b.skip, 2);
  if (!b.skip && !f->coded_lossless && d->s.cdef && !te->cdef_done) {
    int8_t v = d->cdef_idx[(size_t)(r >> 4) * (size_t)d->cdef_stride +
                           (size_t)(c >> 4)];
    wlit(te, v < 0 ? 0 : v, f->cdef_bits);
    te->cdef_done = 1;
  }
  int am = Intra_Mode_Context[t->avail_u ? MI(ymode, r - 1, c) : DC_PRED];
  int lm = Intra_Mode_Context[t->avail_l ? MI(ymode, r, c - 1) : DC_PRED];
  wsym(te, cd->yf[am][lm], b.ymode, 13);
  if (bs >= BLOCK_8X8 && is_dir(b.ymode))
    wsym(te, cd->ang[b.ymode - V_PRED], b.ay + 3, 7);
  if (t->has_chroma) {
    if (cfl_ok(t))
      wsym(te, cd->uvc[b.ymode], b.uvmode, 14);
    else
      wsym(te, cd->uvn[b.ymode], b.uvmode, 13);
    if (b.uvmode == UV_CFL_PRED) {
      int su = b.cfl_u == 0 ? 0 : b.cfl_u < 0 ? 1 : 2;
      int sv = b.cfl_v == 0 ? 0 : b.cfl_v < 0 ? 1 : 2;
      wsym(te, cd->cfls, su * 3 + sv - 1, 8);
      if (su)
        wsym(te, cd->cfla[(su - 1) * 3 + sv], iabs(b.cfl_u) - 1, 16);
      if (sv)
        wsym(te, cd->cfla[(sv - 1) * 3 + su], iabs(b.cfl_v) - 1, 16);
    }
    if (bs >= BLOCK_8X8 && is_dir(b.uvmode))
      wsym(te, cd->ang[b.uvmode - V_PRED], b.auv + 3, 7);
  }
  if (pal_ok(t)) {
    int bctx = Mi_Width_Log2[bs] + Mi_Height_Log2[bs] - 2;
    if (b.ymode == DC_PRED) {
      wsym(te, cd->paly[bctx][pal_ctx(t)], b.pal_n > 0, 2);
      if (b.pal_n) {
        wsym(te, cd->palys[bctx], b.pal_n - 2, 7);
        w_pal_colors(te, t, d->bd, 0, b.pal, b.pal_n);
      }
    }
    if (t->has_chroma && b.uvmode == DC_PRED) {
      wsym(te, cd->paluv[b.pal_n > 0], b.pal_uv > 0, 2);
      if (b.pal_uv) {
        wsym(te, cd->paluvs[bctx], b.pal_uv - 2, 7);
        w_pal_colors(te, t, d->bd, 1, b.palu, b.pal_uv);
        w_pal_v(te, d->bd, b.palv, b.pal_uv);
      }
    }
  }
  if (fi_ok(t)) {
    wsym(te, cd->fi[bs], b.use_fi, 2);
    if (b.use_fi)
      wsym(te, cd->fim, b.fi_mode, 5);
  }
  for (int pl = 0; pl < 2; pl++) {
    int n = pl ? b.pal_uv : b.pal_n;
    const uint16_t *pc = pl ? b.palu : b.pal;
    if (!n)
      continue;
    pal_map(te->E, t, pl, pc, b.palv, n);
    pal_tokens(te, t, pl, n, 1);
    for (int x = 0; x < t->bw4; x++)
      for (int k = 0; k < 8; k++)
        t->apal[c + x][pl][k] = k < n ? pc[k] : 0;
    for (int y = 0; y < t->bh4; y++)
      for (int k = 0; k < 8; k++)
        t->lpal[(r + y) & 31][pl][k] = k < n ? pc[k] : 0;
  }
  if (!t->lossless && bs > BLOCK_4X4 && f->tx_select) {
    int maxr = Max_Tx_Size_Rect[bs], depth = Max_Tx_Depth[bs];
    int aw = t->avail_u ? Tx_Width[MI(itx, r - 1, c)] : 0;
    int lh = t->avail_l ? Tx_Height[MI(itx, r, c - 1)] : 0;
    int tctx = (aw >= Tx_Width[maxr]) + (lh >= Tx_Height[maxr]);
    int v = 0;
    for (int tx = maxr; tx != b.txsz; tx = Split_Tx_Size[tx])
      v++;
    if (depth == 4)
      wsym(te, cd->tx64[tctx], v, 3);
    else if (depth == 3)
      wsym(te, cd->tx32[tctx], v, 3);
    else if (depth == 2)
      wsym(te, cd->tx16[tctx], v, 3);
    else
      wsym(te, cd->tx8[tctx], v, 2);
  }
  for (int plane = 0; plane < 1 + 2 * t->has_chroma; plane++) {
    int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
    if (b.skip) {
      for (int i = c >> ssx; i < (c + t->bw4) >> ssx; i++)
        t->alvl[plane][i] = t->adc[plane][i] = 0;
      for (int i = r >> ssy; i < (r + t->bh4) >> ssy; i++)
        t->llvl[plane][i & 31] = t->ldc[plane][i & 31] = 0;
      continue;
    }
    int tx = t->lossless ? TX_4X4 : plane ? uv_txsz(d, bs) : b.txsz;
    int stx = Tx_Width[tx] >> 2, sty = Tx_Height[tx] >> 2;
    int psz = plane_bs(d, bs, plane);
    int n4w = Num_4x4_Blocks_Wide[psz], n4h = Num_4x4_Blocks_High[psz];
    int bx = (c >> ssx) * 4, by = (r >> ssy) * 4;
    int maxx = (f->mi_cols * 4) >> ssx, maxy = (f->mi_rows * 4) >> ssy;
    int ctype = plane ? uv_type(t, tx) : 0;
    for (int y = 0; y < n4h; y += sty)
      for (int x = 0; x < n4w; x += stx) {
        int sx = bx + 4 * x, sy = by + 4 * y;
        if (sx >= maxx || sy >= maxy)
          continue;
        int eob = log_get(te), ptx = log_get(te);
        int32_t lv[1024];
        for (int i = 0; i < eob; i++)
          lv[i] = log_get(te);
        w_coeffs(te, plane, sx, sy, tx, plane ? ctype : ptx, lv, eob);
      }
  }
}

static void w_part(tenc_t *te, int r, int c, int bs) {
  tile_t *t = te->wt;
  dec_t *d = t->d;
  if (r >= d->f.mi_rows || c >= d->f.mi_cols)
    return;
  int n4 = Num_4x4_Blocks_Wide[bs], half = n4 >> 1;
  int hr = r + half < d->f.mi_rows, hc = c + half < d->f.mi_cols;
  int part = PARTITION_NONE;
  if (bs >= BLOCK_8X8) {
    part = log_get(te);
    int au = r - 1 >= t->r0, al = c - 1 >= t->c0;
    int bsl = Mi_Width_Log2[bs];
    int above = au && Mi_Width_Log2[MI(misz, r - 1, c)] < bsl;
    int left = al && Mi_Height_Log2[MI(misz, r, c - 1)] < bsl;
    int ctx = left * 2 + above, n;
    uint16_t *cdf;
    switch (bsl) {
    case 1:
      cdf = t->cdf.p8[ctx];
      n = 4;
      break;
    case 2:
      cdf = t->cdf.p16[ctx];
      n = 10;
      break;
    case 3:
      cdf = t->cdf.p32[ctx];
      n = 10;
      break;
    default:
      cdf = t->cdf.p64[ctx];
      n = 10;
      break;
    }
#define PP(x) (cdf[x] - ((x) ? cdf[(x) - 1] : 0))
    if (hr && hc) {
      wsym(te, cdf, part, n);
    } else if (hc || hr) {
      int ps;
      if (hc)
        ps = PP(PARTITION_VERT) + PP(PARTITION_SPLIT) + PP(PARTITION_HORZ_A) +
             PP(PARTITION_VERT_A) + PP(PARTITION_VERT_B) +
             PP(PARTITION_VERT_4);
      else
        ps = PP(PARTITION_HORZ) + PP(PARTITION_SPLIT) + PP(PARTITION_HORZ_A) +
             PP(PARTITION_HORZ_B) + PP(PARTITION_VERT_A) +
             PP(PARTITION_HORZ_4);
      uint16_t tmp[3] = {(uint16_t)(32768 - ps), 32768, 0};
      if (te->ec)
        ecw_put(te->ec, part == PARTITION_SPLIT, tmp, 2);
    }
#undef PP
  }
  int sub = Partition_Subsize[part][bs];
  if (part == PARTITION_NONE) {
    w_block(te, r, c, sub);
  } else if (part == PARTITION_HORZ) {
    w_block(te, r, c, sub);
    if (hr)
      w_block(te, r + half, c, sub);
  } else if (part == PARTITION_VERT) {
    w_block(te, r, c, sub);
    if (hc)
      w_block(te, r, c + half, sub);
  } else {
    w_part(te, r, c, sub);
    w_part(te, r, c + half, sub);
    w_part(te, r + half, c, sub);
    w_part(te, r + half, c + half, sub);
  }
}

/* forward = the decoder's butterfly network run backwards, transposed */
typedef struct {
  uint8_t hada, a, b, flip;
  float c, s;
} txop_t;

typedef struct {
  int nops;
  txop_t op[400];
  uint8_t iidx[64], oidx[64];
  int8_t osgn[64];
} txnet_t;

static txnet_t g_net[2][7]; /* [dct, adst][log2 n] */

static float cos_fx128(int a) {
  a &= 255;
  int v = a <= 64    ? Cos128_Lookup[a]
          : a <= 128 ? -Cos128_Lookup[128 - a]
          : a <= 192 ? -Cos128_Lookup[a - 128]
                     : Cos128_Lookup[256 - a];
  return (float)v / 4096.0f;
}

static txnet_t *g_rec;

static void rb_(int a, int b, int ang, int flip) {
  txop_t *o = &g_rec->op[g_rec->nops++];
  o->hada = 0;
  o->a = (uint8_t)a;
  o->b = (uint8_t)b;
  o->flip = (uint8_t)flip;
  o->c = cos_fx128(ang);
  o->s = cos_fx128(ang - 64);
}

static void rh_(int a, int b, int flip) {
  txop_t *o = &g_rec->op[g_rec->nops++];
  o->hada = 1;
  o->a = (uint8_t)a;
  o->b = (uint8_t)b;
  o->flip = (uint8_t)flip;
}

static int brev_(int nb, int x) {
  int t = 0;
  for (int i = 0; i < nb; i++)
    t |= ((x >> i) & 1) << (nb - 1 - i);
  return t;
}

/* same step order as the decoder's idct() */
static void rec_dct(int n) {
  int N = 1 << n;
  for (int i = 0; i < N; i++) {
    g_rec->iidx[i] = (uint8_t)brev_(n, i);
    g_rec->oidx[i] = (uint8_t)i;
    g_rec->osgn[i] = 1;
  }
  if (n == 6)
    for (int i = 0; i < 16; i++)
      rb_(32 + i, 63 - i, 63 - 4 * brev_(4, i), 0);
  if (n >= 5)
    for (int i = 0; i < 8; i++)
      rb_(16 + i, 31 - i, 6 + (brev_(3, 7 - i) << 3), 0);
  if (n == 6)
    for (int i = 0; i < 16; i++)
      rh_(32 + i * 2, 33 + i * 2, i & 1);
  if (n >= 4)
    for (int i = 0; i < 4; i++)
      rb_(8 + i, 15 - i, 12 + (brev_(2, 3 - i) << 4), 0);
  if (n >= 5)
    for (int i = 0; i < 8; i++)
      rh_(16 + 2 * i, 17 + 2 * i, i & 1);
  if (n == 6)
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 2; j++)
        rb_(62 - i * 4 - j, 33 + i * 4 + j, 60 - 16 * brev_(2, i) + 64 * j, 1);
  if (n >= 3)
    for (int i = 0; i < 2; i++)
      rb_(4 + i, 7 - i, 56 - 32 * i, 0);
  if (n >= 4)
    for (int i = 0; i < 4; i++)
      rh_(8 + 2 * i, 9 + 2 * i, i & 1);
  if (n >= 5)
    for (int i = 0; i < 2; i++)
      for (int j = 0; j < 2; j++)
        rb_(30 - 4 * i - j, 17 + 4 * i + j, 24 + (j << 6) + ((1 - i) << 5), 1);
  if (n == 6)
    for (int i = 0; i < 8; i++)
      for (int j = 0; j < 2; j++)
        rh_(32 + i * 4 + j, 35 + i * 4 - j, i & 1);
  for (int i = 0; i < 2; i++)
    rb_(2 * i, 2 * i + 1, 32 + 16 * i, 1 - i);
  if (n >= 3)
    for (int i = 0; i < 2; i++)
      rh_(4 + 2 * i, 5 + 2 * i, i);
  if (n >= 4)
    for (int i = 0; i < 2; i++)
      rb_(14 - i, 9 + i, 48 + 64 * i, 1);
  if (n >= 5)
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 2; j++)
        rh_(16 + 4 * i + j, 19 + 4 * i - j, i & 1);
  if (n == 6)
    for (int i = 0; i < 2; i++)
      for (int j = 0; j < 4; j++)
        rb_(61 - i * 8 - j, 34 + i * 8 + j, 56 - i * 32 + (j >> 1) * 64, 1);
  for (int i = 0; i < 2; i++)
    rh_(i, 3 - i, 0);
  if (n >= 3)
    rb_(6, 5, 32, 1);
  if (n >= 4)
    for (int i = 0; i < 2; i++)
      for (int j = 0; j < 2; j++)
        rh_(8 + 4 * i + j, 11 + 4 * i - j, i);
  if (n >= 5)
    for (int i = 0; i < 4; i++)
      rb_(29 - i, 18 + i, 48 + (i >> 1) * 64, 1);
  if (n == 6)
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
        rh_(32 + 8 * i + j, 39 + 8 * i - j, i & 1);
  if (n >= 3)
    for (int i = 0; i < 4; i++)
      rh_(i, 7 - i, 0);
  if (n >= 4)
    for (int i = 0; i < 2; i++)
      rb_(13 - i, 10 + i, 32, 1);
  if (n >= 5)
    for (int i = 0; i < 2; i++)
      for (int j = 0; j < 4; j++)
        rh_(16 + i * 8 + j, 23 + i * 8 - j, i);
  if (n == 6)
    for (int i = 0; i < 8; i++)
      rb_(59 - i, 36 + i, i < 4 ? 48 : 112, 1);
  if (n >= 4)
    for (int i = 0; i < 8; i++)
      rh_(i, 15 - i, 0);
  if (n >= 5)
    for (int i = 0; i < 4; i++)
      rb_(27 - i, 20 + i, 32, 1);
  if (n == 6)
    for (int i = 0; i < 8; i++) {
      rh_(32 + i, 47 - i, 0);
      rh_(48 + i, 63 - i, 1);
    }
  if (n >= 5)
    for (int i = 0; i < 16; i++)
      rh_(i, 31 - i, 0);
  if (n == 6)
    for (int i = 0; i < 8; i++)
      rb_(55 - i, 40 + i, 32, 1);
  if (n == 6)
    for (int i = 0; i < 32; i++)
      rh_(i, 63 - i, 0);
}

/* same step order as the decoder's iadst8() and iadst16() */
static void rec_adst(int n) {
  int N = 1 << n;
  for (int i = 0; i < N; i++) {
    g_rec->iidx[i] = (uint8_t)((i & 1) ? i - 1 : N - i - 1);
    int a = (i >> 3) & 1, b = ((i >> 2) & 1) ^ ((i >> 3) & 1);
    int cc = ((i >> 1) & 1) ^ ((i >> 2) & 1), dd = (i & 1) ^ ((i >> 1) & 1);
    int idx = (dd << 3) | (cc << 2) | (b << 1) | a;
    g_rec->oidx[i] = (uint8_t)(idx >> (4 - n));
    g_rec->osgn[i] = (int8_t)((i & 1) ? -1 : 1);
  }
  if (n == 3) {
    for (int i = 0; i < 4; i++)
      rb_(2 * i, 2 * i + 1, 60 - 16 * i, 1);
    for (int i = 0; i < 4; i++)
      rh_(i, 4 + i, 0);
    for (int i = 0; i < 2; i++)
      rb_(4 + 3 * i, 5 + i, 48 - 32 * i, 1);
    for (int i = 0; i < 2; i++)
      for (int j = 0; j < 2; j++)
        rh_(4 * j + i, 2 + 4 * j + i, 0);
    for (int i = 0; i < 2; i++)
      rb_(2 + 4 * i, 3 + 4 * i, 32, 1);
    return;
  }
  for (int i = 0; i < 8; i++)
    rb_(2 * i, 2 * i + 1, 62 - 8 * i, 1);
  for (int i = 0; i < 8; i++)
    rh_(i, 8 + i, 0);
  for (int i = 0; i < 2; i++) {
    rb_(8 + 2 * i, 9 + 2 * i, 56 - 32 * i, 1);
    rb_(13 + 2 * i, 12 + 2 * i, 8 + 32 * i, 1);
  }
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 2; j++)
      rh_(8 * j + i, 4 + 8 * j + i, 0);
  for (int i = 0; i < 2; i++)
    for (int j = 0; j < 2; j++)
      rb_(4 + 8 * j + 3 * i, 5 + 8 * j + i, 48 - 32 * i, 1);
  for (int i = 0; i < 2; i++)
    for (int j = 0; j < 4; j++)
      rh_(4 * j + i, 2 + 4 * j + i, 0);
  for (int i = 0; i < 4; i++)
    rb_(2 + 4 * i, 3 + 4 * i, 32, 1);
}

static void init_nets(void) {
  for (int n = 2; n <= 6; n++) {
    g_rec = &g_net[0][n];
    rec_dct(n);
  }
  for (int n = 3; n <= 4; n++) {
    g_rec = &g_net[1][n];
    rec_adst(n);
  }
}

/* batching L vectors lets the compiler vectorize across lanes */
static void fwd_lanes(float *v, float *tmp, int L, int kind, int n, float g) {
  int N = 1 << n;
  if (kind == 2) {
    for (int i = 0; i < N * L; i++)
      v[i] *= g;
    return;
  }
  if (kind == 1 && n == 2) {
    const float *B = g_adst4;
    memcpy(tmp, v, (size_t)(4 * L) * sizeof(float));
    for (int k = 0; k < 4; k++)
      for (int l = 0; l < L; l++)
        v[k * L + l] = (B[k] * tmp[l] + B[4 + k] * tmp[L + l] +
                        B[8 + k] * tmp[2 * L + l] +
                        B[12 + k] * tmp[3 * L + l]) *
                       g;
    return;
  }
  const txnet_t *t = &g_net[kind][n];
  static const float isq[7] = {0, 0, 0.70710678f, 0.5f, 0.35355339f, 0.25f,
                               0.17677670f};
  for (int i = 0; i < N; i++) {
    float *d = tmp + t->oidx[i] * L;
    const float *s = v + i * L;
    if (t->osgn[i] > 0)
      memcpy(d, s, (size_t)L * sizeof(float));
    else
      for (int l = 0; l < L; l++)
        d[l] = -s[l];
  }
  for (int k = t->nops - 1; k >= 0; k--) {
    const txop_t *o = &t->op[k];
    float *pa = tmp + o->a * L, *pb = tmp + o->b * L;
    float c = o->c, sn = o->s;
    if (o->hada) {
      if (o->flip)
        for (int l = 0; l < L; l++) {
          float x = pa[l], y = pb[l];
          pa[l] = y - x;
          pb[l] = x + y;
        }
      else
        for (int l = 0; l < L; l++) {
          float x = pa[l], y = pb[l];
          pa[l] = x + y;
          pb[l] = x - y;
        }
    } else if (o->flip) {
      for (int l = 0; l < L; l++) {
        float x = pa[l], y = pb[l];
        pa[l] = sn * x + c * y;
        pb[l] = c * x - sn * y;
      }
    } else {
      for (int l = 0; l < L; l++) {
        float x = pa[l], y = pb[l];
        pa[l] = c * x + sn * y;
        pb[l] = c * y - sn * x;
      }
    }
  }
  float sc = g * isq[n];
  for (int i = 0; i < N; i++) {
    float *d = v + t->iidx[i] * L;
    const float *s = tmp + i * L;
    for (int l = 0; l < L; l++)
      d[l] = s[l] * sc;
  }
}

static void fwd_tx(const int16_t *R, int rs, int txsz, int ptx, int32_t *C) {
  int lw = Tx_Width_Log2[txsz], lh = Tx_Height_Log2[txsz];
  int w = 1 << lw, h = 1 << lh, tw = imin(w, 32), th = imin(h, 32);
  int rk = row_kind[ptx], ck = col_kind[ptx];
  int fud = ptx == FLIPADST_DCT || ptx == FLIPADST_ADST || ptx == V_FLIPADST ||
            ptx == FLIPADST_FLIPADST;
  int flr = ptx == DCT_FLIPADST || ptx == ADST_FLIPADST || ptx == H_FLIPADST ||
            ptx == FLIPADST_FLIPADST;
  float a[64 * 64], b[64 * 64], tmp[64 * 64];
  for (int y = 0; y < h; y++) {
    const int16_t *row = R + (size_t)(fud ? h - 1 - y : y) * (size_t)rs;
    for (int x = 0; x < w; x++)
      a[x * h + y] = (float)row[flr ? w - 1 - x : x];
  }
  fwd_lanes(a, tmp, h, rk, lw, 1.0f);
  for (int jx = 0; jx < tw; jx++)
    for (int y = 0; y < h; y++)
      b[y * tw + jx] = a[jx * h + y];
  fwd_lanes(b, tmp, tw, ck, lh, 8.0f);
  for (int i = 0; i < th * tw; i++) {
    float v = b[i];
    C[i] = v >= 0 ? (int32_t)(v + 0.5f) : -(int32_t)(-v + 0.5f);
  }
}

/* exact inverse of the decoder's 4-point Walsh-Hadamard lifting */
static void fwht_lift(int32_t *v) {
  int32_t a1 = v[0] + v[1], d1 = v[3] - v[2];
  int32_t e = (a1 - d1) >> 1, b0 = e - v[1], c0 = e - v[2];
  int32_t a0 = a1 - c0, d0 = d1 + b0;
  v[0] = a0;
  v[1] = c0;
  v[2] = d0;
  v[3] = b0;
}

static void fwht4(const int16_t *R, int rs, int32_t *C) {
  int32_t m[16];
  for (int j = 0; j < 4; j++) {
    int32_t v[4];
    for (int i = 0; i < 4; i++)
      v[i] = R[i * rs + j];
    fwht_lift(v);
    for (int i = 0; i < 4; i++)
      m[i * 4 + j] = v[i];
  }
  for (int i = 0; i < 4; i++) {
    fwht_lift(m + i * 4);
    for (int j = 0; j < 4; j++)
      C[i * 4 + j] = m[i * 4 + j];
  }
}

static int eob_cost(const cost_t *k, int eob, int ems, int pt, int ec,
                    int szc) {
  int ept = eob_pt(eob), r = k->eob[ems][pt][ec][ept - 1];
  if (ept >= 3) {
    int nb = ept - 2, rem = eob - ((1 << nb) + 1);
    r += k->eobx[szc][pt][ept - 3][(rem >> (nb - 1)) & 1] + (nb - 1) * 256;
  }
  return r;
}

static int type_cost(const tenc_t *te, const tile_t *t, int txsz, int ptx) {
  const dec_t *d = t->d;
  if (d->f.base_q == 0)
    return 0;
  int set = intra_set(d, txsz), sq = Tx_Size_Sqr[txsz];
  int dir = t->use_fi ? Filter_Intra_Mode_To_Intra_Dir[t->fi_mode] : t->ymode;
  if (set == TX_SET_INTRA_1)
    return te->k.itx1[sq][dir][g_fwd1[ptx]];
  if (set == TX_SET_INTRA_2)
    return te->k.itx2[sq][dir][g_fwd2[ptx]];
  return 0;
}

static int coef_cost(const tenc_t *te, int plane, int txsz, int ptx, int ctx,
                     int dctx, const int32_t *lv, int eob) {
  const cost_t *k = &te->k;
  int szc = (Tx_Size_Sqr[txsz] + Tx_Size_Sqr_Up[txsz] + 1) >> 1;
  int pt = plane > 0;
  if (!eob)
    return k->txb[szc][ctx][1];
  int r = k->txb[szc][ctx][0];
  if (plane == 0)
    r += type_cost(te, te->t, txsz, ptx);
  int cls = tx_cls(ptx);
  const uint16_t *scan = get_scan(txsz, ptx);
  int ems = imin(Tx_Width_Log2[txsz], 5) + imin(Tx_Height_Log2[txsz], 5) - 4;
  r += eob_cost(k, eob, ems, pt, cls != TX_CLASS_2D, szc);
  int adj = Adjusted_Tx_Size[txsz], bwl = Tx_Width_Log2[adj];
  int width = 1 << bwl, height = Tx_Height[adj], ls = width + 4;
  uint8_t lev[36 * 36];
  memset(lev, 0, (size_t)((height + 4) * ls));
  int area = height << bwl, z3 = imin(szc, 3);
  for (int ci = eob - 1; ci >= 0; ci--) {
    int pos = scan[ci], row = pos >> bwl, col = pos & (width - 1);
    uint8_t *lp = lev + row * ls + col;
    int a = iabs(lv[ci]), level = imin(a, 15);
    if (ci == eob - 1)
      r += k->cbe[szc][pt][last_ctx(ci, area)][imin(level, 3) - 1];
    else
      r += k->cb[szc][pt][base_ctx(lp, ls, cls, pos, row, col, txsz)]
                [imin(level, 3)];
    if (level > 2)
      r += k->br[z3][pt][br_ctx(lp, ls, cls, pos, row, col)][level - 3];
    if (a) {
      r += ci == 0 ? k->dcs[pt][dctx][lv[ci] < 0] : 256;
      if (a > 14)
        r += 256 * golomb_bits(a - 15);
    }
    *lp = (uint8_t)level;
  }
  return r;
}

/* C is at 8x orthonormal scale: (C - level * q)^2 is 64x pixel error */
static int quantize(tenc_t *te, const int32_t *C, int plane, int txsz,
                    int ptx, int ctx, int dctx, int32_t *lv, int64_t *J,
                    int64_t *Dq, int64_t *En) {
  const aenc_t *E = te->E;
  const cost_t *k = &te->k;
  int szc = (Tx_Size_Sqr[txsz] + Tx_Size_Sqr_Up[txsz] + 1) >> 1;
  int pt = plane > 0, cls = tx_cls(ptx);
  const uint16_t *scan = get_scan(txsz, ptx);
  int adj = Adjusted_Tx_Size[txsz], bwl = Tx_Width_Log2[adj];
  int width = 1 << bwl, height = Tx_Height[adj], ls = width + 4;
  int area = height << bwl, z3 = imin(szc, 3);
  int ems = imin(Tx_Width_Log2[txsz], 5) + imin(Tx_Height_Log2[txsz], 5) - 4;
  int ec = cls != TX_CLASS_2D;
  int qd = E->q[plane][0], qa = E->q[plane][1];
  int64_t lam = E->lam;
  if (E->lossless) {
    int eob = 0;
    for (int ci = 0; ci < area; ci++) {
      lv[ci] = C[scan[ci]];
      if (lv[ci])
        eob = ci + 1;
    }
    *J = *Dq = *En = 0;
    return eob;
  }
  int32_t hi[1024];
  int prevnz[1024];
  int64_t dz = 0, tail = 0;
  int last = -1;
  for (int ci = 0; ci < area; ci++) {
    int a = iabs(C[scan[ci]]), q = ci ? qa : qd;
    dz += (int64_t)a * a;
    tail += (int64_t)a * a;
    int l = (a + (q >> 1)) / q;
    hi[ci] = imin(l, 1 << 18);
    prevnz[ci] = last;
    if (l) {
      last = ci;
      tail = 0;
    }
  }
  int64_t jz = dz + ((lam * k->txb[szc][ctx][1]) >> 8);
  *En = dz;
  if (last < 0) {
    *J = jz;
    *Dq = dz;
    return 0;
  }
  uint8_t lev[36 * 36];
  memset(lev, 0, (size_t)((height + 4) * ls));
  int eob = last + 1;
  int64_t D = tail;
  int R = k->txb[szc][ctx][0];
  for (int ci = last; ci >= 0; ci--) {
    int pos = scan[ci], row = pos >> bwl, col = pos & (width - 1);
    uint8_t *lp = lev + row * ls + col;
    int32_t cv = C[pos];
    int a = iabs(cv), q = ci ? qa : qd, l0 = hi[ci];
    int64_t a2 = (int64_t)a * a;
    lv[ci] = 0;
    if (ci == eob - 1 && l0 == 0) {
      eob = ci;
      D += a2;
      continue;
    }
    int islast = ci == eob - 1;
    int kb = islast ? last_ctx(ci, area)
                    : base_ctx(lp, ls, cls, pos, row, col, txsz);
    if (l0 == 0) {
      R += k->cb[szc][pt][kb][0];
      D += a2;
      continue;
    }
    int kr = br_ctx(lp, ls, cls, pos, row, col);
    int sc = ci == 0 ? k->dcs[pt][dctx][cv < 0] : 256;
    int bestl = 0, bestr = 0;
    int64_t bestj = JMAX;
    for (int l = l0; l >= imax(l0 - 1, 1); l--) {
      int lvl = imin(l, 15);
      int r = islast ? k->cbe[szc][pt][kb][imin(lvl, 3) - 1]
                     : k->cb[szc][pt][kb][imin(lvl, 3)];
      if (lvl > 2)
        r += k->br[z3][pt][kr][lvl - 3];
      r += sc;
      if (l > 14)
        r += 256 * golomb_bits(l - 15);
      int64_t e = (int64_t)a - (int64_t)l * q;
      int64_t j = e * e + ((lam * r) >> 8);
      if (j < bestj) {
        bestj = j;
        bestl = l;
        bestr = r;
      }
    }
    if (islast) {
      int er = eob_cost(k, eob, ems, pt, ec, szc);
      int64_t jl = bestj + ((lam * er) >> 8);
      if (l0 == 1 && prevnz[ci] >= 0) {
        int er2 = eob_cost(k, prevnz[ci] + 1, ems, pt, ec, szc);
        int64_t j0 = a2 + ((lam * er2) >> 8);
        if (j0 < jl) {
          eob = ci;
          D += a2;
          continue;
        }
      }
      R += er;
    } else if (l0 == 1) {
      int64_t j0 = a2 + ((lam * k->cb[szc][pt][kb][0]) >> 8);
      if (j0 <= bestj) {
        R += k->cb[szc][pt][kb][0];
        D += a2;
        continue;
      }
    }
    lv[ci] = cv < 0 ? -bestl : bestl;
    *lp = (uint8_t)imin(bestl, 15);
    int64_t e = (int64_t)a - (int64_t)bestl * q;
    D += e * e;
    R += bestr;
  }
  int64_t jc = D + ((lam * R) >> 8);
  if (jz <= jc) {
    *J = jz;
    *Dq = dz;
    return 0;
  }
  *J = jc;
  *Dq = D;
  return eob;
}

static void pred_txb(tile_t *t, int plane, int bx, int by, int txsz, int x,
                     int y) {
  dec_t *d = t->d;
  int sx = bx + 4 * x, sy = by + 4 * y;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int row = (sy << ssy) >> 2, col = (sx << ssx) >> 2;
  int sbr = row & 15, sbc = col & 15;
  int stx = Tx_Width[txsz] >> 2, sty = Tx_Height[txsz] >> 2;
  if (plane == 0 ? t->pal_y : t->pal_uv) {
    size_t st = (size_t)d->stride[plane];
    uint16_t *o = d->pl[plane] + (size_t)sy * st + (size_t)sx;
    const uint8_t *m = t->cmap[plane > 0] + y * 4 * 64 + x * 4;
    for (int i = 0; i < Tx_Height[txsz]; i++)
      for (int j = 0; j < Tx_Width[txsz]; j++)
        o[(size_t)i * st + (size_t)j] = t->pal[plane][m[i * 64 + j]];
    return;
  }
  int cfl = plane > 0 && t->uvmode == UV_CFL_PRED;
  int mode = plane == 0 ? t->ymode : cfl ? DC_PRED : t->uvmode;
  int hl = (plane == 0 ? t->avail_l : t->avail_lc) || x > 0;
  int ha = (plane == 0 ? t->avail_u : t->avail_uc) || y > 0;
  uint8_t (*bdc)[34] = t->bdec[plane];
  int har = bdc[(sbr >> ssy) - 1 + 1][(sbc >> ssx) + stx + 1];
  int hbl = bdc[(sbr >> ssy) + sty + 1][(sbc >> ssx) - 1 + 1];
  predict_intra(t, plane, sx, sy, hl, ha, har, hbl, mode, Tx_Width_Log2[txsz],
                Tx_Height_Log2[txsz]);
  if (cfl)
    predict_cfl(t, plane, sx, sy, txsz);
}

static void mark_txb(tile_t *t, int plane, int sx, int sy, int txsz) {
  dec_t *d = t->d;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int row = (sy << ssy) >> 2, col = (sx << ssx) >> 2;
  int sbr = row & 15, sbc = col & 15;
  int stx = Tx_Width[txsz] >> 2, sty = Tx_Height[txsz] >> 2;
  for (int i = 0; i < sty; i++) {
    memset(d->lftx[plane] + (size_t)((row >> ssy) + i) * (size_t)d->ms +
               (size_t)(col >> ssx),
           txsz, (size_t)stx);
    memset(&t->bdec[plane][(sbr >> ssy) + i + 1][(sbc >> ssx) + 1], 1,
           (size_t)stx);
  }
}

static int64_t sse_txb(const aenc_t *E, int plane, int x0, int y0, int w,
                       int h) {
  const dec_t *d = &E->d;
  int x1 = imin(x0 + w, E->vw[plane]), y1 = imin(y0 + h, E->vh[plane]);
  size_t st = (size_t)d->stride[plane];
  int64_t s = 0;
  for (int y = y0; y < y1; y++) {
    const uint16_t *a = E->src[plane] + (size_t)y * st;
    const uint16_t *b = d->pl[plane] + (size_t)y * st;
    int64_t acc = 0;
    for (int x = x0; x < x1; x++) {
      int e = a[x] - b[x];
      acc += e * e;
    }
    s += acc;
  }
  return s;
}

static void recon_txb(tile_t *t, int plane, int sx, int sy, int txsz, int ptx,
                      const int32_t *lv, int eob) {
  if (!eob)
    return;
  const uint16_t *scan = get_scan(txsz, ptx);
  for (int i = 0; i < eob; i++)
    t->quant[scan[i]] = lv[i];
  t->ptx = ptx;
  t->scan = scan;
  reconstruct(t, plane, sx, sy, txsz, eob);
}

static const uint8_t type_order[7] = {DCT_DCT, ADST_ADST, ADST_DCT, DCT_ADST,
                                      IDTX,    V_DCT,     H_DCT};

/* replay: the write pass must emit the levels the search chose */
static void enc_plane(tenc_t *te, int plane, int txsz, int replay, txs_t *st,
                      int64_t *Dout, int *Rout, int *nz) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  dec_t *d = t->d;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int psz = plane_bs(d, t->mi_size, plane);
  int n4w = Num_4x4_Blocks_Wide[psz], n4h = Num_4x4_Blocks_High[psz];
  int stx = Tx_Width[txsz] >> 2, sty = Tx_Height[txsz] >> 2;
  int tw = Tx_Width[txsz], th = Tx_Height[txsz];
  int bx = (t->mi_col >> ssx) * 4, by = (t->mi_row >> ssy) * 4;
  int maxx = (d->f.mi_cols * 4) >> ssx, maxy = (d->f.mi_rows * 4) >> ssy;
  size_t ps = (size_t)d->stride[plane];
  int64_t D = 0;
  int R = 0, idx = 0, anynz = 0;
  if (!replay) {
    st->n = 0;
    st->nlv = 0;
  }
  int set = intra_set(d, txsz), ntypes = 1, deft = DCT_DCT;
  if (plane == 0 && !t->lossless && d->f.base_q > 0 && set != TX_SET_DCTONLY) {
    int dir = t->use_fi ? Filter_Intra_Mode_To_Intra_Dir[t->fi_mode] : t->ymode;
    if (Tx_Type_In_Set_Intra[set][Mode_To_Txfm[dir]])
      deft = Mode_To_Txfm[dir];
    if (te->typesearch)
      ntypes = imin(te->sp.types, set == TX_SET_INTRA_1 ? 7 : 5);
  }
  for (int y = 0; y < n4h; y += sty)
    for (int x = 0; x < n4w; x += stx) {
      int sx = bx + 4 * x, sy = by + 4 * y;
      if (sx >= maxx || sy >= maxy)
        continue;
      int tdom = n4w == stx && n4h == sty && !replay && !t->lossless &&
                 sx + tw <= E->vw[plane] && sy + th <= E->vh[plane];
      const int16_t *rin = tdom ? te->rin[plane] : NULL;
      if (!rin)
        pred_txb(t, plane, bx, by, txsz, x, y);
      if (plane == 0) {
        t->max_luma_w = sx + stx * 4;
        t->max_luma_h = sy + sty * 4;
      }
      int ctx, dctx;
      txb_ctx(t, plane, sx >> 2, sy >> 2, txsz, &ctx, &dctx);
      int eob, ptx;
      int32_t *lv;
      if (replay) {
        eob = st->eob[idx];
        ptx = st->type[idx];
        lv = st->lv + st->off[idx];
      } else {
        const uint16_t *s = E->src[plane] + (size_t)sy * ps + (size_t)sx;
        const uint16_t *p = d->pl[plane] + (size_t)sy * ps + (size_t)sx;
        if (rin)
          memcpy(te->res, rin, (size_t)(tw * th) * sizeof(int16_t));
        else
          for (int i = 0; i < th; i++)
            for (int j = 0; j < tw; j++)
              te->res[i * tw + j] =
                  (int16_t)(s[(size_t)i * ps + (size_t)j] -
                            p[(size_t)i * ps + (size_t)j]);
        int64_t bj = JMAX, bdq = 0, ben = 0;
        eob = 0;
        ptx = plane ? uv_type(t, txsz) : deft;
        for (int k = 0; k < ntypes; k++) {
          int tt = ntypes > 1 ? type_order[k] : ptx;
          if (ntypes > 1 && !Tx_Type_In_Set_Intra[set][tt])
            continue;
          if (t->lossless)
            fwht4(te->res, tw, te->coef);
          else
            fwd_tx(te->res, tw, txsz, tt, te->coef);
          int64_t j, dq, en;
          int e = quantize(te, te->coef, plane, txsz, tt, ctx, dctx, te->lv, &j,
                           &dq, &en);
          if (e && plane == 0)
            j += (E->lam * type_cost(te, t, txsz, tt)) >> 8;
          if (j < bj) {
            bj = j;
            bdq = dq;
            ben = en;
            eob = e;
            ptx = tt;
            memcpy(te->lvb, te->lv, (size_t)e * sizeof(int32_t));
          }
        }
        if (!eob)
          ptx = plane ? ptx : DCT_DCT;
        lv = st->lv + st->nlv;
        memcpy(lv, te->lvb, (size_t)eob * sizeof(int32_t));
        st->eob[idx] = (uint16_t)eob;
        st->type[idx] = (uint8_t)ptx;
        st->off[idx] = st->nlv;
        st->nlv += eob;
        st->n = idx + 1;
        R += coef_cost(te, plane, txsz, ptx, ctx, dctx, lv, eob);
        if (tdom) {
          int64_t e2 = 0;
          for (int i = 0; i < tw * th; i++)
            e2 += te->res[i] * te->res[i];
          /* the decoder's integer rounding adds about 1/16 per pixel */
          D += (e2 * 64 - ben + bdq + (eob ? tw * th * 4 : 0)) >> 6;
          txb_ctx_set(t, plane, sx >> 2, sy >> 2, txsz, lv, eob);
          mark_txb(t, plane, sx, sy, txsz);
          anynz |= eob != 0;
          idx++;
          continue;
        }
      }
      recon_txb(t, plane, sx, sy, txsz, ptx, lv, eob);
      txb_ctx_set(t, plane, sx >> 2, sy >> 2, txsz, lv, eob);
      mark_txb(t, plane, sx, sy, txsz);
      if (!replay)
        D += sse_txb(E, plane, sx, sy, tw, th);
      anynz |= eob != 0;
      idx++;
    }
  if (Dout)
    *Dout = D * 64;
  if (Rout)
    *Rout = R;
  if (nz)
    *nz = anynz;
}

static int hadamard8(const int16_t *r, int st) {
  int m[64];
  for (int i = 0; i < 8; i++) {
    const int16_t *p = r + i * st;
    int a0 = p[0] + p[1], a1 = p[0] - p[1], a2 = p[2] + p[3], a3 = p[2] - p[3];
    int a4 = p[4] + p[5], a5 = p[4] - p[5], a6 = p[6] + p[7], a7 = p[6] - p[7];
    int b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
    int b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;
    int *o = m + i * 8;
    o[0] = b0 + b4;
    o[1] = b1 + b5;
    o[2] = b2 + b6;
    o[3] = b3 + b7;
    o[4] = b0 - b4;
    o[5] = b1 - b5;
    o[6] = b2 - b6;
    o[7] = b3 - b7;
  }
  int s = 0;
  for (int j = 0; j < 8; j++) {
    int *p = m + j;
    int a0 = p[0] + p[8], a1 = p[0] - p[8], a2 = p[16] + p[24];
    int a3 = p[16] - p[24], a4 = p[32] + p[40], a5 = p[32] - p[40];
    int a6 = p[48] + p[56], a7 = p[48] - p[56];
    int b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
    int b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;
    s += iabs(b0 + b4) + iabs(b1 + b5) + iabs(b2 + b6) + iabs(b3 + b7) +
         iabs(b0 - b4) + iabs(b1 - b5) + iabs(b2 - b6) + iabs(b3 - b7);
  }
  return s;
}

static int hadamard4(const int16_t *r, int st) {
  int m[16];
  for (int i = 0; i < 4; i++) {
    const int16_t *p = r + i * st;
    int a0 = p[0] + p[1], a1 = p[0] - p[1], a2 = p[2] + p[3], a3 = p[2] - p[3];
    m[i * 4] = a0 + a2;
    m[i * 4 + 1] = a1 + a3;
    m[i * 4 + 2] = a0 - a2;
    m[i * 4 + 3] = a1 - a3;
  }
  int s = 0;
  for (int j = 0; j < 4; j++) {
    int a0 = m[j] + m[4 + j], a1 = m[j] - m[4 + j];
    int a2 = m[8 + j] + m[12 + j], a3 = m[8 + j] - m[12 + j];
    s += iabs(a0 + a2) + iabs(a1 + a3) + iabs(a0 - a2) + iabs(a1 - a3);
  }
  return s;
}

static int64_t satd(const int16_t *r, int w, int h) {
  int64_t s = 0;
  if (w >= 8 && h >= 8) {
    for (int y = 0; y < h; y += 8)
      for (int x = 0; x < w; x += 8)
        s += hadamard8(r + y * w + x, w);
    return s;
  }
  for (int y = 0; y < h; y += 4)
    for (int x = 0; x < w; x += 4)
      s += 2 * hadamard4(r + y * w + x, w);
  return s;
}

typedef struct {
  uint8_t mode, fi, fim, slot;
  int8_t ang, cu, cv;
  int64_t score;
} cand_t;

static void cand_sort(cand_t *c, int n) {
  for (int i = 1; i < n; i++) {
    cand_t v = c[i];
    int j = i;
    while (j > 0 && c[j - 1].score > v.score) {
      c[j] = c[j - 1];
      j--;
    }
    c[j] = v;
  }
}

static int ymode_cost(const tenc_t *te, const tile_t *t, int mode, int ang,
                      int fi, int fim) {
  const dec_t *d = t->d;
  int r = t->mi_row, c = t->mi_col, bs = t->mi_size;
  int am = Intra_Mode_Context[t->avail_u ? MI(ymode, r - 1, c) : DC_PRED];
  int lm = Intra_Mode_Context[t->avail_l ? MI(ymode, r, c - 1) : DC_PRED];
  int cost = te->k.ym[am][lm][mode];
  if (bs >= BLOCK_8X8 && is_dir(mode))
    cost += te->k.ang[mode - V_PRED][ang + 3];
  if (mode == DC_PRED && pal_ok(t)) {
    int bctx = Mi_Width_Log2[bs] + Mi_Height_Log2[bs] - 2;
    cost += symcost(te->wt->cdf.paly[bctx][pal_ctx(t)], 0, 2);
  }
  if (mode == DC_PRED && d->s.filter_intra && imax(BW(bs), BH(bs)) <= 32) {
    cost += te->k.fi[bs][fi];
    if (fi)
      cost += te->k.fim[fim];
  }
  return cost;
}

static int txd_cost(const tenc_t *te, const tile_t *t, int txsz) {
  const dec_t *d = t->d;
  int bs = t->mi_size, r = t->mi_row, c = t->mi_col;
  if (t->lossless || bs == BLOCK_4X4 || !d->f.tx_select)
    return 0;
  int maxr = Max_Tx_Size_Rect[bs], depth = Max_Tx_Depth[bs];
  int aw = t->avail_u ? Tx_Width[MI(itx, r - 1, c)] : 0;
  int lh = t->avail_l ? Tx_Height[MI(itx, r, c - 1)] : 0;
  int ctx = (aw >= Tx_Width[maxr]) + (lh >= Tx_Height[maxr]), v = 0;
  for (int tx = maxr; tx != txsz; tx = Split_Tx_Size[tx])
    v++;
  if (depth == 1)
    return te->k.tx8[ctx][v];
  return te->k.txd[depth - 2][ctx][v];
}

static int64_t pre_score(tenc_t *te, int plane, int txsz, int16_t *keep) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  dec_t *d = t->d;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int bx = (t->mi_col >> ssx) * 4, by = (t->mi_row >> ssy) * 4;
  int w = Tx_Width[txsz], h = Tx_Height[txsz];
  pred_txb(t, plane, bx, by, txsz, 0, 0);
  size_t ps = (size_t)d->stride[plane];
  const uint16_t *s = E->src[plane] + (size_t)by * ps + (size_t)bx;
  const uint16_t *p = d->pl[plane] + (size_t)by * ps + (size_t)bx;
  for (int i = 0; i < h; i++)
    for (int j = 0; j < w; j++)
      te->res[i * w + j] =
          (int16_t)(s[(size_t)i * ps + (size_t)j] -
                    p[(size_t)i * ps + (size_t)j]);
  if (keep)
    memcpy(keep, te->res, (size_t)(w * h) * sizeof(int16_t));
  return satd(te->res, w, h);
}

static void ctx_save(tenc_t *te, int plane, uint8_t buf[4][16]) {
  tile_t *t = te->t;
  dec_t *d = t->d;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int x4 = t->mi_col >> ssx, y4 = t->mi_row >> ssy;
  int w4 = imax(1, t->bw4 >> ssx), h4 = imax(1, t->bh4 >> ssy);
  memcpy(buf[0], t->alvl[plane] + x4, (size_t)w4);
  memcpy(buf[1], t->adc[plane] + x4, (size_t)w4);
  for (int i = 0; i < h4; i++) {
    buf[2][i] = t->llvl[plane][(y4 + i) & 31];
    buf[3][i] = t->ldc[plane][(y4 + i) & 31];
  }
}

static void ctx_load(tenc_t *te, int plane, uint8_t buf[4][16]) {
  tile_t *t = te->t;
  dec_t *d = t->d;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int x4 = t->mi_col >> ssx, y4 = t->mi_row >> ssy;
  int w4 = imax(1, t->bw4 >> ssx), h4 = imax(1, t->bh4 >> ssy);
  memcpy(t->alvl[plane] + x4, buf[0], (size_t)w4);
  memcpy(t->adc[plane] + x4, buf[1], (size_t)w4);
  for (int i = 0; i < h4; i++) {
    t->llvl[plane][(y4 + i) & 31] = buf[2][i];
    t->ldc[plane][(y4 + i) & 31] = buf[3][i];
  }
}

static void swap_st(txs_t **a, txs_t **b) {
  txs_t *x = *a;
  *a = *b;
  *b = x;
}

static int64_t search_luma(tenc_t *te, int depth, node_t *nd, int *rate) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  int bs = t->mi_size;
  int maxr = t->lossless ? TX_4X4 : Max_Tx_Size_Rect[bs];
  uint8_t cbuf[4][16], bd[34][34];
  ctx_save(te, 0, cbuf);
  memcpy(bd, t->bdec[0], sizeof(bd));
  cand_t c[NCAND];
  int n = 0;
  static const uint8_t base_modes[13] = {
      DC_PRED,   V_PRED,      H_PRED,        SMOOTH_PRED,   PAETH_PRED,
      D45_PRED,  D135_PRED,   D113_PRED,     D157_PRED,     D203_PRED,
      D67_PRED,  SMOOTH_V_PRED, SMOOTH_H_PRED};
  int nm = imin(te->sp.modes, 13);
  int64_t ls = E->lams;
  for (int i = 0; i < nm; i++) {
    t->ymode = base_modes[i];
    t->angle_y = 0;
    t->use_fi = 0;
    c[n].mode = base_modes[i];
    c[n].ang = 0;
    c[n].fi = 0;
    c[n].fim = 0;
    c[n].slot = (uint8_t)n;
    c[n].score = pre_score(te, 0, maxr, te->rcy + n * 4096) * 256 +
                 ls * ymode_cost(te, t, base_modes[i], 0, 0, 0);
    n++;
  }
  if (te->sp.deltas && bs >= BLOCK_8X8) {
    cand_t dirs[8];
    int nd2 = 0;
    for (int i = 0; i < n; i++)
      if (is_dir(c[i].mode))
        dirs[nd2++] = c[i];
    cand_sort(dirs, nd2);
    int top = imin(nd2, te->sp.deltas);
    for (int i = 0; i < top; i++)
      for (int a = -3; a <= 3; a++) {
        if (!a)
          continue;
        t->ymode = dirs[i].mode;
        t->angle_y = a;
        t->use_fi = 0;
        c[n] = dirs[i];
        c[n].ang = (int8_t)a;
        c[n].slot = (uint8_t)n;
        c[n].score = pre_score(te, 0, maxr, te->rcy + n * 4096) * 256 +
                     ls * ymode_cost(te, t, dirs[i].mode, a, 0, 0);
        n++;
      }
  }
  if (te->sp.fi && t->d->s.filter_intra && imax(BW(bs), BH(bs)) <= 32 &&
      !t->lossless) {
    for (int m = 0; m < 5; m++) {
      t->ymode = DC_PRED;
      t->angle_y = 0;
      t->use_fi = 1;
      t->fi_mode = m;
      c[n].mode = DC_PRED;
      c[n].ang = 0;
      c[n].fi = 1;
      c[n].fim = (uint8_t)m;
      c[n].slot = (uint8_t)n;
      c[n].score = pre_score(te, 0, maxr, te->rcy + n * 4096) * 256 +
                   ls * ymode_cost(te, t, DC_PRED, 0, 1, m);
      n++;
    }
  }
  cand_sort(c, n);
  int K = imin(n, te->sp.K);
  int64_t best = JMAX;
  int bestr = 0;
  blk_t *b = &nd->b;
  txs_t **cur = &te->scr[depth][0], **keep = &nd->st[0];
  int ntx = t->lossless ? 1 : imin(te->sp.txdepth, Max_Tx_Depth[bs]) + 1;
  if (ntx > 3)
    ntx = 3;
  te->typesearch = 0;
  for (int i = 0; i < K; i++) {
    int tx = maxr;
    for (int k = 0; k < ntx; k++, tx = Split_Tx_Size[tx]) {
      if (k && i >= imax(1, K / 2))
        break;
      ctx_load(te, 0, cbuf);
      memcpy(t->bdec[0], bd, sizeof(bd));
      t->ymode = c[i].mode;
      t->angle_y = c[i].ang;
      t->use_fi = c[i].fi;
      t->fi_mode = c[i].fim;
      int64_t D;
      int R;
      te->rin[0] = k == 0 ? te->rcy + c[i].slot * 4096 : NULL;
      enc_plane(te, 0, tx, 0, *cur, &D, &R, NULL);
      te->rin[0] = NULL;
      R += ymode_cost(te, t, c[i].mode, c[i].ang, c[i].fi, c[i].fim) +
           txd_cost(te, t, tx);
      int64_t j = D + ((E->lam * R) >> 8);
      if (j < best) {
        best = j;
        bestr = R;
        b->ymode = c[i].mode;
        b->ay = c[i].ang;
        b->use_fi = c[i].fi;
        b->fi_mode = c[i].fim;
        b->txsz = (uint8_t)tx;
        swap_st(cur, keep);
      }
      if (tx == TX_4X4)
        break;
    }
  }
  uint32_t cand[7][8];
  int csz[7];
  int nc = pal_ok(t) ? pal_cands(E, t, 0, te->sp.palfit, cand, csz) : 0;
  int64_t prevj = JMAX, worse = 0;
  for (int ci = 0; ci < nc && worse < 2; ci++) {
    uint16_t pal[8];
    int pn = csz[ci];
    for (int k = 0; k < pn; k++)
      pal[k] = (uint16_t)cand[ci][k];
    int64_t cj = JMAX;
    const dec_t *d = t->d;
    int r = t->mi_row, cc = t->mi_col;
    int am = Intra_Mode_Context[t->avail_u ? MI(ymode, r - 1, cc) : DC_PRED];
    int lm = Intra_Mode_Context[t->avail_l ? MI(ymode, r, cc - 1) : DC_PRED];
    int bctx = Mi_Width_Log2[bs] + Mi_Height_Log2[bs] - 2, nb = d->bd;
    t->ymode = DC_PRED;
    t->angle_y = 0;
    t->use_fi = 0;
    pal_map(E, t, 0, pal, NULL, pn);
    int pr = te->k.ym[am][lm][DC_PRED] +
             symcost(te->wt->cdf.paly[bctx][pal_ctx(t)], 1, 2) +
             symcost(te->wt->cdf.palys[bctx], pn - 2, 7) +
             256 * w_pal_colors(NULL, NULL, nb, 0, pal, pn) +
             pal_tokens(te, t, 0, pn, 0);
    int tx = maxr;
    for (int k = 0; k < ntx; k++, tx = Split_Tx_Size[tx]) {
      ctx_load(te, 0, cbuf);
      memcpy(t->bdec[0], bd, sizeof(bd));
      int64_t D;
      int R;
      enc_plane(te, 0, tx, 0, *cur, &D, &R, NULL);
      R += pr + txd_cost(te, t, tx);
      int64_t j = D + ((E->lam * R) >> 8);
      cj = j < cj ? j : cj;
      if (j < best) {
        best = j;
        bestr = R;
        b->ymode = DC_PRED;
        b->ay = 0;
        b->use_fi = 0;
        b->fi_mode = 0;
        b->pal_n = (uint8_t)pn;
        memcpy(b->pal, pal, sizeof(pal));
        b->txsz = (uint8_t)tx;
        swap_st(cur, keep);
      }
      if (tx == TX_4X4)
        break;
    }
    worse = cj > prevj ? worse + 1 : 0;
    prevj = cj;
  }
  if (b->pal_n)
    pal_map(E, t, 0, b->pal, NULL, b->pal_n);
  else
    t->pal_y = 0;
  t->ymode = b->ymode;
  t->angle_y = b->ay;
  t->use_fi = b->use_fi;
  t->fi_mode = b->fi_mode;
  if (te->sp.types > 1 && !t->lossless && b->txsz != TX_64X64) {
    ctx_load(te, 0, cbuf);
    memcpy(t->bdec[0], bd, sizeof(bd));
    te->typesearch = 1;
    int64_t D;
    int R;
    enc_plane(te, 0, b->txsz, 0, *cur, &D, &R, NULL);
    te->typesearch = 0;
    R += ymode_cost(te, t, b->ymode, b->ay, b->use_fi, b->fi_mode) +
         txd_cost(te, t, b->txsz);
    int64_t j = D + ((E->lam * R) >> 8);
    if (j < best) {
      best = j;
      bestr = R;
      swap_st(cur, keep);
    }
  }
  ctx_load(te, 0, cbuf);
  memcpy(t->bdec[0], bd, sizeof(bd));
  enc_plane(te, 0, b->txsz, 1, *keep, NULL, NULL, NULL);
  *rate = bestr;
  return best;
}

static int uvmode_cost(const tenc_t *te, const tile_t *t, int uvmode, int ang,
                       int cu, int cv) {
  int cost = cfl_ok(t) ? te->k.uvc[t->ymode][uvmode]
                       : te->k.uvn[t->ymode][uvmode];
  if (uvmode == DC_PRED && pal_ok(t))
    cost += symcost(te->wt->cdf.paluv[t->pal_y > 0], 0, 2);
  if (uvmode == UV_CFL_PRED) {
    int su = cu == 0 ? 0 : cu < 0 ? 1 : 2, sv = cv == 0 ? 0 : cv < 0 ? 1 : 2;
    cost += te->k.cfls[su * 3 + sv - 1];
    if (su)
      cost += te->k.cfla[(su - 1) * 3 + sv][iabs(cu) - 1];
    if (sv)
      cost += te->k.cfla[(sv - 1) * 3 + su][iabs(cv) - 1];
  }
  if (t->mi_size >= BLOCK_8X8 && is_dir(uvmode))
    cost += te->k.ang[uvmode - V_PRED][ang + 3];
  return cost;
}

/* least-squares CfL scale for one chroma plane, in 1/8 units */
static int cfl_alpha(tenc_t *te, int plane, int txsz) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  dec_t *d = t->d;
  int ssx = d->ssx, ssy = d->ssy;
  int sx = (t->mi_col >> ssx) * 4, sy = (t->mi_row >> ssy) * 4;
  int w = Tx_Width[txsz], h = Tx_Height[txsz];
  t->uvmode = DC_PRED;
  pred_txb(t, plane, sx, sy, txsz, 0, 0);
  const uint16_t *luma = d->pl[0];
  size_t ls = (size_t)d->stride[0], cs = (size_t)d->stride[plane];
  int L[32 * 32];
  int64_t avg = 0;
  for (int i = 0; i < h; i++) {
    int ly = imin((sy + i) << ssy, t->max_luma_h - (1 << ssy));
    for (int j = 0; j < w; j++) {
      int lx = imin((sx + j) << ssx, t->max_luma_w - (1 << ssx));
      int s = 0;
      for (int dy = 0; dy <= ssy; dy++)
        for (int dx = 0; dx <= ssx; dx++)
          s += luma[(size_t)(ly + dy) * ls + (size_t)(lx + dx)];
      L[i * w + j] = s << (3 - ssx - ssy);
      avg += L[i * w + j];
    }
  }
  int lwh = Tx_Width_Log2[txsz] + Tx_Height_Log2[txsz];
  int a = (int)((avg + ((w * h) >> 1)) >> lwh);
  int64_t sxy = 0, sxx = 0;
  int x1 = imin(sx + w, E->vw[plane]) - sx;
  int y1 = imin(sy + h, E->vh[plane]) - sy;
  for (int i = 0; i < y1; i++)
    for (int j = 0; j < x1; j++) {
      int l = L[i * w + j] - a;
      int e = E->src[plane][(size_t)(sy + i) * cs + (size_t)(sx + j)] -
              d->pl[plane][(size_t)(sy + i) * cs + (size_t)(sx + j)];
      sxy += (int64_t)l * e;
      sxx += (int64_t)l * l;
    }
  if (sxx == 0)
    return 0;
  int64_t al = (64 * sxy * 2 + (sxy >= 0 ? sxx : -sxx)) / (2 * sxx);
  return clip3(-16, 16, (int)al);
}

static int64_t search_chroma(tenc_t *te, int depth, node_t *nd, int *rate) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  int bs = t->mi_size;
  int tx = t->lossless ? TX_4X4 : uv_txsz(t->d, bs);
  uint8_t cbuf[2][4][16], bd[2][34][34];
  for (int p = 1; p < 3; p++) {
    ctx_save(te, p, cbuf[p - 1]);
    memcpy(bd[p - 1], t->bdec[p], sizeof(bd[0]));
  }
  cand_t c[NCAND];
  int n = 0;
  static const uint8_t uvm[13] = {DC_PRED,    V_PRED,       H_PRED,
                                  SMOOTH_PRED, PAETH_PRED,  D45_PRED,
                                  D135_PRED,  D113_PRED,    D157_PRED,
                                  D203_PRED,  D67_PRED,     SMOOTH_V_PRED,
                                  SMOOTH_H_PRED};
  int nm = imin(te->sp.uvmodes, 13);
  int64_t ls = E->lams;
  for (int i = 0; i < nm; i++) {
    t->uvmode = uvm[i];
    t->angle_uv = 0;
    c[n].mode = uvm[i];
    c[n].ang = 0;
    c[n].cu = c[n].cv = 0;
    c[n].slot = (uint8_t)n;
    c[n].score = (pre_score(te, 1, tx, te->rcu + n * 8192) +
                  pre_score(te, 2, tx, te->rcu + n * 8192 + 4096)) *
                     256 +
                 ls * uvmode_cost(te, t, uvm[i], 0, 0, 0);
    n++;
  }
  cand_sort(c, n);
  int K = imin(n, imax(1, te->sp.K - 1));
  if (cfl_ok(t)) {
    int cu = cfl_alpha(te, 1, tx), cv = cfl_alpha(te, 2, tx);
    if (cu || cv) {
      c[K].mode = UV_CFL_PRED;
      c[K].ang = 0;
      c[K].cu = (int8_t)cu;
      c[K].cv = (int8_t)cv;
      c[K].slot = 255;
      K++;
    }
  }
  int64_t best = JMAX;
  int bestr = 0;
  blk_t *b = &nd->b;
  for (int i = 0; i < K; i++) {
    for (int p = 1; p < 3; p++) {
      ctx_load(te, p, cbuf[p - 1]);
      memcpy(t->bdec[p], bd[p - 1], sizeof(bd[0]));
    }
    t->uvmode = c[i].mode;
    t->angle_uv = c[i].ang;
    t->cfl_u = c[i].cu;
    t->cfl_v = c[i].cv;
    int64_t D1, D2;
    int R1, R2;
    int16_t *rc = c[i].slot < 255 ? te->rcu + c[i].slot * 8192 : NULL;
    te->rin[1] = rc;
    enc_plane(te, 1, tx, 0, te->scr[depth][1], &D1, &R1, NULL);
    te->rin[1] = NULL;
    te->rin[2] = rc ? rc + 4096 : NULL;
    enc_plane(te, 2, tx, 0, te->scr[depth][2], &D2, &R2, NULL);
    te->rin[2] = NULL;
    int R = R1 + R2 + uvmode_cost(te, t, c[i].mode, c[i].ang, c[i].cu, c[i].cv);
    int64_t j = ((D1 + D2) * E->wchroma >> 8) + ((E->lam * R) >> 8);
    if (j < best) {
      best = j;
      bestr = R;
      b->uvmode = c[i].mode;
      b->auv = c[i].ang;
      b->cfl_u = c[i].cu;
      b->cfl_v = c[i].cv;
      swap_st(&te->scr[depth][1], &nd->st[1]);
      swap_st(&te->scr[depth][2], &nd->st[2]);
    }
  }
  uint32_t cand[7][8];
  int csz[7];
  int nc = pal_ok(t) ? pal_cands(E, t, 1, te->sp.palfit, cand, csz) : 0;
  int64_t prevj = JMAX, worse = 0;
  for (int ci = 0; ci < nc && worse < 2; ci++) {
    uint16_t pu[8], pv[8];
    int pn = csz[ci];
    for (int k = 0; k < pn; k++) {
      pu[k] = (uint16_t)(cand[ci][k] >> 16);
      pv[k] = (uint16_t)(cand[ci][k] & 0xffff);
    }
    for (int p = 1; p < 3; p++) {
      ctx_load(te, p, cbuf[p - 1]);
      memcpy(t->bdec[p], bd[p - 1], sizeof(bd[0]));
    }
    const cdf_t *cw = &te->wt->cdf;
    int bctx = Mi_Width_Log2[bs] + Mi_Height_Log2[bs] - 2, nb = t->d->bd;
    t->uvmode = DC_PRED;
    t->angle_uv = 0;
    t->cfl_u = t->cfl_v = 0;
    pal_map(E, t, 1, pu, pv, pn);
    int R = uvmode_cost(te, t, DC_PRED, 0, 0, 0) -
            symcost(cw->paluv[t->pal_y > 0], 0, 2) +
            symcost(cw->paluv[t->pal_y > 0], 1, 2) +
            symcost(cw->paluvs[bctx], pn - 2, 7) +
            256 * (w_pal_colors(NULL, NULL, nb, 1, pu, pn) +
                   w_pal_v(NULL, nb, pv, pn)) +
            pal_tokens(te, t, 1, pn, 0);
    int64_t D1, D2;
    int R1, R2;
    enc_plane(te, 1, tx, 0, te->scr[depth][1], &D1, &R1, NULL);
    enc_plane(te, 2, tx, 0, te->scr[depth][2], &D2, &R2, NULL);
    R += R1 + R2;
    int64_t j = ((D1 + D2) * E->wchroma >> 8) + ((E->lam * R) >> 8);
    worse = j > prevj ? worse + 1 : 0;
    prevj = j;
    if (j < best) {
      best = j;
      bestr = R;
      b->uvmode = DC_PRED;
      b->auv = 0;
      b->cfl_u = b->cfl_v = 0;
      b->pal_uv = (uint8_t)pn;
      memcpy(b->palu, pu, sizeof(pu));
      memcpy(b->palv, pv, sizeof(pv));
      swap_st(&te->scr[depth][1], &nd->st[1]);
      swap_st(&te->scr[depth][2], &nd->st[2]);
    }
    t->pal_uv = 0;
  }
  for (int p = 1; p < 3; p++) {
    ctx_load(te, p, cbuf[p - 1]);
    memcpy(t->bdec[p], bd[p - 1], sizeof(bd[0]));
  }
  t->uvmode = b->uvmode;
  t->angle_uv = b->auv;
  t->cfl_u = b->cfl_u;
  t->cfl_v = b->cfl_v;
  if (b->pal_uv)
    pal_map(E, t, 1, b->palu, b->palv, b->pal_uv);
  enc_plane(te, 1, tx, 1, nd->st[1], NULL, NULL, NULL);
  enc_plane(te, 2, tx, 1, nd->st[2], NULL, NULL, NULL);
  *rate = bestr;
  return best;
}

static int st_allzero(const txs_t *s) {
  for (int i = 0; i < s->n; i++)
    if (s->eob[i])
      return 0;
  return 1;
}

static void commit_mi(tenc_t *te, const blk_t *b) {
  tile_t *t = te->t;
  dec_t *d = t->d;
  int r = t->mi_row, c = t->mi_col;
  for (int y = 0; y < t->bh4; y++) {
    size_t o = (size_t)(r + y) * (size_t)d->ms + (size_t)c;
    memset(d->ymode + o, b->ymode, (size_t)t->bw4);
    if (t->has_chroma)
      memset(d->uvmode + o, b->uvmode, (size_t)t->bw4);
    memset(d->skip + o, b->skip, (size_t)t->bw4);
    memset(d->misz + o, b->bs, (size_t)t->bw4);
    memset(d->itx + o, t->lossless ? TX_4X4 : b->txsz, (size_t)t->bw4);
    memset(d->pal0 + o, b->pal_n, (size_t)t->bw4);
    memset(d->pal1 + o, b->pal_uv, (size_t)t->bw4);
  }
}

static int64_t search_block(tenc_t *te, int depth, int r, int c, int bs,
                            node_t *nd) {
  aenc_t *E = te->E;
  tile_t *t = te->t;
  dec_t *d = t->d;
  blk_setup(t, r, c, bs);
  blk_t *b = &nd->b;
  memset(b, 0, sizeof(*b));
  b->bs = (uint8_t)bs;
  int ry, ruv = 0;
  int64_t dist = search_luma(te, depth, nd, &ry) - ((E->lam * ry) >> 8);
  if (t->has_chroma)
    dist += search_chroma(te, depth, nd, &ruv) - ((E->lam * ruv) >> 8);
  else
    nd->st[1]->n = nd->st[2]->n = 0;
  int zero = st_allzero(nd->st[0]) &&
             (!t->has_chroma ||
              (st_allzero(nd->st[1]) && st_allzero(nd->st[2])));
  b->skip = (uint8_t)zero;
  int sctx = (t->avail_u ? MI(skip, r - 1, c) : 0) +
             (t->avail_l ? MI(skip, r, c - 1) : 0);
  int R = ry + ruv + te->k.skip[sctx][zero];
  commit_mi(te, b);
  return dist + ((E->lam * R) >> 8);
}

static void snap_take(tenc_t *te, snap_t *s, int r, int c, int bs, int load) {
  tile_t *t = te->t;
  dec_t *d = t->d;
  int bw4 = Num_4x4_Blocks_Wide[bs], bh4 = Num_4x4_Blocks_High[bs];
  for (int p = 0; p < d->np; p++) {
    int ssx = p ? d->ssx : 0, ssy = p ? d->ssy : 0;
    int x0 = (c * 4) >> ssx, y0 = (r * 4) >> ssy;
    int w = imax(4, (bw4 * 4) >> ssx), h = imax(4, (bh4 * 4) >> ssy);
    size_t st = (size_t)d->stride[p];
    for (int y = 0; y < h; y++) {
      uint16_t *a = d->pl[p] + (size_t)(y0 + y) * st + (size_t)x0;
      uint16_t *b = s->pix[p] + (size_t)y * (size_t)w;
      if (load)
        memcpy(a, b, (size_t)w * 2);
      else
        memcpy(b, a, (size_t)w * 2);
    }
    int x4 = c >> ssx, y4 = r >> ssy;
    int w4 = imax(1, bw4 >> ssx), h4 = imax(1, bh4 >> ssy);
    uint8_t (*cx)[16] = s->ctx[p];
    if (load) {
      memcpy(t->alvl[p] + x4, cx[0], (size_t)w4);
      memcpy(t->adc[p] + x4, cx[1], (size_t)w4);
      for (int i = 0; i < h4; i++) {
        t->llvl[p][(y4 + i) & 31] = cx[2][i];
        t->ldc[p][(y4 + i) & 31] = cx[3][i];
      }
      memcpy(t->bdec[p], s->bdec[p], sizeof(s->bdec[p]));
    } else {
      memcpy(cx[0], t->alvl[p] + x4, (size_t)w4);
      memcpy(cx[1], t->adc[p] + x4, (size_t)w4);
      for (int i = 0; i < h4; i++) {
        cx[2][i] = t->llvl[p][(y4 + i) & 31];
        cx[3][i] = t->ldc[p][(y4 + i) & 31];
      }
      memcpy(s->bdec[p], t->bdec[p], sizeof(s->bdec[p]));
    }
    uint8_t *arr = d->lftx[p];
    for (int y = 0; y < h4; y++) {
      uint8_t *a = arr + (size_t)(y4 + y) * (size_t)d->ms + (size_t)x4;
      uint8_t *b = s->mi[5 + p] + y * w4;
      if (load)
        memcpy(a, b, (size_t)w4);
      else
        memcpy(b, a, (size_t)w4);
    }
  }
  uint8_t *arrs[7] = {d->ymode, d->uvmode, d->skip, d->misz,
                      d->itx,   d->pal0,   d->pal1};
  for (int k = 0; k < 7; k++)
    for (int y = 0; y < bh4; y++) {
      uint8_t *a = arrs[k] + (size_t)(r + y) * (size_t)d->ms + (size_t)c;
      uint8_t *b = s->mi[k >= 5 ? k + 3 : k] + y * bw4;
      if (load)
        memcpy(a, b, (size_t)bw4);
      else
        memcpy(b, a, (size_t)bw4);
    }
}

static int part_cost(tenc_t *te, int r, int c, int bs, int part) {
  tile_t *t = te->wt;
  dec_t *d = t->d;
  if (bs < BLOCK_8X8)
    return 0;
  int n4 = Num_4x4_Blocks_Wide[bs], half = n4 >> 1;
  int hr = r + half < d->f.mi_rows, hc = c + half < d->f.mi_cols;
  int au = r - 1 >= t->r0, al = c - 1 >= t->c0;
  int bsl = Mi_Width_Log2[bs];
  int above = au && Mi_Width_Log2[MI(misz, r - 1, c)] < bsl;
  int left = al && Mi_Height_Log2[MI(misz, r, c - 1)] < bsl;
  int ctx = left * 2 + above, n;
  const uint16_t *cdf;
  switch (bsl) {
  case 1:
    cdf = t->cdf.p8[ctx];
    n = 4;
    break;
  case 2:
    cdf = t->cdf.p16[ctx];
    n = 10;
    break;
  case 3:
    cdf = t->cdf.p32[ctx];
    n = 10;
    break;
  default:
    cdf = t->cdf.p64[ctx];
    n = 10;
    break;
  }
  if (hr && hc)
    return symcost(cdf, part, n);
  if (!hr && !hc)
    return 0;
#define PP(x) (cdf[x] - ((x) ? cdf[(x) - 1] : 0))
  int ps;
  if (hc)
    ps = PP(PARTITION_VERT) + PP(PARTITION_SPLIT) + PP(PARTITION_HORZ_A) +
         PP(PARTITION_VERT_A) + PP(PARTITION_VERT_B) + PP(PARTITION_VERT_4);
  else
    ps = PP(PARTITION_HORZ) + PP(PARTITION_SPLIT) + PP(PARTITION_HORZ_A) +
         PP(PARTITION_HORZ_B) + PP(PARTITION_VERT_A) + PP(PARTITION_HORZ_4);
#undef PP
  ps = clip3(1, 32767, ps);
  return g_bits[part == PARTITION_SPLIT ? ps : 32768 - ps];
}

static node_t *node_at(tenc_t *te, int depth, int xi, int yi) {
  return &te->nodes[depth][(yi << depth) + xi];
}

static int64_t search_half(tenc_t *te, int depth, int r, int c, int bs,
                           node_t *nd, int o, int k) {
  node_t v;
  memset(&v, 0, sizeof(v));
  for (int p = 0; p < 3; p++)
    v.st[p] = nd->hvst[o][k][p];
  int64_t j = search_block(te, depth, r, c, bs, &v);
  nd->hv[o][k] = v.b;
  for (int p = 0; p < 3; p++)
    nd->hvst[o][k][p] = v.st[p];
  return j;
}

static int64_t search_part(tenc_t *te, int depth, int xi, int yi, int r,
                           int c, int bs) {
  aenc_t *E = te->E;
  dec_t *d = te->t->d;
  if (r >= d->f.mi_rows || c >= d->f.mi_cols)
    return 0;
  node_t *nd = node_at(te, depth, xi, yi);
  int n4 = Num_4x4_Blocks_Wide[bs], half = n4 >> 1;
  int hr = r + half < d->f.mi_rows, hc = c + half < d->f.mi_cols;
  int can_split = bs > te->sp.minbs || (!hr && !hc);
  int ok[3] = {hr && hc, 0, 0};
  if (bs >= BLOCK_8X8 && (te->sp.rect || !(hr && hc)))
    for (int o = 0; o < 2; o++) {
      int sub = Partition_Subsize[PARTITION_HORZ + o][bs];
      if (d->np > 1 && plane_bs(d, sub, 1) == BLOCK_INVALID)
        continue;
      ok[1 + o] = o ? hr : hc;
    }
  if (hr && hc && !te->sp.rect)
    ok[1] = ok[2] = 0;
  int nleft = can_split + ok[0] + ok[1] + ok[2], evals = 0, cur = 0;
  snap_t *s0 = te->snap[depth][0], *s1 = te->snap[depth][1];
  int64_t best = JMAX;
  for (int o = 0; o < 3; o++) {
    if (!ok[o])
      continue;
    if (evals++)
      snap_take(te, s0, r, c, bs, 1);
    else if (nleft > 1)
      snap_take(te, s0, r, c, bs, 0);
    nleft--;
    int part = o == 0   ? PARTITION_NONE
               : o == 1 ? PARTITION_HORZ
                        : PARTITION_VERT;
    int64_t j = (E->lam * part_cost(te, r, c, bs, part)) >> 8;
    if (o == 0) {
      j += search_block(te, depth, r, c, bs, nd);
    } else {
      int sub = Partition_Subsize[part][bs];
      j += search_half(te, depth, r, c, sub, nd, o - 1, 0);
      if (j < best && (o == 1 ? hr : hc))
        j += search_half(te, depth, o == 1 ? r + half : r,
                         o == 1 ? c : c + half, sub, nd, o - 1, 1);
    }
    cur = j < best;
    if (cur) {
      best = j;
      nd->part = (uint8_t)part;
      if (nleft)
        snap_take(te, s1, r, c, bs, 0);
    }
  }
  if (!can_split) {
    if (!cur)
      snap_take(te, s1, r, c, bs, 1);
    return best;
  }
  if (evals)
    snap_take(te, s0, r, c, bs, 1);
  int sub = Partition_Subsize[PARTITION_SPLIT][bs];
  int64_t js = (E->lam * part_cost(te, r, c, bs, PARTITION_SPLIT)) >> 8;
  for (int k = 0; k < 4 && js < best; k++) {
    int dy = k >> 1, dx = k & 1;
    js += search_part(te, depth + 1, xi * 2 + dx, yi * 2 + dy, r + dy * half,
                      c + dx * half, sub);
  }
  if (js < best) {
    nd->part = PARTITION_SPLIT;
    return js;
  }
  snap_take(te, s1, r, c, bs, 1);
  return best;
}

static int log_put(tenc_t *te, int v) {
  int32_t x = v;
  if (pd_buf_put(&te->log, &x, 4)) {
    te->err = PD_ERR_NOMEM;
    return 1;
  }
  return 0;
}

static void log_blk(tenc_t *te, const blk_t *b, txs_t *const *st, int r,
                    int c) {
  dec_t *d = te->t->d;
  int v[11] = {b->bs,    b->skip,  b->ymode,  b->ay,      b->uvmode, b->auv,
               b->cfl_u, b->cfl_v, b->use_fi, b->fi_mode, b->txsz};
  for (int i = 0; i < 11; i++)
    log_put(te, v[i]);
  log_put(te, b->pal_n);
  for (int i = 0; i < b->pal_n; i++)
    log_put(te, b->pal[i]);
  log_put(te, b->pal_uv);
  for (int i = 0; i < b->pal_uv; i++) {
    log_put(te, b->palu[i]);
    log_put(te, b->palv[i]);
  }
  if (b->skip)
    return;
  int bw4 = Num_4x4_Blocks_Wide[b->bs], bh4 = Num_4x4_Blocks_High[b->bs];
  int hasc = d->np > 1;
  if (bh4 == 1 && d->ssy && (r & 1) == 0)
    hasc = 0;
  else if (bw4 == 1 && d->ssx && (c & 1) == 0)
    hasc = 0;
  for (int p = 0; p < 1 + 2 * hasc; p++) {
    const txs_t *s = st[p];
    for (int i = 0; i < s->n; i++) {
      log_put(te, s->eob[i]);
      log_put(te, s->type[i]);
      const int32_t *lv = s->lv + s->off[i];
      for (int k = 0; k < s->eob[i]; k++)
        log_put(te, lv[k]);
    }
  }
}

static void log_tree(tenc_t *te, int depth, int xi, int yi, int r, int c,
                     int bs) {
  dec_t *d = te->t->d;
  if (r >= d->f.mi_rows || c >= d->f.mi_cols)
    return;
  node_t *nd = node_at(te, depth, xi, yi);
  int half = Num_4x4_Blocks_Wide[bs] >> 1;
  if (bs >= BLOCK_8X8)
    log_put(te, nd->part);
  if (nd->part == PARTITION_SPLIT) {
    int sub = Partition_Subsize[PARTITION_SPLIT][bs];
    for (int k = 0; k < 4; k++) {
      int dy = k >> 1, dx = k & 1;
      log_tree(te, depth + 1, xi * 2 + dx, yi * 2 + dy, r + dy * half,
               c + dx * half, sub);
    }
  } else if (nd->part == PARTITION_NONE) {
    log_blk(te, &nd->b, nd->st, r, c);
  } else {
    int o = nd->part == PARTITION_VERT;
    log_blk(te, &nd->hv[o][0], nd->hvst[o][0], r, c);
    int r2 = o ? r : r + half, c2 = o ? c + half : c;
    if (r2 < d->f.mi_rows && c2 < d->f.mi_cols)
      log_blk(te, &nd->hv[o][1], nd->hvst[o][1], r2, c2);
  }
}

static void sb_bdec(tile_t *t, int r, int c) {
  dec_t *d = t->d;
  for (int p = 0; p < d->np; p++) {
    int ssx = p ? d->ssx : 0, ssy = p ? d->ssy : 0;
    int sw = (t->c1 - c) >> ssx, sh = (t->r1 - r) >> ssy;
    for (int y = -1; y <= (16 >> ssy); y++)
      for (int x = -1; x <= (16 >> ssx); x++) {
        int v = 0;
        if (y < 0 && x < sw)
          v = 1;
        else if (x < 0 && y < sh)
          v = 1;
        t->bdec[p][y + 1][x + 1] = (uint8_t)v;
      }
    t->bdec[p][(16 >> ssy) + 1][0] = 0;
  }
}

static void tile_reset(tenc_t *te, tile_t *t, uint8_t *buf) {
  aenc_t *E = te->E;
  size_t cols = (size_t)E->d.ms + 64;
  memset(buf, 0, cols * 6);
  for (int p = 0; p < 3; p++) {
    t->alvl[p] = buf + cols * (size_t)p;
    t->adc[p] = buf + cols * (size_t)(3 + p);
  }
  memset(t->llvl, 0, sizeof(t->llvl));
  memset(t->ldc, 0, sizeof(t->ldc));
  t->cdf = E->d.cdf0;
}

/* the decoder's lr_src: rows past the stripe come from the deblocked frame */
static inline int lr_px(const lr_ctx *c, int x, int y) {
  x = clip3(0, c->endx, x);
  y = clip3(0, c->endy, y);
  if (y < c->sty0)
    return c->cur[(size_t)imax(c->sty0 - 2, y) * c->st + (size_t)x];
  if (y > c->sty1)
    return c->cur[(size_t)imin(c->sty1 + 2, y) * c->st + (size_t)x];
  return c->cdef[(size_t)y * c->st + (size_t)x];
}

typedef struct {
  int64_t e[3]; /* SSE unfiltered, with the Wiener pick, with the SGR pick */
  lru_t w, s;
} lrst_t;

typedef struct {
  aenc_t *E;
  int plane, us, rows, cols, nstripes, nsets;
  const uint8_t *sets;
  const uint16_t *cur, *cdef;
  uint16_t *dst;
  lrst_t *st;
} lrjob_t;

typedef struct {
  lr_ctx c;
  int x, y, w, h;
} lrchunk_t;

/* chunks are at most 64 wide; the filters reach 3 samples out */
#define LR_PW 70
#define SG_W 66

typedef struct {
  int32_t *Pall; /* the gathered window of every chunk of the unit */
  int32_t T[LR_PW * LR_PW];
  int32_t s[2][SG_W * SG_W], q[2][SG_W * SG_W]; /* radius 1 and 2 sums */
  int32_t A[SG_W * SG_W], B[SG_W * SG_W];
  int32_t hs[2][LR_PW * SG_W], hq[2][LR_PW * SG_W];
  int32_t F[16][2][64 * 64];
} lrbuf_t;

/* the pieces of unit (ur, uc) the decoder filters, stripe by stripe */
static int lr_chunks(const lrjob_t *j, int ur, int uc, lrchunk_t *o) {
  const dec_t *d = &j->E->d;
  int p = j->plane, ssx = p ? d->ssx : 0, ssy = p ? d->ssy : 0, n = 0;
  lr_ctx c;
  c.d = d;
  c.plane = p;
  c.cur = j->cur;
  c.cdef = j->cdef;
  c.dst = j->dst;
  c.st = (size_t)d->stride[p];
  c.endx = rnd2(d->f.upw, ssx) - 1;
  c.endy = rnd2(d->f.h, ssy) - 1;
  int x0 = uc * j->us;
  int x1 = uc == j->cols - 1 ? c.endx : imin(c.endx, x0 + j->us - 1);
  for (int sn = 0; sn < j->nstripes; sn++) {
    c.sty0 = (-8 + sn * 64) >> ssy;
    c.sty1 = c.sty0 + (64 >> ssy) - 1;
    int y0 = imax(0, c.sty0), y1 = imin(c.endy, c.sty1);
    int lumay = imax(0, sn * 64 - 8);
    if (y0 > y1 || imin(j->rows - 1, ((lumay + 8) >> ssy) / j->us) != ur)
      continue;
    for (int x = x0; x <= x1; x += 64) {
      o[n].c = c;
      o[n].x = x;
      o[n].y = y0;
      o[n].w = imin(64, x1 - x + 1);
      o[n].h = y1 - y0 + 1;
      n++;
    }
  }
  return n;
}

static void lr_gather(const lrchunk_t *k, int32_t *P) {
  for (int i = -3; i < k->h + 3; i++)
    for (int jx = -3; jx < k->w + 3; jx++)
      P[(i + 3) * LR_PW + jx + 3] = lr_px(&k->c, k->x + jx, k->y + i);
}

static int64_t lr_sse(const aenc_t *E, int p, const lrchunk_t *k,
                      const uint16_t *a) {
  int64_t s = 0;
  size_t st = (size_t)E->d.stride[p];
  for (int i = 0; i < k->h; i++) {
    size_t o = (size_t)(k->y + i) * st + (size_t)k->x;
    for (int jx = 0; jx < k->w; jx++) {
      int e = E->src[p][o + (size_t)jx] - a[o + (size_t)jx];
      s += e * e;
    }
  }
  return s;
}

static int64_t rdiv(__int128 n, __int128 d) {
  __int128 q = n >= 0 ? (2 * n + d) / (2 * d) : -((-2 * n + d) / (2 * d));
  return (int64_t)q;
}

/* solves A x = b over the unknowns k0..2, rounded; 0 when singular */
static int solve3(int64_t A[3][3], const int64_t b[3], int k0, int64_t *x) {
  int64_t m = 1;
  for (int r = k0; r < 3; r++) {
    for (int c = k0; c < 3; c++) {
      int64_t v = A[r][c] < 0 ? -A[r][c] : A[r][c];
      m = v > m ? v : m;
    }
    int64_t v = b[r] < 0 ? -b[r] : b[r];
    m = v > m ? v : m;
  }
  int sh = 0;
  while ((m >> sh) >= ((int64_t)1 << 40))
    sh++;
  __int128 a[3][3], v[3];
  for (int r = 0; r < 3; r++) {
    v[r] = b[r] >> sh;
    for (int c = 0; c < 3; c++)
      a[r][c] = A[r][c] >> sh;
  }
  if (k0 == 2) {
    if (a[2][2] <= 0)
      return 0;
    x[2] = rdiv(v[2], a[2][2]);
    return 1;
  }
  if (k0 == 1) {
    __int128 det = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    if (det <= 0)
      return 0;
    x[1] = rdiv(v[1] * a[2][2] - a[1][2] * v[2], det);
    x[2] = rdiv(a[1][1] * v[2] - v[1] * a[2][1], det);
    return 1;
  }
  __int128 det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                 a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                 a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (det <= 0)
    return 0;
  for (int k = 0; k < 3; k++) {
    __int128 m3[3][3];
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 3; c++)
        m3[r][c] = c == k ? v[r] : a[r][c];
    __int128 dk = m3[0][0] * (m3[1][1] * m3[2][2] - m3[1][2] * m3[2][1]) -
                  m3[0][1] * (m3[1][0] * m3[2][2] - m3[1][2] * m3[2][0]) +
                  m3[0][2] * (m3[1][0] * m3[2][1] - m3[1][1] * m3[2][0]);
    x[k] = rdiv(dk, det);
  }
  return 1;
}

/* Wiener taps by alternating least squares: the vertical taps for fixed
 * horizontal ones, then the other way round */
static void wiener_search(const lrjob_t *j, const lrchunk_t *ch, int nch,
                          lrbuf_t *g, lrst_t *o) {
  const aenc_t *E = j->E;
  int p = j->plane, k0 = p > 0, sh = E->d.bd - 8;
  size_t st = (size_t)E->d.stride[p];
  int f[2][7] = {{0, 0, 0, 128, 0, 0, 0}, {0, 0, 0, 128, 0, 0, 0}};
  for (int it = 0; it < 4; it++) {
    int pass = !(it & 1);
    int64_t A[3][3] = {{0}}, b[3] = {0};
    const int *h = f[pass ? 1 : 0];
    int sx = pass ? 1 : LR_PW, sy = pass ? LR_PW : 1;
    for (int q = 0; q < nch; q++) {
      const lrchunk_t *k = &ch[q];
      const int32_t *P = g->Pall + (size_t)q * LR_PW * LR_PW;
      int32_t *T = g->T;
      int ty = pass ? k->h + 6 : k->h, tx = pass ? k->w : k->w + 6;
      for (int y = 0; y < ty; y++)
        for (int x = 0; x < tx; x++) {
          const int32_t *v = P + y * LR_PW + x;
          T[y * LR_PW + x] = h[3] * v[3 * sx] + h[0] * (v[0] + v[6 * sx]) +
                             h[1] * (v[sx] + v[5 * sx]) +
                             h[2] * (v[2 * sx] + v[4 * sx]);
        }
      for (int i = 0; i < k->h; i++)
        for (int jx = 0; jx < k->w; jx++) {
          const int32_t *w0 = T + i * LR_PW + jx;
          int64_t R[7];
          for (int r = 0; r < 7; r++)
            R[r] = w0[r * sy];
          int sv = E->src[p][(size_t)(k->y + i) * st + (size_t)(k->x + jx)];
          int64_t tv = ((int64_t)sv * 16384 - 128 * R[3]) >> sh, F[3];
          for (int t = 0; t < 3; t++)
            F[t] = (R[t] + R[6 - t] - 2 * R[3]) >> sh;
          for (int r = k0; r < 3; r++) {
            b[r] += F[r] * tv;
            for (int c = k0; c <= r; c++)
              A[r][c] += F[r] * F[c];
          }
        }
    }
    for (int r = k0; r < 3; r++)
      for (int c = r + 1; c < 3; c++)
        A[r][c] = A[c][r];
    int64_t x[3] = {0, 0, 0};
    if (!solve3(A, b, k0, x))
      continue;
    int tap = pass ? 0 : 1, sum = 0;
    for (int t = 0; t < 3; t++) {
      int64_t v = t < k0 ? 0 : x[t];
      v = v < Wiener_Taps_Min[t] ? Wiener_Taps_Min[t]
          : v > Wiener_Taps_Max[t] ? Wiener_Taps_Max[t]
                                   : v;
      f[tap][t] = f[tap][6 - t] = (int)v;
      sum += (int)v;
    }
    f[tap][3] = 128 - 2 * sum;
  }
  lru_t *u = &o->w;
  u->type = RESTORE_WIENER;
  for (int pass = 0; pass < 2; pass++)
    for (int t = 0; t < 3; t++)
      u->wiener[pass][t] = f[pass][t];
  int64_t e = 0;
  for (int q = 0; q < nch; q++) {
    lr_wiener(&ch[q].c, u, ch[q].x, ch[q].y, ch[q].w, ch[q].h);
    e += lr_sse(E, p, &ch[q], j->dst);
  }
  o->e[1] = e;
}

/* box sums of radius 1 and 2 around every position box_filter visits */
static void sgr_sums(lrbuf_t *g, const int32_t *P, int w, int h) {
  static const int R = SG_W;
  int32_t (*hs)[LR_PW * SG_W] = g->hs, (*hq)[LR_PW * SG_W] = g->hq;
  for (int r = 0; r < h + 6; r++)
    for (int j = -1; j <= w; j++) {
      const int32_t *p = P + r * LR_PW + j + 3;
      int32_t s1 = p[-1] + p[0] + p[1];
      int32_t q1 = p[-1] * p[-1] + p[0] * p[0] + p[1] * p[1];
      hs[0][r * R + j + 1] = s1;
      hq[0][r * R + j + 1] = q1;
      hs[1][r * R + j + 1] = s1 + p[-2] + p[2];
      hq[1][r * R + j + 1] = q1 + p[-2] * p[-2] + p[2] * p[2];
    }
  for (int k = 0; k < 2; k++)
    for (int i = -1; i <= h; i++)
      for (int j = 0; j < w + 2; j++) {
        int32_t s = 0, q = 0;
        for (int dy = -k - 1; dy <= k + 1; dy++) {
          s += hs[k][(i + 3 + dy) * R + j];
          q += hq[k][(i + 3 + dy) * R + j];
        }
        g->s[k][(i + 1) * R + j] = s;
        g->q[k][(i + 1) * R + j] = q;
      }
}

/* box_filter's output for one pass, from the shared sums */
static void sgr_pass(lrbuf_t *g, const lrchunk_t *k, int bd, int set,
                     int pass, int32_t *F) {
  static const int R = SG_W;
  int r = Sgr_Params[set][pass * 2], eps = Sgr_Params[set][pass * 2 + 1];
  int n = (2 * r + 1) * (2 * r + 1), n2e = n * n * eps;
  int s = ((1 << 20) + n2e / 2) / n2e, one_n = ((1 << 12) + n / 2) / n;
  const int32_t *S = g->s[r - 1], *Q = g->q[r - 1];
  int w = k->w, h = k->h;
  for (int i = 0; i < h + 2; i++) {
    if (pass == 0 && !((k->y + i - 1) & 1))
      continue;
    for (int j = 0; j < w + 2; j++) {
      int idx = i * R + j, b = S[idx];
      int a = rnd2(Q[idx], 2 * (bd - 8)), dd = rnd2(b, bd - 8);
      int pp = imax(0, a * n - dd * dd);
      int z = (int)rnd2l((int64_t)pp * s, 20);
      int a2 = g_sgr_a2[imin(z, 255)];
      g->A[idx] = a2;
      g->B[idx] = (int32_t)rnd2l((int64_t)((1 << 8) - a2) * b * one_n, 12);
    }
  }
  const uint16_t *cd = k->c.cdef;
  size_t st = k->c.st;
  for (int i = 0; i < h; i++) {
    int odd = (k->y + i) & 1, sh = (pass == 0 && odd) ? 4 : 5;
    for (int j = 0; j < w; j++) {
      const int32_t *A = g->A + (i + 1) * R + j + 1;
      const int32_t *B = g->B + (i + 1) * R + j + 1;
      int a, b;
      if (pass == 0 && odd) {
        a = 6 * A[0] + 5 * (A[-1] + A[1]);
        b = 6 * B[0] + 5 * (B[-1] + B[1]);
      } else if (pass == 0) {
        a = 6 * (A[-R] + A[R]) + 5 * (A[-R - 1] + A[-R + 1] + A[R - 1] +
                                      A[R + 1]);
        b = 6 * (B[-R] + B[R]) + 5 * (B[-R - 1] + B[-R + 1] + B[R - 1] +
                                      B[R + 1]);
      } else {
        a = 4 * (A[0] + A[-1] + A[1] + A[-R] + A[R]) +
            3 * (A[-R - 1] + A[-R + 1] + A[R - 1] + A[R + 1]);
        b = 4 * (B[0] + B[-1] + B[1] + B[-R] + B[R]) +
            3 * (B[-R - 1] + B[-R + 1] + B[R - 1] + B[R + 1]);
      }
      int v = a * cd[(size_t)(k->y + i) * st + (size_t)(k->x + j)] + b;
      F[i * 64 + j] = rnd2(v, 8 + sh - 4);
    }
  }
}

/* self-guided weights by least squares per set; the set with the lowest
 * modelled error is then filtered exactly */
static void sgr_search(const lrjob_t *j, const lrchunk_t *ch, int nch,
                       lrbuf_t *g, lrst_t *o) {
  const aenc_t *E = j->E;
  int p = j->plane, bd = E->d.bd, sh = bd - 8;
  size_t st = (size_t)E->d.stride[p];
  int64_t S[16][6];
  memset(S, 0, sizeof(S));
  for (int q = 0; q < nch; q++) {
    const lrchunk_t *k = &ch[q];
    sgr_sums(g, g->Pall + (size_t)q * LR_PW * LR_PW, k->w, k->h);
    for (int si = 0; si < j->nsets; si++) {
      int set = j->sets[si];
      for (int pass = 0; pass < 2; pass++)
        if (Sgr_Params[set][pass * 2])
          sgr_pass(g, k, bd, set, pass, g->F[si][pass]);
    }
    for (int i = 0; i < k->h; i++)
      for (int jx = 0; jx < k->w; jx++) {
        size_t o2 = (size_t)(k->y + i) * st + (size_t)(k->x + jx);
        int c = k->c.cdef[o2], u = c << 4;
        int64_t t = ((int64_t)(E->src[p][o2] - c) * 2048) >> sh;
        for (int si = 0; si < j->nsets; si++) {
          int set = j->sets[si];
          int64_t d0 = Sgr_Params[set][0]
                           ? (g->F[si][0][i * 64 + jx] - u) >> sh
                           : 0;
          int64_t d1 = Sgr_Params[set][2]
                           ? (g->F[si][1][i * 64 + jx] - u) >> sh
                           : 0;
          int64_t *s = S[si];
          s[0] += d0 * d0;
          s[1] += d0 * d1;
          s[2] += d1 * d1;
          s[3] += d0 * t;
          s[4] += d1 * t;
          s[5] += t * t;
        }
      }
  }
  int64_t best = JMAX;
  for (int si = 0; si < j->nsets; si++) {
    int set = j->sets[si], r0 = Sgr_Params[set][0], r1 = Sgr_Params[set][2];
    int64_t *s = S[si], w0 = 0, w2 = 0;
    if (r0 && r1) {
      __int128 det = (__int128)s[0] * s[2] - (__int128)s[1] * s[1];
      if (det > 0) {
        w0 = rdiv((__int128)s[3] * s[2] - (__int128)s[1] * s[4], det);
        w2 = rdiv((__int128)s[0] * s[4] - (__int128)s[1] * s[3], det);
      }
    } else if (r0 && s[0] > 0) {
      w0 = rdiv(s[3], s[0]);
    } else if (r1 && s[2] > 0) {
      w2 = rdiv(s[4], s[2]);
    }
    int x0 = r0 ? clip3(Sgrproj_Xqd_Min[0], Sgrproj_Xqd_Max[0],
                        (int)imax(-1000, imin(1000, (int)w0)))
                : 0;
    int x1 = r1 ? 128 - x0 - (int)imax(-1000, imin(1000, (int)w2))
                : 128 - x0;
    x1 = clip3(Sgrproj_Xqd_Min[1], Sgrproj_Xqd_Max[1], x1);
    int64_t a = x0, c = 128 - x0 - x1;
    int64_t e = s[5] - 2 * (a * s[3] + c * s[4]) + a * a * s[0] +
                2 * a * c * s[1] + c * c * s[2];
    if (e < best) {
      best = e;
      o->s.type = RESTORE_SGRPROJ;
      o->s.sgr_set = set;
      o->s.sgr[0] = x0;
      o->s.sgr[1] = x1;
    }
  }
  int64_t e = 0;
  for (int q = 0; q < nch; q++) {
    lr_sgr(&ch[q].c, &o->s, ch[q].x, ch[q].y, ch[q].w, ch[q].h);
    e += lr_sse(E, p, &ch[q], j->dst);
  }
  o->e[2] = e;
}

static void lr_row(void *ctx, int ur) {
  lrjob_t *j = (lrjob_t *)ctx;
  lrbuf_t *g = (lrbuf_t *)malloc(sizeof(lrbuf_t));
  lrchunk_t *ch = (lrchunk_t *)malloc(sizeof(lrchunk_t) * 64);
  int32_t *Pall = (int32_t *)malloc(sizeof(int32_t) * 64 * LR_PW * LR_PW);
  if (!g || !ch || !Pall) {
    free(g);
    free(ch);
    free(Pall);
    for (int uc = 0; uc < j->cols; uc++) {
      lrst_t *o = &j->st[ur * j->cols + uc];
      o->e[0] = 0;
      o->e[1] = o->e[2] = JMAX;
    }
    return;
  }
  for (int uc = 0; uc < j->cols; uc++) {
    lrst_t *o = &j->st[ur * j->cols + uc];
    int n = lr_chunks(j, ur, uc, ch);
    g->Pall = Pall;
    o->e[0] = 0;
    for (int q = 0; q < n; q++) {
      o->e[0] += lr_sse(j->E, j->plane, &ch[q], j->cdef);
      lr_gather(&ch[q], Pall + (size_t)q * LR_PW * LR_PW);
    }
    wiener_search(j, ch, n, g, o);
    o->e[2] = JMAX;
    if (j->nsets)
      sgr_search(j, ch, n, g, o);
  }
  free(g);
  free(ch);
  free(Pall);
}

static int recenter(int r, int x) {
  if (x > 2 * r)
    return x;
  if (x >= r)
    return (x - r) << 1;
  return ((r - x) << 1) - 1;
}

/* the value decode_signed_subexp_with_ref reads to rebuild x from ref r */
static int subexp_val(int low, int high, int r, int x) {
  int mx = high - low;
  r -= low;
  x -= low;
  if ((r << 1) <= mx)
    return recenter(r, x);
  return recenter(mx - 1 - r, mx - 1 - x);
}

static int ns_bits(int n, int v) {
  int w = flog2((uint32_t)n) + 1, m = (1 << w) - n;
  return v < m ? w - 1 : w;
}

static int subexp_bits(int num, int k, int v) {
  int i = 0, mk = 0, bits = 0;
  for (;;) {
    int b2 = i ? k + i - 1 : k, a = 1 << b2;
    if (num <= mk + 3 * a)
      return bits + ns_bits(num - mk, v - mk);
    bits++;
    if (v < mk + a)
      return bits + b2;
    i++;
    mk += a;
  }
}

static void w_subexp(tenc_t *te, int num, int k, int v) {
  int i = 0, mk = 0;
  for (;;) {
    int b2 = i ? k + i - 1 : k, a = 1 << b2;
    if (num <= mk + 3 * a) {
      int n = num - mk, x = v - mk;
      int w = flog2((uint32_t)n) + 1, m = (1 << w) - n;
      if (x < m) {
        wlit(te, x, w - 1);
      } else {
        wlit(te, m + ((x - m) >> 1), w - 1);
        wbit(te, (x - m) & 1);
      }
      return;
    }
    int more = v >= mk + a;
    wbit(te, more);
    if (!more) {
      wlit(te, v - mk, b2);
      return;
    }
    i++;
    mk += a;
  }
}

typedef struct {
  int w[2][3], s[2];
} lrref_t;

static void lrref_init(lrref_t *r) {
  for (int pass = 0; pass < 2; pass++) {
    r->s[pass] = Sgrproj_Xqd_Mid[pass];
    for (int i = 0; i < 3; i++)
      r->w[pass][i] = Wiener_Taps_Mid[i];
  }
}

/* literal bits of a unit's filter parameters; updates the references */
static int lr_param_bits(const lru_t *u, int plane, lrref_t *r, tenc_t *te) {
  int bits = 0;
  if (u->type == RESTORE_WIENER) {
    for (int pass = 0; pass < 2; pass++)
      for (int i = plane ? 1 : 0; i < 3; i++) {
        int lo = Wiener_Taps_Min[i], hi = Wiener_Taps_Max[i] + 1;
        int v = subexp_val(lo, hi, r->w[pass][i], u->wiener[pass][i]);
        bits += subexp_bits(hi - lo, Wiener_Taps_K[i], v);
        if (te)
          w_subexp(te, hi - lo, Wiener_Taps_K[i], v);
        r->w[pass][i] = u->wiener[pass][i];
      }
  } else if (u->type == RESTORE_SGRPROJ) {
    bits += 4;
    if (te)
      wlit(te, u->sgr_set, 4);
    for (int i = 0; i < 2; i++) {
      int lo = Sgrproj_Xqd_Min[i], hi = Sgrproj_Xqd_Max[i] + 1;
      if (Sgr_Params[u->sgr_set][i * 2]) {
        int v = subexp_val(lo, hi, r->s[i], u->sgr[i]);
        bits += subexp_bits(hi - lo, 4, v);
        if (te)
          w_subexp(te, hi - lo, 4, v);
      }
      r->s[i] = u->sgr[i];
    }
  }
  return bits;
}

static void cdf_upd(uint16_t *cdf, int s, int n) {
  int c = cdf[n];
  int rate = 3 + (c > 15) + (c > 31) + (n > 3 ? 2 : 1);
  for (int i = 0; i < n - 1; i++) {
    if (i >= s)
      cdf[i] = (uint16_t)(cdf[i] + ((32768 - cdf[i]) >> rate));
    else
      cdf[i] = (uint16_t)(cdf[i] - (cdf[i] >> rate));
  }
  cdf[n] = (uint16_t)(c + (c < 32));
}

/* the restoration units whose top-left lies in the superblock at (r, c) */
static void lr_sb_units(const dec_t *d, int p, int r, int c, int *ur0,
                        int *ur1, int *uc0, int *uc1) {
  int ssx = p ? d->ssx : 0, ssy = p ? d->ssy : 0, us = d->f.lr_size[p];
  *ur0 = (r * (4 >> ssy) + us - 1) / us;
  *ur1 = imin(d->lr_rows[p], ((r + 16) * (4 >> ssy) + us - 1) / us);
  *uc0 = (c * (4 >> ssx) + us - 1) / us;
  *uc1 = imin(d->lr_cols[p], ((c + 16) * (4 >> ssx) + us - 1) / us);
}

/* RD cost of the plane with frame type T, choosing each unit greedily in
 * bitstream order; with apply, stores the choices in d->lr */
static int64_t lr_sim(aenc_t *E, int p, int T, const lrst_t *st, int apply) {
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  int64_t tot = 0;
  for (int tr = 0; tr < f->trows; tr++)
    for (int tc = 0; tc < f->tcols; tc++) {
      uint16_t wien[3], sgr[3], rtype[4];
      memcpy(wien, d->cdf0.wien, sizeof(wien));
      memcpy(sgr, d->cdf0.sgr, sizeof(sgr));
      memcpy(rtype, d->cdf0.rtype, sizeof(rtype));
      lrref_t ref;
      lrref_init(&ref);
      for (int r = f->rstart[tr]; r < f->rstart[tr + 1]; r += 16)
        for (int c = f->cstart[tc]; c < f->cstart[tc + 1]; c += 16) {
          int ur0, ur1, uc0, uc1;
          lr_sb_units(d, p, r, c, &ur0, &ur1, &uc0, &uc1);
          for (int ur = ur0; ur < ur1; ur++)
            for (int uc = uc0; uc < uc1; uc++) {
              const lrst_t *o = &st[ur * d->lr_cols[p] + uc];
              int64_t bj = JMAX;
              int bt = 0;
              for (int ty = 0; ty < 3; ty++) {
                if (ty && T != 3 && ty != T)
                  continue;
                if (o->e[ty] == JMAX)
                  continue;
                int R;
                if (T == 3)
                  R = symcost(rtype, ty, 3);
                else
                  R = symcost(T == RESTORE_WIENER ? wien : sgr, ty != 0, 2);
                lrref_t tmp = ref;
                const lru_t *u = ty == 1 ? &o->w : &o->s;
                if (ty)
                  R += 256 * lr_param_bits(u, p, &tmp, NULL);
                int64_t j = o->e[ty] * 64 + ((E->lam * R) >> 8);
                if (j < bj) {
                  bj = j;
                  bt = ty;
                }
              }
              tot += bj;
              if (T == 3)
                cdf_upd(rtype, bt, 3);
              else
                cdf_upd(T == RESTORE_WIENER ? wien : sgr, bt != 0, 2);
              lru_t none;
              memset(&none, 0, sizeof(none));
              const lru_t *u = bt == 1 ? &o->w : bt == 2 ? &o->s : &none;
              lr_param_bits(u, p, &ref, NULL);
              if (apply)
                d->lr[p][ur * d->lr_cols[p] + uc] = *u;
            }
        }
    }
  return tot;
}

static void w_lr(tenc_t *te, int r, int c) {
  tile_t *t = te->wt;
  dec_t *d = t->d;
  for (int p = 0; p < d->np; p++) {
    int T = d->f.lr_type[p];
    if (!T)
      continue;
    lrref_t ref;
    memcpy(ref.w, t->ref_wiener[p], sizeof(ref.w));
    memcpy(ref.s, t->ref_sgr[p], sizeof(ref.s));
    int ur0, ur1, uc0, uc1;
    lr_sb_units(d, p, r, c, &ur0, &ur1, &uc0, &uc1);
    for (int ur = ur0; ur < ur1; ur++)
      for (int uc = uc0; uc < uc1; uc++) {
        const lru_t *u = &d->lr[p][ur * d->lr_cols[p] + uc];
        if (T == 3)
          wsym(te, t->cdf.rtype, u->type, 3);
        else
          wsym(te, T == RESTORE_WIENER ? t->cdf.wien : t->cdf.sgr,
               u->type != 0, 2);
        lr_param_bits(u, p, &ref, te);
      }
    memcpy(t->ref_wiener[p], ref.w, sizeof(ref.w));
    memcpy(t->ref_sgr[p], ref.s, sizeof(ref.s));
  }
}

/* searches plane p with unit size us and returns its RD cost; with apply,
 * also signals the choices */
static int64_t lr_plane(aenc_t *E, int p, int us, const uint16_t *cdef,
                        uint16_t *dst, int apply) {
  static const uint8_t sets[16] = {0, 9, 6, 3, 7,  1,  8,  4,
                                   2, 5, 10, 11, 12, 13, 14, 15};
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  int ssx = p ? d->ssx : 0, ssy = p ? d->ssy : 0;
  f->lr_size[p] = us;
  d->lr_rows[p] = count_units(us, rnd2(f->h, ssy));
  d->lr_cols[p] = count_units(us, rnd2(f->upw, ssx));
  size_t nu = (size_t)d->lr_rows[p] * (size_t)d->lr_cols[p];
  lrst_t *st = (lrst_t *)calloc(nu, sizeof(lrst_t));
  if (apply && st)
    d->lr[p] = (lru_t *)calloc(nu, sizeof(lru_t));
  if (!st || (apply && !d->lr[p])) {
    free(st);
    return JMAX;
  }
  lrjob_t j;
  j.E = E;
  j.plane = p;
  j.us = us;
  j.rows = d->lr_rows[p];
  j.cols = d->lr_cols[p];
  j.nstripes = (f->h + 8 + 63) / 64;
  j.sets = sets;
  j.nsets = E->sp.lr_sets;
  j.cur = d->pl[p];
  j.cdef = cdef;
  j.dst = dst;
  j.st = st;
  pd_parallel_for(j.rows, E->threads, lr_row, &j);
  int64_t bj = 0;
  for (size_t i = 0; i < nu; i++)
    bj += st[i].e[0] * 64;
  int bt = 0;
  for (int T = 1; T <= 3; T++) {
    int64_t jt = lr_sim(E, p, T, st, 0);
    if (jt < bj) {
      bj = jt;
      bt = T;
    }
  }
  if (apply) {
    f->lr_type[p] = bt;
    if (bt) {
      lr_sim(E, p, bt, st, 1);
      f->uses_lr = 1;
    }
  }
  free(st);
  return bj;
}

/* 128 px units by default; the top effort also tries 64 and 256 */
static void lr_search(aenc_t *E) {
  dec_t *d = &E->d;
  uint16_t *cdef[3] = {NULL, NULL, NULL};
  uint16_t *dst = (uint16_t *)malloc((size_t)d->pw[0] * (size_t)d->ph[0] * 2);
  for (int p = 0; p < d->np; p++) {
    size_t n = (size_t)d->pw[p] * (size_t)d->ph[p];
    cdef[p] = (uint16_t *)malloc(n * 2);
    if (cdef[p])
      memcpy(cdef[p], d->pl[p], n * 2);
  }
  if (dst && cdef[0] && (d->np == 1 || (cdef[1] && cdef[2]))) {
    cdef_frame(d, cdef);
    int us = 128;
    if (E->sp.lr_sizes) {
      int64_t bj = JMAX;
      for (int k = 64; k <= 256; k *= 2) {
        int64_t jk = 0;
        for (int p = 0; p < d->np && jk < JMAX; p++) {
          int64_t jp = lr_plane(E, p, k, cdef[p], dst, 0);
          jk = jp == JMAX ? JMAX : jk + jp;
        }
        if (jk < bj) {
          bj = jk;
          us = k;
        }
      }
    }
    for (int p = 0; p < d->np; p++)
      lr_plane(E, p, us, cdef[p], dst, 1);
  }
  free(dst);
  for (int p = 0; p < 3; p++)
    free(cdef[p]);
}

static void write_tile(tenc_t *te) {
  tile_t *t = te->wt;
  tile_reset(te, t, te->ctxbuf[1]);
  te->lpos = 0;
  lrref_t ref;
  lrref_init(&ref);
  for (int p = 0; p < 3; p++) {
    memcpy(t->ref_wiener[p], ref.w, sizeof(ref.w));
    memcpy(t->ref_sgr[p], ref.s, sizeof(ref.s));
  }
  for (int r = t->r0; r < t->r1; r += 16) {
    memset(t->llvl, 0, sizeof(t->llvl));
    memset(t->ldc, 0, sizeof(t->ldc));
    for (int c = t->c0; c < t->c1; c += 16) {
      te->cdef_done = 0;
      w_lr(te, r, c);
      w_part(te, r, c, BLOCK_64X64);
    }
  }
}

typedef struct {
  aenc_t *E;
  int pass, plane;
} lfj_t;

static void lf_band(void *ctx, int i) {
  lfj_t *j = (lfj_t *)ctx;
  dec_t *d = &j->E->d;
  int p = j->plane;
  int rs = p ? 1 << d->ssy : 1, cs = p ? 1 << d->ssx : 1;
  if (j->pass == 0) {
    int r0 = i * 16, r1 = imin(d->f.mi_rows, r0 + 16);
    for (int r = r0; r < r1; r += rs)
      for (int c = 0; c < d->f.mi_cols; c += cs)
        lf_edge(d, p, 0, r, c);
  } else {
    int c0 = i * 16, c1 = imin(d->f.mi_cols, c0 + 16);
    for (int r = 0; r < d->f.mi_rows; r += rs)
      for (int c = c0; c < c1; c += cs)
        lf_edge(d, p, 1, r, c);
  }
}

static void lf_plane(aenc_t *E, int p) {
  dec_t *d = &E->d;
  for (int seg = 0; seg < 8; seg++)
    for (int i = 0; i < 4; i++)
      lf_strength(&d->f, seg, i, 0, d->lfv[seg][i]);
  lfj_t j = {E, 0, p};
  pd_parallel_for((d->f.mi_rows + 15) / 16, E->threads, lf_band, &j);
  j.pass = 1;
  pd_parallel_for((d->f.mi_cols + 15) / 16, E->threads, lf_band, &j);
}

static int64_t plane_sse(const aenc_t *E, int p) {
  return sse_txb(E, p, 0, 0, E->vw[p], E->vh[p]);
}

static int64_t lf_try(aenc_t *E, int p, int lvl, const uint16_t *keep) {
  dec_t *d = &E->d;
  size_t n = (size_t)d->pw[p] * (size_t)d->ph[p];
  memcpy(d->pl[p], keep, n * 2);
  int save[4];
  memcpy(save, d->f.lfl, sizeof(save));
  if (p == 0)
    d->f.lfl[0] = d->f.lfl[1] = lvl;
  else
    d->f.lfl[1 + p] = lvl;
  if (lvl)
    lf_plane(E, p);
  memcpy(d->f.lfl, save, sizeof(save));
  return plane_sse(E, p);
}

static int lf_search(aenc_t *E, int p, int guess) {
  dec_t *d = &E->d;
  size_t n = (size_t)d->pw[p] * (size_t)d->ph[p];
  uint16_t *keep = (uint16_t *)malloc(n * 2);
  if (!keep)
    return guess;
  memcpy(keep, d->pl[p], n * 2);
  int64_t cost[64];
  for (int i = 0; i < 64; i++)
    cost[i] = -1;
  int best = clip3(0, 63, guess);
  cost[best] = lf_try(E, p, best, keep);
  int step = imax(2, best / 4);
  while (step >= 1) {
    int moved = 0;
    for (int s = -1; s <= 1; s += 2) {
      int l = clip3(0, 63, best + s * step);
      if (cost[l] < 0)
        cost[l] = lf_try(E, p, l, keep);
      if (cost[l] < cost[best]) {
        best = l;
        moved = 1;
      }
    }
    if (!moved)
      step >>= 1;
  }
  memcpy(d->pl[p], keep, n * 2);
  free(keep);
  return best;
}

#define CDEF_MAXS 16

typedef struct {
  aenc_t *E;
  int np_[2], ns_[2]; /* primary and secondary list sizes, y and uv */
  uint8_t pv[2][CDEF_MAXS], sv[2][4];
  int ny, nuv;
  int64_t *ey, *euv; /* [fb][strength] */
  uint8_t *coded;
  int nfc;
} cdefj_t;

static inline int cdef_c(int diff, int th, int adj) {
  int a = iabs(diff), v = th - (a >> adj);
  v = v < 0 ? 0 : v > a ? a : v;
  return diff < 0 ? -v : v;
}

/* the decoder's cdef_filter arithmetic, for every strength pair at once */
static void cdef_eval(const cdefj_t *j, int plane, int r, int c, int ydir,
                      int var, int64_t *out) {
  const aenc_t *E = j->E;
  const dec_t *d = &E->d;
  int u = plane > 0;
  int ssx = plane ? d->ssx : 0, ssy = plane ? d->ssy : 0;
  int x0 = (c * 4) >> ssx, y0 = (r * 4) >> ssy;
  int w = 8 >> ssx, h = 8 >> ssy;
  int ph = (d->f.mi_rows * 4) >> ssy, pw = (d->f.mi_cols * 4) >> ssx;
  ptrdiff_t st = d->stride[plane];
  const uint16_t *src = d->pl[plane];
  int cs = d->bd - 8, damp = d->f.cdef_damp + cs - u;
  int dirs[2] = {0, plane ? Cdef_Uv_Dir[d->ssx][d->ssy][ydir] : ydir};
  int n = w * h;
  int16_t pd[2][4][64], sd[2][8][64];
  uint16_t mn[2][64], mx[2][64], xs[64];
  uint8_t vis[64];
  for (int cf = 0; cf < 2; cf++) {
    int dd[3];
    dd[0] = dirs[cf];
    dd[1] = (dirs[cf] - 2) & 7;
    dd[2] = (dirs[cf] + 2) & 7;
    for (int i = 0; i < h; i++)
      for (int jx = 0; jx < w; jx++) {
        int px = i * w + jx, yy0 = y0 + i, xx0 = x0 + jx;
        int x = src[yy0 * st + xx0], lo = x, hi = x;
        xs[px] = (uint16_t)x;
        vis[px] = xx0 < E->vw[plane] && yy0 < E->vh[plane];
        for (int o = 0; o < 3; o++)
          for (int k = 0; k < 2; k++)
            for (int sg = 0; sg < 2; sg++) {
              int dy = Cdef_Directions[dd[o]][k][0] * (sg ? -1 : 1);
              int dx = Cdef_Directions[dd[o]][k][1] * (sg ? -1 : 1);
              int yy = yy0 + dy, xx = xx0 + dx, diff = 0;
              if (yy >= 0 && yy < ph && xx >= 0 && xx < pw) {
                int p = src[yy * st + xx];
                diff = p - x;
                lo = imin(lo, p);
                hi = imax(hi, p);
              }
              if (o == 0)
                pd[cf][k * 2 + sg][px] = (int16_t)diff;
              else
                sd[cf][(o - 1) * 4 + k * 2 + sg][px] = (int16_t)diff;
            }
        mn[cf][px] = (uint16_t)lo;
        mx[cf][px] = (uint16_t)hi;
      }
  }
  int npv = j->np_[u], nsv = j->ns_[u];
  int vs = (var >> 6) ? imin(flog2((uint32_t)(var >> 6)), 12) : 0;
  int16_t S[2][4][64];
  for (int cf = 0; cf < 2; cf++)
    for (int b = 0; b < nsv; b++) {
      int sec = j->sv[u][b] << cs;
      int sadj = sec ? imax(0, damp - flog2((uint32_t)sec)) : 0;
      for (int px = 0; px < n; px++) {
        int s = 0;
        for (int k = 0; k < 8; k++)
          s += Cdef_Sec_Taps[0][(k >> 1) & 1] *
               cdef_c(sd[cf][k][px], sec, sadj);
        S[cf][b][px] = (int16_t)s;
      }
    }
  const uint16_t *sp = E->src[plane];
  for (int a = 0; a < npv; a++) {
    int raw = j->pv[u][a] << cs, cf = raw > 0;
    int pa = u ? raw : var ? (raw * (4 + vs) + 8) >> 4 : 0;
    int pt = (pa >> cs) & 1;
    int padj = pa ? imax(0, damp - flog2((uint32_t)pa)) : 0;
    int16_t P[64];
    for (int px = 0; px < n; px++) {
      int s = 0;
      for (int k = 0; k < 4; k++)
        s += Cdef_Pri_Taps[pt][k >> 1] * cdef_c(pd[cf][k][px], pa, padj);
      P[px] = (int16_t)s;
    }
    for (int b = 0; b < nsv; b++) {
      int64_t e = 0;
      int filt = pa || j->sv[u][b];
      for (int i = 0; i < h; i++)
        for (int jx = 0; jx < w; jx++) {
          int px = i * w + jx;
          if (!vis[px])
            continue;
          int y = xs[px];
          if (filt) {
            int sum = P[px] + S[cf][b][px];
            y = clip3(mn[cf][px], mx[cf][px], y + ((8 + sum - (sum < 0)) >> 4));
          }
          int df = sp[(size_t)(y0 + i) * (size_t)st + (size_t)(x0 + jx)] - y;
          e += df * df;
        }
      out[a * nsv + b] += e;
    }
  }
}

static void cdef_row(void *ctx, int fbr) {
  cdefj_t *j = (cdefj_t *)ctx;
  aenc_t *E = j->E;
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  for (int fbc = 0; fbc < j->nfc; fbc++) {
    size_t fb = (size_t)fbr * (size_t)j->nfc + (size_t)fbc;
    int64_t *ey = j->ey + fb * (size_t)j->ny;
    int64_t *eu = j->euv + fb * (size_t)j->nuv;
    memset(ey, 0, sizeof(int64_t) * (size_t)j->ny);
    memset(eu, 0, sizeof(int64_t) * (size_t)j->nuv);
    j->coded[fb] = 0;
    int r1 = imin(f->mi_rows, fbr * 16 + 16);
    int c1 = imin(f->mi_cols, fbc * 16 + 16);
    for (int r = fbr * 16; r < r1; r += 2)
      for (int c = fbc * 16; c < c1; c += 2) {
        if (MI(skip, r, c) && MI(skip, r + 1, c) && MI(skip, r, c + 1) &&
            MI(skip, r + 1, c + 1))
          continue;
        j->coded[fb] = 1;
        int ydir, var;
        cdef_dir(d, r, c, &ydir, &var);
        cdef_eval(j, 0, r, c, ydir, var, ey);
        for (int p = 1; p < d->np; p++)
          cdef_eval(j, p, r, c, ydir, var, eu);
      }
  }
}

static int64_t cdef_pick(const cdefj_t *j, size_t nfb, int n, int *sel,
                         int64_t *cur) {
  int npair = j->ny * j->nuv;
  for (size_t fb = 0; fb < nfb; fb++)
    cur[fb] = JMAX;
  int64_t tot = 0;
  for (int k = 0; k < n; k++) {
    int64_t bt = JMAX;
    int bp = 0;
    for (int p = 0; p < npair; p++) {
      int iy = p / j->nuv, iu = p % j->nuv;
      int64_t t2 = 0;
      for (size_t fb = 0; fb < nfb && t2 < bt; fb++) {
        if (!j->coded[fb])
          continue;
        int64_t v = j->ey[fb * (size_t)j->ny + (size_t)iy] +
                    j->euv[fb * (size_t)j->nuv + (size_t)iu];
        t2 += v < cur[fb] ? v : cur[fb];
      }
      if (t2 < bt) {
        bt = t2;
        bp = p;
      }
    }
    sel[k] = bp;
    tot = bt;
    int iy = bp / j->nuv, iu = bp % j->nuv;
    for (size_t fb = 0; fb < nfb; fb++) {
      int64_t v = j->ey[fb * (size_t)j->ny + (size_t)iy] +
                  j->euv[fb * (size_t)j->nuv + (size_t)iu];
      if (v < cur[fb])
        cur[fb] = v;
    }
  }
  return tot;
}

static void cdef_search(aenc_t *E) {
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  static const uint8_t pri_full[16] = {0, 1, 2,  3,  4,  5,  6,  7,
                                       8, 9, 10, 11, 12, 13, 14, 15};
  static const uint8_t pri_mid[8] = {0, 1, 2, 3, 4, 6, 8, 11};
  static const uint8_t pri_low[5] = {0, 2, 4, 6, 9};
  static const uint8_t sec_full[4] = {0, 1, 2, 4};
  static const uint8_t sec_low[2] = {0, 2};
  cdefj_t j;
  memset(&j, 0, sizeof(j));
  j.E = E;
  for (int u = 0; u < 2; u++) {
    const uint8_t *pl = E->sp.cdef >= 2 ? pri_full
                        : E->sp.cdef  ? pri_mid
                                      : pri_low;
    int np = E->sp.cdef >= 2 ? 16 : E->sp.cdef ? 8 : 5;
    int fullsec = E->sp.cdef >= 2 || (E->sp.cdef && !u);
    const uint8_t *sl = fullsec ? sec_full : sec_low;
    int ns = fullsec ? 4 : 2;
    if (u && d->np == 1)
      np = ns = 1;
    j.np_[u] = np;
    j.ns_[u] = ns;
    memcpy(j.pv[u], pl, (size_t)np);
    memcpy(j.sv[u], sl, (size_t)ns);
  }
  j.ny = j.np_[0] * j.ns_[0];
  j.nuv = j.np_[1] * j.ns_[1];
  int nfr = (f->mi_rows + 15) / 16, nfc = (f->mi_cols + 15) / 16;
  size_t nfb = (size_t)nfr * (size_t)nfc;
  j.nfc = nfc;
  j.ey = (int64_t *)malloc(nfb * (size_t)j.ny * sizeof(int64_t));
  j.euv = (int64_t *)malloc(nfb * (size_t)j.nuv * sizeof(int64_t));
  j.coded = (uint8_t *)malloc(nfb);
  int64_t *cur = (int64_t *)malloc(nfb * sizeof(int64_t));
  f->cdef_bits = 0;
  memset(f->cdef_y, 0, sizeof(f->cdef_y));
  memset(f->cdef_uv, 0, sizeof(f->cdef_uv));
  if (j.ey && j.euv && j.coded && cur) {
    pd_parallel_for(nfr, E->threads, cdef_row, &j);
    size_t ncoded = 0;
    for (size_t fb = 0; fb < nfb; fb++)
      ncoded += j.coded[fb];
    int bestn = 1, bsel[8] = {0}, sel[8];
    int64_t bestc = JMAX;
    for (int nb = 0; nb <= 3; nb++) {
      int n = 1 << nb;
      int64_t tot = cdef_pick(&j, nfb, n, sel, cur);
      int64_t cost = tot * 64 + ((E->lam * (int64_t)(ncoded * (size_t)nb)));
      if (cost < bestc) {
        bestc = cost;
        bestn = n;
        memcpy(bsel, sel, sizeof(sel));
      }
    }
    f->cdef_bits = flog2((uint32_t)bestn);
    for (int k = 0; k < bestn; k++) {
      int iy = bsel[k] / j.nuv, iu = bsel[k] % j.nuv;
      f->cdef_y[k][0] = j.pv[0][iy / j.ns_[0]];
      f->cdef_y[k][1] = j.sv[0][iy % j.ns_[0]];
      if (d->np > 1) {
        f->cdef_uv[k][0] = j.pv[1][iu / j.ns_[1]];
        f->cdef_uv[k][1] = j.sv[1][iu % j.ns_[1]];
      }
    }
    for (int fbr = 0; fbr < nfr; fbr++)
      for (int fbc = 0; fbc < nfc; fbc++) {
        size_t fb = (size_t)fbr * (size_t)nfc + (size_t)fbc;
        int8_t idx = -1;
        if (j.coded[fb]) {
          int64_t m = JMAX;
          for (int k = 0; k < bestn; k++) {
            int iy = bsel[k] / j.nuv, iu = bsel[k] % j.nuv;
            int64_t v = j.ey[fb * (size_t)j.ny + (size_t)iy] +
                        j.euv[fb * (size_t)j.nuv + (size_t)iu];
            if (v < m) {
              m = v;
              idx = (int8_t)k;
            }
          }
        }
        d->cdef_idx[(size_t)fbr * (size_t)d->cdef_stride + (size_t)fbc] = idx;
      }
  }
  free(j.ey);
  free(j.euv);
  free(j.coded);
  free(cur);
}

static int tile_log2(int blk, int target) {
  int k = 0;
  while ((blk << k) < target)
    k++;
  return k;
}

static int pick_level(int w, int h) {
  static const struct {
    int idx;
    int64_t pic;
    int mw, mh;
  } lv[] = {{0, 147456, 2048, 1152},    {1, 278784, 2816, 1584},
            {4, 665856, 4352, 2448},    {5, 1065024, 5504, 3096},
            {8, 2359296, 6144, 3456},   {12, 8912896, 8192, 4352},
            {16, 35651584, 16384, 8704}};
  for (size_t i = 0; i < sizeof(lv) / sizeof(lv[0]); i++)
    if ((int64_t)w * h <= lv[i].pic && w <= lv[i].mw && h <= lv[i].mh)
      return lv[i].idx;
  return 31;
}

static int write_seq(aenc_t *E, pd_buf *out) {
  const pd_av1_enc_cfg *g = E->cfg;
  pd_buf pay = {0};
  bw_t b = {&pay, 0, 0, 0};
  int w = E->w, h = E->h;
  int fwb = imax(1, flog2((uint32_t)imax(1, w - 1)) + 1);
  int fhb = imax(1, flog2((uint32_t)imax(1, h - 1)) + 1);
  if (w == 1)
    fwb = 1;
  if (h == 1)
    fhb = 1;
  bw_put(&b, (uint32_t)E->profile, 3);
  bw_put(&b, 1, 1);
  bw_put(&b, 1, 1);
  bw_put(&b, (uint32_t)E->level, 5);
  bw_put(&b, (uint32_t)fwb - 1, 4);
  bw_put(&b, (uint32_t)fhb - 1, 4);
  bw_put(&b, (uint32_t)w - 1, fwb);
  bw_put(&b, (uint32_t)h - 1, fhb);
  bw_put(&b, 0, 1);
  bw_put(&b, (uint32_t)E->d.s.filter_intra, 1);
  bw_put(&b, 1, 1);
  bw_put(&b, 0, 1);
  bw_put(&b, (uint32_t)E->d.s.cdef, 1);
  bw_put(&b, (uint32_t)E->d.s.lr, 1);
  bw_put(&b, (uint32_t)(E->d.bd > 8), 1);
  if (E->profile == 2 && E->d.bd > 8)
    bw_put(&b, (uint32_t)(E->d.bd == 12), 1);
  if (E->profile != 1)
    bw_put(&b, (uint32_t)(E->np == 1), 1);
  bw_put(&b, (uint32_t)(g->cdesc != 0), 1);
  int cp = 2, tc = 2, mc = 2;
  if (g->cdesc) {
    cp = g->cp;
    tc = g->tc;
    mc = g->mc;
    bw_put(&b, (uint32_t)cp, 8);
    bw_put(&b, (uint32_t)tc, 8);
    bw_put(&b, (uint32_t)mc, 8);
  }
  if (E->np == 1) {
    bw_put(&b, (uint32_t)(g->full_range != 0), 1);
  } else if (!(cp == 1 && tc == 13 && mc == 0)) {
    bw_put(&b, (uint32_t)(g->full_range != 0), 1);
    if (E->profile == 2 && E->d.bd == 12) {
      bw_put(&b, (uint32_t)E->ssx, 1);
      if (E->ssx)
        bw_put(&b, (uint32_t)E->ssy, 1);
    }
    if (E->ssx && E->ssy)
      bw_put(&b, 0, 2);
  }
  if (E->np > 1)
    bw_put(&b, 0, 1);
  bw_put(&b, 0, 1);
  bw_trailing(&b);
  int err = b.err ? PD_ERR_NOMEM : put_obu(out, 1, &pay);
  pd_buf_free(&pay);
  return err;
}

static void write_fh(aenc_t *E, bw_t *b) {
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  bw_put(b, 0, 1);
  bw_put(b, (uint32_t)f->sct, 1);
  if (f->sct)
    bw_put(b, 0, 1);
  bw_put(b, 0, 1);
  if (f->sct)
    bw_put(b, 0, 1);
  int sbc = (f->mi_cols + 15) >> 4, sbr = (f->mi_rows + 15) >> 4;
  int max_tw = 4096 >> 6, max_ta = (4096 * 2304) >> 12;
  int min_cl2 = tile_log2(max_tw, sbc), max_cl2 = tile_log2(1, imin(sbc, 64));
  int max_rl2 = tile_log2(1, imin(sbr, 64));
  int min_l2 = imax(min_cl2, tile_log2(max_ta, sbr * sbc));
  bw_put(b, 1, 1);
  for (int v = min_cl2; v < f->tcl2; v++)
    bw_put(b, 1, 1);
  if (f->tcl2 < max_cl2)
    bw_put(b, 0, 1);
  for (int v = imax(min_l2 - f->tcl2, 0); v < f->trl2; v++)
    bw_put(b, 1, 1);
  if (f->trl2 < max_rl2)
    bw_put(b, 0, 1);
  if (f->tcl2 || f->trl2) {
    bw_put(b, 0, f->tcl2 + f->trl2);
    bw_put(b, (uint32_t)f->tsb - 1, 2);
  }
  bw_put(b, (uint32_t)f->base_q, 8);
  bw_put(b, 0, 1);
  if (d->np > 1) {
    bw_put(b, 0, 1);
    bw_put(b, 0, 1);
  }
  bw_put(b, 0, 1);
  bw_put(b, 0, 1);
  if (f->base_q > 0)
    bw_put(b, 0, 1);
  if (!f->coded_lossless) {
    bw_put(b, (uint32_t)f->lfl[0], 6);
    bw_put(b, (uint32_t)f->lfl[1], 6);
    if (d->np > 1 && (f->lfl[0] || f->lfl[1])) {
      bw_put(b, (uint32_t)f->lfl[2], 6);
      bw_put(b, (uint32_t)f->lfl[3], 6);
    }
    bw_put(b, 0, 3);
    bw_put(b, 0, 1);
    if (d->s.cdef) {
      bw_put(b, (uint32_t)f->cdef_damp - 3, 2);
      bw_put(b, (uint32_t)f->cdef_bits, 2);
      for (int i = 0; i < (1 << f->cdef_bits); i++) {
        bw_put(b, (uint32_t)f->cdef_y[i][0], 4);
        bw_put(b, (uint32_t)(f->cdef_y[i][1] == 4 ? 3 : f->cdef_y[i][1]), 2);
        if (d->np > 1) {
          bw_put(b, (uint32_t)f->cdef_uv[i][0], 4);
          bw_put(b, (uint32_t)(f->cdef_uv[i][1] == 4 ? 3 : f->cdef_uv[i][1]),
                 2);
        }
      }
    }
    if (d->s.lr) {
      static const uint8_t code[4] = {0, 2, 3, 1};
      for (int p = 0; p < d->np; p++)
        bw_put(b, code[f->lr_type[p]], 2);
      if (f->uses_lr) {
        int sh = f->lr_size[0] == 64 ? 0 : f->lr_size[0] == 128 ? 1 : 2;
        bw_put(b, sh > 0, 1);
        if (sh)
          bw_put(b, sh > 1, 1);
        if (d->ssx && d->ssy && d->np > 1 && (f->lr_type[1] || f->lr_type[2]))
          bw_put(b, f->lr_size[1] < f->lr_size[0], 1);
      }
    }
    bw_put(b, (uint32_t)f->tx_select, 1);
  }
  bw_put(b, (uint32_t)f->reduced_tx, 1);
}

static int write_frame(aenc_t *E, pd_buf *out) {
  fh_t *f = &E->d.f;
  pd_buf pay = {0};
  bw_t b = {&pay, 0, 0, 0};
  write_fh(E, &b);
  bw_align(&b);
  int nt = f->tcols * f->trows;
  if (nt > 1)
    bw_put(&b, 0, 8);
  int err = b.err ? PD_ERR_NOMEM : PD_OK;
  for (int i = 0; i < nt && !err; i++) {
    const pd_buf *tb = &E->tiles[i];
    if (i < nt - 1) {
      size_t v = tb->n - 1;
      for (int k = 0; k < f->tsb; k++)
        if (pd_buf_u8(&pay, (uint8_t)(v >> (8 * k))))
          err = PD_ERR_NOMEM;
    }
    if (!err && pd_buf_put(&pay, tb->p, tb->n))
      err = PD_ERR_NOMEM;
  }
  if (!err)
    err = put_obu(out, 6, &pay);
  pd_buf_free(&pay);
  return err;
}

/* palettes pay off when many 8x8 blocks hold only a few distinct values */
static int screen_like(const aenc_t *E) {
  size_t st = (size_t)E->d.stride[0];
  int64_t few = 0, all = 0;
  for (int y = 0; y + 8 <= E->h; y += 8)
    for (int x = 0; x + 8 <= E->w; x += 8) {
      uint16_t v[9];
      int n = 0;
      for (int i = 0; i < 8 && n <= 8; i++)
        for (int j = 0; j < 8 && n <= 8; j++) {
          uint16_t p = E->src[0][(size_t)(y + i) * st + (size_t)(x + j)];
          int k = 0;
          while (k < n && v[k] != p)
            k++;
          if (k == n)
            v[n++] = p;
        }
      few += n >= 2 && n <= 8;
      all++;
    }
  return all && few * 20 > all;
}

/* k-means palettes only pay off on drawn content: 16x16 blocks of 2 to 4
 * values with sharp steps (text, UI). Smooth photos have none. */
static int graphics_like(const aenc_t *E) {
  size_t st = (size_t)E->d.stride[0];
  int64_t sharp = 0, all = 0;
  int step = 32 << (E->d.bd - 8);
  for (int y = 0; y + 16 <= E->h; y += 16)
    for (int x = 0; x + 16 <= E->w; x += 16) {
      uint16_t v[5];
      int n = 0, lo = 65535, hi = 0;
      for (int i = 0; i < 16 && n <= 4; i++)
        for (int j = 0; j < 16 && n <= 4; j++) {
          uint16_t p = E->src[0][(size_t)(y + i) * st + (size_t)(x + j)];
          int k = 0;
          lo = imin(lo, p);
          hi = imax(hi, p);
          while (k < n && v[k] != p)
            k++;
          if (k == n)
            v[n++] = p;
        }
      sharp += n >= 2 && n <= 4 && hi - lo >= step;
      all++;
    }
  return all && sharp * 100 > all;
}

static void pick_speed(aenc_t *E) {
  speed_t *s = &E->sp;
  int e = E->effort;
  memset(s, 0, sizeof(*s));
  s->minbs = BLOCK_8X8;
  s->modes = e <= 1 ? 5 : 13;
  s->K = e <= 2 ? 1 : e <= 4 ? 2 : e <= 6 ? 3 : e <= 7 ? 4 : e <= 8 ? 5 : 8;
  s->deltas = e <= 2 ? 0 : e <= 6 ? 1 : e <= 7 ? 3 : 8;
  s->txdepth = e <= 1 ? 0 : e <= 5 ? 1 : 2;
  s->types = e <= 2 ? 1 : e <= 3 ? 4 : 7;
  s->uvmodes = e <= 1 ? 2 : e <= 6 ? 3 : e <= 7 ? 6 : 13;
  s->fi = e >= 4;
  s->rect = e >= 8;
  s->cdef = e == 0 ? -1 : e <= 3 ? 0 : e <= 7 ? 1 : 2;
  s->lf = e >= 1;
  s->lr = e >= 4;
  s->lr_sets = e <= 6 ? 0 : e == 7 ? 4 : e == 8 ? 8 : 16;
  s->lr_sizes = e >= 9;
  s->palfit = e >= 4;
}

static int quality_qindex(int q) {
  q = clip3(1, 100, q);
  int qi = ((100 - q) * 63 + 50) / 100 * 4;
  return clip3(1, 255, qi);
}

static void setup_tiles(aenc_t *E) {
  fh_t *f = &E->d.f;
  int sbc = (f->mi_cols + 15) >> 4, sbr = (f->mi_rows + 15) >> 4;
  int max_tw = 4096 >> 6, max_ta = (4096 * 2304) >> 12;
  int min_cl2 = tile_log2(max_tw, sbc), max_cl2 = tile_log2(1, imin(sbc, 64));
  int max_rl2 = tile_log2(1, imin(sbr, 64));
  int min_l2 = imax(min_cl2, tile_log2(max_ta, sbr * sbc));
  int cl2 = 0, rl2 = 0;
  int area = sbc * sbr, want = clip3(1, 16, area / 40);
  while ((1 << (cl2 + rl2)) < want) {
    int tw = (sbc + (1 << cl2) - 1) >> cl2, th = (sbr + (1 << rl2) - 1) >> rl2;
    if (tw >= th && cl2 < max_cl2)
      cl2++;
    else if (rl2 < max_rl2)
      rl2++;
    else if (cl2 < max_cl2)
      cl2++;
    else
      break;
  }
  cl2 = imax(cl2, min_cl2);
  rl2 = imax(rl2, imax(min_l2 - cl2, 0));
  f->tcl2 = cl2;
  f->trl2 = rl2;
  int tw = (sbc + (1 << cl2) - 1) >> cl2, i = 0;
  for (int st = 0; st < sbc; st += tw)
    f->cstart[i++] = st << 4;
  f->cstart[i] = f->mi_cols;
  f->tcols = i;
  int th = (sbr + (1 << rl2) - 1) >> rl2;
  i = 0;
  for (int st = 0; st < sbr; st += th)
    f->rstart[i++] = st << 4;
  f->rstart[i] = f->mi_rows;
  f->trows = i;
}

static void free_search(tenc_t *te) {
  free(te->t);
  free(te->ctxbuf[0]);
  free(te->rcy);
  free(te->rcu);
  free(te->stmem);
  te->t = NULL;
  te->ctxbuf[0] = NULL;
  te->rcy = te->rcu = NULL;
  te->stmem = NULL;
  for (int dd = 0; dd < 5; dd++) {
    free(te->nodes[dd]);
    te->nodes[dd] = NULL;
    for (int k = 0; k < 2; k++)
      if (te->snap[dd][k]) {
        for (int p = 0; p < 3; p++)
          free(te->snap[dd][k]->pix[p]);
        free(te->snap[dd][k]);
        te->snap[dd][k] = NULL;
      }
  }
}

static void free_te(tenc_t *te) {
  free_search(te);
  if (te->wt)
    free(te->wt->apal);
  free(te->wt);
  free(te->ctxbuf[1]);
  pd_buf_free(&te->log);
}

static size_t st_size(int area) {
  size_t a = (size_t)area, n = a / 16;
  return (sizeof(txs_t) + a * 4 + n * 7 + 7) & ~(size_t)7;
}

static txs_t *new_st(uint8_t **mem, int area) {
  size_t a = (size_t)area, n = a / 16;
  txs_t *s = (txs_t *)*mem;
  *mem += st_size(area);
  s->lv = (int32_t *)(s + 1);
  s->off = s->lv + a;
  s->eob = (uint16_t *)(s->off + n);
  s->type = (uint8_t *)(s->eob + n);
  return s;
}

static tile_t *new_tile(aenc_t *E, int ti) {
  fh_t *f = &E->d.f;
  tile_t *t = (tile_t *)calloc(1, sizeof(tile_t));
  if (!t)
    return NULL;
  int tr = ti / f->tcols, tc = ti % f->tcols;
  t->d = &E->d;
  t->r0 = f->rstart[tr];
  t->r1 = f->rstart[tr + 1];
  t->c0 = f->cstart[tc];
  t->c1 = f->cstart[tc + 1];
  t->cur_q = f->base_q;
  return t;
}

static int alloc_te(aenc_t *E, tenc_t *te, int ti) {
  size_t cols = (size_t)E->d.ms + 64;
  te->E = E;
  te->sp = E->sp;
  te->wt = new_tile(E, ti);
  te->ctxbuf[1] = (uint8_t *)calloc(cols * 6, 1);
  if (!te->wt || !te->ctxbuf[1])
    return PD_ERR_NOMEM;
  te->wt->apal = (uint16_t (*)[2][8])calloc(cols, sizeof(*te->wt->apal));
  return te->wt->apal ? PD_OK : PD_ERR_NOMEM;
}

static int alloc_search(aenc_t *E, tenc_t *te, int ti) {
  size_t cols = (size_t)E->d.ms + 64, total = 0;
  for (int dd = 0; dd < 5; dd++)
    total += (((size_t)15 << (2 * dd)) + 3) * st_size(4096 >> (2 * dd));
  te->t = new_tile(E, ti);
  te->ctxbuf[0] = (uint8_t *)calloc(cols * 6, 1);
  te->rcy = (int16_t *)malloc((size_t)NCAND * 4096 * sizeof(int16_t));
  te->rcu = (int16_t *)malloc((size_t)16 * 8192 * sizeof(int16_t));
  te->stmem = (uint8_t *)calloc(total, 1);
  if (!te->t || !te->ctxbuf[0] || !te->rcy || !te->rcu || !te->stmem)
    return PD_ERR_NOMEM;
  uint8_t *mem = te->stmem;
  for (int dd = 0; dd < 5; dd++) {
    int nn = 1 << (2 * dd), area = 4096 >> (2 * dd);
    te->nodes[dd] = (node_t *)calloc((size_t)nn, sizeof(node_t));
    if (!te->nodes[dd])
      return PD_ERR_NOMEM;
    for (int i = 0; i < nn; i++)
      for (int p = 0; p < 3; p++) {
        te->nodes[dd][i].st[p] = new_st(&mem, area);
        for (int k = 0; k < 4; k++)
          te->nodes[dd][i].hvst[k >> 1][k & 1][p] = new_st(&mem, area);
      }
    for (int p = 0; p < 3; p++)
      te->scr[dd][p] = new_st(&mem, area);
    for (int k = 0; k < 2; k++) {
      snap_t *s = (snap_t *)calloc(1, sizeof(snap_t));
      if (!s)
        return PD_ERR_NOMEM;
      te->snap[dd][k] = s;
      for (int p = 0; p < 3; p++)
        if (!(s->pix[p] = (uint16_t *)malloc((size_t)area * 2)))
          return PD_ERR_NOMEM;
    }
  }
  return PD_OK;
}

static void search_tile(void *ctx, int i) {
  aenc_t *E = (aenc_t *)ctx;
  tenc_t *te = &E->te[i];
  if ((te->err = alloc_search(E, te, i))) {
    free_search(te);
    return;
  }
  tile_t *t = te->t, *w = te->wt;
  tile_reset(te, t, te->ctxbuf[0]);
  tile_reset(te, w, te->ctxbuf[1]);
  for (int r = t->r0; r < t->r1 && !te->err; r += 16) {
    memset(t->llvl, 0, sizeof(t->llvl));
    memset(t->ldc, 0, sizeof(t->ldc));
    memset(w->llvl, 0, sizeof(w->llvl));
    memset(w->ldc, 0, sizeof(w->ldc));
    for (int c = t->c0; c < t->c1 && !te->err; c += 16) {
      fill_costs(&te->k, &w->cdf);
      sb_bdec(t, r, c);
      search_part(te, 0, 0, 0, r, c, BLOCK_64X64);
      size_t start = te->log.n / 4;
      log_tree(te, 0, 0, 0, r, c, BLOCK_64X64);
      te->lpos = start;
      te->ec = NULL;
      te->cdef_done = 0;
      w_part(te, r, c, BLOCK_64X64);
    }
  }
  free_search(te);
}

static void write_task(void *ctx, int i) {
  aenc_t *E = (aenc_t *)ctx;
  tenc_t *te = &E->te[i];
  ecw_t ec;
  ecw_init(&ec);
  te->ec = &ec;
  write_tile(te);
  ecw_done(&ec, &E->tiles[i]);
  if (ec.err)
    te->err = PD_ERR_NOMEM;
  free(ec.pre);
  te->ec = NULL;
}

void pd_av1_enc_out_free(pd_av1_enc_out *out) {
  pd_buf_free(&out->seq);
  pd_buf_free(&out->data);
  for (int p = 0; p < 3; p++) {
    free(out->recon[p]);
    out->recon[p] = NULL;
  }
}

int pd_av1_encode(const pd_av1_enc_cfg *cfg, const uint16_t *const plane[3],
                  const size_t stride[3], pd_av1_enc_out *out) {
  pthread_once(&g_once, enc_tables);
  memset(out, 0, sizeof(*out));
  if (cfg->width < 1 || cfg->height < 1 || cfg->width > 65536 ||
      cfg->height > 65536)
    return PD_ERR_LIMIT;
  aenc_t *E = (aenc_t *)calloc(1, sizeof(aenc_t));
  if (!E)
    return PD_ERR_NOMEM;
  int err = PD_ERR_NOMEM;
  dec_t *d = &E->d;
  fh_t *f = &d->f;
  seq_t *s = &d->s;
  E->cfg = cfg;
  E->w = cfg->width;
  E->h = cfg->height;
  E->np = cfg->mono ? 1 : 3;
  E->ssx = cfg->mono ? 1 : cfg->ssx;
  E->ssy = cfg->mono ? 1 : cfg->ssy;
  E->effort = clip3(0, 9, cfg->effort);
  E->threads = cfg->threads;
  E->lossless = cfg->lossless;
  E->qidx = E->lossless ? 0 : quality_qindex(cfg->quality);
  int bd = cfg->bit_depth == 10 || cfg->bit_depth == 12 ? cfg->bit_depth : 8;
  if (bd == 12)
    E->profile = 2;
  else
    E->profile = E->np == 1 || (E->ssx && E->ssy) ? 0 : !E->ssx ? 1 : 2;
  E->level = pick_level(E->w, E->h);
  pick_speed(E);
  if ((E->lossless || E->effort >= 7) && (E->np == 1 || !E->ssx))
    E->sp.minbs = BLOCK_4X4;
  s->profile = E->profile;
  s->still = s->reduced = 1;
  s->filter_intra = E->sp.fi;
  s->edge_filter = 1;
  s->cdef = !E->lossless;
  s->lr = E->sp.lr && !E->lossless;
  s->bd = bd;
  s->mono = E->np == 1;
  s->ssx = E->ssx;
  s->ssy = E->ssy;
  s->valid = 1;
  d->bd = bd;
  d->np = E->np;
  d->ssx = E->ssx;
  d->ssy = E->ssy;
  f->show = 1;
  f->w = f->upw = E->w;
  f->h = E->h;
  f->sr_denom = 8;
  f->mi_cols = 2 * ((E->w + 7) >> 3);
  f->mi_rows = 2 * ((E->h + 7) >> 3);
  f->base_q = E->qidx;
  f->coded_lossless = f->all_lossless = E->lossless;
  for (int i = 0; i < 8; i++) {
    f->lossless[i] = E->lossless;
    for (int p = 0; p < 3; p++)
      f->qml[p][i] = 15;
  }
  f->lf_delta = 0;
  f->cdef_damp = 3 + (E->qidx >> 6);
  f->tx_select = !E->lossless;
  f->reduced_tx = 0;
  setup_tiles(E);
  if (dec_alloc(d))
    goto done;
  for (int p = 0; p < E->np; p++) {
    int ss = p ? 1 : 0;
    E->vw[p] = ss ? (E->w + E->ssx) >> E->ssx : E->w;
    E->vh[p] = ss ? (E->h + E->ssy) >> E->ssy : E->h;
    size_t n = (size_t)d->pw[p] * (size_t)d->ph[p];
    E->src[p] = (uint16_t *)malloc(n * 2);
    if (!E->src[p])
      goto done;
    for (int y = 0; y < d->ph[p]; y++) {
      const uint16_t *sr = plane[p] + (size_t)imin(y, E->vh[p] - 1) * stride[p];
      uint16_t *o = E->src[p] + (size_t)y * (size_t)d->stride[p];
      memcpy(o, sr, (size_t)E->vw[p] * 2);
      for (int x = E->vw[p]; x < d->pw[p]; x++)
        o[x] = sr[E->vw[p] - 1];
    }
    E->q[p][0] = Dc_Qlookup[(bd - 8) >> 1][E->qidx];
    E->q[p][1] = Ac_Qlookup[(bd - 8) >> 1][E->qidx];
  }
  {
    int64_t aq = E->q[0][1];
    E->lam = E->lossless ? 256 : (aq * aq * 20) >> 8;
    E->lams = isqrt64(E->lam * 64);
    E->wchroma = 256;
  }
  f->sct = screen_like(E);
  E->sp.palfit = E->sp.palfit && f->sct && graphics_like(E);
  init_cdfs(&d->cdf0, f->base_q);
  E->ntiles = f->tcols * f->trows;
  E->te = (tenc_t *)calloc((size_t)E->ntiles, sizeof(tenc_t));
  if (!E->te)
    goto done;
  for (int i = 0; i < E->ntiles; i++)
    if (alloc_te(E, &E->te[i], i))
      goto done;
  pd_parallel_for(E->ntiles, E->threads, search_tile, E);
  for (int i = 0; i < E->ntiles; i++)
    if (E->te[i].err) {
      err = E->te[i].err;
      goto done;
    }
  uint16_t *pre[3] = {NULL, NULL, NULL};
  if (cfg->want_recon)
    for (int p = 0; p < E->np; p++) {
      size_t n = (size_t)d->pw[p] * (size_t)d->ph[p];
      pre[p] = (uint16_t *)malloc(n * 2);
      if (pre[p])
        memcpy(pre[p], d->pl[p], n * 2);
    }
  if (!E->lossless) {
    if (E->sp.lf) {
      int aq = E->q[0][1] >> (bd - 8);
      int guess = clip3(0, 63, (aq * 20723 + 1015158) >> 18);
      int ly = lf_search(E, 0, guess);
      f->lfl[0] = f->lfl[1] = ly;
      if (ly && E->np > 1) {
        f->lfl[2] = lf_search(E, 1, ly);
        f->lfl[3] = lf_search(E, 2, ly);
      }
      for (int p = 0; p < E->np; p++)
        if (p == 0 ? f->lfl[0] : f->lfl[1 + p])
          lf_plane(E, p);
    }
    if (E->sp.cdef >= 0)
      cdef_search(E);
    if (d->s.lr)
      lr_search(E);
  }
  for (int i = 0; i < E->ntiles; i++)
    E->te[i].ec = NULL;
  pd_parallel_for(E->ntiles, E->threads, write_task, E);
  for (int i = 0; i < E->ntiles; i++)
    if (E->te[i].err) {
      err = E->te[i].err;
      goto done;
    }
  {
    size_t mx = 0;
    for (int i = 0; i < E->ntiles - 1; i++)
      if (E->tiles[i].n > mx)
        mx = E->tiles[i].n;
    f->tsb = 1;
    while (f->tsb < 4 && mx - 1 >= ((size_t)1 << (8 * f->tsb)))
      f->tsb++;
  }
  if ((err = write_seq(E, &out->seq)))
    goto done;
  if (pd_buf_put(&out->data, out->seq.p, out->seq.n)) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  if ((err = write_frame(E, &out->data)))
    goto done;
  out->profile = E->profile;
  out->level = E->level;
  if (cfg->want_recon) {
    for (int p = 0; p < E->np; p++) {
      if (!pre[p])
        continue;
      memcpy(d->pl[p], pre[p], (size_t)d->pw[p] * (size_t)d->ph[p] * 2);
      free(pre[p]);
    }
    uint16_t *o[3] = {NULL, NULL, NULL};
    size_t ost[3] = {0, 0, 0};
    if (!postfilter(d, o, ost))
      for (int p = 0; p < E->np; p++) {
        out->recon[p] = o[p];
        out->recon_stride[p] = ost[p];
      }
  }
  err = PD_OK;
done:
  if (E->te) {
    for (int i = 0; i < E->ntiles; i++)
      free_te(&E->te[i]);
    free(E->te);
  }
  for (int i = 0; i < MAXTILE * MAXTILE; i++)
    pd_buf_free(&E->tiles[i]);
  for (int p = 0; p < 3; p++)
    free(E->src[p]);
  dec_free(d);
  free(E);
  if (err)
    pd_av1_enc_out_free(out);
  return err;
}

#ifndef PD_AV1_INT_H
#define PD_AV1_INT_H

#include <stddef.h>
#include <stdint.h>

#define Dc_Qlookup pdav1_Dc_Qlookup
#define Ac_Qlookup pdav1_Ac_Qlookup
#define Partition_Subsize pdav1_Partition_Subsize
#define Num_4x4_Blocks_Wide pdav1_Num_4x4_Blocks_Wide
#define Num_4x4_Blocks_High pdav1_Num_4x4_Blocks_High
#define Mi_Width_Log2 pdav1_Mi_Width_Log2
#define Mi_Height_Log2 pdav1_Mi_Height_Log2
#define Max_Tx_Size_Rect pdav1_Max_Tx_Size_Rect
#define Max_Tx_Depth pdav1_Max_Tx_Depth
#define Split_Tx_Size pdav1_Split_Tx_Size
#define Tx_Width pdav1_Tx_Width
#define Tx_Height pdav1_Tx_Height
#define Tx_Width_Log2 pdav1_Tx_Width_Log2
#define Tx_Height_Log2 pdav1_Tx_Height_Log2
#define Tx_Size_Sqr pdav1_Tx_Size_Sqr
#define Tx_Size_Sqr_Up pdav1_Tx_Size_Sqr_Up
#define Adjusted_Tx_Size pdav1_Adjusted_Tx_Size
#define Subsampled_Size pdav1_Subsampled_Size
#define Mode_To_Txfm pdav1_Mode_To_Txfm
#define Tx_Type_In_Set_Intra pdav1_Tx_Type_In_Set_Intra
#define Tx_Type_Intra_Inv_Set1 pdav1_Tx_Type_Intra_Inv_Set1
#define Tx_Type_Intra_Inv_Set2 pdav1_Tx_Type_Intra_Inv_Set2
#define Coeff_Base_Ctx_Offset pdav1_Coeff_Base_Ctx_Offset
#define Coeff_Base_Pos_Ctx_Offset pdav1_Coeff_Base_Pos_Ctx_Offset
#define Intra_Mode_Context pdav1_Intra_Mode_Context
#define Filter_Intra_Mode_To_Intra_Dir pdav1_Filter_Intra_Mode_To_Intra_Dir
#define Cdef_Uv_Dir pdav1_Cdef_Uv_Dir
#define Cos128_Lookup pdav1_Cos128_Lookup
#define Cdef_Pri_Taps pdav1_Cdef_Pri_Taps
#define Cdef_Sec_Taps pdav1_Cdef_Sec_Taps
#define Cdef_Directions pdav1_Cdef_Directions
#define row_kind pdav1_row_kind
#define col_kind pdav1_col_kind
#define init_cdfs pdav1_init_cdfs
#define predict_intra pdav1_predict_intra
#define predict_cfl pdav1_predict_cfl
#define reconstruct pdav1_reconstruct
#define get_scan pdav1_get_scan
#define tx1d pdav1_tx1d
#define lf_edge pdav1_lf_edge
#define lf_strength pdav1_lf_strength
#define cdef_dir pdav1_cdef_dir
#define cdef_filter pdav1_cdef_filter
#define dec_alloc pdav1_dec_alloc
#define dec_free pdav1_dec_free
#define postfilter pdav1_postfilter
#define Sgr_Params pdav1_Sgr_Params
#define Wiener_Taps_Mid pdav1_Wiener_Taps_Mid
#define Wiener_Taps_Min pdav1_Wiener_Taps_Min
#define Wiener_Taps_Max pdav1_Wiener_Taps_Max
#define Wiener_Taps_K pdav1_Wiener_Taps_K
#define Sgrproj_Xqd_Mid pdav1_Sgrproj_Xqd_Mid
#define Sgrproj_Xqd_Min pdav1_Sgrproj_Xqd_Min
#define Sgrproj_Xqd_Max pdav1_Sgrproj_Xqd_Max
#define count_units pdav1_count_units
#define lr_wiener pdav1_lr_wiener
#define lr_sgr pdav1_lr_sgr
#define box_filter pdav1_box_filter
#define cdef_frame pdav1_cdef_frame

#define ADST_FLIPADST 7
#define BLOCK_INVALID 22
#define DCT_DCT 0
#define DCT_FLIPADST 5
#define FLIPADST_ADST 8
#define FLIPADST_DCT 4
#define FLIPADST_FLIPADST 6
#define H_ADST 13
#define H_DCT 11
#define H_FLIPADST 15
#define IDTX 9
#define SEG_LVL_ALT_LF_Y_V 1
#define SEG_LVL_SKIP 6
#define TX_CLASS_2D 0
#define TX_CLASS_HORIZ 1
#define TX_CLASS_VERT 2
#define V_ADST 12
#define V_DCT 10
#define V_FLIPADST 14

enum {
  BLOCK_4X4 = 0,
  DC_PRED = 0,
  PARTITION_NONE = 0,
  RESTORE_NONE = 0,
  TX_4X4 = 0,
  TX_SET_DCTONLY = 0,
  PARTITION_HORZ = 1,
  RESTORE_WIENER = 1,
  TX_8X8 = 1,
  TX_SET_INTER_1 = 1,
  TX_SET_INTRA_1 = 1,
  V_PRED = 1,
  PARTITION_VERT = 2,
  RESTORE_SGRPROJ = 2,
  TX_16X16 = 2,
  TX_SET_INTER_2 = 2,
  TX_SET_INTRA_2 = 2,
  BLOCK_8X8 = 3,
  PARTITION_SPLIT = 3,
  TX_32X32 = 3,
  TX_SET_INTER_3 = 3,
  PARTITION_HORZ_A = 4,
  TX_64X64 = 4,
  PARTITION_HORZ_B = 5,
  PARTITION_VERT_A = 6,
  PARTITION_VERT_B = 7,
  D67_PRED = 8,
  PARTITION_HORZ_4 = 8,
  PARTITION_VERT_4 = 9,
  SMOOTH_PRED = 9,
  TX_16X32 = 9,
  SMOOTH_V_PRED = 10,
  TX_32X16 = 10,
  SMOOTH_H_PRED = 11,
  TX_32X64 = 11,
  BLOCK_64X64 = 12,
  TX_64X32 = 12,
  UV_CFL_PRED = 13,
  BLOCK_128X128 = 15,
  TX_16X64 = 17,
  TX_64X16 = 18,
};

#define MAXTILE 64

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int clip3(int lo, int hi, int v) {
  return v < lo ? lo : v > hi ? hi : v;
}
static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int rnd2(int v, int n) {
  return n ? (v + (1 << (n - 1))) >> n : v;
}
static inline int64_t rnd2l(int64_t v, int n) {
  return n ? (v + ((int64_t)1 << (n - 1))) >> n : v;
}
static inline int rnd2s(int v, int n) {
  return v >= 0 ? rnd2(v, n) : -rnd2(-v, n);
}
static inline int flog2(uint32_t v) {
  int r = 0;
  while (v >>= 1)
    r++;
  return r;
}
static inline int clog2(int x) {
  if (x < 2)
    return 0;
  int i = 1, p = 2;
  while (p < x)
    i++, p <<= 1;
  return i;
}

typedef struct {
  int profile, still, reduced;
  int op_idc;
  int timing, equal_pic, decoder_model, bdl, brt_len, fpt_len;
  int op_cnt, op_idc_all[32], dm_op[32];
  int fwb, fhb, max_w, max_h;
  int fid, dfid_len, afid_len;
  int sb128, filter_intra, edge_filter, order_hint, oh_bits;
  int force_sct, force_imv;
  int superres, cdef, lr;
  int bd, mono, ssx, ssy, cdesc, cp, tc, mc, range, sep_uv;
  int grain;
  int valid;
} seq_t;

typedef struct {
  int apply, seed, ny, nc[2];
  int py[16][2], pc[2][16][2];
  int csfl, scaling, lag, ar_y[24], ar_c[2][25], ar_shift, scale_shift;
  int mult[2], lmult[2], off[2], overlap, clip;
} grain_t;

typedef struct {
  int type, show, showable, err_res, no_cdf_upd, sct, imv;
  int fso, w, h, upw, use_sr, sr_denom, mi_cols, mi_rows;
  int intrabc;
  int tcols, trows, tcl2, trl2, cstart[MAXTILE + 1], rstart[MAXTILE + 1];
  int tsb;
  int base_q, dq[3][2], using_qm, qm[3];
  int seg_on, fen[8][8], fdat[8][8], seg_pre, seg_last;
  int dq_on, dq_res, dlf_on, dlf_res, dlf_multi;
  int lossless[8], coded_lossless, all_lossless, qml[3][8];
  int lfl[4], sharp, lf_delta, ref_delta[8], mode_delta[2];
  int cdef_damp, cdef_bits, cdef_y[8][2], cdef_uv[8][2];
  int lr_type[3], uses_lr, lr_size[3];
  int tx_select, reduced_tx;
  grain_t g;
} fh_t;

typedef struct {
  uint16_t yf[5][5][14], uvn[13][14], uvc[13][15], ang[8][8], ibc[3];
  uint16_t p8[4][5], p16[4][11], p32[4][11], p64[4][11], p128[4][9];
  uint16_t seg[3][9], tx8[3][3], tx16[3][4], tx32[3][4], tx64[3][4];
  uint16_t txs[21][3], fim[6], fi[22][3], skip[3][3];
  uint16_t paly[7][3][3], paluv[2][3], palys[7][8], paluvs[7][8];
  uint16_t pcol[2][7][5][9];
  uint16_t dq[5], dlf[5], dlfm[4][5];
  uint16_t itx1[2][13][8], itx2[3][13][6];
  uint16_t etx1[2][17], etx2[13], etx3[4][3];
  uint16_t cfls[9], cfla[6][17], wien[3], sgr[3], rtype[4];
  uint16_t mvj[5], mvc[2][12], mvc0[2][3], mvc0fr[2][2][5], mvc0hp[2][3];
  uint16_t mvfr[2][5], mvhp[2][3], mvs[2][3], mvb[2][10][3];
  uint16_t txb[5][13][3];
  uint16_t eob16[2][2][6], eob32[2][2][7], eob64[2][2][8];
  uint16_t eob128[2][2][9], eob256[2][2][10], eob512[2][11], eob1024[2][12];
  uint16_t eobx[5][2][9][3], dcs[2][3][3], cbe[5][2][4][4];
  uint16_t cb[5][2][42][5], br[5][2][21][5];
} cdf_t;

typedef struct {
  int type, wiener[2][3], sgr_set, sgr[2];
} lru_t;

typedef struct dec dec_t;

typedef struct {
  dec_t *d;
  const uint8_t *p, *end;
  uint64_t dif; /* inverted stream bits; the top 16 hold SymbolValue */
  int cnt;      /* bits held below SymbolValue */
  uint32_t rng;
  int no_upd;
  cdf_t cdf;
  int r0, r1, c0, c1;
  int cur_q, dlf[4], read_deltas;
  int ref_sgr[3][2], ref_wiener[3][2][3];
  uint8_t *alvl[3], *adc[3];
  uint8_t llvl[3][32], ldc[3][32];
  uint16_t (*apal)[2][8];
  uint16_t lpal[32][2][8];
  uint8_t bdec[3][34][34];
  int mi_row, mi_col, mi_size, bw4, bh4, has_chroma;
  int avail_u, avail_l, avail_uc, avail_lc;
  int skip, seg_id, lossless, ymode, uvmode, angle_y, angle_uv;
  int cfl_u, cfl_v, use_fi, fi_mode, pal_y, pal_uv, is_inter, use_ibc;
  uint16_t pal[3][8];
  uint8_t cmap[2][64 * 64];
  int tx_size, max_luma_w, max_luma_h, ptx;
  const uint16_t *scan;
  int mv[2];
  int32_t quant[1024 + 64];
  uint8_t lev[(32 + 4) * (32 + 4)];
  int32_t res[64 * 64];
  int err;
} tile_t;

struct dec {
  seq_t s;
  fh_t f;
  int bd, np, ssx, ssy;
  uint16_t *pl[3];
  int stride[3], pw[3], ph[3];
  int ms, mr; /* mi array stride and rows */
  uint8_t *misz, *skip, *ymode, *uvmode, *seg, *itx, *pal0, *pal1, *isint;
  uint8_t *txtype, *lftx[3];
  int8_t (*dlf)[4];
  int lfv[8][4][4];
  int32_t (*mvs)[2];
  int8_t *cdef_idx;
  int cdef_stride;
  lru_t *lr[3];
  int lr_cols[3], lr_rows[3];
  cdf_t cdf0;
  const uint8_t *tdata[MAXTILE * MAXTILE];
  size_t tsize[MAXTILE * MAXTILE];
  int ntiles;
  int *terr;
};

/* one loop restoration stripe of a plane: rows outside sty0..sty1 come
 * from cur (deblocked), rows inside from cdef */
typedef struct {
  const dec_t *d;
  int plane;
  const uint16_t *cur, *cdef;
  uint16_t *dst;
  size_t st;
  int sty0, sty1, endx, endy;
} lr_ctx;

#define MI(a, r, c) (d->a[(size_t)(r) * (size_t)d->ms + (size_t)(c)])
#define BW(bs) (4 * Num_4x4_Blocks_Wide[bs])
#define BH(bs) (4 * Num_4x4_Blocks_High[bs])

extern const uint16_t Dc_Qlookup[3][256];
extern const uint16_t Ac_Qlookup[3][256];
extern const uint8_t Partition_Subsize[10][22];
extern const uint8_t Num_4x4_Blocks_Wide[22];
extern const uint8_t Num_4x4_Blocks_High[22];
extern const uint8_t Mi_Width_Log2[22];
extern const uint8_t Mi_Height_Log2[22];
extern const uint8_t Max_Tx_Size_Rect[22];
extern const uint8_t Max_Tx_Depth[22];
extern const uint8_t Split_Tx_Size[19];
extern const uint8_t Tx_Width[19];
extern const uint8_t Tx_Height[19];
extern const uint8_t Tx_Width_Log2[19];
extern const uint8_t Tx_Height_Log2[19];
extern const uint8_t Tx_Size_Sqr[19];
extern const uint8_t Tx_Size_Sqr_Up[19];
extern const uint8_t Adjusted_Tx_Size[19];
extern const uint8_t Subsampled_Size[22][2][2];
extern const uint8_t Mode_To_Txfm[14];
extern const uint8_t Tx_Type_In_Set_Intra[3][16];
extern const uint8_t Tx_Type_Intra_Inv_Set1[7];
extern const uint8_t Tx_Type_Intra_Inv_Set2[5];
extern const uint8_t Coeff_Base_Ctx_Offset[19][5][5];
extern const uint8_t Coeff_Base_Pos_Ctx_Offset[3];
extern const uint8_t Intra_Mode_Context[13];
extern const uint8_t Filter_Intra_Mode_To_Intra_Dir[5];
extern const uint8_t Cdef_Uv_Dir[2][2][8];
extern const uint16_t Cos128_Lookup[65];
extern const uint8_t Cdef_Pri_Taps[2][2];
extern const uint8_t Cdef_Sec_Taps[2][2];
extern const int8_t Cdef_Directions[8][2][2];
extern const uint8_t row_kind[16];
extern const uint8_t Sgr_Params[16][4];
extern const int8_t Wiener_Taps_Mid[3];
extern const int8_t Wiener_Taps_Min[3];
extern const uint8_t Wiener_Taps_Max[3];
extern const uint8_t Wiener_Taps_K[3];
extern const int8_t Sgrproj_Xqd_Mid[2];
extern const int8_t Sgrproj_Xqd_Min[2];
extern const uint8_t Sgrproj_Xqd_Max[2];
extern const uint8_t col_kind[16];

void init_cdfs(cdf_t *c, int base_q);
void predict_intra(tile_t *t, int plane, int x, int y, int hl, int ha,
                   int har, int hbl, int mode, int lw, int lh);
void predict_cfl(tile_t *t, int plane, int sx, int sy, int txsz);
void reconstruct(tile_t *t, int plane, int x, int y, int txsz, int eob);
const uint16_t *get_scan(int txsz, int ptx);
void tx1d(int32_t *T, int kind, int n, int r, int lossless, int pass);
void lf_edge(dec_t *d, int plane, int pass, int row, int col);
void lf_strength(const fh_t *f, int seg, int i, int dl, int *v);
void cdef_dir(const dec_t *d, int r, int c, int *ydir, int *var);
void cdef_filter(const dec_t *d, uint16_t *dst, int plane, int r, int c,
                 int pri, int sec, int damp, int dir);
int dec_alloc(dec_t *d);
void dec_free(dec_t *d);
int postfilter(dec_t *d, uint16_t *out[3], size_t ost[3]);
int count_units(int unit, int size);
void lr_wiener(const lr_ctx *c, const lru_t *u, int x, int y, int w, int h);
void lr_sgr(const lr_ctx *c, const lru_t *u, int x, int y, int w, int h);
void box_filter(const lr_ctx *c, int x, int y, int w, int h, int set,
                int pass, int32_t *F);
/* CDEF of the deblocked planes into dst, which must start as their copy */
void cdef_frame(dec_t *d, uint16_t *dst[3]);

#endif

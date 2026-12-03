#ifndef PD_AV1_H
#define PD_AV1_H

#include "hevc.h"
#include "internal.h"

/* Decodes the first frame of an AV1 OBU stream. cfg holds the configOBUs of
 * an av1C box and may be empty. Free the result with pd_hevc_picture_free. */
int pd_av1_decode(const uint8_t *cfg, size_t cfg_n, const uint8_t *data,
                  size_t n, hevc_picture *out);

typedef struct pd_av1_enc_cfg {
  int width, height;
  int mono, ssx, ssy;
  int cdesc, cp, tc, mc, full_range; /* colour description, cdesc 0 = none */
  int quality, effort, threads, lossless;
  int bit_depth;  /* 8, 10 or 12 */
  int want_recon; /* fill pd_av1_enc_out.recon with the decoded frame */
} pd_av1_enc_cfg;

typedef struct pd_av1_enc_out {
  pd_buf seq;  /* sequence header OBU, the av1C configOBUs */
  pd_buf data; /* sequence header and frame OBUs */
  int profile, level;
  uint16_t *recon[3];
  size_t recon_stride[3];
} pd_av1_enc_out;

/* Encodes one intra frame as a reduced still picture. Planes hold
 * width x height luma samples and subsampled chroma (ignored when mono). */
int pd_av1_encode(const pd_av1_enc_cfg *cfg, const uint16_t *const plane[3],
                  const size_t stride[3], pd_av1_enc_out *out);
void pd_av1_enc_out_free(pd_av1_enc_out *out);

/* AVIF encode that splits into a grid when a side exceeds max_tile */
int pd_avif_encode_tiled(const pd_image *img, const pd_options *o,
                         uint32_t max_tile, pd_buf *out);

#endif

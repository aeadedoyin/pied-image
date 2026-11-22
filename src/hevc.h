#ifndef PD_HEVC_H
#define PD_HEVC_H

#include <stddef.h>
#include <stdint.h>

/* One NAL unit without start code or length prefix. */
typedef struct hevc_nal {
  const uint8_t *p;
  size_t n;
} hevc_nal;

/** Decoded intra picture, cropped to the conformance window. */
typedef struct hevc_picture {
  int width, height;   /* luma size */
  int chroma_format;   /* 0 = 4:0:0, 1 = 4:2:0, 2 = 4:2:2, 3 = 4:4:4 */
  int cwidth, cheight; /* chroma plane size, 0 for 4:0:0 */
  int bit_depth, bit_depth_chroma;
  const uint16_t *plane[3];
  size_t stride[3]; /* in samples */
  int vui_colour;   /* 1 when the VUI carried colour description */
  int primaries, transfer, matrix;
  int vui_range;  /* 1 when video_signal_type was present */
  int full_range; /* video_full_range_flag */
  int coded_width, coded_height, crop_left, crop_top; /* luma samples */
  void *priv;
} hevc_picture;

/* Decodes the first picture found in nals. Returns a PD_ error code. */
int pd_hevc_decode(const hevc_nal *nals, int count, hevc_picture *out);
void pd_hevc_picture_free(hevc_picture *pic);

#endif

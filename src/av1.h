#ifndef PD_AV1_H
#define PD_AV1_H

#include "hevc.h"

/* Decodes the first frame of an AV1 OBU stream. cfg holds the configOBUs of
 * an av1C box and may be empty. Free the result with pd_hevc_picture_free. */
int pd_av1_decode(const uint8_t *cfg, size_t cfg_n, const uint8_t *data,
                  size_t n, hevc_picture *out);

#endif

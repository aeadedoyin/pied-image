#include "../src/internal.h"
#define W __attribute__((weak))
#define D(n) W int n(const uint8_t *d, size_t s, pd_image *o) { (void)d; (void)s; (void)o; return PD_ERR_UNSUPPORTED; }
#define E(n) W int n(const pd_image *i, const pd_options *o, pd_buf *b) { (void)i; (void)o; (void)b; return PD_ERR_UNSUPPORTED; }
#define O(n) W int n(const uint8_t *d, size_t s, const pd_options *o, pd_buf *b) { (void)d; (void)s; (void)o; (void)b; return PD_ERR_UNSUPPORTED; }
D(pd_jpeg_decode) E(pd_jpeg_encode) O(pd_jpeg_optimize)
D(pd_gif_decode) E(pd_gif_encode) O(pd_gif_optimize)
D(pd_webp_decode) E(pd_webp_encode)
D(pd_bmp_decode) E(pd_bmp_encode) D(pd_tga_decode) E(pd_tga_encode)
D(pd_pnm_decode) E(pd_pnm_encode) D(pd_qoi_decode) E(pd_qoi_encode)
D(pd_tiff_decode) E(pd_tiff_encode) D(pd_ico_decode) E(pd_ico_encode)
D(pd_heif_decode) D(pd_icns_decode) E(pd_icns_encode)
D(pd_pied_decode) E(pd_pied_encode)

#include "jxl.h"

struct jx_vd {
  int dummy;
};

int jx_vd_new(jx_vd **v, const jx_meta *m, const jx_frame *f,
              const float *lfq) {
  (void)m;
  (void)f;
  (void)lfq;
  *v = NULL;
  return PD_ERR_UNSUPPORTED;
}
void jx_vd_free(jx_vd *v) { free(v); }
int jx_vd_lfglobal(jx_vd *v, jx_br *br) {
  (void)v;
  (void)br;
  return PD_ERR_UNSUPPORTED;
}
int jx_vd_lfgroup(jx_vd *v, jx_br *br, uint32_t lg, int part,
                  const jx_tree *gt, const jx_code *gc) {
  (void)v, (void)br, (void)lg, (void)part, (void)gt, (void)gc;
  return PD_ERR_UNSUPPORTED;
}
int jx_vd_hfglobal(jx_vd *v, jx_br *br) {
  (void)v, (void)br;
  return PD_ERR_UNSUPPORTED;
}
int jx_vd_group(jx_vd *v, jx_br *br, uint32_t pass, uint32_t g) {
  (void)v, (void)br, (void)pass, (void)g;
  return PD_ERR_UNSUPPORTED;
}
int jx_vd_finish(jx_vd *v, float *const *planes, int threads) {
  (void)v, (void)planes, (void)threads;
  return PD_ERR_UNSUPPORTED;
}

void jx_xyb_to_rgb(const jx_meta *m, float *const *p, size_t n) {
  (void)m, (void)p, (void)n;
}

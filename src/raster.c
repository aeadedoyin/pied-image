#include "internal.h"

#define SUB 16

static void add_edge(pd_path *p, double x0, double y0, double x1, double y1) {
  if (p->err || y0 == y1) return;
  const double lim = 1e7;
  if (!(x0 > -lim && x0 < lim && y0 > -lim && y0 < lim && x1 > -lim &&
        x1 < lim && y1 > -lim && y1 < lim)) {
    p->err = PD_ERR_LIMIT;
    return;
  }
  if (p->n == p->cap) {
    size_t cap = p->cap ? p->cap * 2 : 64;
    pd_edge *e = cap > (1u << 24)
                     ? NULL
                     : (pd_edge *)realloc(p->e, cap * sizeof(pd_edge));
    if (!e) {
      p->err = PD_ERR_NOMEM;
      return;
    }
    p->e = e;
    p->cap = cap;
  }
  p->e[p->n++] = (pd_edge){x0, y0, x1, y1};
}

void pd_path_line(pd_path *p, double x, double y) {
  add_edge(p, p->x, p->y, x, y);
  p->x = x;
  p->y = y;
}

void pd_path_close(pd_path *p) { pd_path_line(p, p->sx, p->sy); }

void pd_path_move(pd_path *p, double x, double y) {
  pd_path_close(p);
  p->x = p->sx = x;
  p->y = p->sy = y;
}

/* segments that keep a curve within about 0.05 px of the truth */
static int curve_steps(double ddx, double ddy) {
  double d = pd_sqrt(ddx * ddx + ddy * ddy);
  double k = pd_sqrt(d * 2.5) + 1;
  return k > 200 ? 200 : (int)k;
}

void pd_path_quad(pd_path *p, double x1, double y1, double x, double y) {
  double x0 = p->x, y0 = p->y;
  int n = curve_steps(x0 - 2 * x1 + x, y0 - 2 * y1 + y);
  for (int i = 1; i < n; i++) {
    double t = (double)i / n, u = 1 - t;
    pd_path_line(p, u * u * x0 + 2 * u * t * x1 + t * t * x,
                 u * u * y0 + 2 * u * t * y1 + t * t * y);
  }
  pd_path_line(p, x, y);
}

void pd_path_cubic(pd_path *p, double x1, double y1, double x2, double y2,
                   double x, double y) {
  double x0 = p->x, y0 = p->y;
  double ax = x0 - 2 * x1 + x2, ay = y0 - 2 * y1 + y2;
  double bx = x1 - 2 * x2 + x, by = y1 - 2 * y2 + y;
  if (bx * bx + by * by > ax * ax + ay * ay) ax = bx, ay = by;
  int n = curve_steps(3 * ax, 3 * ay);
  for (int i = 1; i < n; i++) {
    double t = (double)i / n, u = 1 - t;
    double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
    pd_path_line(p, a * x0 + b * x1 + c * x2 + d * x,
                 a * y0 + b * y1 + c * y2 + d * y);
  }
  pd_path_line(p, x, y);
}

void pd_path_free(pd_path *p) {
  free(p->e);
  memset(p, 0, sizeof(*p));
}

typedef struct {
  double x, dx; /* crossing at the current sample row, step per row */
  int y0, y1;   /* sample rows [y0, y1) */
  int dir;
} aedge;

static int aedge_cmp(const void *a, const void *b) {
  const aedge *x = (const aedge *)a, *y = (const aedge *)b;
  if (x->y0 != y->y0) return x->y0 < y->y0 ? -1 : 1;
  return x->x < y->x ? -1 : x->x > y->x;
}

static int row_at(double y, int max) {
  y = y * SUB + 0.5;
  if (y <= 0) return 0;
  if (y >= max) return max;
  return (int)y;
}

typedef struct {
  int32_t *part, *diff;
  int w, lo, hi;
} acc_t;

static void add_span(acc_t *a, double x0, double x1) {
  if (x0 < 0) x0 = 0;
  if (x1 > a->w) x1 = a->w;
  if (!(x1 > x0)) return;
  int f0 = (int)(x0 * 256 + 0.5), f1 = (int)(x1 * 256 + 0.5);
  int i0 = f0 >> 8, i1 = f1 >> 8;
  if (i0 == i1) {
    a->part[i0] += f1 - f0;
  } else {
    a->part[i0] += 256 - (f0 & 255);
    a->part[i1] += f1 & 255;
    a->diff[i0 + 1] += 256;
    a->diff[i1] -= 256;
  }
  if (i0 < a->lo) a->lo = i0;
  if (i1 > a->hi) a->hi = i1;
}

int pd_path_fill(const pd_path *path, int w, int h, int evenodd, pd_span_fn fn,
                 void *ctx) {
  if (path->err) return path->err;
  if (w < 1 || h < 1) return PD_ERR_ARG;
  pd_path p = *path;
  size_t n = p.n, m = 0;
  aedge *e = (aedge *)malloc((n + 1) * sizeof(aedge));
  aedge **act = (aedge **)malloc((n + 1) * sizeof(aedge *));
  int32_t *buf = (int32_t *)calloc(2 * (size_t)w + 4, sizeof(int32_t));
  uint8_t *cov = (uint8_t *)malloc((size_t)w + 1);
  int err = PD_OK;
  if (!e || !act || !buf || !cov) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (size_t i = 0; i <= n; i++) {
    /* the last round closes an open subpath */
    pd_edge g = i < n ? p.e[i] : (pd_edge){p.x, p.y, p.sx, p.sy};
    int dir = 1;
    if (g.y0 > g.y1) {
      g = (pd_edge){g.x1, g.y1, g.x0, g.y0};
      dir = -1;
    }
    int y0 = row_at(g.y0, h * SUB), y1 = row_at(g.y1, h * SUB);
    if (y0 >= y1) continue;
    double dx = (g.x1 - g.x0) / (g.y1 - g.y0);
    double at = (y0 + 0.5) / SUB;
    e[m++] = (aedge){g.x0 + (at - g.y0) * dx, dx / SUB, y0, y1, dir};
  }
  qsort(e, m, sizeof(aedge), aedge_cmp);
  acc_t a = {buf, buf + w + 2, w, w, -1};
  size_t next = 0, na = 0;
  for (int y = m ? e[0].y0 : h * SUB; y < h * SUB; y++) {
    if (!na) {
      if (next >= m && a.hi < 0) break;
      if (next < m && e[next].y0 / SUB > y / SUB && a.hi < 0) y = e[next].y0;
    }
    size_t k = 0;
    for (size_t i = 0; i < na; i++)
      if (act[i]->y1 > y) act[k++] = act[i];
    na = k;
    while (next < m && e[next].y0 <= y) act[na++] = &e[next++];
    for (size_t i = 1; i < na; i++) {
      aedge *t = act[i];
      size_t j = i;
      for (; j && act[j - 1]->x > t->x; j--) act[j] = act[j - 1];
      act[j] = t;
    }
    int wind = 0;
    for (size_t i = 0; i < na; i++) {
      int was = evenodd ? wind & 1 : wind != 0;
      if (was) add_span(&a, act[i - 1]->x, act[i]->x);
      wind += act[i]->dir;
    }
    for (size_t i = 0; i < na; i++) act[i]->x += act[i]->dx;
    if (y % SUB != SUB - 1 || a.hi < 0) continue;
    int32_t sum = 0;
    for (int x = a.lo; x <= a.hi; x++) {
      sum += a.diff[x];
      int32_t v = ((sum + a.part[x]) * 255 + 128 * SUB) / (256 * SUB);
      if (x < w) cov[x] = (uint8_t)(v > 255 ? 255 : v < 0 ? 0 : v);
      a.diff[x] = a.part[x] = 0;
    }
    a.diff[a.hi + 1] = 0;
    int end = a.hi < w ? a.hi + 1 : w;
    if (end > a.lo) fn(ctx, y / SUB, a.lo, end - a.lo, cov + a.lo);
    a.lo = w;
    a.hi = -1;
  }
done:
  free(e);
  free(act);
  free(buf);
  free(cov);
  return err;
}

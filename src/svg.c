#include "internal.h"
#include <strings.h>

#define MAX_NODES 200000
#define MAX_DEPTH 48
#define PI 3.141592653589793

/* ---- document tree ---- */

typedef struct {
  const char *k, *v;
} attr_t;

typedef struct node {
  const char *tag; /* NULL for text */
  const char *text;
  attr_t *attr;
  int nattr;
  struct node *child, *last, *next;
} node_t;

typedef struct {
  char *sel;
  const char *body;
  int spec;
} rule_t;

typedef struct cached {
  const node_t *node;
  pd_image img; /* premultiplied rgba */
  uint32_t sw, sh; /* natural size */
  struct cached *next;
} cached_t;

typedef struct {
  char *buf;
  char *p, *end;
  void **blocks;
  size_t nblk, capblk;
  node_t *root;
  int nnodes;
  rule_t *rules;
  int nrules;
  node_t **ids;
  int nids;
  cached_t *imgs;
  double budget; /* work left, about 5 ns a unit; bounds hostile files */
  int err;
} doc_t;

static void *dalloc(doc_t *d, size_t n) {
  if (d->nblk == d->capblk) {
    size_t c = d->capblk ? d->capblk * 2 : 256;
    void **b = (void **)realloc(d->blocks, c * sizeof(void *));
    if (!b) {
      d->err = PD_ERR_NOMEM;
      return NULL;
    }
    d->blocks = b;
    d->capblk = c;
  }
  void *p = calloc(1, n);
  if (!p) {
    d->err = PD_ERR_NOMEM;
    return NULL;
  }
  d->blocks[d->nblk++] = p;
  return p;
}

static void doc_free(doc_t *d) {
  for (cached_t *c = d->imgs; c; c = c->next) pd_image_free(&c->img);
  for (size_t i = 0; i < d->nblk; i++) free(d->blocks[i]);
  free(d->blocks);
  free(d->rules);
  free(d->ids);
  free(d->buf);
}

static int is_ws(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static size_t put_utf8(char *o, uint32_t c) {
  if (c < 0x80) {
    o[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    o[0] = (char)(0xC0 | c >> 6);
    o[1] = (char)(0x80 | (c & 63));
    return 2;
  }
  if (c < 0x10000) {
    o[0] = (char)(0xE0 | c >> 12);
    o[1] = (char)(0x80 | (c >> 6 & 63));
    o[2] = (char)(0x80 | (c & 63));
    return 3;
  }
  o[0] = (char)(0xF0 | (c >> 18 & 7));
  o[1] = (char)(0x80 | (c >> 12 & 63));
  o[2] = (char)(0x80 | (c >> 6 & 63));
  o[3] = (char)(0x80 | (c & 63));
  return 4;
}

/* in place: an entity is never shorter than what it stands for */
static void unescape(char *s) {
  char *o = strchr(s, '&');
  if (!o) return;
  s = o;
  while (*s) {
    if (*s != '&') {
      *o++ = *s++;
      continue;
    }
    static const char *const names[5][2] = {{"&lt;", "<"}, {"&gt;", ">"},
                                            {"&quot;", "\""}, {"&apos;", "'"},
                                            {"&amp;", "&"}};
    int hit = 0;
    for (int i = 0; i < 5 && !hit; i++) {
      size_t n = strlen(names[i][0]);
      if (!strncmp(s, names[i][0], n)) {
        *o++ = names[i][1][0];
        s += n;
        hit = 1;
      }
    }
    if (hit) continue;
    if (s[1] == '#') {
      char *e;
      unsigned long v = (s[2] | 32) == 'x' ? strtoul(s + 3, &e, 16)
                                           : strtoul(s + 2, &e, 10);
      if (*e == ';' && e > s + 2 && v && v < 0x110000) {
        o += put_utf8(o, (uint32_t)v);
        s = e + 1;
        continue;
      }
    }
    *o++ = *s++;
  }
  *o = 0;
}

static node_t *new_node(doc_t *d, node_t *parent) {
  if (++d->nnodes > MAX_NODES) {
    d->err = PD_ERR_LIMIT;
    return NULL;
  }
  node_t *n = (node_t *)dalloc(d, sizeof(node_t));
  if (!n) return NULL;
  if (parent) {
    if (parent->last) parent->last->next = n;
    else parent->child = n;
    parent->last = n;
  }
  return n;
}

static char *strip_ns(char *s) {
  char *c = strchr(s, ':');
  return c ? c + 1 : s;
}

static int parse_attrs(doc_t *d, node_t *n) {
  attr_t tmp[128];
  int k = 0;
  for (;;) {
    while (d->p < d->end && is_ws(*d->p)) d->p++;
    if (d->p >= d->end) return 0;
    if (*d->p == '>' || *d->p == '/') break;
    char *name = d->p;
    while (d->p < d->end && *d->p != '=' && !is_ws(*d->p) && *d->p != '>' &&
           *d->p != '/')
      d->p++;
    char *ne = d->p;
    while (d->p < d->end && is_ws(*d->p)) d->p++;
    if (d->p >= d->end || *d->p != '=') return 0;
    d->p++;
    while (d->p < d->end && is_ws(*d->p)) d->p++;
    if (d->p >= d->end || (*d->p != '"' && *d->p != '\'')) return 0;
    char q = *d->p++;
    char *v = d->p;
    while (d->p < d->end && *d->p != q) d->p++;
    if (d->p >= d->end) return 0;
    *d->p++ = 0;
    *ne = 0;
    unescape(v);
    if (k < 128) tmp[k++] = (attr_t){strip_ns(name), v};
  }
  if (k) {
    n->attr = (attr_t *)dalloc(d, (size_t)k * sizeof(attr_t));
    if (!n->attr) return 0;
    memcpy(n->attr, tmp, (size_t)k * sizeof(attr_t));
  }
  n->nattr = k;
  return 1;
}

static int skip_to(doc_t *d, const char *s) {
  char *q = strstr(d->p, s);
  if (!q) return 0;
  d->p = q + strlen(s);
  return 1;
}

static int skip_doctype(doc_t *d) {
  int depth = 0;
  for (; d->p < d->end; d->p++) {
    if (*d->p == '[') depth++;
    if (*d->p == ']') depth--;
    if (*d->p == '>' && depth <= 0) {
      d->p++;
      return 1;
    }
  }
  return 0;
}

static int parse_xml(doc_t *d) {
  node_t *stack[256];
  int sp = 0;
  while (d->p < d->end && !d->err) {
    if (*d->p != '<') {
      char *t = d->p;
      while (d->p < d->end && *d->p != '<') d->p++;
      if (!sp) continue;
      size_t len = (size_t)(d->p - t);
      node_t *n = new_node(d, stack[sp - 1]);
      char *s = n ? (char *)dalloc(d, len + 1) : NULL;
      if (!s) return d->err;
      memcpy(s, t, len);
      unescape(s);
      n->text = s;
      continue;
    }
    if (!strncmp(d->p, "<!--", 4)) {
      d->p += 4;
      if (!skip_to(d, "-->")) return PD_ERR_CORRUPT;
      continue;
    }
    if (!strncmp(d->p, "<![CDATA[", 9)) {
      char *t = d->p + 9;
      if (!skip_to(d, "]]>")) return PD_ERR_CORRUPT;
      if (!sp) continue;
      size_t len = (size_t)(d->p - 3 - t);
      node_t *n = new_node(d, stack[sp - 1]);
      char *s = n ? (char *)dalloc(d, len + 1) : NULL;
      if (!s) return d->err;
      memcpy(s, t, len);
      n->text = s;
      continue;
    }
    if (d->p[1] == '?') {
      if (!skip_to(d, "?>")) return PD_ERR_CORRUPT;
      continue;
    }
    if (d->p[1] == '!') {
      if (!skip_doctype(d)) return PD_ERR_CORRUPT;
      continue;
    }
    if (d->p[1] == '/') {
      if (!sp || !skip_to(d, ">")) return PD_ERR_CORRUPT;
      if (!--sp) return PD_OK;
      continue;
    }
    char *tag = ++d->p;
    while (d->p < d->end && !is_ws(*d->p) && *d->p != '>' && *d->p != '/')
      d->p++;
    char *te = d->p;
    node_t *n = new_node(d, sp ? stack[sp - 1] : NULL);
    if (!n) return d->err;
    if (!sp) d->root = n;
    if (!parse_attrs(d, n)) return d->err ? d->err : PD_ERR_CORRUPT;
    int empty = *d->p == '/';
    if (empty) d->p++;
    if (d->p >= d->end || *d->p != '>') return PD_ERR_CORRUPT;
    d->p++;
    *te = 0;
    n->tag = strip_ns(tag);
    if (empty) {
      if (!sp) return PD_OK;
      continue;
    }
    if (sp == 256) return PD_ERR_LIMIT;
    stack[sp++] = n;
  }
  /* unclosed document: draw what arrived whole */
  return d->err ? d->err : PD_ERR_CORRUPT;
}

static const char *attr(const node_t *n, const char *k) {
  for (int i = 0; i < n->nattr; i++)
    if (!strcmp(n->attr[i].k, k)) return n->attr[i].v;
  return NULL;
}

static int is_tag(const node_t *n, const char *t) {
  return n->tag && !strcmp(n->tag, t);
}

/* ---- values ---- */

static const char *skip_sep(const char *s) {
  while (is_ws(*s) || *s == ',') s++;
  return s;
}

/* strtod depends on the locale and accepts hex, inf and nan */
static int num(const char **ps, double *out) {
  const char *s = skip_sep(*ps);
  double sign = 1, v = 0, f = 1;
  int nd = 0;
  if (*s == '+' || *s == '-') sign = *s++ == '-' ? -1 : 1;
  for (; *s >= '0' && *s <= '9'; s++, nd++) v = v * 10 + (*s - '0');
  if (*s == '.')
    for (s++; *s >= '0' && *s <= '9'; s++, nd++) {
      if (f < 1e15) {
        f *= 10;
        v = v * 10 + (*s - '0');
      }
    }
  if (!nd) return 0;
  v /= f;
  if ((*s | 32) == 'e' && ((s[1] >= '0' && s[1] <= '9') ||
                           ((s[1] == '-' || s[1] == '+') && s[2] >= '0' &&
                            s[2] <= '9'))) {
    int neg = 0, e = 0;
    s++;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    for (; *s >= '0' && *s <= '9'; s++)
      if (e < 400) e = e * 10 + (*s - '0');
    while (e-- > 0 && v < 1e300 && v > 1e-300) v = neg ? v / 10 : v * 10;
  }
  if (v > 1e30) v = 1e30;
  *out = sign * v;
  *ps = s;
  return 1;
}

/* rel is what 100% means */
static double length(const char *s, double rel, double em, double def) {
  double v;
  if (!s || !num(&s, &v)) return def;
  if (*s == '%') return v * rel / 100;
  static const struct {
    char u[3];
    double k;
  } units[] = {{"px", 1}, {"pt", 1}, {"pc", 12}, {"in", 72},
               {"cm", 72 / 2.54}, {"mm", 72 / 25.4}};
  if (!strncasecmp(s, "em", 2)) return v * em;
  if (!strncasecmp(s, "ex", 2)) return v * em / 2;
  for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++)
    if (!strncasecmp(s, units[i].u, 2)) return v * units[i].k;
  return v;
}

static double get_len(const node_t *n, const char *k, double rel, double em,
                      double def) {
  return length(attr(n, k), rel, em, def);
}

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static double ratio(const char *s, double def) {
  double v;
  if (!s || !num(&s, &v)) return def;
  return clamp01(*s == '%' ? v / 100 : v);
}

typedef struct {
  char name[21];
  uint32_t rgb;
} color_name;

static const color_name color_names[] = {
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc},
    {"bisque", 0xffe4c4}, {"black", 0x000000}, {"blanchedalmond", 0xffebcd},
    {"blue", 0x0000ff}, {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
    {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00},
    {"chocolate", 0xd2691e}, {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed},
    {"cornsilk", 0xfff8dc}, {"crimson", 0xdc143c}, {"cyan", 0x00ffff},
    {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkgrey", 0xa9a9a9},
    {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00},
    {"darkorchid", 0x9932cc}, {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a},
    {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f},
    {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3},
    {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969},
    {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222},
    {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22},
    {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff},
    {"gold", 0xffd700}, {"goldenrod", 0xdaa520}, {"gray", 0x808080},
    {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"grey", 0x808080},
    {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c},
    {"indigo", 0x4b0082}, {"ivory", 0xfffff0}, {"khaki", 0xf0e68c},
    {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5},
    {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd},
    {"lightblue", 0xadd8e6}, {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3},
    {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3}, {"lightpink", 0xffb6c1},
    {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899},
    {"lightslategrey", 0x778899}, {"lightsteelblue", 0xb0c4de},
    {"lightyellow", 0xffffe0}, {"lime", 0x00ff00}, {"limegreen", 0x32cd32},
    {"linen", 0xfaf0e6}, {"magenta", 0xff00ff}, {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd},
    {"mediumorchid", 0xba55d3}, {"mediumpurple", 0x9370db},
    {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970},
    {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5},
    {"navajowhite", 0xffdead}, {"navy", 0x000080}, {"oldlace", 0xfdf5e6},
    {"olive", 0x808000}, {"olivedrab", 0x6b8e23}, {"orange", 0xffa500},
    {"orangered", 0xff4500}, {"orchid", 0xda70d6}, {"palegoldenrod", 0xeee8aa},
    {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5},
    {"peachpuff", 0xffdab9}, {"peru", 0xcd853f}, {"pink", 0xffc0cb},
    {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6}, {"purple", 0x800080},
    {"rebeccapurple", 0x663399}, {"red", 0xff0000}, {"rosybrown", 0xbc8f8f},
    {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57}, {"seashell", 0xfff5ee},
    {"sienna", 0xa0522d}, {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb},
    {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4},
    {"tan", 0xd2b48c}, {"teal", 0x008080}, {"thistle", 0xd8bfd8},
    {"tomato", 0xff6347}, {"turquoise", 0x40e0d0}, {"violet", 0xee82ee},
    {"wheat", 0xf5deb3}, {"white", 0xffffff}, {"whitesmoke", 0xf5f5f5},
    {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32}};

static int hexv(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  c |= 32;
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static uint8_t u8r(double v) {
  return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5);
}

static double hue_part(double p, double q, double t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  if (t < 1.0 / 6) return p + (q - p) * 6 * t;
  if (t < 0.5) return q;
  if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

static int parse_color(const char *s, uint8_t c[4]) {
  while (is_ws(*s)) s++;
  c[3] = 255;
  if (*s == '#') {
    int v[8], n = 0;
    while (n < 8 && hexv(s[1 + n]) >= 0) v[n] = hexv(s[1 + n]), n++;
    if (n == 3 || n == 4)
      for (int i = 0; i < n; i++) c[i] = (uint8_t)(v[i] * 17);
    else if (n == 6 || n == 8)
      for (int i = 0; i < n / 2; i++)
        c[i] = (uint8_t)(v[2 * i] * 16 + v[2 * i + 1]);
    else
      return 0;
    return 1;
  }
  int hsl = !strncasecmp(s, "hsl", 3);
  if (hsl || !strncasecmp(s, "rgb", 3)) {
    s = strchr(s, '(');
    if (!s) return 0;
    s++;
    double v[4] = {0, 0, 0, 1};
    for (int i = 0; i < 4; i++) {
      s = skip_sep(s);
      if (*s == '/') s++;
      if (!num(&s, &v[i])) {
        if (i < 3) return 0;
        break;
      }
      if (*s == '%') {
        v[i] = i == 3 ? v[i] / 100 : hsl ? v[i] : v[i] * 2.55;
        s++;
      }
      while (*s && *s != ',' && *s != ' ' && *s != ')' && *s != '/') s++;
    }
    c[3] = u8r(clamp01(v[3]) * 255);
    if (hsl) {
      double h = v[0] / 360, sat = clamp01(v[1] / 100), l = clamp01(v[2] / 100);
      if (!(h > -1e6 && h < 1e6)) return 0;
      h -= (double)(int64_t)h;
      if (h < 0) h += 1;
      double q = l < 0.5 ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q;
      for (int i = 0; i < 3; i++)
        c[i] = u8r(255 * hue_part(p, q, h + (1 - i) / 3.0));
    } else {
      for (int i = 0; i < 3; i++) c[i] = u8r(v[i]);
    }
    return 1;
  }
  size_t n = 0;
  while ((s[n] | 32) >= 'a' && (s[n] | 32) <= 'z') n++;
  if (n == 11 && !strncasecmp(s, "transparent", 11)) {
    memset(c, 0, 4);
    return 1;
  }
  for (size_t i = 0; i < sizeof(color_names) / sizeof(color_names[0]); i++)
    if (strlen(color_names[i].name) == n &&
        !strncasecmp(s, color_names[i].name, n)) {
      c[0] = (uint8_t)(color_names[i].rgb >> 16);
      c[1] = (uint8_t)(color_names[i].rgb >> 8);
      c[2] = (uint8_t)color_names[i].rgb;
      return 1;
    }
  return 0;
}

/* ---- matrices: x' = a x + c y + e, y' = b x + d y + f ---- */

typedef struct {
  double a, b, c, d, e, f;
} mat;

static const mat ident = {1, 0, 0, 1, 0, 0};

static mat mul(mat m, mat n) {
  return (mat){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,
               m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
               m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

static int invert(mat m, mat *o) {
  double det = m.a * m.d - m.b * m.c;
  if (det > -1e-12 && det < 1e-12) return 0;
  *o = (mat){m.d / det, -m.b / det, -m.c / det, m.a / det,
             (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det};
  return 1;
}

static double mat_scale(mat m) {
  double d = m.a * m.d - m.b * m.c;
  return pd_sqrt(d < 0 ? -d : d);
}

static mat parse_transform(const char *s) {
  mat m = ident;
  while (s && *s) {
    s = skip_sep(s);
    const char *name = s;
    while (*s && *s != '(') s++;
    if (!*s) break;
    s++;
    double v[6] = {0};
    int n = 0;
    while (n < 6 && num(&s, &v[n])) n++;
    s = strchr(s, ')');
    if (!s) break;
    s++;
    mat t = ident;
    if (!strncmp(name, "matrix", 6)) {
      if (n == 6) t = (mat){v[0], v[1], v[2], v[3], v[4], v[5]};
    } else if (!strncmp(name, "translate", 9)) {
      t.e = v[0];
      t.f = v[1];
    } else if (!strncmp(name, "scale", 5)) {
      t.a = v[0];
      t.d = n > 1 ? v[1] : v[0];
    } else if (!strncmp(name, "rotate", 6)) {
      double r = v[0] * PI / 180, c = pd_cos(r), k = pd_sin(r);
      t = (mat){c, k, -k, c, v[1] - c * v[1] + k * v[2],
                v[2] - k * v[1] - c * v[2]};
    } else if (!strncmp(name, "skewX", 5)) {
      t.c = pd_sin(v[0] * PI / 180) / pd_cos(v[0] * PI / 180);
    } else if (!strncmp(name, "skewY", 5)) {
      t.b = pd_sin(v[0] * PI / 180) / pd_cos(v[0] * PI / 180);
    }
    m = mul(m, t);
  }
  return m;
}

/* ---- style ---- */

typedef struct {
  int kind; /* 0 none, 1 color, 2 reference */
  uint8_t c[4];
  const node_t *ref;
} paint_t;

typedef struct {
  paint_t fill, stroke;
  double fill_op, stroke_op, sw, miter, dashoff, font;
  double dash[16];
  int ndash, cap, join, evenodd, clip_evenodd, bold, anchor, hidden;
  uint8_t color[4];
  const char *family;
  /* below: not inherited */
  double opacity, stop_op;
  uint8_t stop[4];
  int none;
  const node_t *clip, *mask;
} style_t;

static const node_t *by_id(const doc_t *d, const char *id, size_t n) {
  for (int i = 0; i < d->nids; i++) {
    const char *v = attr(d->ids[i], "id");
    if (strlen(v) == n && !memcmp(v, id, n)) return d->ids[i];
  }
  return NULL;
}

/* url(#id), with optional quotes */
static const node_t *url_ref(const doc_t *d, const char *s) {
  s = strchr(s, '#');
  if (!s) return NULL;
  size_t n = strcspn(++s, "'\") ");
  return by_id(d, s, n);
}

static void set_paint(const doc_t *d, const char *v, const style_t *st,
                      paint_t *p) {
  while (is_ws(*v)) v++;
  if (!strncmp(v, "none", 4)) {
    p->kind = 0;
  } else if (!strncasecmp(v, "currentcolor", 12)) {
    p->kind = 1;
    memcpy(p->c, st->color, 4);
  } else if (!strncmp(v, "url(", 4)) {
    const node_t *r = url_ref(d, v);
    if (r && (is_tag(r, "linearGradient") || is_tag(r, "radialGradient"))) {
      p->kind = 2;
      p->ref = r;
      return;
    }
    const char *alt = strchr(v, ')');
    p->kind = 0;
    if (alt && parse_color(alt + 1, p->c)) p->kind = 1;
  } else if (parse_color(v, p->c)) {
    p->kind = 1;
  }
}

static int key_is(const char *k, size_t n, const char *name) {
  return strlen(name) == n && !memcmp(k, name, n);
}

static void set_prop(const doc_t *d, style_t *s, const char *k, size_t n,
                     const char *v) {
  while (is_ws(*v)) v++;
  if (!strncmp(v, "inherit", 7)) return;
#define K(x) key_is(k, n, x)
  if (K("fill")) set_paint(d, v, s, &s->fill);
  else if (K("stroke")) set_paint(d, v, s, &s->stroke);
  else if (K("fill-opacity")) s->fill_op = ratio(v, s->fill_op);
  else if (K("stroke-opacity")) s->stroke_op = ratio(v, s->stroke_op);
  else if (K("opacity")) s->opacity = ratio(v, s->opacity);
  else if (K("stroke-width")) s->sw = length(v, 100, s->font, s->sw);
  else if (K("stroke-miterlimit")) s->miter = length(v, 1, 1, s->miter);
  else if (K("stroke-dashoffset")) s->dashoff = length(v, 100, s->font, 0);
  else if (K("stroke-linecap"))
    s->cap = !strncmp(v, "round", 5) ? 1 : !strncmp(v, "square", 6) ? 2 : 0;
  else if (K("stroke-linejoin"))
    s->join = !strncmp(v, "round", 5) ? 1 : !strncmp(v, "bevel", 5) ? 2 : 0;
  else if (K("stroke-dasharray")) {
    double sum = 0;
    s->ndash = 0;
    while (s->ndash < 8 && num(&v, &s->dash[s->ndash])) {
      if (s->dash[s->ndash] < 0) {
        s->ndash = 0;
        return;
      }
      sum += s->dash[s->ndash++];
      while (*v && !is_ws(*v) && *v != ',') v++;
    }
    if (!(sum > 0)) s->ndash = 0;
    if (s->ndash & 1) {
      memcpy(s->dash + s->ndash, s->dash, (size_t)s->ndash * sizeof(double));
      s->ndash *= 2;
    }
  } else if (K("fill-rule")) s->evenodd = !strncmp(v, "evenodd", 7);
  else if (K("clip-rule")) s->clip_evenodd = !strncmp(v, "evenodd", 7);
  else if (K("color")) parse_color(v, s->color);
  else if (K("font-size")) {
    double f = length(v, s->font, s->font, s->font);
    if (f > 0 && f < 1e5) s->font = f;
  } else if (K("font-family")) s->family = v;
  else if (K("font-weight")) {
    double w;
    const char *t = v;
    s->bold = num(&t, &w) ? w >= 600 : !strncmp(v, "bold", 4);
  } else if (K("text-anchor"))
    s->anchor = !strncmp(v, "middle", 6) ? 1 : !strncmp(v, "end", 3) ? 2 : 0;
  else if (K("visibility")) s->hidden = strncmp(v, "visible", 7) != 0;
  else if (K("display")) s->none = !strncmp(v, "none", 4);
  else if (K("stop-opacity")) s->stop_op = ratio(v, s->stop_op);
  else if (K("stop-color")) {
    if (!strncasecmp(v, "currentcolor", 12)) memcpy(s->stop, s->color, 4);
    else parse_color(v, s->stop);
  } else if (K("clip-path")) {
    const node_t *r = url_ref(d, v);
    s->clip = r && is_tag(r, "clipPath") ? r : NULL;
  } else if (K("mask")) {
    const node_t *r = url_ref(d, v);
    s->mask = r && is_tag(r, "mask") ? r : NULL;
  }
#undef K
}

/* "a: b; c: d" up to the end of the string or a closing brace */
static void set_decls(const doc_t *d, style_t *s, const char *p) {
  while (*p && *p != '}') {
    while (is_ws(*p) || *p == ';') p++;
    const char *k = p;
    while (*p && *p != ':' && *p != ';' && *p != '}') p++;
    if (*p != ':') continue;
    size_t n = (size_t)(p - k);
    while (n && is_ws(k[n - 1])) n--;
    p++;
    set_prop(d, s, k, n, p);
    while (*p && *p != ';' && *p != '}') p++;
  }
}

static int has_class(const node_t *n, const char *c, size_t len) {
  const char *v = attr(n, "class");
  while (v && *v) {
    while (is_ws(*v)) v++;
    size_t k = strcspn(v, " \t\r\n");
    if (k == len && !memcmp(v, c, k)) return 1;
    v += k;
  }
  return 0;
}

/* one compound selector such as path.a#b */
static int matches(const node_t *n, const char *s) {
  if (*s == '*') s++;
  while (*s) {
    char t = *s == '.' || *s == '#' ? *s++ : 0;
    size_t len = strcspn(s, ".#");
    if (!t) {
      if (strlen(n->tag) != len || memcmp(n->tag, s, len)) return 0;
    } else if (t == '.') {
      if (!has_class(n, s, len)) return 0;
    } else {
      const char *id = attr(n, "id");
      if (!id || strlen(id) != len || memcmp(id, s, len)) return 0;
    }
    s += len;
  }
  return 1;
}

static void parse_css(doc_t *d, char *p) {
  for (char *c = p; (c = strstr(c, "/*"));) {
    char *e = strstr(c + 2, "*/");
    size_t n = e ? (size_t)(e + 2 - c) : strlen(c);
    memset(c, ' ', n);
    c += n;
  }
  while (*p) {
    while (is_ws(*p)) p++;
    char *sel = p, *body = strchr(p, '{');
    if (!body) return;
    char *end = strchr(body, '}');
    if (!end) return;
    *body++ = 0;
    p = end + 1;
    if (*sel == '@') continue;
    while (sel) {
      char *next = strchr(sel, ',');
      if (next) *next++ = 0;
      while (is_ws(*sel)) sel++;
      size_t n = strlen(sel);
      while (n && is_ws(sel[n - 1])) sel[--n] = 0;
      if (n && !strpbrk(sel, " \t\r\n>+~:[") && d->nrules < 4096) {
        rule_t *r = (rule_t *)realloc(d->rules, (size_t)(d->nrules + 1) *
                                                    sizeof(rule_t));
        if (!r) {
          d->err = PD_ERR_NOMEM;
          return;
        }
        int spec = strchr(sel, '#') ? 2 : strchr(sel, '.') ? 1 : 0;
        d->rules = r;
        r[d->nrules++] = (rule_t){sel, body, spec};
      }
      sel = next;
    }
  }
}

static void style_reset(style_t *s) {
  s->opacity = s->stop_op = 1;
  memset(s->stop, 0, 3);
  s->stop[3] = 255;
  s->none = 0;
  s->clip = s->mask = NULL;
}

static void style_default(style_t *s) {
  memset(s, 0, sizeof(*s));
  s->fill.kind = 1;
  s->fill.c[3] = s->color[3] = 255;
  s->fill_op = s->stroke_op = s->sw = 1;
  s->miter = 4;
  s->font = 16;
  style_reset(s);
}

static style_t style_of(const doc_t *d, const node_t *n, const style_t *up) {
  style_t s = *up;
  style_reset(&s);
  /* color and font-size first: other values refer to them */
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < n->nattr; i++) {
      const char *k = n->attr[i].k;
      int early = !strcmp(k, "color") || !strcmp(k, "font-size");
      if (early != !pass || !strcmp(k, "style")) continue;
      set_prop(d, &s, k, strlen(k), n->attr[i].v);
    }
  for (int spec = 0; spec < 3; spec++)
    for (int i = 0; i < d->nrules; i++)
      if (d->rules[i].spec == spec && matches(n, d->rules[i].sel))
        set_decls(d, &s, d->rules[i].body);
  const char *v = attr(n, "style");
  if (v) set_decls(d, &s, v);
  return s;
}

/* ---- geometry ---- */

typedef struct {
  double x, y;
} pt;

typedef struct {
  pt *p;
  size_t n, cap;
  size_t *sub; /* start of each subpath */
  uint8_t *closed;
  size_t ns, caps;
  double tol; /* user units per device pixel */
  int err;
} poly;

static void poly_free(poly *g) {
  free(g->p);
  free(g->sub);
  free(g->closed);
}

static void poly_pt(poly *g, double x, double y) {
  if (g->err) return;
  if (!(x > -1e9 && x < 1e9 && y > -1e9 && y < 1e9)) {
    g->err = PD_ERR_LIMIT;
    return;
  }
  if (g->n == g->cap) {
    size_t c = g->cap ? g->cap * 2 : 64;
    pt *p = c > (1u << 23) ? NULL : (pt *)realloc(g->p, c * sizeof(pt));
    if (!p) {
      g->err = PD_ERR_LIMIT;
      return;
    }
    g->p = p;
    g->cap = c;
  }
  g->p[g->n++] = (pt){x, y};
}

static void poly_move(poly *g, double x, double y) {
  if (g->err) return;
  if (g->ns == g->caps) {
    size_t c = g->caps ? g->caps * 2 : 16;
    size_t *s = (size_t *)realloc(g->sub, (c + 1) * sizeof(size_t));
    if (s) g->sub = s;
    uint8_t *k = s ? (uint8_t *)realloc(g->closed, c) : NULL;
    if (!k) {
      g->err = PD_ERR_NOMEM;
      return;
    }
    g->closed = k;
    g->caps = c;
  }
  g->sub[g->ns] = g->n;
  g->closed[g->ns++] = 0;
  poly_pt(g, x, y);
}

static pt poly_end(const poly *g) { return g->n ? g->p[g->n - 1] : (pt){0, 0}; }

static void poly_close(poly *g) {
  if (!g->err && g->ns) g->closed[g->ns - 1] = 1;
}

static void poly_cubic(poly *g, pt a, pt b, pt c) {
  if (g->err) return;
  pt o = poly_end(g);
  double ux = o.x - 2 * a.x + b.x, uy = o.y - 2 * a.y + b.y;
  double vx = a.x - 2 * b.x + c.x, vy = a.y - 2 * b.y + c.y;
  double m = ux * ux + uy * uy, k = vx * vx + vy * vy;
  double q = pd_sqrt(pd_sqrt(m > k ? m : k) * 7.5 / g->tol) + 1;
  int n = q > 256 ? 256 : (int)q;
  for (int i = 1; i <= n; i++) {
    double t = (double)i / n, u = 1 - t;
    double w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t;
    double w3 = t * t * t;
    poly_pt(g, w0 * o.x + w1 * a.x + w2 * b.x + w3 * c.x,
            w0 * o.y + w1 * a.y + w2 * b.y + w3 * c.y);
  }
}

static void poly_quad(poly *g, pt a, pt b) {
  pt o = poly_end(g);
  pt c1 = {o.x + 2 * (a.x - o.x) / 3, o.y + 2 * (a.y - o.y) / 3};
  pt c2 = {b.x + 2 * (a.x - b.x) / 3, b.y + 2 * (a.y - b.y) / 3};
  poly_cubic(g, c1, c2, b);
}

/* sweep around a centre from angle t0 by dt, axes rx ry turned by phi */
static void poly_sweep(poly *g, double cx, double cy, double rx, double ry,
                       double phi, double t0, double dt) {
  double r = rx > ry ? rx : ry, a = dt < 0 ? -dt : dt;
  double q = a * pd_sqrt(r / g->tol) * 1.2 + 2;
  int n = q > 512 ? 512 : (int)q;
  double cp = pd_cos(phi), sp = pd_sin(phi);
  for (int i = 1; i <= n; i++) {
    double t = t0 + dt * i / n, x = rx * pd_cos(t), y = ry * pd_sin(t);
    poly_pt(g, cx + cp * x - sp * y, cy + sp * x + cp * y);
  }
}

static void poly_arc(poly *g, double rx, double ry, double deg, int large,
                     int sweep, pt b) {
  pt a = poly_end(g);
  rx = rx < 0 ? -rx : rx;
  ry = ry < 0 ? -ry : ry;
  if (a.x == b.x && a.y == b.y) return;
  if (rx < 1e-9 || ry < 1e-9) {
    poly_pt(g, b.x, b.y);
    return;
  }
  double phi = deg * PI / 180, cp = pd_cos(phi), sp = pd_sin(phi);
  double dx = (a.x - b.x) / 2, dy = (a.y - b.y) / 2;
  double x = cp * dx + sp * dy, y = -sp * dx + cp * dy;
  double l = x * x / (rx * rx) + y * y / (ry * ry);
  if (l > 1) {
    rx *= pd_sqrt(l);
    ry *= pd_sqrt(l);
  }
  double k = rx * rx * y * y + ry * ry * x * x;
  double s = pd_sqrt((rx * rx * ry * ry - k) / k);
  if (large == sweep) s = -s;
  double cx = s * rx * y / ry, cy = -s * ry * x / rx;
  double t0 = pd_atan2((y - cy) / ry, (x - cx) / rx);
  double t1 = pd_atan2((-y - cy) / ry, (-x - cx) / rx), dt = t1 - t0;
  if (sweep && dt < 0) dt += 2 * PI;
  if (!sweep && dt > 0) dt -= 2 * PI;
  poly_sweep(g, cp * cx - sp * cy + (a.x + b.x) / 2,
             sp * cx + cp * cy + (a.y + b.y) / 2, rx, ry, phi, t0, dt);
  if (!g->err) g->p[g->n - 1] = b;
}

static int flag(const char **ps, double *v) {
  const char *s = skip_sep(*ps);
  if (*s != '0' && *s != '1') return 0;
  *v = *s - '0';
  *ps = s + 1;
  return 1;
}

static void parse_path(poly *g, const char *s) {
  static const char cmds[] = "MLHVCSQTAZ";
  static const uint8_t argc[] = {2, 2, 1, 1, 6, 4, 4, 2, 7, 0};
  char c = 0, prev = 0;
  pt cur = {0, 0}, start = {0, 0}, ctl = {0, 0};
  while (*(s = skip_sep(s)) && !g->err) {
    if ((*s | 32) >= 'a' && (*s | 32) <= 'z') {
      c = *s++;
    } else if (!c || (c | 32) == 'z') {
      return;
    } else if ((c | 32) == 'm') {
      c = (char)(c - 1); /* extra pairs after M or m draw lines */
    }
    char up = (char)(c & ~32);
    const char *w = strchr(cmds, up);
    if (!w || !up) return;
    double v[7];
    for (int i = 0; i < argc[w - cmds]; i++)
      if (!(up == 'A' && (i == 3 || i == 4) ? flag(&s, &v[i]) : num(&s, &v[i])))
        return;
    double ox = c & 32 ? cur.x : 0, oy = c & 32 ? cur.y : 0;
    if (up != 'M' && up != 'Z' && (!g->ns || prev == 'Z'))
      poly_move(g, cur.x, cur.y);
    pt a, b;
    switch (up) {
    case 'M':
      cur = start = (pt){v[0] + ox, v[1] + oy};
      poly_move(g, cur.x, cur.y);
      break;
    case 'L':
      cur = (pt){v[0] + ox, v[1] + oy};
      poly_pt(g, cur.x, cur.y);
      break;
    case 'H':
      cur.x = v[0] + ox;
      poly_pt(g, cur.x, cur.y);
      break;
    case 'V':
      cur.y = v[0] + oy;
      poly_pt(g, cur.x, cur.y);
      break;
    case 'C':
    case 'S':
      a = prev == 'C' || prev == 'S'
              ? (pt){2 * cur.x - ctl.x, 2 * cur.y - ctl.y}
              : cur;
      if (up == 'C') a = (pt){v[0] + ox, v[1] + oy};
      {
        const double *q = up == 'C' ? v + 2 : v;
        ctl = (pt){q[0] + ox, q[1] + oy};
        cur = (pt){q[2] + ox, q[3] + oy};
      }
      poly_cubic(g, a, ctl, cur);
      break;
    case 'Q':
    case 'T':
      if (up == 'Q') a = (pt){v[0] + ox, v[1] + oy};
      else
        a = prev == 'Q' || prev == 'T'
                ? (pt){2 * cur.x - ctl.x, 2 * cur.y - ctl.y}
                : cur;
      b = up == 'Q' ? (pt){v[2] + ox, v[3] + oy} : (pt){v[0] + ox, v[1] + oy};
      ctl = a;
      cur = b;
      poly_quad(g, a, b);
      break;
    case 'A':
      cur = (pt){v[5] + ox, v[6] + oy};
      poly_arc(g, v[0], v[1], v[2], v[3] != 0, v[4] != 0, cur);
      break;
    default:
      poly_close(g);
      cur = start;
    }
    prev = up;
  }
}

typedef struct {
  double w, h; /* viewport for percentages */
} view_t;

static void shape_poly(const node_t *n, view_t vp, double em, poly *g) {
  double diag = pd_sqrt((vp.w * vp.w + vp.h * vp.h) / 2);
#define X(k) get_len(n, k, vp.w, em, 0)
#define Y(k) get_len(n, k, vp.h, em, 0)
  if (is_tag(n, "path")) {
    const char *d = attr(n, "d");
    if (d) parse_path(g, d);
  } else if (is_tag(n, "rect")) {
    double x = X("x"), y = Y("y"), w = X("width"), h = Y("height");
    double rx = get_len(n, "rx", vp.w, em, -1);
    double ry = get_len(n, "ry", vp.h, em, -1);
    if (!(w > 0) || !(h > 0)) return;
    if (rx < 0) rx = ry < 0 ? 0 : ry;
    if (ry < 0) ry = rx;
    if (rx > w / 2) rx = w / 2;
    if (ry > h / 2) ry = h / 2;
    if (rx <= 0 || ry <= 0) {
      poly_move(g, x, y);
      poly_pt(g, x + w, y);
      poly_pt(g, x + w, y + h);
      poly_pt(g, x, y + h);
    } else {
      poly_move(g, x + rx, y);
      poly_pt(g, x + w - rx, y);
      poly_sweep(g, x + w - rx, y + ry, rx, ry, 0, -PI / 2, PI / 2);
      poly_pt(g, x + w, y + h - ry);
      poly_sweep(g, x + w - rx, y + h - ry, rx, ry, 0, 0, PI / 2);
      poly_pt(g, x + rx, y + h);
      poly_sweep(g, x + rx, y + h - ry, rx, ry, 0, PI / 2, PI / 2);
      poly_pt(g, x, y + ry);
      poly_sweep(g, x + rx, y + ry, rx, ry, 0, PI, PI / 2);
    }
    poly_close(g);
  } else if (is_tag(n, "circle") || is_tag(n, "ellipse")) {
    double rx = get_len(n, "rx", vp.w, em, 0), ry = Y("ry");
    if (n->tag[0] == 'c') rx = ry = get_len(n, "r", diag, em, 0);
    if (!(rx > 0) || !(ry > 0)) return;
    double cx = X("cx"), cy = Y("cy");
    poly_move(g, cx + rx, cy);
    poly_sweep(g, cx, cy, rx, ry, 0, 0, 2 * PI);
    poly_close(g);
  } else if (is_tag(n, "line")) {
    poly_move(g, X("x1"), Y("y1"));
    poly_pt(g, X("x2"), Y("y2"));
  } else if (is_tag(n, "polyline") || is_tag(n, "polygon")) {
    const char *s = attr(n, "points");
    double x, y;
    int first = 1;
    while (s && num(&s, &x) && num(&s, &y)) {
      if (first) poly_move(g, x, y);
      else poly_pt(g, x, y);
      first = 0;
    }
    if (n->tag[4] == 'g') poly_close(g);
  }
#undef X
#undef Y
}

static void add_poly(pd_path *o, mat m, const pt *p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    double x = m.a * p[i].x + m.c * p[i].y + m.e;
    double y = m.b * p[i].x + m.d * p[i].y + m.f;
    if (i) pd_path_line(o, x, y);
    else pd_path_move(o, x, y);
  }
  pd_path_close(o);
}

/* convex pieces all wound one way, so nonzero filling gives their union */
static void add_piece(pd_path *o, mat m, pt *p, size_t n) {
  double a = 0;
  for (size_t i = 0; i < n; i++) {
    pt q = p[(i + 1) % n];
    a += p[i].x * q.y - q.x * p[i].y;
  }
  if (a < 0)
    for (size_t i = 0; i < n / 2; i++) {
      pt t = p[i];
      p[i] = p[n - 1 - i];
      p[n - 1 - i] = t;
    }
  add_poly(o, m, p, n);
}

static void add_dot(pd_path *o, mat m, pt c, double r, double tol) {
  pt p[64];
  double q = 6.5 * pd_sqrt(r / tol) + 8;
  int n = q > 64 ? 64 : (int)q;
  for (int i = 0; i < n; i++) {
    double t = 2 * PI * i / n;
    p[i] = (pt){c.x + r * pd_cos(t), c.y + r * pd_sin(t)};
  }
  add_piece(o, m, p, (size_t)n);
}

static int unit(pt a, pt b, pt *d) {
  double x = b.x - a.x, y = b.y - a.y, l = pd_sqrt(x * x + y * y);
  if (l < 1e-9) return 0;
  *d = (pt){x / l, y / l};
  return 1;
}

static void add_join(pd_path *o, mat m, const style_t *s, pt c, pt d0, pt d1,
                     double r, double tol) {
  double cr = d0.x * d1.y - d0.y * d1.x, dt = d0.x * d1.x + d0.y * d1.y;
  if (cr > -1e-6 && cr < 1e-6 && dt > 0) return;
  if (s->join == 1) {
    add_dot(o, m, c, r, tol);
    return;
  }
  double k = cr > 0 ? -r : r;
  pt a = {c.x - d0.y * k, c.y + d0.x * k}, b = {c.x - d1.y * k, c.y + d1.x * k};
  pt p[4] = {c, a, b, b};
  size_t n = 3;
  /* miter length over width is 1 / sin(half the angle between segments) */
  double half = pd_sqrt((1 + dt) / 2);
  if (s->join == 0 && half > 1e-6 && 1 / half <= s->miter) {
    double t = r * pd_sqrt((1 - dt) / (1 + dt));
    p[2] = (pt){a.x + d0.x * t, a.y + d0.y * t};
    n = 4;
  }
  add_piece(o, m, p, n);
}

static void stroke_run(pd_path *o, mat m, const style_t *s, const pt *p,
                       size_t n, int closed, double tol) {
  double r = s->sw / 2;
  pt first = {0, 0}, last = {0, 0}, d, a0 = p[0], end = p[0];
  int have = 0;
  size_t total = closed ? n + 1 : n;
  for (size_t i = 1; i < total; i++) {
    pt b = p[i % n];
    if (!unit(end, b, &d)) continue;
    pt a = end;
    if (have) add_join(o, m, s, a, last, d, r, tol);
    else first = d;
    pt q0 = a, q1 = b;
    if (s->cap == 2 && !closed) {
      if (!have) q0 = (pt){a.x - d.x * r, a.y - d.y * r};
      if (i == n - 1) q1 = (pt){b.x + d.x * r, b.y + d.y * r};
    }
    pt q[4] = {{q0.x - d.y * r, q0.y + d.x * r},
               {q1.x - d.y * r, q1.y + d.x * r},
               {q1.x + d.y * r, q1.y - d.x * r},
               {q0.x + d.y * r, q0.y - d.x * r}};
    add_piece(o, m, q, 4);
    last = d;
    end = b;
    have = 1;
  }
  if (!have) {
    if (s->cap == 1) add_dot(o, m, a0, r, tol);
    if (s->cap == 2) {
      pt q[4] = {{a0.x - r, a0.y - r}, {a0.x + r, a0.y - r},
                 {a0.x + r, a0.y + r}, {a0.x - r, a0.y + r}};
      add_piece(o, m, q, 4);
    }
    return;
  }
  if (closed) {
    add_join(o, m, s, end, last, first, r, tol);
  } else if (s->cap == 1) {
    add_dot(o, m, a0, r, tol);
    add_dot(o, m, end, r, tol);
  }
}

static int dash_run(pd_path *o, mat m, const style_t *s, const pt *p, size_t n,
                    int closed, double tol) {
  double sum = 0, off = s->dashoff;
  for (int i = 0; i < s->ndash; i++) sum += s->dash[i];
  if (sum < tol / 4) {
    stroke_run(o, m, s, p, n, closed, tol);
    return PD_OK;
  }
  off -= sum * (double)(int64_t)(off / sum);
  if (off < 0) off += sum;
  int k = 0;
  while (off >= s->dash[k] && off > 0) {
    off -= s->dash[k];
    k = (k + 1) % s->ndash;
  }
  double left = s->dash[k] - off;
  pt *run = (pt *)malloc((n + 3) * sizeof(pt));
  if (!run) return PD_ERR_NOMEM;
  size_t rn = 0, total = closed ? n + 1 : n;
  int pieces = 0;
  if (!(k & 1)) run[rn++] = p[0];
  for (size_t i = 1; i < total && pieces < 100000; i++) {
    pt a = p[i - 1], b = p[i % n], d;
    if (!unit(a, b, &d)) continue;
    double len = (b.x - a.x) * d.x + (b.y - a.y) * d.y, at = 0;
    while (len - at > left && pieces++ < 100000) {
      at += left;
      pt q = {a.x + d.x * at, a.y + d.y * at};
      if (!(k & 1)) {
        run[rn++] = q;
        stroke_run(o, m, s, run, rn, 0, tol);
        rn = 0;
      } else {
        run[0] = q;
        rn = 1;
      }
      k = (k + 1) % s->ndash;
      left = s->dash[k];
    }
    left -= len - at;
    if (!(k & 1)) run[rn++] = b;
  }
  if (rn > 1) stroke_run(o, m, s, run, rn, 0, tol);
  free(run);
  return PD_OK;
}

/* ---- painting ---- */

typedef struct {
  uint8_t *px; /* premultiplied rgba */
  int w, h;
} layer_t;

typedef struct {
  uint8_t lut[256][4]; /* premultiplied */
  mat inv;
  int radial, spread;
  double x1, y1, dx, dy, len2; /* linear */
  double cx, cy, r, fx, fy;
} grad_t;

typedef struct {
  layer_t *l;
  uint8_t c[4]; /* premultiplied solid */
  const grad_t *g;
} fill_t;

PD_INLINE void blend(uint8_t *d, const uint8_t *s, uint32_t cov) {
  uint32_t a = pd_div255(s[3] * cov), ia = 255 - a;
  for (int k = 0; k < 4; k++)
    d[k] = (uint8_t)(pd_div255(s[k] * cov) + pd_div255(d[k] * ia));
}

static const uint8_t *grad_at(const grad_t *g, double x, double y) {
  double ux = g->inv.a * x + g->inv.c * y + g->inv.e;
  double uy = g->inv.b * x + g->inv.d * y + g->inv.f, t;
  if (!g->radial) {
    t = ((ux - g->x1) * g->dx + (uy - g->y1) * g->dy) / g->len2;
  } else {
    /* largest t where the point lies on circle(f + t (c - f), t r) */
    double px = ux - g->fx, py = uy - g->fy;
    double cx = g->cx - g->fx, cy = g->cy - g->fy;
    double a = g->r * g->r - cx * cx - cy * cy, b = px * cx + py * cy;
    t = (pd_sqrt(b * b + a * (px * px + py * py)) - b) / a;
  }
  if (!(t > -1e9 && t < 1e9)) t = t > 0 ? 1 : 0;
  if (g->spread) {
    double f = t - (double)(int64_t)t;
    if (f < 0) f += 1;
    if (g->spread == 1 && ((int64_t)(t - f + (t < 0 ? -0.5 : 0.5)) & 1))
      f = 1 - f;
    t = f;
  }
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  return g->lut[(int)(t * 255 + 0.5)];
}

static void paint_span(void *ctx, int y, int x, int len, const uint8_t *cov) {
  const fill_t *f = (const fill_t *)ctx;
  uint8_t *d = f->l->px + ((size_t)y * (size_t)f->l->w + (size_t)x) * 4;
  for (int i = 0; i < len; i++, d += 4) {
    if (!cov[i]) continue;
    blend(d, f->g ? grad_at(f->g, x + i + 0.5, y + 0.5) : f->c, cov[i]);
  }
}

static const char *grad_attr(const doc_t *d, const node_t *n, const char *k) {
  for (int hop = 0; n && hop < 8; hop++) {
    const char *v = attr(n, k);
    if (v) return v;
    const char *h = attr(n, "href");
    n = h ? url_ref(d, h) : NULL;
  }
  return NULL;
}

static const node_t *grad_stops(const doc_t *d, const node_t *n) {
  for (int hop = 0; n && hop < 8; hop++) {
    for (const node_t *c = n->child; c; c = c->next)
      if (is_tag(c, "stop")) return n;
    const char *h = attr(n, "href");
    n = h ? url_ref(d, h) : NULL;
  }
  return NULL;
}

typedef struct {
  double x0, y0, x1, y1;
} box;

/* returns 0 when nothing should be painted, 2 when a flat color is enough */
static int grad_make(const doc_t *d, const node_t *n, box bb, view_t vp, mat m,
                     double op, const style_t *up, grad_t *g, uint8_t flat[4]) {
  const node_t *src = grad_stops(d, n);
  if (!src) return 0;
  double pos[64];
  uint8_t col[64][4];
  int ns = 0;
  for (const node_t *c = src->child; c && ns < 64; c = c->next) {
    if (!is_tag(c, "stop")) continue;
    style_t s = style_of(d, c, up);
    pos[ns] = ratio(attr(c, "offset"), 0);
    if (ns && pos[ns] < pos[ns - 1]) pos[ns] = pos[ns - 1];
    memcpy(col[ns], s.stop, 3);
    col[ns++][3] = u8r(s.stop[3] * s.stop_op * op);
  }
  const uint8_t *end = col[ns - 1];
  for (int k = 0; k < 4; k++)
    flat[k] = k < 3 ? u8r(end[k] * end[3] / 255.0) : end[3];
  if (ns == 1) return 2;
  memset(g, 0, sizeof(*g));
  int at = 0;
  for (int i = 0; i < 256; i++) {
    double t = i / 255.0;
    while (at < ns - 2 && t > pos[at + 1]) at++;
    double w = pos[at + 1] - pos[at];
    w = w > 0 ? clamp01((t - pos[at]) / w) : t >= pos[at + 1];
    double v[4];
    for (int k = 0; k < 4; k++)
      v[k] = col[at][k] + (col[at + 1][k] - col[at][k]) * w;
    for (int k = 0; k < 4; k++)
      g->lut[i][k] = u8r(k < 3 ? v[k] * v[3] / 255 : v[3]);
  }
  const char *u = grad_attr(d, n, "gradientUnits");
  int user = u && !strcmp(u, "userSpaceOnUse");
  double rw = user ? vp.w : 1, rh = user ? vp.h : 1;
  double rd = user ? pd_sqrt((rw * rw + rh * rh) / 2) : 1;
#define G(k, rel, def) length(grad_attr(d, n, k), rel, 16, def)
  if (!user) {
    if (!(bb.x1 > bb.x0) || !(bb.y1 > bb.y0)) return 0;
    m = mul(m, (mat){bb.x1 - bb.x0, 0, 0, bb.y1 - bb.y0, bb.x0, bb.y0});
  }
  m = mul(m, parse_transform(grad_attr(d, n, "gradientTransform")));
  if (!invert(m, &g->inv)) return 0;
  const char *sp = grad_attr(d, n, "spreadMethod");
  if (sp) g->spread = !strcmp(sp, "reflect") ? 1 : !strcmp(sp, "repeat") * 2;
  g->radial = is_tag(n, "radialGradient");
  if (g->radial) {
    g->cx = G("cx", rw, rw / 2);
    g->cy = G("cy", rh, rh / 2);
    g->r = G("r", rd, rd / 2);
    g->fx = G("fx", rw, g->cx);
    g->fy = G("fy", rh, g->cy);
    if (!(g->r > 0)) return 2;
    double fx = g->fx - g->cx, fy = g->fy - g->cy;
    double l = pd_sqrt(fx * fx + fy * fy), lim = g->r * 0.99;
    if (l > lim) {
      g->fx = g->cx + fx * lim / l;
      g->fy = g->cy + fy * lim / l;
    }
  } else {
    g->x1 = G("x1", rw, 0);
    g->y1 = G("y1", rh, 0);
    g->dx = G("x2", rw, rw) - g->x1;
    g->dy = G("y2", rh, 0) - g->y1;
    g->len2 = g->dx * g->dx + g->dy * g->dy;
    if (!(g->len2 > 0)) return 2;
  }
#undef G
  return 1;
}

static void paint(doc_t *d, layer_t *l, const pd_path *path, const paint_t *p,
                  double op, int evenodd, box bb, view_t vp, mat m,
                  const style_t *st) {
  if (d->err || !p->kind || op <= 0) return;
  fill_t f;
  grad_t *g = NULL;
  memset(&f, 0, sizeof(f));
  f.l = l;
  if (p->kind == 1) {
    double a = p->c[3] * op;
    for (int k = 0; k < 3; k++) f.c[k] = u8r(p->c[k] * a / 255);
    f.c[3] = u8r(a);
  } else {
    g = (grad_t *)malloc(sizeof(grad_t));
    if (!g) {
      d->err = PD_ERR_NOMEM;
      return;
    }
    int r = grad_make(d, p->ref, bb, vp, m, op, st, g, f.c);
    if (r == 1) f.g = g;
    if (!r) {
      free(g);
      return;
    }
  }
  int e = pd_path_fill(path, l->w, l->h, evenodd, paint_span, &f);
  if (e) d->err = e;
  free(g);
}

static void spend(doc_t *d, double px) {
  d->budget -= px;
  if (d->budget < 0 && !d->err) d->err = PD_ERR_LIMIT;
}

/* ---- embedded images ---- */

static int b64(int c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  return c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
}

static int data_uri(const char *s, pd_buf *o) {
  if (strncmp(s, "data:", 5)) return PD_ERR_UNSUPPORTED;
  const char *c = strchr(s, ',');
  if (!c || c - s < 7 || strncmp(c - 7, ";base64", 7))
    return PD_ERR_UNSUPPORTED;
  size_t n = strlen(++c);
  if (pd_buf_grow(o, n / 4 * 3 + 4)) return PD_ERR_NOMEM;
  uint32_t v = 0;
  int k = 0;
  for (; *c && *c != '='; c++) {
    int b = b64(*c);
    if (b < 0) continue;
    v = v << 6 | (uint32_t)b;
    if ((k += 6) >= 8) {
      k -= 8;
      o->p[o->n++] = (uint8_t)(v >> k);
    }
  }
  return PD_OK;
}

/* to a whole pixel count, at least 1 */
static uint32_t round_up1(double v) {
  uint32_t r = v > 0 ? (uint32_t)(v + 0.5) : 0;
  return r ? r : 1;
}

static cached_t *image_of(doc_t *d, const node_t *n, double tw, double th) {
  for (cached_t *c = d->imgs; c; c = c->next)
    if (c->node == n) return c;
  cached_t *c = (cached_t *)dalloc(d, sizeof(cached_t));
  if (!c) return NULL;
  c->node = n;
  c->next = d->imgs;
  d->imgs = c;
  const char *h = attr(n, "href");
  pd_buf b = {0};
  pd_image im;
  memset(&im, 0, sizeof(im));
  pd_info info;
  /* an image that cannot load is left out, as browsers do */
  if (h && !data_uri(h, &b) && !pd_probe(b.p, b.n, &info) &&
      info.format != PD_FMT_SVG && info.format != PD_FMT_TGA &&
      (uint64_t)info.width * info.height <= 1u << 27 &&
      !pd_decode(b.p, b.n, &im)) {
    spend(d, (double)im.width * im.height);
    c->sw = im.width;
    c->sh = im.height;
    uint32_t w = tw < im.width ? round_up1(tw) : im.width;
    uint32_t t = th < im.height ? round_up1(th) : im.height;
    if (w != im.width || t != im.height) {
      pd_window win = {0, 0, im.width, im.height, w, t, 0, 0, w, t};
      pd_image s;
      d->err = pd_resample(&im, &win, PD_KERNEL_LANCZOS3, 0, &s);
      pd_image_free(&im);
      im = s;
    }
    if (!d->err) d->err = pd_image_convert(&im, 4, 8, &c->img);
    if (!d->err) d->err = pd_to_srgb(&c->img, 0, 0);
    for (size_t i = 0; !d->err && i < (size_t)w * t; i++) {
      uint8_t *p = c->img.pixels + i * 4;
      for (int k = 0; k < 3; k++)
        p[k] = (uint8_t)pd_div255(p[k] * (uint32_t)p[3]);
    }
  }
  pd_image_free(&im);
  pd_buf_free(&b);
  return c;
}

/* scale and offset that place a w x h box in the viewport */
static mat fit_view(const char *par, double x, double y, double w, double h,
                    double bx, double by, double bw, double bh) {
  double sx = w / bw, sy = h / bh, ax = 0.5, ay = 0.5;
  if (!par || !strstr(par, "none")) {
    int slice = par && strstr(par, "slice");
    double s = (sx < sy) != slice ? sx : sy;
    if (par && strstr(par, "xMin")) ax = 0;
    if (par && strstr(par, "xMax")) ax = 1;
    if (par && strstr(par, "YMin")) ay = 0;
    if (par && strstr(par, "YMax")) ay = 1;
    sx = sy = s;
  }
  return (mat){sx, 0, 0, sy, x + (w - bw * sx) * ax - bx * sx,
               y + (h - bh * sy) * ay - by * sy};
}

static void draw_image(doc_t *d, layer_t *l, const node_t *n, mat m, view_t vp,
                       double em, double op) {
  double x = get_len(n, "x", vp.w, em, 0), y = get_len(n, "y", vp.h, em, 0);
  double w = get_len(n, "width", vp.w, em, -1);
  double h = get_len(n, "height", vp.h, em, -1);
  double s = mat_scale(m);
  cached_t *c = image_of(d, n, w < 0 ? 1e9 : w * s, h < 0 ? 1e9 : h * s);
  if (!c || !c->img.pixels || d->err) return;
  if (w < 0 && h < 0) w = c->sw, h = c->sh;
  if (w < 0) w = h * c->sw / c->sh;
  if (h < 0) h = w * c->sh / c->sw;
  if (!(w > 0) || !(h > 0)) return;
  int iw = (int)c->img.width, ih = (int)c->img.height;
  mat t = fit_view(attr(n, "preserveAspectRatio"), x, y, w, h, 0, 0, c->sw,
                   c->sh);
  t = mul(mul(m, t), (mat){(double)c->sw / iw, 0, 0, (double)c->sh / ih, 0, 0});
  mat inv;
  if (!invert(t, &inv)) return;
  double bx0 = 1e9, by0 = 1e9, bx1 = -1e9, by1 = -1e9;
  for (int k = 0; k < 4; k++) {
    double px = k & 1 ? iw : 0, py = k & 2 ? ih : 0;
    double qx = t.a * px + t.c * py + t.e, qy = t.b * px + t.d * py + t.f;
    if (qx < bx0) bx0 = qx;
    if (qx > bx1) bx1 = qx;
    if (qy < by0) by0 = qy;
    if (qy > by1) by1 = qy;
  }
  int x0 = bx0 < 1 ? 0 : (int)bx0 - 1, y0 = by0 < 1 ? 0 : (int)by0 - 1;
  int x1 = bx1 + 2 > l->w ? l->w : (int)(bx1 + 2);
  int y1 = by1 + 2 > l->h ? l->h : (int)(by1 + 2);
  if (x1 <= x0 || y1 <= y0) return;
  spend(d, (double)(x1 - x0) * (y1 - y0));
  uint32_t cov = u8r(op * 255);
  /* a pixel-aligned image copies through without softening */
  int exact = inv.b == 0 && inv.c == 0 && t.a > 0.9999 && t.a < 1.0001 &&
              t.d > 0.9999 && t.d < 1.0001;
  /* enlarged pixels keep a hard outer edge instead of fading out */
  int grow = mat_scale(t) > 1.01;
  for (int py = y0; py < y1; py++) {
    uint8_t *o = l->px + ((size_t)py * (size_t)l->w + (size_t)x0) * 4;
    for (int px = x0; px < x1; px++, o += 4) {
      double u = inv.a * (px + 0.5) + inv.c * (py + 0.5) + inv.e + 0.5;
      double v = inv.b * (px + 0.5) + inv.d * (py + 0.5) + inv.f + 0.5;
      if (exact) {
        u = u > 0 ? (double)(int64_t)(u + 0.5) : 0;
        v = v > 0 ? (double)(int64_t)(v + 0.5) : 0;
      }
      if (grow) {
        if (u < 0.5 || v < 0.5 || u > iw + 0.5 || v > ih + 0.5) continue;
        u = u < 1 ? 1 : u > iw ? iw : u;
        v = v < 1 ? 1 : v > ih ? ih : v;
      }
      if (u < 0 || v < 0 || u >= iw + 1 || v >= ih + 1) continue;
      int iu = (int)u, iv = (int)v;
      uint32_t fu = (uint32_t)((u - iu) * 256), fv = (uint32_t)((v - iv) * 256);
      uint32_t a[4] = {0, 0, 0, 0};
      for (int k = 0; k < 4; k++) {
        int sx = iu - 1 + (k & 1), sy = iv - 1 + (k >> 1);
        if (sx < 0 || sy < 0 || sx >= iw || sy >= ih) continue;
        uint32_t wt = (k & 1 ? fu : 256 - fu) * (k >> 1 ? fv : 256 - fv);
        const uint8_t *q =
            c->img.pixels + ((size_t)sy * (size_t)iw + (size_t)sx) * 4;
        for (int j = 0; j < 4; j++) a[j] += wt * q[j];
      }
      uint8_t q[4];
      for (int j = 0; j < 4; j++) q[j] = (uint8_t)((a[j] + 32768) >> 16);
      if (q[3]) blend(o, q, cov);
    }
  }
}

/* ---- walking the tree ---- */

static void draw(doc_t *d, layer_t *l, const node_t *n, mat m,
                 const style_t *up, view_t vp, int depth);

static int layer_new(doc_t *d, const layer_t *like, layer_t *o) {
  *o = (layer_t){NULL, like->w, like->h};
  spend(d, 0.5 * like->w * like->h);
  if (d->err) return 0;
  o->px = (uint8_t *)calloc((size_t)like->w * (size_t)like->h, 4);
  if (!o->px) d->err = PD_ERR_NOMEM;
  return o->px != NULL;
}

static void draw_children(doc_t *d, layer_t *l, const node_t *n, mat m,
                          const style_t *s, view_t vp, int depth) {
  for (const node_t *c = n->child; c && !d->err; c = c->next)
    if (c->tag) draw(d, l, c, m, s, vp, depth + 1);
}

static box poly_box(const poly *g) {
  box b = {1e30, 1e30, -1e30, -1e30};
  for (size_t i = 0; i < g->n; i++) {
    if (g->p[i].x < b.x0) b.x0 = g->p[i].x;
    if (g->p[i].x > b.x1) b.x1 = g->p[i].x;
    if (g->p[i].y < b.y0) b.y0 = g->p[i].y;
    if (g->p[i].y > b.y1) b.y1 = g->p[i].y;
  }
  return b;
}

static int is_shape(const node_t *n) {
  static const char *const t[] = {"path", "rect",     "circle", "ellipse",
                                  "line", "polyline", "polygon"};
  for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    if (is_tag(n, t[i])) return 1;
  return 0;
}

static void draw_shape(doc_t *d, layer_t *l, const node_t *n, mat m,
                       const style_t *s, view_t vp, double op) {
  poly g;
  memset(&g, 0, sizeof(g));
  double sc = mat_scale(m);
  if (!(sc > 1e-9)) return;
  g.tol = 1 / sc;
  shape_poly(n, vp, s->font, &g);
  if (g.err) d->err = g.err;
  if (!g.err && g.n) {
    g.sub[g.ns] = g.n;
    box bb = poly_box(&g);
    double area = (bb.x1 - bb.x0) * (bb.y1 - bb.y0) * sc * sc;
    double full = (double)l->w * l->h;
    spend(d, 256 + (double)g.n * 16 + (area < full ? area : full) *
                                         (s->fill.kind == 2 ? 3 : 1));
    if (s->fill.kind && !is_tag(n, "line")) {
      pd_path p;
      memset(&p, 0, sizeof(p));
      for (size_t i = 0; i < g.ns; i++)
        add_poly(&p, m, g.p + g.sub[i], g.sub[i + 1] - g.sub[i]);
      paint(d, l, &p, &s->fill, s->fill_op * op, s->evenodd, bb, vp, m, s);
      pd_path_free(&p);
    }
    if (s->stroke.kind && s->sw > 0) {
      pd_path p;
      memset(&p, 0, sizeof(p));
      for (size_t i = 0; i < g.ns; i++) {
        const pt *q = g.p + g.sub[i];
        size_t k = g.sub[i + 1] - g.sub[i];
        if (s->ndash) {
          int e = dash_run(&p, m, s, q, k, g.closed[i], g.tol);
          if (e) d->err = e;
        } else {
          stroke_run(&p, m, s, q, k, g.closed[i], g.tol);
        }
      }
      paint(d, l, &p, &s->stroke, s->stroke_op * op, 0, bb, vp, m, s);
      pd_path_free(&p);
    }
  }
  poly_free(&g);
}

typedef struct {
  char *s;
  size_t n, cap;
} str_t;

/* collapses white space; lead drops it at the start of the line */
static void collect(doc_t *d, const node_t *n, str_t *o, int lead) {
  for (const node_t *c = n->child; c && !d->err; c = c->next) {
    if (c->tag) {
      if (is_tag(c, "tspan") || is_tag(c, "a")) collect(d, c, o, lead);
      continue;
    }
    for (const char *t = c->text; *t; t++) {
      char ch = is_ws(*t) ? ' ' : *t;
      if (ch == ' ' && (o->n ? o->s[o->n - 1] == ' ' : lead)) continue;
      if (o->n + 2 > o->cap) {
        size_t k = o->cap ? o->cap * 2 : 128;
        char *s = (char *)realloc(o->s, k);
        if (!s) {
          d->err = PD_ERR_NOMEM;
          return;
        }
        o->s = s;
        o->cap = k;
      }
      o->s[o->n++] = ch;
      o->s[o->n] = 0;
    }
  }
}

static void draw_run(doc_t *d, layer_t *l, const node_t *n, mat m,
                     const style_t *s, view_t vp, double op, double *x,
                     double *y, int *lead) {
  *x = get_len(n, "x", vp.w, s->font, *x) + get_len(n, "dx", vp.w, s->font, 0);
  *y = get_len(n, "y", vp.h, s->font, *y) + get_len(n, "dy", vp.h, s->font, 0);
  /* tspans that move the pen are drawn on their own */
  int split = 0;
  for (const node_t *c = n->child; c; c = c->next)
    if (is_tag(c, "tspan") && c->nattr) split = 1;
  if (split) {
    for (const node_t *c = n->child; c && !d->err; c = c->next) {
      if (c->tag && !is_tag(c, "tspan")) continue;
      node_t one = {0};
      node_t text = {0};
      const node_t *run = c;
      style_t cs = *s;
      if (c->tag) {
        cs = style_of(d, c, s);
      } else {
        text = *c;
        text.next = NULL;
        one.tag = "tspan";
        one.child = &text;
        run = &one;
      }
      if (!cs.none) 
        draw_run(d, l, run, m, &cs, vp, op * cs.opacity, x, y, lead);
    }
    return;
  }
  str_t t = {0};
  if (attr(n, "x")) *lead = 1;
  collect(d, n, &t, *lead);
  if (!t.n || d->err) {
    free(t.s);
    return;
  }
  *lead = t.s[t.n - 1] == ' ';
  const pd_font *f = pd_font_system(s->family, s->bold, t.s);
  if (!f) {
    d->err = PD_ERR_IO;
    free(t.s);
    return;
  }
  double id[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
  double w = pd_font_text(f, t.s, s->font, 0, 0, id, NULL);
  double px = *x - (s->anchor == 1 ? w / 2 : s->anchor == 2 ? w : 0);
  pd_path p;
  memset(&p, 0, sizeof(p));
  pd_font_text(f, t.s, s->font, px, *y, id, &p);
  spend(d, 256 + (double)p.n * 16);
  box bb = {px, *y - s->font, px + w, *y + s->font * 0.25};
  if (!s->hidden)
    paint(d, l, &p, &s->fill, s->fill_op * op, 0, bb, vp, m, s);
  *x = px + w;
  pd_path_free(&p);
  free(t.s);
}

/* children drawn into a fresh layer, for clips and masks */
static int side_layer(doc_t *d, const layer_t *l, const node_t *n, mat m,
                      const style_t *s, view_t vp, box bb, int clip, int depth,
                      layer_t *o) {
  if (depth > MAX_DEPTH || !layer_new(d, l, o)) return 0;
  const char *u = attr(n, clip ? "clipPathUnits" : "maskContentUnits");
  if (u && !strcmp(u, "objectBoundingBox"))
    m = mul(m, (mat){bb.x1 - bb.x0, 0, 0, bb.y1 - bb.y0, bb.x0, bb.y0});
  if (clip) m = mul(m, parse_transform(attr(n, "transform")));
  style_t base;
  style_default(&base);
  base.font = s->font;
  base = style_of(d, n, &base);
  base.none = 0;
  style_reset(&base);
  if (!clip) {
    draw_children(d, o, n, m, &base, vp, depth);
    return !d->err;
  }
  for (const node_t *c = n->child; c && !d->err; c = c->next) {
    if (!c->tag) continue;
    const node_t *t = c;
    mat k = m;
    if (is_tag(c, "use")) {
      const char *h = attr(c, "href");
      t = h ? url_ref(d, h) : NULL;
      k = mul(k, parse_transform(attr(c, "transform")));
      k = mul(k, (mat){1, 0, 0, 1, get_len(c, "x", vp.w, 16, 0),
                       get_len(c, "y", vp.h, 16, 0)});
    }
    if (!t || !(is_shape(t) || is_tag(t, "text"))) continue;
    style_t cs = style_of(d, t, &base);
    if (cs.none || cs.hidden) continue;
    cs.fill = (paint_t){1, {0, 0, 0, 255}, NULL};
    cs.stroke.kind = 0;
    cs.fill_op = 1;
    cs.evenodd = cs.clip_evenodd;
    k = mul(k, parse_transform(attr(t, "transform")));
    double x = 0, y = 0;
    int lead = 1;
    if (is_shape(t)) draw_shape(d, o, t, k, &cs, vp, 1);
    else draw_run(d, o, t, k, &cs, vp, 1, &x, &y, &lead);
  }
  return !d->err;
}

static box node_box(const node_t *n, const style_t *s, view_t vp) {
  poly g;
  memset(&g, 0, sizeof(g));
  g.tol = 1;
  box b = {0, 0, vp.w, vp.h};
  if (is_shape(n)) shape_poly(n, vp, s->font, &g);
  else
    for (const node_t *c = n->child; c; c = c->next)
      if (c->tag && is_shape(c) && !attr(c, "transform"))
        shape_poly(c, vp, s->font, &g);
  if (!g.err && g.n) b = poly_box(&g);
  poly_free(&g);
  return b;
}

static void merge(layer_t *l, const layer_t *s, const layer_t *clip,
                  const layer_t *mask, double op) {
  size_t n = (size_t)l->w * (size_t)l->h;
  uint32_t o = u8r(op * 255);
  for (size_t i = 0; i < n; i++) {
    const uint8_t *q = s->px + i * 4;
    if (!q[3]) continue;
    uint32_t c = o;
    if (clip) c = pd_div255(c * clip->px[i * 4 + 3]);
    if (mask) {
      /* luminance of the premultiplied colour already includes alpha */
      const uint8_t *k = mask->px + i * 4;
      c = pd_div255(c * ((k[0] * 54u + k[1] * 183u + k[2] * 19u + 128) >> 8));
    }
    if (c) blend(l->px + i * 4, q, c);
  }
}

static mat view_matrix(const node_t *n, double w, double h, view_t *vp) {
  const char *vb = attr(n, "viewBox");
  double v[4];
  int k = 0;
  while (vb && k < 4 && num(&vb, &v[k])) k++;
  vp->w = w;
  vp->h = h;
  if (k < 4 || !(v[2] > 0) || !(v[3] > 0)) return ident;
  vp->w = v[2];
  vp->h = v[3];
  return fit_view(attr(n, "preserveAspectRatio"), 0, 0, w, h, v[0], v[1], v[2],
                  v[3]);
}

static void draw_inner(doc_t *d, layer_t *l, const node_t *n, mat m,
                       const style_t *s, view_t vp, int depth, double op) {
  if (is_shape(n)) {
    if (!s->hidden) draw_shape(d, l, n, m, s, vp, op);
  } else if (is_tag(n, "image")) {
    if (!s->hidden) draw_image(d, l, n, m, vp, s->font, op);
  } else if (is_tag(n, "text")) {
    double x = 0, y = 0;
    int lead = 1;
    draw_run(d, l, n, m, s, vp, op, &x, &y, &lead);
  } else if (is_tag(n, "g") || is_tag(n, "a") || is_tag(n, "switch")) {
    draw_children(d, l, n, m, s, vp, depth);
  } else if (is_tag(n, "svg")) {
    double w = get_len(n, "width", vp.w, s->font, vp.w);
    double h = get_len(n, "height", vp.h, s->font, vp.h);
    view_t in;
    m = mul(m, (mat){1, 0, 0, 1, get_len(n, "x", vp.w, s->font, 0),
                     get_len(n, "y", vp.h, s->font, 0)});
    m = mul(m, view_matrix(n, w, h, &in));
    draw_children(d, l, n, m, s, in, depth);
  } else if (is_tag(n, "use")) {
    const char *h = attr(n, "href");
    const node_t *t = h ? url_ref(d, h) : NULL;
    if (!t) return;
    m = mul(m, (mat){1, 0, 0, 1, get_len(n, "x", vp.w, s->font, 0),
                     get_len(n, "y", vp.h, s->font, 0)});
    if (is_tag(t, "symbol")) {
      double w = get_len(n, "width", vp.w, s->font, vp.w);
      double k = get_len(n, "height", vp.h, s->font, vp.h);
      view_t in;
      style_t ts = style_of(d, t, s);
      m = mul(m, view_matrix(t, w, k, &in));
      draw_children(d, l, t, m, &ts, in, depth);
    } else {
      draw(d, l, t, m, s, vp, depth + 1);
    }
  }
}

static void draw(doc_t *d, layer_t *l, const node_t *n, mat m,
                 const style_t *up, view_t vp, int depth) {
  if (d->err) return;
  spend(d, 64 + d->nrules * 8);
  if (depth > MAX_DEPTH) return;
  style_t s = style_of(d, n, up);
  if (s.none || s.opacity <= 0) return;
  m = mul(m, parse_transform(attr(n, "transform")));
  /* a lone fill, stroke or image can take the opacity itself */
  int simple = is_tag(n, "image") || is_tag(n, "text") ||
               (is_shape(n) && !(s.fill.kind && s.stroke.kind));
  if (!s.clip && !s.mask && (s.opacity >= 1 || simple)) {
    draw_inner(d, l, n, m, &s, vp, depth, s.opacity);
    return;
  }
  layer_t own = {0}, clip = {0}, mask = {0};
  box bb = node_box(n, &s, vp);
  if (layer_new(d, l, &own)) {
    draw_inner(d, &own, n, m, &s, vp, depth, 1);
    int ok = !d->err;
    if (ok && s.clip)
      ok = side_layer(d, l, s.clip, m, &s, vp, bb, 1, depth + 1, &clip);
    if (ok && s.mask)
      ok = side_layer(d, l, s.mask, m, &s, vp, bb, 0, depth + 1, &mask);
    if (ok)
      merge(l, &own, clip.px ? &clip : NULL, mask.px ? &mask : NULL, s.opacity);
  }
  free(own.px);
  free(clip.px);
  free(mask.px);
}

static void index_doc(doc_t *d, node_t *n, int count) {
  for (; n; n = n->next) {
    if (!n->tag) continue;
    if (attr(n, "id")) {
      if (!count) d->ids[d->nids] = n;
      d->nids++;
    }
    if (!count && is_tag(n, "style"))
      for (node_t *c = n->child; c; c = c->next)
        if (c->text) parse_css(d, (char *)(uintptr_t)c->text);
    index_doc(d, n->child, count);
  }
}

static int doc_open(doc_t *d, const uint8_t *p, size_t n) {
  memset(d, 0, sizeof(*d));
  if (n > (64u << 20)) return PD_ERR_LIMIT;
  d->buf = (char *)malloc(n + 1);
  if (!d->buf) return PD_ERR_NOMEM;
  memcpy(d->buf, p, n);
  d->buf[n] = 0;
  d->p = d->buf;
  d->end = d->buf + n;
  if (n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) d->p += 3;
  if (memchr(d->buf, 0, n)) return PD_ERR_UNSUPPORTED;
  int err = parse_xml(d);
  if (err) return err;
  if (!d->root || !is_tag(d->root, "svg")) return PD_ERR_CORRUPT;
  index_doc(d, d->root, 1);
  d->ids = (node_t **)malloc((size_t)(d->nids + 1) * sizeof(node_t *));
  if (!d->ids) return PD_ERR_NOMEM;
  d->nids = 0;
  index_doc(d, d->root, 0);
  return d->err;
}

static int doc_size(const doc_t *d, double *w, double *h) {
  const node_t *r = d->root;
  const char *vb = attr(r, "viewBox"), *aw = attr(r, "width");
  const char *ah = attr(r, "height");
  double v[4], bw = 0, bh = 0;
  int k = 0;
  while (vb && k < 4 && num(&vb, &v[k])) k++;
  if (k == 4 && v[2] > 0 && v[3] > 0) bw = v[2], bh = v[3];
  if (aw && strchr(aw, '%')) aw = NULL;
  if (ah && strchr(ah, '%')) ah = NULL;
  *w = length(aw, 0, 16, 0);
  *h = length(ah, 0, 16, 0);
  if (*w <= 0 && *h <= 0) *w = bw, *h = bh;
  else if (*w <= 0) *w = bh > 0 ? *h * bw / bh : *h;
  else if (*h <= 0) *h = bw > 0 ? *w * bh / bw : *w;
  /* the replaced element size browsers fall back to */
  if (!(*w > 0) || !(*h > 0)) *w = 300, *h = 150;
  return *w > 1e6 || *h > 1e6 ? PD_ERR_LIMIT : PD_OK;
}

int pd_svg_probe(const uint8_t *p, size_t n, pd_info *info) {
  doc_t d;
  double w = 0, h = 0;
  int err = doc_open(&d, p, n);
  if (!err) err = doc_size(&d, &w, &h);
  doc_free(&d);
  if (err) return err;
  info->width = round_up1(w);
  info->height = round_up1(h);
  info->channels = 4;
  info->depth = 8;
  info->has_alpha = 1;
  return PD_OK;
}

int pd_svg_render(const uint8_t *p, size_t n, uint32_t w, uint32_t h,
                  pd_image *out) {
  memset(out, 0, sizeof(*out));
  doc_t d;
  double nw = 0, nh = 0;
  int err = doc_open(&d, p, n);
  if (!err) err = doc_size(&d, &nw, &nh);
  if (!err) {
    if (!w) w = round_up1(nw);
    if (!h) h = round_up1(nh);
    if ((uint64_t)w * h > (1u << 28)) err = PD_ERR_LIMIT;
  }
  if (!err) err = pd_image_alloc(out, w, h, 4, 8);
  if (!err) {
    memset(out->pixels, 0, (size_t)w * h * 4);
    layer_t l = {out->pixels, (int)w, (int)h};
    d.budget = 16.0 * w * h + 4e8;
    style_t s;
    style_default(&s);
    s = style_of(&d, d.root, &s);
    view_t vp;
    mat m = {w / nw, 0, 0, h / nh, 0, 0};
    m = mul(m, view_matrix(d.root, nw, nh, &vp));
    if (!s.none) draw_children(&d, &l, d.root, m, &s, vp, 0);
    err = d.err;
    for (size_t i = 0; !err && i < (size_t)w * h; i++) {
      uint8_t *q = out->pixels + i * 4;
      uint32_t a = q[3];
      if (a && a < 255)
        for (int k = 0; k < 3; k++) {
          uint32_t v = (q[k] * 255u + a / 2) / a;
          q[k] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
  }
  doc_free(&d);
  if (err) pd_image_free(out);
  return err;
}

int pd_svg_decode(const uint8_t *p, size_t n, pd_image *out) {
  return pd_svg_render(p, n, 0, 0, out);
}

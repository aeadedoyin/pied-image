'use strict';

const fs = require('fs');
const path = require('path');

const OP = {
  decode: 0, encode: 1, convert: 2, optimize: 3, decodeAnim: 4, encodeAnim: 5,
  render: 6, text: 7,
};

/* literal paths, so bundlers that trace requires copy the addon along */
const PREBUILT = {
  'darwin-arm64': [() => require('../prebuilds/darwin-arm64/pied.node')],
  'darwin-x64': [() => require('../prebuilds/darwin-x64/pied.node')],
  'linux-arm64': [
    () => require('../prebuilds/linux-arm64/pied.node'),
    () => require('../prebuilds/linux-arm64-musl/pied.node'),
  ],
  'linux-x64': [
    () => require('../prebuilds/linux-x64/pied.node'),
    () => require('../prebuilds/linux-x64-musl/pied.node'),
  ],
};

function load() {
  if (process.env.PIED_NATIVE) return require(process.env.PIED_NATIVE);
  const platform = `${process.platform}-${process.arch}`;
  const tried = [];
  for (const get of [() => require('../build/pied.node'), ...(PREBUILT[platform] || [])]) {
    try {
      return get();
    } catch (e) {
      tried.push(e.message.split('\n')[0]);
    }
  }
  throw new Error(
    `pied: no native addon for ${platform}. Run \`make\` in the package.\n${tried.join('\n')}`
  );
}

const native = load();

const FORMATS = [
  'png', 'jpeg', 'webp', 'avif', 'gif', 'bmp', 'tga', 'pnm', 'qoi', 'tiff',
  'ico', 'icns', 'pied',
];
const DECODE_ONLY = ['heic', 'heif', 'jxl', 'svg'];

const bytes = (b) => {
  if (b instanceof Uint8Array) return b;
  if (b instanceof ArrayBuffer) return new Uint8Array(b);
  throw new TypeError('pied: expected Buffer, Uint8Array or ArrayBuffer');
};

const fmtOf = (f) => {
  if (typeof f !== 'string') throw new TypeError('pied: format must be a string');
  return f.replace(/^\./, '').toLowerCase();
};

const pick = (names, v, what) => {
  const i = names.indexOf(v);
  if (i < 0) throw new TypeError(`pied: unknown ${what} "${v}"`);
  return i;
};

const FITS = ['cover', 'contain', 'fill', 'inside', 'outside'];
const KERNELS = ['lanczos3', 'lanczos2', 'mitchell', 'cubic', 'linear', 'nearest'];
const GRAVITIES = [
  'center', 'north', 'northeast', 'east', 'southeast', 'south', 'southwest',
  'west', 'northwest',
];
const ALPHAS = ['keep', 'add', 'drop'];

const side = (v, what) => {
  if (v === undefined || v === null) return 0;
  if (!Number.isInteger(v) || v < 1)
    throw new RangeError(`pied: ${what} must be a positive integer, got ${v}`);
  return v;
};

const rect = (r, what) => {
  if (!r) return undefined;
  const { x = 0, y = 0 } = r;
  if (![x, y].every((n) => Number.isInteger(n) && n >= 0))
    throw new RangeError(`pied: ${what} needs whole numbers`);
  return { x, y, width: side(r.width, what), height: side(r.height, what) };
};

const rgba = (c, what = 'color') => {
  if (c instanceof Uint8Array && c.length === 4) return c;
  if (typeof c === 'string') {
    const m = /^#([0-9a-f]{3,4}|[0-9a-f]{6}|[0-9a-f]{8})$/i.exec(c);
    if (m) {
      const h = m[1].length < 6 ? m[1].replace(/./g, '$&$&') : m[1];
      return Uint8Array.from([0, 2, 4, 6], (i) => parseInt(h.slice(i, i + 2) || 'ff', 16));
    }
  } else if (c && typeof c === 'object') {
    const { r = 0, g = 0, b = 0, alpha = 1 } = c;
    return Uint8Array.from([r, g, b, Math.round(alpha * 255)]);
  }
  throw new TypeError(`pied: ${what} must be #rrggbb or {r, g, b, alpha}`);
};

const source = (v) => (v && typeof v === 'object' && v.width && v.data ? v : bytes(v));

const overlay = (o) => {
  const { opacity = 1, at } = o;
  if (!(opacity >= 0 && opacity <= 1)) throw new RangeError('pied: opacity must be 0 to 1');
  const out = { input: source(o.input), opacity };
  if (at) {
    if (!(o.width > 0 && o.height > 0))
      throw new RangeError('pied: an overlay with `at` needs width and height');
    if (!at.length) return null;
    out.centers = Float64Array.from(at.flatMap((c) => [c.x, c.y]));
    out.width = o.width;
    out.height = o.height;
    out.rotate = o.rotate || 0;
  } else if (o.left !== undefined || o.top !== undefined) {
    out.placed = 1;
    out.left = Math.round(o.left || 0);
    out.top = Math.round(o.top || 0);
  } else {
    out.gravity = pick(GRAVITIES, o.gravity || 'center', 'gravity');
  }
  return out;
};

/** The addon reads this object while it works, so it is always a fresh copy. */
const renderOps = (o = {}) => ({
  autoOrient: o.autoOrient !== false,
  crop: rect(o.crop, 'crop'),
  width: side(o.width, 'width'),
  height: side(o.height, 'height'),
  fit: pick(FITS, o.fit || 'cover', 'fit'),
  gravity: pick(GRAVITIES, o.gravity || 'center', 'gravity'),
  kernel: pick(KERNELS, o.kernel || 'lanczos3', 'kernel'),
  noEnlarge: !!o.withoutEnlargement,
  noReduce: !!o.withoutReduction,
  background: rgba(o.background || '#000', 'background'),
  extract: rect(o.extract, 'extract'),
  overlays: (o.overlays || []).map(overlay).filter(Boolean),
  alpha: pick(ALPHAS, o.alpha || 'keep', 'alpha'),
  rgb8: !!o.rgb8,
  keepIcc: !!o.keepIcc,
  strict: o.strict !== false,
  maxPixels: o.maxPixels || 0,
  quality: o.quality ?? 80,
  effort: o.effort ?? 4,
  threads: o.threads || 0,
  lossless: !!o.lossless,
  strip: !!o.strip,
  progressive: o.progressive !== false,
  subsample: o.subsample || 0,
  palette: o.palette === true ? 256 : o.palette || 0,
});

const outFormat = (o) => (o && o.format && o.format !== 'raw' ? fmtOf(o.format) : null);

const known = (f) => {
  if (f && !FORMATS.includes(f) && !['jpg', 'tif', 'ppm', 'pgm', 'pam'].includes(f))
    throw new TypeError(`pied: cannot write format "${f}"`);
  return f;
};

const textOps = (t) => {
  if (!t || typeof t.text !== 'string' || !t.text) throw new TypeError('pied: text is required');
  if (t.text.includes('\0')) throw new TypeError('pied: text must not contain NUL');
  return {
    text: t.text,
    size: t.size || 64,
    color: rgba(t.color || '#fff'),
    font: t.font ? bytes(t.font) : undefined,
    bold: t.bold !== false,
    serif: t.family === 'serif',
    mono: t.family === 'mono',
  };
};

const extFormat = (p) => fmtOf(path.extname(p) || '.png');

module.exports = {
  _rgba: rgba,
  version: native.version,
  cpus: native.cpus,
  formats: { encode: FORMATS, decode: FORMATS.concat(DECODE_ONLY) },

  detect: (buf) => native.detect(bytes(buf)),

  decode: (buf) => native.run(OP.decode, bytes(buf)),
  decodeSync: (buf) => native.runSync(OP.decode, bytes(buf)),

  encode: (img, format, opts) => native.run(OP.encode, img, fmtOf(format), opts),
  encodeSync: (img, format, opts) =>
    native.runSync(OP.encode, img, fmtOf(format), opts),

  /** Every frame, composited to full size. Stills give one frame. */
  decodeAnimation: (buf) => native.run(OP.decodeAnim, bytes(buf)),
  decodeAnimationSync: (buf) => native.runSync(OP.decodeAnim, bytes(buf)),

  encodeAnimation: (anim, format, opts) =>
    native.run(OP.encodeAnim, anim, fmtOf(format), opts),
  encodeAnimationSync: (anim, format, opts) =>
    native.runSync(OP.encodeAnim, anim, fmtOf(format), opts),

  convert: (buf, format, opts) =>
    native.run(OP.convert, bytes(buf), fmtOf(format), opts),
  convertSync: (buf, format, opts) =>
    native.runSync(OP.convert, bytes(buf), fmtOf(format), opts),

  optimize: (buf, opts) => native.run(OP.optimize, bytes(buf), null, opts),
  optimizeSync: (buf, opts) => native.runSync(OP.optimize, bytes(buf), null, opts),

  /** Size, format and orientation from the header, without decoding. */
  probe: (buf) => native.probe(bytes(buf)),

  /**
   * Orient, crop, resize, overlay and convert to sRGB in one native call.
   * Without `format` the result holds raw pixels.
   */
  render: async (input, opts) =>
    native.run(OP.render, source(input), known(outFormat(opts)), renderOps(opts)),
  renderSync: (input, opts) =>
    native.runSync(OP.render, source(input), known(outFormat(opts)), renderOps(opts)),

  /** A line of text as an RGBA image cropped to its ink. */
  drawText: async (opts) => native.run(OP.text, textOps(opts)),
  drawTextSync: (opts) => native.runSync(OP.text, textOps(opts)),

  /** Caps threads for the whole process; 0 is every core. Returns the cap. */
  setConcurrency: (n) => native.concurrency(n),

  /** One native call, all cores. Failed items come back as Error objects. */
  optimizeMany: (bufs, opts) =>
    native.run(OP.optimize, bufs.map(bytes), null, opts),
  convertMany: (bufs, format, opts) =>
    native.run(OP.convert, bufs.map(bytes), fmtOf(format), opts),
  decodeMany: (bufs) => native.run(OP.decode, bufs.map(bytes)),

  async optimizeFile(input, output = input, opts) {
    const src = await fs.promises.readFile(input);
    const out = await module.exports.optimize(src, opts);
    await fs.promises.writeFile(output, out);
    return { input: src.length, output: out.length };
  },

  async convertFile(input, output, opts) {
    const src = await fs.promises.readFile(input);
    const out = await module.exports.convert(src, extFormat(output), opts);
    await fs.promises.writeFile(output, out);
    return { input: src.length, output: out.length };
  },
};

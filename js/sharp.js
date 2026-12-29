'use strict';

const fs = require('fs');
const path = require('path');
const pied = require('./index.js');

/* sharp's own default ceiling, 0x3FFF squared */
const MAX_PIXELS = 268402689;
const GRAVITY = {
  centre: 'center', top: 'north', right: 'east', bottom: 'south', left: 'west',
  'right top': 'northeast', 'top right': 'northeast',
  'right bottom': 'southeast', 'bottom right': 'southeast',
  'left bottom': 'southwest', 'bottom left': 'southwest',
  'left top': 'northwest', 'top left': 'northwest',
};
const SUBSAMPLE = { '4:4:4': 444, '4:2:2': 422, '4:2:0': 420 };
const FORMATS = {
  jpeg: 'jpeg', jpg: 'jpeg', png: 'png', webp: 'webp', avif: 'avif',
  heif: 'avif', gif: 'gif', tiff: 'tiff', tif: 'tiff', raw: 'raw',
};

const unsupported = (what) =>
  new Error(`pied: ${what} is not supported by the sharp-compatible API`);

const refuse = (opts, names, where) => {
  for (const n of names)
    if (opts && opts[n] !== undefined && opts[n] !== false)
      throw unsupported(`${where} option "${n}"`);
};

const gravityOf = (v) => {
  if (v === undefined || v === null) return 'center';
  if (typeof v !== 'string') throw unsupported(`position ${v}`);
  return GRAVITY[v] || v;
};

const solid = ({ width, height, channels = 3, background = '#000' }) => {
  const c = pied._rgba(background, 'background');
  const data = Buffer.alloc(width * height * channels);
  for (let i = 0; i < data.length; i++) data[i] = c[i % channels];
  return { width, height, channels, depth: 8, data };
};

/* the Pango markup subset sharp callers use: one span with a colour */
const parseMarkup = (t) => {
  refuse(t, ['fontfile', 'width', 'height', 'align', 'justify', 'spacing', 'wrap'], 'text');
  const span = /foreground\s*=\s*["']([^"']+)["']/.exec(t.text);
  const text = t.text
    .replace(/<[^>]*>/g, '')
    .replace(/&lt;/g, '<').replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"').replace(/&apos;/g, '\'')
    .replace(/&amp;/g, '&');
  const font = String(t.font || 'sans');
  const pt = Number(/(\d+(?:\.\d+)?)\s*$/.exec(font)?.[1]) || 12;
  return {
    text,
    color: span ? span[1] : '#000000',
    size: (pt * (t.dpi || 72)) / 72,
    bold: /bold/i.test(font),
    family: /mono/i.test(font) ? 'mono' : /(^|[^-])\bserif/i.test(font) ? 'serif' : 'sans',
  };
};

const rawImage = (data, raw) => {
  const { width, height, channels } = raw;
  const view = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  if (view.length !== width * height * channels)
    throw new Error('pied: raw input length does not match width x height x channels');
  return { width, height, channels, depth: 8, data: view };
};

const loadInput = async (input, opts = {}) => {
  if (opts.create) return solid(opts.create);
  if (opts.text) return pied.drawText(parseMarkup(opts.text));
  if (input && input.create) return solid(input.create);
  if (input && input.text) return pied.drawText(parseMarkup(input.text));
  if (typeof input === 'string') input = await fs.promises.readFile(input);
  if (input instanceof ArrayBuffer) input = new Uint8Array(input);
  if (!ArrayBuffer.isView(input)) throw new Error('Input is missing or of an unsupported type');
  if (opts.raw) return rawImage(input, opts.raw);
  if (!input.byteLength) throw new Error('Input Buffer is empty');
  return input;
};

class Sharp {
  constructor(input, opts) {
    if (input && Object.getPrototypeOf(input) === Object.prototype) {
      opts = input;
      input = undefined;
    }
    opts = opts || {};
    refuse(opts, ['animated', 'page', 'density', 'join'], 'input');
    if (opts.pages !== undefined && opts.pages !== 1) throw unsupported('input option "pages"');
    this._input = input;
    this._inOpts = opts;
    this._ops = {
      autoOrient: opts.autoOrient === true,
      strict: opts.failOn !== 'none',
      maxPixels: opts.limitInputPixels === false ? 0
        : typeof opts.limitInputPixels === 'number' ? opts.limitInputPixels : MAX_PIXELS,
      overlays: [],
      resized: false,
    };
    this._format = null;
    this._enc = {};
  }

  clone() {
    const c = Object.create(Sharp.prototype);
    return Object.assign(c, this, {
      _ops: { ...this._ops, overlays: [...this._ops.overlays] },
      _enc: { ...this._enc },
    });
  }

  /** Holds nothing; exists because sharp instances are streams. */
  destroy() { return this; }

  rotate(angle) {
    if (angle !== undefined && angle !== null) throw unsupported('rotate by an angle');
    return this.autoOrient();
  }

  autoOrient() {
    this._ops.autoOrient = true;
    return this;
  }

  resize(width, height, options) {
    if (width && typeof width === 'object') {
      options = width;
      ({ width, height } = options);
    } else if (height && typeof height === 'object') {
      options = height;
      height = options.height;
    }
    const o = options || {};
    const round = (v) => (typeof v === 'number' ? Math.round(v) : v || undefined);
    Object.assign(this._ops, {
      width: round(width),
      height: round(height),
      fit: o.fit,
      gravity: gravityOf(o.position ?? o.gravity),
      kernel: o.kernel === 'mks2013' || o.kernel === 'mks2021' ? 'lanczos3' : o.kernel,
      withoutEnlargement: o.withoutEnlargement,
      withoutReduction: o.withoutReduction,
      background: o.background,
      resized: true,
    });
    return this;
  }

  extract({ left, top, width, height }) {
    for (const [k, v] of Object.entries({ left, top, width, height }))
      if (!Number.isInteger(v) || v < 0) throw new Error(`Expected integer for ${k} but received ${v}`);
    this._ops[this._ops.resized ? 'extract' : 'crop'] = { x: left, y: top, width, height };
    return this;
  }

  ensureAlpha(alpha = 1) {
    if (alpha !== 1) throw unsupported('ensureAlpha with a partial alpha');
    this._ops.alpha = 'add';
    return this;
  }

  removeAlpha() {
    this._ops.alpha = 'drop';
    return this;
  }

  keepIccProfile() {
    this._ops.keepIcc = true;
    return this;
  }

  composite(images) {
    this._ops.overlays = images.map((i) => {
      refuse(i, ['tile', 'premultiplied', 'density', 'animated'], 'composite');
      if (i.blend && i.blend !== 'over') throw unsupported(`blend "${i.blend}"`);
      return i;
    });
    return this;
  }

  raw() { return this._as('raw', {}); }

  jpeg(o = {}) {
    return this._as('jpeg', {
      quality: o.quality ?? 80,
      effort: 6,
      progressive: !!(o.progressive || o.mozjpeg),
      subsample: SUBSAMPLE[o.chromaSubsampling || '4:2:0'],
    });
  }

  /** As in sharp, asking for a quality means a palette image. */
  png(o = {}) {
    const palette = o.palette ?? [o.quality, o.colours, o.colors, o.dither].some((v) => v !== undefined);
    return this._as('png', {
      quality: o.quality ?? 100,
      effort: Math.min(6, Math.max(1, Math.round((o.compressionLevel ?? 6) * 2 / 3))),
      palette: palette ? o.colours ?? o.colors ?? 256 : 0,
    });
  }

  webp(o = {}) {
    return this._as('webp', {
      quality: o.quality ?? 80,
      effort: o.effort ?? 4,
      lossless: !!(o.lossless || o.nearLossless),
    });
  }

  /* pied spends about twice as long per effort step as libaom */
  avif(o = {}) {
    return this._as('avif', {
      quality: o.quality ?? 50,
      effort: Math.floor((o.effort ?? 4) / 2),
      lossless: !!o.lossless,
      subsample: SUBSAMPLE[o.chromaSubsampling || '4:4:4'],
    });
  }

  heif(o) { return this.avif(o); }

  gif() { return this._as('gif', { quality: 100, effort: 4 }); }

  tiff(o = {}) { return this._as('tiff', { quality: o.quality ?? 80 }); }

  toFormat(format, options) {
    const f = FORMATS[typeof format === 'string' ? format.toLowerCase() : format?.id];
    if (!f) throw new Error(`Unsupported output format ${format}`);
    return this[f](options || {});
  }

  _as(format, enc) {
    this._format = format;
    this._enc = enc;
    return this;
  }

  async metadata() {
    const input = await loadInput(this._input, this._inOpts);
    if (!(input instanceof Uint8Array) && !ArrayBuffer.isView(input)) {
      const { width, height, channels } = input;
      return {
        format: 'raw', width, height, channels, depth: 'uchar', space: channels < 3 ? 'b-w' : 'srgb',
        hasAlpha: channels === 2 || channels === 4, hasProfile: false,
      };
    }
    const p = inputError(() => pied.probe(input));
    if (this._ops.maxPixels && p.width * p.height > this._ops.maxPixels)
      throw new Error('Input image exceeds pixel limit');
    const paged = p.pages > 1 || p.format === 'gif' || p.format === 'heic' || p.format === 'avif';
    return {
      format: p.format === 'heic' || p.format === 'avif' ? 'heif' : p.format,
      size: input.byteLength,
      width: p.width,
      height: p.height,
      space: p.channels < 3 ? 'b-w' : 'srgb',
      channels: p.channels,
      depth: p.depth === 16 ? 'ushort' : 'uchar',
      hasAlpha: p.hasAlpha,
      hasProfile: p.hasIcc,
      ...(p.orientation > 1 ? { orientation: p.orientation } : {}),
      ...(paged ? { pages: p.pages } : {}),
    };
  }

  async _run(fallback) {
    const input = await loadInput(this._input, this._inOpts);
    const { resized, overlays, ...ops } = this._ops;
    const encoded = ArrayBuffer.isView(input);
    let format = this._format || fallback;
    let job = this;
    if (!format) {
      const src = encoded ? inputError(() => pied.probe(input)).format : 'png';
      format = src === 'heic' ? 'avif' : FORMATS[src] || 'png';
    }
    if (!this._format && format !== 'raw') job = this.clone().toFormat(format);
    const layers = await Promise.all(overlays.map(async (o) => ({
      input: await loadInput(o.input, o),
      gravity: gravityOf(o.gravity),
      left: o.left,
      top: o.top,
    })));
    const out = await pied.render(input, {
      ...ops, ...job._enc, overlays: layers, rgb8: format === 'raw', format,
      alpha: ops.alpha || (layers.length ? 'add' : 'keep'),
    }).catch((e) => { throw inputMessage(e); });
    const info = {
      format,
      width: out.width,
      height: out.height,
      channels: out.channels,
      hasAlpha: out.channels === 4,
      premultiplied: false,
      size: out.data.length,
    };
    return { data: out.data, info };
  }

  async toBuffer(options) {
    const out = await this._run();
    return options && options.resolveWithObject ? out : out.data;
  }

  async toFile(file) {
    const ext = path.extname(file).slice(1).toLowerCase();
    const { data, info } = await this._run(FORMATS[ext]);
    await fs.promises.writeFile(file, data);
    return info;
  }
}

function inputMessage(e) {
  if (/unsupported feature or format/.test(e.message))
    return new Error('Input buffer contains unsupported image format', { cause: e });
  if (/exceeds limits/.test(e.message)) return new Error('Input image exceeds pixel limit', { cause: e });
  return e;
}

function inputError(fn) {
  try {
    return fn();
  } catch (e) {
    throw inputMessage(e);
  }
}

const sharp = (input, options) => new Sharp(input, options);

/** pied keeps no cache; accepted so existing setup code runs unchanged. */
sharp.cache = () => ({ memory: { current: 0, high: 0, max: 0 }, files: { current: 0, max: 0 }, items: { current: 0, max: 0 } });
sharp.concurrency = (n) => pied.setConcurrency(n === null ? 0 : n);
sharp.simd = () => true;
sharp.versions = { pied: pied.version };
sharp.fit = { contain: 'contain', cover: 'cover', fill: 'fill', inside: 'inside', outside: 'outside' };
sharp.kernel = { nearest: 'nearest', linear: 'linear', cubic: 'cubic', mitchell: 'mitchell', lanczos2: 'lanczos2', lanczos3: 'lanczos3' };
sharp.gravity = Object.fromEntries(
  ['center', 'centre', 'north', 'east', 'south', 'west', 'northeast', 'southeast', 'southwest', 'northwest'].map((g) => [g, g])
);

module.exports = sharp;
module.exports.default = sharp;

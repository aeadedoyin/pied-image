'use strict';

const fs = require('fs');
const path = require('path');

const OP = {
  decode: 0, encode: 1, convert: 2, optimize: 3, decodeAnim: 4, encodeAnim: 5,
};

function load() {
  const tried = [];
  const paths = [
    process.env.PIED_NATIVE,
    path.join(__dirname, '..', 'build', 'pied.node'),
  ].filter(Boolean);
  for (const p of paths) {
    try {
      return require(p);
    } catch (e) {
      tried.push(`${p}: ${e.message}`);
    }
  }
  throw new Error(
    `pied: native addon not found, run \`make\` first.\n${tried.join('\n')}`
  );
}

const native = load();

const FORMATS = [
  'png', 'jpeg', 'webp', 'avif', 'gif', 'bmp', 'tga', 'pnm', 'qoi', 'tiff',
  'ico', 'icns', 'pied',
];
const DECODE_ONLY = ['heic', 'heif', 'jxl'];

const bytes = (b) => {
  if (b instanceof Uint8Array) return b;
  if (b instanceof ArrayBuffer) return new Uint8Array(b);
  throw new TypeError('pied: expected Buffer, Uint8Array or ArrayBuffer');
};

const fmtOf = (f) => {
  if (typeof f !== 'string') throw new TypeError('pied: format must be a string');
  return f.replace(/^\./, '').toLowerCase();
};

const extFormat = (p) => fmtOf(path.extname(p) || '.png');

module.exports = {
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

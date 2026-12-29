import pied from './index.js';

export default pied;
export const {
  version, cpus, formats, detect, decode, decodeSync, encode, encodeSync,
  convert, convertSync, optimize, optimizeSync, optimizeMany, convertMany,
  decodeMany, optimizeFile, convertFile, decodeAnimation, decodeAnimationSync,
  encodeAnimation, encodeAnimationSync, probe, render, renderSync, drawText,
  drawTextSync, setConcurrency,
} = pied;

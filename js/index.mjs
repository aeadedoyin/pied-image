import { createRequire } from 'module';

const pied = createRequire(import.meta.url)('./index.js');

export default pied;
export const {
  version, cpus, formats, detect, decode, decodeSync, encode, encodeSync,
  convert, convertSync, optimize, optimizeSync, optimizeMany, convertMany,
  decodeMany, optimizeFile, convertFile, decodeAnimation, decodeAnimationSync,
  encodeAnimation, encodeAnimationSync,
} = pied;

/// <reference types="node" />

export type Format =
  | 'png' | 'jpeg' | 'jpg' | 'webp' | 'avif' | 'gif' | 'bmp' | 'tga' | 'pnm'
  | 'ppm' | 'pgm' | 'pam' | 'qoi' | 'tiff' | 'tif' | 'ico' | 'icns' | 'pied';

export interface Options {
  /** 0..9, default 6 */
  effort?: number;
  /** 1..100 for lossy formats, default 90 */
  quality?: number;
  /** 0 = all cores */
  threads?: number;
  lossless?: boolean;
  strip?: boolean;
  /** jpeg, default true; false writes baseline */
  progressive?: boolean;
  subsample?: 444 | 422 | 420;
}

export interface Image {
  width: number;
  height: number;
  /** 1 gray, 2 gray+alpha, 3 rgb, 4 rgba */
  channels: 1 | 2 | 3 | 4;
  /** 16-bit samples are native-endian uint16 */
  depth: 8 | 16;
  data: Buffer;
  icc?: Buffer;
}

export interface Frame extends Image {
  /** milliseconds */
  duration: number;
}

export interface Animation {
  width: number;
  height: number;
  /** total plays, 0 = forever */
  loop: number;
  frames: Frame[];
  icc?: Buffer;
}

/** Frames must all be width x height; duration defaults to 100 ms. */
export interface AnimationInput {
  width?: number;
  height?: number;
  loop?: number;
  frames: (Image & { duration?: number })[];
  icc?: Buffer | Uint8Array;
}

type Input = Buffer | Uint8Array | ArrayBuffer;

export const version: string;
export const cpus: number;
export const formats: { encode: string[]; decode: string[] };
export function detect(input: Input): string;
export function decode(input: Input): Promise<Image>;
export function decodeSync(input: Input): Image;
export function encode(img: Image, format: Format, opts?: Options): Promise<Buffer>;
export function encodeSync(img: Image, format: Format, opts?: Options): Buffer;
export function decodeAnimation(input: Input): Promise<Animation>;
export function decodeAnimationSync(input: Input): Animation;
export function encodeAnimation(anim: AnimationInput, format: Format, opts?: Options): Promise<Buffer>;
export function encodeAnimationSync(anim: AnimationInput, format: Format, opts?: Options): Buffer;
export function convert(input: Input, format: Format, opts?: Options): Promise<Buffer>;
export function convertSync(input: Input, format: Format, opts?: Options): Buffer;
export function optimize(input: Input, opts?: Options): Promise<Buffer>;
export function optimizeSync(input: Input, opts?: Options): Buffer;
export function optimizeMany(inputs: Input[], opts?: Options): Promise<(Buffer | Error)[]>;
export function convertMany(inputs: Input[], format: Format, opts?: Options): Promise<(Buffer | Error)[]>;
export function decodeMany(inputs: Input[]): Promise<(Image | Error)[]>;
export function optimizeFile(input: string, output?: string, opts?: Options): Promise<{ input: number; output: number }>;
export function convertFile(input: string, output: string, opts?: Options): Promise<{ input: number; output: number }>;

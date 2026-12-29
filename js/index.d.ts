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
  /** png only: reduce to this many colors (true is 256) for smaller files */
  palette?: number | boolean;
}

export interface Info {
  /** heic and avif are told apart, unlike sharp's "heif" */
  format: string;
  /** as stored: swap with height when orientation is 5 or more */
  width: number;
  height: number;
  channels: number;
  depth: 8 | 16;
  /** animation frames or tiff pages, at least 1 */
  pages: number;
  hasAlpha: boolean;
  hasIcc: boolean;
  /** EXIF orientation, 1 to 8 */
  orientation: number;
}

export type Fit = 'cover' | 'contain' | 'fill' | 'inside' | 'outside';
export type Gravity =
  | 'center' | 'north' | 'northeast' | 'east' | 'southeast' | 'south'
  | 'southwest' | 'west' | 'northwest';
export type Kernel = 'lanczos3' | 'lanczos2' | 'mitchell' | 'cubic' | 'linear' | 'nearest';
export type Color = string | Uint8Array | { r?: number; g?: number; b?: number; alpha?: number };
export interface Rect { x?: number; y?: number; width: number; height: number }

export interface Overlay {
  /** encoded bytes, SVG included, or decoded pixels */
  input: Input | Image;
  /** 0 to 1, default 1 */
  opacity?: number;
  /** used when neither left, top nor at is given */
  gravity?: Gravity;
  left?: number;
  top?: number;
  /** draw one copy around each point, scaled to width x height */
  at?: { x: number; y: number }[];
  width?: number;
  height?: number;
  /** degrees clockwise; only with `at` */
  rotate?: number;
}

/** Steps run in this order, whatever order they are written in. */
export interface RenderOptions extends Options {
  /** apply EXIF orientation, default true */
  autoOrient?: boolean;
  /** before resizing */
  crop?: Rect;
  width?: number;
  height?: number;
  /** default cover */
  fit?: Fit;
  gravity?: Gravity;
  kernel?: Kernel;
  withoutEnlargement?: boolean;
  withoutReduction?: boolean;
  /** padding for contain, default black */
  background?: Color;
  /** after resizing */
  extract?: Rect;
  overlays?: Overlay[];
  alpha?: 'keep' | 'add' | 'drop';
  /** always return 8-bit rgb or rgba */
  rgb8?: boolean;
  /** keep the source colors and profile instead of converting to sRGB */
  keepIcc?: boolean;
  /** reject truncated jpegs, default true */
  strict?: boolean;
  maxPixels?: number;
  /** omit for raw pixels; quality defaults to 80 and effort to 4 here */
  format?: Format | 'raw';
}

export interface Rendered { data: Buffer; width: number; height: number; channels: number }

export interface TextOptions {
  text: string;
  /** pixels per em, default 64 */
  size?: number;
  /** default white */
  color?: Color;
  /** default true */
  bold?: boolean;
  family?: 'sans' | 'serif' | 'mono';
  /** TrueType file contents; a system font is used otherwise */
  font?: Buffer | Uint8Array;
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
export function probe(input: Input): Info;
export function render(input: Input | Image, opts: RenderOptions & { format: Format }): Promise<Rendered>;
export function render(input: Input | Image, opts?: RenderOptions): Promise<Image>;
export function renderSync(input: Input | Image, opts: RenderOptions & { format: Format }): Rendered;
export function renderSync(input: Input | Image, opts?: RenderOptions): Image;
export function drawText(opts: TextOptions): Promise<Image>;
export function drawTextSync(opts: TextOptions): Image;
/** Caps threads for the whole process; 0 is every core. */
export function setConcurrency(threads: number): number;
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

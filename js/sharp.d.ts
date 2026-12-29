/// <reference types="node" />

/** Colour as #rrggbb or parts; alpha is 0..1. */
type Color = string | { r?: number; g?: number; b?: number; alpha?: number };
type Input = Buffer | Uint8Array | ArrayBuffer | string;

declare function sharp(input?: Input | sharp.SharpOptions, options?: sharp.SharpOptions): sharp.Sharp;

declare namespace sharp {
  type Channels = 1 | 2 | 3 | 4;

  interface Raw { width: number; height: number; channels: Channels }
  interface Create { width: number; height: number; channels: Channels; background: Color }
  interface CreateText { text: string; font?: string; rgba?: boolean; dpi?: number }

  interface SharpOptions {
    raw?: Raw;
    create?: Create;
    text?: CreateText;
    autoOrient?: boolean;
    /** 'none' fills missing jpeg data with gray instead of failing */
    failOn?: 'none' | 'truncated' | 'error' | 'warning';
    limitInputPixels?: number | boolean;
    pages?: 1;
  }

  interface FitEnum { contain: 'contain'; cover: 'cover'; fill: 'fill'; inside: 'inside'; outside: 'outside' }
  interface KernelEnum {
    nearest: 'nearest'; linear: 'linear'; cubic: 'cubic'; mitchell: 'mitchell';
    lanczos2: 'lanczos2'; lanczos3: 'lanczos3';
  }

  interface ResizeOptions {
    width?: number;
    height?: number;
    fit?: keyof FitEnum;
    /** a compass point or side such as 'north' or 'right top' */
    position?: string;
    gravity?: string;
    background?: Color;
    kernel?: keyof KernelEnum | 'mks2013' | 'mks2021';
    withoutEnlargement?: boolean;
    withoutReduction?: boolean;
    fastShrinkOnLoad?: boolean;
  }

  interface Region { left: number; top: number; width: number; height: number }

  interface OverlayOptions {
    input: Input | { create: Create } | { text: CreateText };
    raw?: Raw;
    gravity?: string;
    left?: number;
    top?: number;
    blend?: 'over';
  }

  interface JpegOptions {
    quality?: number; progressive?: boolean; mozjpeg?: boolean;
    chromaSubsampling?: string;
  }
  interface PngOptions {
    quality?: number; palette?: boolean; colours?: number; colors?: number;
    compressionLevel?: number; adaptiveFiltering?: boolean; dither?: number;
    effort?: number; progressive?: false;
  }
  interface WebpOptions { quality?: number; lossless?: boolean; nearLossless?: boolean; effort?: number }
  interface AvifOptions { quality?: number; lossless?: boolean; effort?: number; chromaSubsampling?: string }
  interface GifOptions { effort?: number }
  interface TiffOptions { quality?: number; compression?: string }

  interface FormatEnum {
    jpeg: unknown; jpg: unknown; png: unknown; webp: unknown; avif: unknown;
    heif: unknown; gif: unknown; tiff: unknown; tif: unknown; raw: unknown;
  }

  interface Metadata {
    format: 'jpeg' | 'png' | 'webp' | 'gif' | 'tiff' | 'heif' | 'svg' | 'raw' | 'jxl' | (string & {});
    size?: number;
    width: number;
    height: number;
    space: string;
    channels: Channels;
    depth: 'uchar' | 'ushort';
    hasAlpha: boolean;
    hasProfile: boolean;
    orientation?: number;
    pages?: number;
  }

  interface OutputInfo {
    format: string;
    size: number;
    width: number;
    height: number;
    channels: Channels;
    hasAlpha: boolean;
    premultiplied: boolean;
  }

  interface Sharp {
    clone(): Sharp;
    destroy(): Sharp;
    /** Applies EXIF orientation; angles are not supported. */
    rotate(): Sharp;
    autoOrient(): Sharp;
    resize(width?: number | null, height?: number | null, options?: ResizeOptions): Sharp;
    resize(options: ResizeOptions): Sharp;
    extract(region: Region): Sharp;
    ensureAlpha(alpha?: 1): Sharp;
    removeAlpha(): Sharp;
    keepIccProfile(): Sharp;
    composite(images: OverlayOptions[]): Sharp;
    raw(): Sharp;
    jpeg(options?: JpegOptions): Sharp;
    png(options?: PngOptions): Sharp;
    webp(options?: WebpOptions): Sharp;
    avif(options?: AvifOptions): Sharp;
    heif(options?: AvifOptions): Sharp;
    gif(options?: GifOptions): Sharp;
    tiff(options?: TiffOptions): Sharp;
    toFormat(format: keyof FormatEnum | { id: string }, options?: object): Sharp;
    metadata(): Promise<Metadata>;
    toBuffer(options?: { resolveWithObject?: false }): Promise<Buffer>;
    toBuffer(options: { resolveWithObject: true }): Promise<{ data: Buffer; info: OutputInfo }>;
    toFile(path: string): Promise<OutputInfo>;
  }

  /** No-op: nothing is cached between calls. */
  function cache(options?: boolean | object): object;
  /** Thread cap for the whole process; 0 is every core. */
  function concurrency(threads?: number | null): number;
  function simd(enable?: boolean): boolean;
  const versions: { pied: string };
  const fit: FitEnum;
  const kernel: KernelEnum;
  const gravity: Record<string, string>;
}

export = sharp;

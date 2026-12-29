# Replacing sharp

`pied-image/sharp` has the same call shapes as sharp, so most code only changes
its import:

```diff
-import sharp from 'sharp'
+import sharp from 'pied-image/sharp'
```

The types `Sharp`, `Metadata`, `ResizeOptions`, `OverlayOptions` and
`OutputInfo` are exported from the same path.

## What works

- Input: a buffer, a file path, `raw`, `create`, and `text` with `rgba: true`.
- `metadata`, `resize`, `extract`, `rotate()`, `autoOrient`, `ensureAlpha`,
  `removeAlpha`, `composite`, `keepIccProfile`, `clone`, `toBuffer`, `toFile`.
- Output: `jpeg`, `png`, `webp`, `avif`, `gif`, `tiff`, `raw`.
- `sharp.concurrency(n)` caps threads. `sharp.cache` does nothing: pied keeps
  no cache.

Anything else throws a "not supported" error instead of being ignored. That
includes rotating by an angle, blend modes other than `over`, `tile`, `blur`,
`sharpen`, streams, and reading every frame of an animation (use
`pied.decodeAnimation`).

## What differs

- iPhone HEIC photos decode. sharp's prebuilt binaries cannot read them.
- Downscaled JPEGs are a little sharper, because pied shrinks less while
  decoding.
- An overlay larger than the image is clipped. sharp throws.
- `avif` effort is halved before it reaches pied, whose steps are slower.
  Expect 1.5 to 3 times sharp's AVIF encode time.
- `png({ quality })` makes a palette image, as in sharp, but always uses up to
  256 colors. Set `colours` for fewer.
- `gif` output keeps the first frame, as sharp does by default.
- Text uses the first font found among DejaVu, Liberation and Noto on Linux,
  or Verdana and Arial on macOS. Set `PIED_FONT` and `PIED_FONT_BOLD` to
  choose a TrueType file. Arabic and other joined or right-to-left scripts are
  not shaped.
- SVG filters, patterns, markers and descendant CSS selectors are skipped, and
  linked files are never loaded.

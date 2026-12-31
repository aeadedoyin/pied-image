# Switching from sharp

`pied-image/sharp` accepts the same calls as sharp, so most code only needs a
new import:

```diff
-import sharp from 'sharp'
+import sharp from 'pied-image/sharp'
```

The TypeScript types `Sharp`, `Metadata`, `ResizeOptions`, `OverlayOptions` and
`OutputInfo` come from the same path.

## What works

- Inputs: a buffer, a file path, `raw`, `create`, and `text` with `rgba: true`.
- Methods: `metadata`, `resize`, `extract`, `rotate()`, `autoOrient`,
  `ensureAlpha`, `removeAlpha`, `composite`, `keepIccProfile`, `clone`,
  `toBuffer`, `toFile`.
- Outputs: `jpeg`, `png`, `webp`, `avif`, `gif`, `tiff`, `raw`.
- `sharp.concurrency(n)` limits the number of threads. `sharp.cache` is accepted
  but does nothing, because pied has no cache.

## What doesn't work

Methods and options that pied doesn't have throw a "not supported" error instead
of being ignored. That includes:

- rotating by an angle
- `tile`, `blur` and `sharpen`
- blend modes other than `over`
- streams
- reading every frame of an animation (use `pied.decodeAnimation`)

## What differs

- **HEIC:** iPhone photos open. sharp's prebuilt version can't read them.
- **Shrunk JPEGs** look a little sharper, because pied keeps more detail while
  reading the file.
- **Large overlays:** an overlay bigger than the image is cut to fit. sharp
  throws an error.
- **AVIF** takes 1.5 to 3 times as long to encode as in sharp. pied's effort
  steps are slower, so the `effort` you pass is halved first.
- **Palette PNGs:** `png({ quality })` limits the image to a set of colors, as
  in sharp, but always allows up to 256. Set `colours` for fewer.
- **GIF** output keeps only the first frame, which is also sharp's default.
- **Text** uses the first font it finds: DejaVu, Liberation or Noto on Linux,
  Verdana or Arial on macOS. To pick your own TrueType files, set `PIED_FONT`
  and `PIED_FONT_BOLD`. Arabic and other joined or right-to-left scripts don't
  display correctly yet.
- **SVG** filters, patterns, markers and descendant CSS selectors (like
  `g path`) are skipped. Linked files are never loaded.

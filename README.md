# pied

A zero-dependency image codec, resizer and lossless optimizer in C, with a CLI,
a native addon for Node.js and Bun, and a Rust crate.

- Reads and writes PNG, JPEG, WebP, AVIF, GIF, TIFF, BMP, TGA, PNM, QOI, ICO
  and ICNS, including animated GIF, WebP and PNG. Reads HEIC
  and JPEG XL.
- Resizes, crops, watermarks and converts color, with a
  [sharp-compatible API](docs/sharp.md). Reads SVG too.
- Shrinks PNG, JPEG and GIF files losslessly, using every core.
- Includes PIED, its own lossless format, which is smaller than JPEG XL on
  most of our test images.
- Produces identical output on macOS and Linux, ARM and x86.

## Quick start

```sh
make
build/pied optimize *.png *.jpg -o out/
build/pied convert photo.heic photo.webp -q 85
```

```js
const pied = require('pied-image');
const smaller = await pied.optimize(buf);
const webp = await pied.convert(buf, 'webp', { quality: 85 });
const thumb = await pied.render(buf, { width: 800, format: 'webp' });
```

## Docs

[Building](docs/building.md) · [CLI](docs/cli.md) ·
[Node and Bun API](docs/js-api.md) · [Rust](docs/rust.md) ·
[Replacing sharp](docs/sharp.md) · [Formats](docs/formats.md) ·
[PIED](docs/pied.md) · [Benchmarks](docs/benchmarks.md)

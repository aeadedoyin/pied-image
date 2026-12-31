# pied

pied converts, resizes and shrinks images. It is written in C with no
dependencies, and works from the command line, Node.js, Bun and Rust.

- **Many formats.** Reads and writes PNG, JPEG, WebP, AVIF, GIF, TIFF, BMP, TGA,
  PNM, QOI, ICO and ICNS, including animated GIF, WebP and PNG. Also reads HEIC
  (iPhone photos), JPEG XL and SVG.
- **Smaller files, same pixels.** Shrinks PNG, JPEG and GIF files without
  losing any quality, using every CPU core.
- **Image editing.** Resizes, crops, adds watermarks and converts colors. If
  you use sharp, [most code only needs a new import](docs/sharp.md).
- **Its own lossless format.** [PIED](docs/pied.md) files are smaller than
  JPEG XL on most of our test images.
- **Same result everywhere.** Output is identical on macOS and Linux, ARM and
  x86.

See [how it compares](docs/benchmarks.md) with sharp, ImageMagick and others,
including where it is slower.

## Quick start

Build it, then try the command line:

```sh
make
build/pied optimize *.png *.jpg -o out/          # shrink, no quality loss
build/pied convert photo.heic photo.webp -q 85   # change format
```

Or use it from Node or Bun ([how to install](docs/building.md)):

```js
const pied = require('pied-image');
const smaller = await pied.optimize(buf);
const webp = await pied.convert(buf, 'webp', { quality: 85 });
const thumb = await pied.render(buf, { width: 800, format: 'webp' });
```

`thumb.data` is the finished file. `thumb.width` and `thumb.height` are its size.

## Docs

- [Building and installing](docs/building.md)
- [Command line](docs/cli.md)
- [Node and Bun](docs/js-api.md)
- [Rust](docs/rust.md)
- [Switching from sharp](docs/sharp.md)
- [Supported formats](docs/formats.md)
- [The PIED format](docs/pied.md)
- [Benchmarks](docs/benchmarks.md)

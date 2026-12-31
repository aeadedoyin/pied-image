# Benchmarks

How pied compares with [sharp](https://sharp.pixelplumbing.com) (the usual
image library for Node), ImageMagick, and the best-known tool for each format.

In short:

- **pied wins** on JPEG optimizing, lossless WebP size, JPEG quality per byte,
  and HEIC and AVIF decoding.
- **It is a tie** with oxipng on PNG size, at pied's highest effort.
- **pied loses** to sharp on AVIF encoding at default settings, and on WebP
  batch speed when both are tuned for batches. It also loses to djxl at opening
  lossy JPEG XL files.

Tests ran on an Apple M4 Pro with sharp 0.34 and ImageMagick 7.1, unless noted.
File sizes are totals for a small set of test images, so expect different
numbers on your own files. "Effort" is how hard pied works to shrink a file,
from 0 (fast) to 9 (smallest). The default is 6.

## Making files smaller without losing quality

Total size after compression. Smaller is better.

| Task | pied | sharp | ImageMagick | Dedicated tool |
|---|---|---|---|---|
| Optimize PNG | **1.96 MB** (effort 9) | 2.49 MB | 2.23 MB | **1.96 MB** (oxipng) |
| Optimize JPEG | **8.96 MB** | not supported | not supported | 9.06 MB (jpegtran) |
| Save as lossless WebP | **1.70 MB** | 1.81 MB | 1.81 MB | 1.81 MB (cwebp) |
| Archive photos | **12.23 MB** (PIED) | 14.94 MB (WebP) | not compared | 12.37 MB (JPEG XL, `-e 7`) |

More on PNG, compared with oxipng:

- **Effort 9** matches its size. On images with 256 colors or fewer it can do
  slightly better: `wizard.png` came out at 71,825 bytes, against 72,090 for
  `oxipng -o max`.
- **Effort 6** (the default) is within 0.3% of the size of `oxipng -o2` on a
  mixed set of images, and faster: 3.6 s against 5.6 s.
- **Effort 5** is faster still on graphics, but files are about 2.5% bigger
  than oxipng's.

## Lossy quality at the same file size

Lossy formats throw away some detail to save space. To compare them fairly, we
make files of the same size and measure how close each one is to the original.
The score is PSNR, in decibels (dB). Higher means closer to the original.

| pied's | Compared with | Result |
|---|---|---|
| JPEG | mozjpeg | 0.25 dB better on average, and encodes 3x faster |
| JPEG | libjpeg-turbo (sharp's default) | 1.4 to 2 dB better at typical web sizes |
| WebP | libwebp, default settings (what sharp uses) | 0.4 dB better |
| WebP | libwebp, slowest settings | 0.3 dB better |

The WebP lead comes mostly from how pied shrinks the color information. On
SSIM, a different score that looks at structure in the brightness only, libwebp
is slightly ahead.

## AVIF encoding

sharp is the better choice at default settings. pied makes smaller files only
at effort 9, and takes about 9 times as long to do it.

| Encoder | Time | File size at equal quality |
|---|---|---|
| sharp (libaom) | **5.1 s** | baseline |
| pied, default effort | 6.5 s | 4% bigger |
| pied, effort 9 | 47 s | **4% smaller** |

We used five Kodak photos and four wallpapers 1500 to 1600 px wide. Sizes are
averaged over quality 35 to 90, at equal PSNR. Times are the total for encoding
at quality 50, 65 and 80. sharp ran with its defaults (effort 4, 4:4:4 color).

## Opening files

Time to decode. Lower is better. The HEIC time is the total for five files.

| Format | pied | sharp | ImageMagick | Dedicated tool |
|---|---|---|---|---|
| HEIC | **0.53 s** | not supported | 1.74 s | 0.66 s (heif-dec) |
| AVIF | **53 ms** | 138 ms | not compared | not compared |
| JPEG XL, 27 MP, lossy | 72 ms | not supported | not compared | **46 ms** (djxl) |
| JPEG XL, 27 MP, lossless | **146 ms** | not supported | not compared | 212 ms (djxl) |

The lossless JPEG XL file was made with `cjxl -e 3`. On files made with `-e 7`,
djxl is faster and pied takes about 1.3x as long.

## Processing many files in Node

Files finished per second. Higher is better.

| Job | pied | sharp |
|---|---|---|
| PNG to JPEG, quality 80 | **707** | 681 (libjpeg-turbo), 190 (mozjpeg) |
| PNG to WebP, quality 80, tuned for batches | 173 | **207** |
| PNG to WebP, quality 80, default settings | **103** | 75 |
| Optimize PNG (pied at effort 5) | **17** | 8, with files 18% bigger |

### Getting the best batch speed

Pass `threads: 1` and set the `UV_THREADPOOL_SIZE` environment variable to your
number of CPU cores. Each core then works on its own image.

By default, pied splits every image across all cores. That is good for one
image at a time, but splitting the work costs extra CPU, which adds up over a
big batch.

### More about the WebP test

The two WebP rows are newer than the others. They use sharp 0.35.5 and
different photos, so don't compare them with the JPEG and PNG rows. The set was
200 PNGs, made from 50 website photos at 320, 640, 960 and 1280 px wide. "Tuned
for batches" means one thread per image with `UV_THREADPOOL_SIZE=14`.

| | pied | sharp |
|---|---|---|
| CPU time per file, one thread each | 72 ms | **62 ms** |
| Total output size | **17.16 MB** | 17.22 MB |

CPU time includes reading the PNG. Speeds are the best of several runs. A recent
rewrite of pied's WebP encoder took it from 89 to 173 files per second, with the
same total output size.

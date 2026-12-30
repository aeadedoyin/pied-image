# Benchmarks

Measured on an Apple M4 Pro against sharp 0.34, ImageMagick 7.1 and the go-to
dedicated tool for each format. Sizes are totals over a small corpus.

| Task | pied | sharp | ImageMagick | Dedicated tool |
|---|---|---|---|---|
| PNG optimize | 1.96 MB (e9) | 2.49 MB | 2.23 MB | oxipng 1.96 MB (2.1 s) |
| JPEG lossless optimize | 8.96 MB | can't | can't | jpegtran 9.06 MB |
| WebP lossless | 1.70 MB | 1.81 MB | 1.81 MB | cwebp 1.81 MB |
| Lossless photo archive | PIED 12.23 MB | WebP 14.94 MB | | JPEG XL e7 12.37 MB |
| AVIF encode, equal quality | 6.5 s, 4% more bytes; e9 47 s, 4% fewer | 5.1 s (libaom) | | |
| HEIC decode | 0.53 s | can't | 1.74 s | heif-dec 0.66 s |
| AVIF decode | 53 ms | 138 ms | | |
| JPEG XL decode, 27 MP lossy | 72 ms | can't | | djxl 46 ms |
| JPEG XL decode, 27 MP lossless | 146 ms | can't | | djxl 212 ms |
| Node batch, PNG to JPEG q80 | 707 files/s | 681 files/s (libjpeg-turbo), 190 files/s (mozjpeg) | | |
| Node batch, PNG to WebP q80 (see below) | 173 files/s | 207 files/s | | |
| Node batch, PNG optimize (e5) | 17 files/s | 8 files/s, 18% bigger output | | |

At equal file size, pied's lossy JPEG (progressive with trellis quantization)
is 0.25 dB sharper than mozjpeg on average and 1.4 to 2 dB sharper than
libjpeg-turbo at typical web sizes, while encoding 3x faster than mozjpeg. Its
lossy WebP is 0.4 dB sharper (RGB PSNR) than libwebp's default, which sharp
uses, and 0.3 dB sharper than its slowest method, mostly from RGB-aware chroma
downsampling; libwebp keeps a slight edge in luma SSIM. For PNG, effort 9 ties
oxipng; the default effort is within 0.3% of oxipng `-o2` on a mixed set
and takes 3.6 s against 5.6 s. Effort 5 is quicker on graphics and about 2.5%
bigger than oxipng. On 256-color images effort 9 picks the palette order per
image and edges past oxipng `-o max` (wizard.png, stripped: 71,825 vs 72,090
bytes).

The WebP batch was measured again after the encoder rewrite, against sharp
0.35.5, on 200 PNGs made from 50 website photos at 320, 640, 960 and 1280 px
wide. The photos differ from the ones behind the JPEG and PNG batch rows, so
compare it only with itself. Figures are the best of several runs; CPU time
includes decoding the PNG.

| PNG to WebP q80 | pied | pied before | sharp |
|---|---|---|---|
| One thread per image, `UV_THREADPOOL_SIZE=14` | 173 files/s | 89 files/s | 207 files/s |
| Default settings | 103 files/s | | 75 files/s |
| CPU per file, one thread each | 72 ms | 135 ms | 62 ms |
| Total size | 17.16 MB | 17.16 MB | 17.22 MB |

For big batches, pass `threads: 1` and raise `UV_THREADPOOL_SIZE` to the core
count. By default each image is split over every core, which suits single images
but costs more CPU in total.

AVIF was measured on five Kodak photos and four 1500 to 1600 px wallpapers. The
size difference is the average over quality 35 to 90 at equal RGB PSNR, against
sharp's defaults (effort 4, 4:4:4). Encode times add up qualities 50, 65 and 80.
The JPEG XL lossless file was made with `cjxl -e 3`; at `-e 7` pied takes about
1.3x as long as djxl.

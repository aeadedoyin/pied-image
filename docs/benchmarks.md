# Benchmarks

Measured on an Apple M4 Pro against sharp 0.34, ImageMagick 7.1 and the go-to
dedicated tool for each format. Sizes are totals over a small corpus.

| Task | pied | sharp | ImageMagick | Dedicated tool |
|---|---|---|---|---|
| PNG optimize | 1.96 MB (e9), 2.01 MB (e6, 0.8 s) | 2.49 MB | 2.23 MB | oxipng 1.96 MB (2.1 s) |
| JPEG lossless optimize | 8.96 MB | can't | can't | jpegtran 9.06 MB |
| WebP lossless | 1.70 MB | 1.81 MB | 1.81 MB | cwebp 1.81 MB |
| Lossless photo archive | PIED 12.23 MB | WebP 14.94 MB | | JPEG XL e7 12.37 MB |
| AVIF encode, equal quality | 7.4 s, 9% to 15% fewer bytes | 9.2 s (libaom) | | |
| HEIC decode | 0.53 s | can't | 1.74 s | heif-dec 0.66 s |
| AVIF decode | 33 ms | 31 ms | 98 ms | |
| Node batch, PNG to JPEG q80 | 707 files/s | 681 files/s (libjpeg-turbo), 190 files/s (mozjpeg) | | |
| Node batch, PNG to WebP q80 | 191 files/s | 156 files/s | | |
| Node batch, PNG optimize | 17 files/s | 8 files/s, 18% bigger output | | |

At equal file size, pied's lossy JPEG (progressive with trellis quantization)
is 0.25 dB sharper than mozjpeg on average and 1.4 to 2 dB sharper than
libjpeg-turbo at typical web sizes, while encoding 3x faster than mozjpeg. Its
lossy WebP is 0.4 dB sharper (RGB PSNR) than libwebp's default, which sharp
uses, and 0.3 dB sharper than its slowest method, mostly from RGB-aware chroma
downsampling; libwebp keeps a slight edge in luma SSIM. For PNG, effort 9 ties
oxipng; the default effort is 2% bigger than oxipng and 2.7x faster. On
256-color images effort 9 picks the palette order per image and edges past
oxipng `-o max` (wizard.png, stripped: 71,825 vs 72,090 bytes).


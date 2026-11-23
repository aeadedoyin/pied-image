# Formats

| Format | Decode | Encode | Lossless optimize |
|---|---|---|---|
| PNG / APNG | all depths, interlaced, tRNS, iCCP | palette, depth and color reduction, 8 filter strategies, zopfli-class deflate | yes, APNG frames kept |
| JPEG | baseline, progressive, CMYK/YCCK, any subsampling | baseline or progressive, optimal Huffman | yes |
| WebP | lossless, lossy, alpha, first animation frame | lossy (default) or lossless | by re-encoding |
| HEIC / HEIF | HEVC Main, Main10 and 12-bit, grids, alpha, rotation, ICC | no | no |
| AVIF | AV1 intra, 8/10/12-bit, all chroma formats, film grain, grids, alpha | 8-bit lossy (4:4:4 default, 4:2:0, 4:2:2), lossless, gray, alpha, ICC | no |
| GIF | first frame | quantized or exact palette | yes, all frames |
| TIFF, BMP, TGA, PNM/PAM, QOI, ICO, ICNS | yes | yes | by re-encoding |
| PIED | yes | yes | n/a |

Not supported yet: JPEG XL, HEIC encoding, AVIF above 16384 pixels per side or
above 8 bits, TIFF CMYK/YCbCr/float/BigTIFF,
and decoding every frame of an animated GIF or WebP.


# Formats

| Format | Decode | Encode | Lossless optimize |
|---|---|---|---|
| PNG / APNG | all depths, interlaced, tRNS, iCCP, every APNG frame | palette, depth and color reduction, 8 filter strategies, zopfli-class deflate, animated | yes, APNG frames kept |
| JPEG | baseline, progressive, CMYK/YCCK, any subsampling | baseline or progressive, optimal Huffman | yes |
| WebP | lossless, lossy, alpha, every animation frame | lossy (default) or lossless, animated | by re-encoding; lossless stays lossless |
| HEIC / HEIF | HEVC Main, Main10 and 12-bit, grids, alpha, rotation, ICC | no | no |
| JPEG XL | lossless and lossy, progressive, patches, JPEG transcodes, alpha, 8 and 16-bit, wide gamut, ICC, first animation frame | no | no |
| AVIF | AV1 intra, 8/10/12-bit, all chroma formats, film grain, grids, alpha | 8/10/12-bit lossy (4:4:4 default, 4:2:0, 4:2:2), lossless, gray, alpha, ICC, grids above 16384 px | no |
| GIF | every frame | quantized or exact palette, animated | yes, all frames |
| SVG | shapes, strokes, gradients, clips, masks, images, simple CSS and text | no | no |
| TIFF, BMP, TGA, PNM/PAM, QOI, ICO, ICNS | yes | yes | by re-encoding |
| PIED | yes | yes | n/a |

Not supported yet: JPEG XL encoding, JPEG XL splines and 8x upsampling, HEIC
encoding, and TIFF CMYK/YCbCr/float/BigTIFF. JPEG XL film grain is left out, and
lossy HDR JPEG XL comes out as sRGB.

## Animation

- Converting between GIF, WebP and APNG keeps every frame, its timing and
  the loop count. Any other output format gets the first frame.
- Frames are decoded as full canvas-sized pictures, composited the way
  browsers do: the canvas starts transparent, and a first frame marked
  "restore previous" clears back to transparent.
- Encoders store only the part of each frame that changed. Identical frames
  in a row merge into one longer frame.
- GIF alpha is on or off, cut at 50%. GIF timing is in 10 ms steps. At lower
  quality, GIF frames also skip pixels within a small color distance of what
  is already on screen.
- A WebP's background color is ignored, as in browsers.

## AVIF bit depth

8-bit images encode at 8 bits. 16-bit images encode at the fewest of 8, 10
or 12 bits that hold every sample, so a lossless 10 or 12-bit AVIF decoded by
pied re-encodes losslessly at its own depth. Other 16-bit content encodes at
10 bits, or at 12 bits with `--lossless` (the most AV1 carries, so not
bit-exact).

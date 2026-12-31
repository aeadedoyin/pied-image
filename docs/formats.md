# Supported formats

| Format | Read | Write | Optimize |
|---|---|---|---|
| PNG, animated PNG | yes | yes | yes |
| JPEG | yes | yes | yes |
| GIF | yes | yes | yes |
| WebP | yes | yes | yes, by re-encoding |
| AVIF | yes | yes | no |
| HEIC / HEIF | yes | no | no |
| JPEG XL | yes | no | no |
| SVG | yes | no | no |
| TIFF, BMP, TGA, PNM/PAM, QOI, ICO, ICNS | yes | yes | yes, by re-encoding |
| [PIED](pied.md) | yes | yes | n/a |

## Optimizing

Optimizing makes a file smaller and keeps its format. PNG, JPEG and GIF keep
their exact quality, and animations keep every frame.

WebP is decoded and saved again. Lossless files stay lossless, but lossy files
are compressed a second time, so they lose a little quality.
TIFF, BMP and the other formats listed with them are also decoded and saved
again.

## Details by format

| Format | Reading | Writing |
|---|---|---|
| PNG | all bit depths, interlaced, transparency (tRNS), color profiles (iCCP) | picks the smallest palette, bit depth and color type; tries 8 filter strategies; slow, thorough compression in the style of zopfli |
| JPEG | baseline, progressive, CMYK/YCCK, any color subsampling | baseline or progressive, with optimal Huffman tables |
| WebP | lossless, lossy, transparency, animation | lossy (default) or lossless, animation |
| AVIF | AV1 intra (still) frames, 8/10/12-bit, all color subsampling, film grain, grids, transparency | 8/10/12-bit, lossy or lossless, gray, transparency, color profiles; 4:4:4 (default), 4:2:2 or 4:2:0; images over 16384 px are split into a grid |
| HEIC / HEIF | 8-bit (Main), 10-bit (Main10) and 12-bit, grids, transparency, rotation, color profiles | |
| JPEG XL | lossless, lossy, progressive, patches, repacked JPEGs, transparency, 8 and 16-bit, wide gamut, color profiles, first animation frame | |
| GIF | every frame | exact colors when they fit the palette, otherwise reduced; animation |
| SVG | shapes, strokes, gradients, clips, masks, images, simple CSS and text | |

## Not supported yet

- Writing JPEG XL or HEIC.
- JPEG XL files that use splines or 8x upsampling. Film grain is left out, and
  lossy HDR files come out as sRGB.
- TIFF files in CMYK, YCbCr, floating point or BigTIFF form.

## Animation

- Converting between GIF, WebP and animated PNG keeps every frame, its timing
  and the loop count. Any other output format gets only the first frame.
- When you decode an animation, every frame is a full picture, drawn the way
  browsers draw it: the canvas starts transparent, and a first frame marked
  "restore previous" clears back to transparent.
- To save space, only the part of each frame that changed is stored, and
  identical frames in a row become one longer frame.
- GIF pixels are either visible or fully transparent, so partial transparency is
  cut at 50%. GIF timing moves in steps of 10 ms.
- At lower quality settings, GIF frames also skip pixels that are close in color
  to what is already on screen.
- A WebP's background color is ignored, as in browsers.

## AVIF bit depth

Bit depth is how many shades each color channel can hold.

- 8-bit images are saved at 8 bits.
- 16-bit images are saved at 8, 10 or 12 bits, whichever is the smallest that
  holds every value exactly. So a lossless 10 or 12-bit AVIF can be opened and
  saved again without losing anything.
- If no depth holds every value, the image is saved at 10 bits, or at 12 bits
  with `--lossless`. AV1, the codec inside AVIF, stops at 12 bits, so these
  images are not an exact copy even with `--lossless`.

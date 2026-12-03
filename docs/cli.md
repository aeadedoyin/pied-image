# CLI

```sh
pied info a.heic b.png
pied optimize *.png *.jpg -o out/          # lossless, all cores
pied optimize photo.jpg --in-place --strip
pied convert in.heic out.webp -q 85
pied convert *.png --to pied -o packed/
pied bench photo.png
```

| Option | Meaning |
|---|---|
| `-e N` | effort 0..9 (default 6) |
| `-q N` | quality 1..100 for lossy output (default 90) |
| `-j N` | worker threads (default: all cores) |
| `-o DIR` | output directory |
| `--to FMT` | output format for batch convert |
| `--lossless` | lossless WebP or AVIF |
| `--baseline` | baseline JPEG instead of the default progressive |
| `--subsample 420\|422\|444` | JPEG or AVIF chroma subsampling |
| `--strip` | drop metadata |
| `--in-place` | overwrite inputs (written through a temp file) |

## Behavior

- `--strip` keeps the PNG color chunks (sRGB, gAMA, cHRM, iCCP), because
  dropping them changes how the image looks.
- `optimize` never returns a larger file than the input unless `--strip` is set.
- `convert` between GIF, WebP and APNG keeps every frame; other output
  formats get the first frame. `info` lists the frame count of animations.

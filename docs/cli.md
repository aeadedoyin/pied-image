# Command line

```sh
pied info a.heic b.png                     # show details about each file
pied optimize *.png *.jpg -o out/          # shrink files, no quality loss
pied optimize photo.jpg --in-place --strip # replace the file, drop metadata
pied convert in.heic out.webp -q 85        # convert one file
pied convert *.png --to pied -o packed/    # convert many files
pied bench photo.png                       # compare formats on your own file
```

`optimize` needs either `-o DIR` or `--in-place`.

| Option | Meaning |
|---|---|
| `-e N` | effort, 0 (fast) to 9 (smallest file); default 6 |
| `-q N` | quality for lossy output, 1 to 100; default 90 |
| `-j N` | number of threads; default is all cores |
| `-o DIR` | folder to write to (a folder, not a file name) |
| `--to FMT` | output format when converting many files |
| `--lossless` | write lossless WebP or AVIF |
| `--baseline` | write baseline JPEG instead of progressive |
| `--subsample 420\|422\|444` | how much color detail JPEG or AVIF keeps: 444 is all of it, 420 the least |
| `--strip` | remove metadata |
| `--in-place` | replace the input files (written to a temp file first) |

## Good to know

- `optimize` never gives you a bigger file, unless you use `--strip`.
- `optimize` re-encodes lossy WebP files, so they lose a little quality. See
  [Supported formats](formats.md#optimizing).
- `--strip` keeps the PNG data that describes color (sRGB, gAMA, cHRM and iCCP),
  because removing it changes how the image looks.
- Converting between GIF, WebP and animated PNG keeps every frame. Other formats
  get only the first frame. `info` shows how many frames a file has.

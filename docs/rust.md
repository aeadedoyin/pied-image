# Rust

Add the crate to `Cargo.toml`. It has no dependencies, but you need a C compiler
because its build script compiles the C code. Set `CC` and `CFLAGS` to change
the compiler or its flags.

```toml
[dependencies]
pied-image = { git = "https://github.com/aeadedoyin/pied-image" }
```

## Resize and watermark

```rust
use pied::{Fit, Format, Gravity, Options, Overlay, Render, Text};

let info = pied::probe(&bytes)?;                 // reads the header only
let thumb = Render::new()
    .size(1600, 1600)
    .fit(Fit::Inside)
    .without_enlargement()
    .max_pixels(268_000_000)
    .encode(&bytes, Format::Webp, &Options::new().quality(80))?;

let mark = Text::new("Acme Studio").size(200.0).draw()?;
let marked = Render::new()
    .overlay(Overlay::new(&mark).opacity(0.6).gravity(Gravity::SouthEast))
    .encode(&bytes, Format::Jpeg, &Options::new().quality(88))?;
```

`thumb.data` is the finished file and can be used as a `&[u8]`. `thumb.width`
and `thumb.height` are its final size.

- By default, `Render` turns the image upright, converts it to sRGB and rejects
  JPEGs that are cut off. You can reuse one `Render` and share it between
  threads.
- `Overlay::stamp` scales, rotates and repeats a mark, for tiled watermarks.
- `decode`, `convert` and `optimize` skip those steps and use the image as it is
  stored in the file.

## Async code and servers

Every call blocks until it is done. In async code, move it to a blocking thread:

```rust
let out = tokio::task::spawn_blocking(move || {
    Render::new().width(800).encode(&bytes, Format::Avif, &Options::new())
})
.await??;
```

Each call uses every core by default. If your server handles many requests at
once, call `pied::set_concurrency(4)` at startup so they don't compete for
cores.

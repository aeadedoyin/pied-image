# Rust

The crate has no dependencies. Its build script compiles the C sources with
the system C compiler (`CC` and `CFLAGS` are honored).

```toml
[dependencies]
pied-image = { git = "https://github.com/aeadedoyin/pied-image" }
```

```rust
use pied::{Fit, Format, Gravity, Options, Overlay, Render, Text};

let info = pied::probe(&bytes)?;                 // header only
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

`thumb.data` can be used as a `&[u8]`. `thumb.width` and `thumb.height` are the final size.

- `Render` fixes orientation, converts to sRGB and rejects truncated JPEGs
  unless told otherwise. It can be reused and shared between threads.
- `Overlay::stamp` scales, rotates and repeats a mark, for tiled watermarks.
- `decode`, `convert` and `optimize` work on files as stored.

Calls block. In async code, wrap them:

```rust
let out = tokio::task::spawn_blocking(move || {
    Render::new().width(800).encode(&bytes, Format::Avif, &Options::new())
})
.await??;
```

Each call uses every core by default. Call `pied::set_concurrency(4)` once at
startup when many requests run at the same time.

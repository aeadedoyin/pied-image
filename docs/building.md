# Building

```sh
make            # build/pied (CLI), build/pied.node (addon), build/libpied.a
make test       # JS tests under Node and Bun
make test-rust  # the Rust crate
make NATIVE=1   # -march=native, for local benchmarking only
```

Works with gcc or clang on macOS and Linux. The addon declares the Node-API
functions itself, so it needs no node headers and no node-gyp. To use it from
another project, run `npm install /path/to/pied-image`; the install step runs `make`.

`npm run prebuild` fills `prebuilds/` with addons for macOS and Linux (glibc and
musl), on ARM and x86. The Linux ones build in Docker. A package packed after
that installs without a compiler, which is what slim images and Bun need: Bun
skips install scripts unless the package is in `trustedDependencies`.


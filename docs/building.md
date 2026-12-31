# Building and installing

You need `make` and a C compiler (gcc or clang), on macOS or Linux.

```sh
make            # builds everything into build/
make test       # runs the JS tests on Node and Bun
make test-rust  # tests the Rust crate
make NATIVE=1   # tuned for your own CPU; use for local benchmarks only
```

`make` creates:

- `build/pied`, the command line tool
- `build/pied.node`, the addon for Node and Bun
- `build/libpied.a`, the C library

## Using it in a Node or Bun project

```sh
npm install /path/to/pied-image
```

This runs `make` for you. You don't need node-gyp or the Node headers, because
the addon declares the Node functions it uses itself.

## Installing without a compiler

Small Docker images often have no compiler, and Bun skips install scripts unless
the package is listed in `trustedDependencies`. For both cases, build the addons
ahead of time:

```sh
npm run prebuild
```

This fills `prebuilds/` with addons for macOS and Linux (glibc and musl), on ARM
and x86. The Linux ones are built in Docker, so Docker must be available. If you
pack the package after this step, it installs without compiling anything.

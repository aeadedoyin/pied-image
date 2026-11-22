# Building

```sh
make            # build/pied (CLI), build/pied.node (addon), build/libpied.a
make test       # JS tests under Node and Bun
make NATIVE=1   # -march=native, for local benchmarking only
```

Works with gcc or clang on macOS and Linux. The addon declares the Node-API
functions itself, so it needs no node headers and no node-gyp. To use it from
another project, run `npm install /path/to/pied-image`; the install step runs `make`.


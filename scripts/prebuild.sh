#!/bin/sh
# Fills prebuilds/ for npm: macOS here, Linux in Docker.
# usage: prebuild.sh [darwin-arm64|darwin-x64|linux-x64|linux-arm64[-musl]]...
set -e
cd "$(dirname "$0")/.."
[ $# -gt 0 ] || set -- darwin-arm64 darwin-x64 linux-arm64 linux-x64 \
  linux-arm64-musl linux-x64-musl

for target; do
  out=prebuilds/$target
  mkdir -p "$out"
  case $target in *arm64*) plat=arm64 ;; *) plat=amd64 ;; esac
  case $target in
  darwin-*)
    arch=$([ $plat = arm64 ] && echo arm64 || echo x86_64)
    obj=$(mktemp -d)
    for c in src/*.c; do
      case $c in src/cli.c) continue ;; esac
      echo "$c"
    done | xargs -P 8 -I{} sh -c 'cc -O2 -std=gnu11 -fPIC -ffp-contract=off \
      -mmacosx-version-min=11.0 -Isrc -arch "$1" -c "$2" \
      -o "$3/$(basename "$2" .c).o"' _ "$arch" {} "$obj"
    cc -arch "$arch" -mmacosx-version-min=11.0 -bundle \
      -undefined dynamic_lookup "$obj"/*.o -o "$out/pied.node"
    rm -r "$obj"
    ;;
  *-musl)
    # Emulated where the host differs; gcc can crash there, hence the retries.
    COPYFILE_DISABLE=1 tar -cf - src Makefile | docker run -i --rm \
      --platform "linux/$plat" alpine:3 sh -c "apk add -q gcc make musl-dev &&
        mkdir /w && cd /w && tar -xf - 2>/dev/null &&
        { make -j4 build/pied.node || make build/pied.node ||
          make build/pied.node; } >&2 &&
        strip build/pied.node && cat build/pied.node" >"$out/pied.node.tmp"
    mv "$out/pied.node.tmp" "$out/pied.node"
    ;;
  *)
    # Cross-compiled on the oldest supported Debian, which sets the glibc floor.
    cpu=$([ $plat = arm64 ] && echo aarch64 || echo x86-64)
    bin=$([ $plat = arm64 ] && echo aarch64 || echo x86_64)-linux-gnu
    COPYFILE_DISABLE=1 tar -cf - src Makefile | docker run -i --rm \
      debian:bookworm-slim sh -c "{ apt-get update -qq &&
        apt-get install -yqq make libc6-dev gcc-$cpu-linux-gnu \
          libc6-dev-$plat-cross; } >&2 &&
        mkdir /w && cd /w && tar -xf - 2>/dev/null &&
        make -j6 CC=$bin-gcc build/pied.node >&2 &&
        $bin-strip build/pied.node && cat build/pied.node" >"$out/pied.node.tmp"
    mv "$out/pied.node.tmp" "$out/pied.node"
    ;;
  esac
  echo "$target $(wc -c <"$out/pied.node") bytes"
done

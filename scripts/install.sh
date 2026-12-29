#!/bin/sh
# Compiles only when no prebuilt addon loads on this machine.
cd "$(dirname "$0")/.." || exit 1
if [ -d prebuilds ]; then
  for js in node bun; do
    command -v "$js" >/dev/null 2>&1 && "$js" js/index.js 2>/dev/null && exit 0
  done
fi
exec make

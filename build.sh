#!/bin/sh
# Compiles src/core.c to lib/core.wasm (needs clang with the wasm32 target + ziglang for wasm-ld)
set -e
cd "$(dirname "$0")"
[ -x tools/venv/bin/python ] || { python3 -m venv tools/venv && tools/venv/bin/pip -q install ziglang==0.17.1; }
clang --target=wasm32 -O3 -ffreestanding -nostdlib -Wall -ffp-contract=off -fno-math-errno \
  -msimd128 -matomics -mbulk-memory -mmutable-globals -c src/core.c -o src/core.o
tools/venv/bin/python -m ziglang wasm-ld src/core.o -o lib/core.wasm --no-entry --import-memory --shared-memory \
  --initial-memory=134217728 --max-memory=2147483648 -z stack-size=262144 \
  --export=__stack_pointer --export=__heap_base --export=frame_ptr --export=run_frame
ls -l lib/core.wasm

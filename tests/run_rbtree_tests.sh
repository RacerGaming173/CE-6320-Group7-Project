#!/usr/bin/env bash
# Builds and runs the red-black tree allocator tests at -O2 and with ASan/UBSan.
# Dev-only, not called by run.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-$(command -v g++ || command -v clang++)}
mkdir -p build

flags=(-std=c++17 -Wall -Wextra -Werror -DHEAP_CHECK -Isrc)
sources=(src/heap.cpp src/rbtree_alloc.cpp tests/test_rbtree_alloc.cpp)

echo "== release (-O2) =="
"$CXX" "${flags[@]}" -O2 "${sources[@]}" -o build/test_rbtree_alloc
./build/test_rbtree_alloc "${1:-100000}"

echo "== debug (-O0 -g, address + undefined sanitizers) =="
"$CXX" "${flags[@]}" -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "${sources[@]}" -o build/test_rbtree_alloc_asan
./build/test_rbtree_alloc_asan "${2:-20000}"

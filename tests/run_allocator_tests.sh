#!/usr/bin/env bash
# Builds and runs the free-list policy tests at -O2 and with ASan/UBSan.
# Dev-only, not called by run.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-$(command -v g++ || command -v clang++)}
mkdir -p build

flags=(-std=c++17 -Wall -Wextra -Werror -DHEAP_CHECK -Isrc)
sources=(src/heap.cpp src/free_list_allocator.cpp tests/test_free_list_allocator.cpp)

echo "== release (-O2, heap and policy checks enabled) =="
"$CXX" "${flags[@]}" -O2 "${sources[@]}" -o build/test_free_list_allocator
./build/test_free_list_allocator "${1:-100000}"

echo "== debug (-O0 -g, address + undefined sanitizers) =="
"$CXX" "${flags[@]}" -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "${sources[@]}" -o build/test_free_list_allocator_asan
./build/test_free_list_allocator_asan "${2:-20000}"

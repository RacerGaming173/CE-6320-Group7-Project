#!/usr/bin/env bash
# Builds and runs the block table tests twice: optimized and with ASan/UBSan.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-$(command -v g++ || command -v clang++)}
mkdir -p build

flags=(-std=c++17 -Wall -Wextra -Werror -Isrc)
sources=(src/block_table.cpp tests/test_block_table.cpp)

echo "== release (-O2) =="
"$CXX" "${flags[@]}" -O2 "${sources[@]}" -o build/test_block_table
./build/test_block_table "${1:-100000}"

echo "== debug (-O0 -g, address + undefined sanitizers) =="
"$CXX" "${flags[@]}" -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "${sources[@]}" -o build/test_block_table_asan
./build/test_block_table_asan "${2:-20000}"

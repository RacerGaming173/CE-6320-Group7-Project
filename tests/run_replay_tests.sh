#!/usr/bin/env bash
# Builds and runs the trace reader and replay tests at -O2 and with ASan/UBSan,
# then replays a prefix of every bundled trace through allocsim with the heap
# checker after every op. Dev-only, not called by run.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
CXX=${CXX:-$(command -v g++ || command -v clang++)}
PREFIX_OPS=${1:-10000}
mkdir -p build/traces build/test_scratch build/test_results

lib=()
for f in src/*.cpp; do [ "$f" = src/main.cpp ] || lib+=("$f"); done
flags=(-std=c++17 -Wall -Wextra -Werror -DHEAP_CHECK -Isrc)
sanitize=(-O0 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined)

echo "== release (-O2) =="
"$CXX" "${flags[@]}" -O2 "${lib[@]}" tests/test_replay.cpp -o build/test_replay
./build/test_replay build/test_scratch

echo "== debug (-O0 -g, address + undefined sanitizers) =="
"$CXX" "${flags[@]}" "${sanitize[@]}" "${lib[@]}" tests/test_replay.cpp -o build/test_replay_asan
./build/test_replay_asan build/test_scratch

echo "== allocsim with HEAP_CHECK and sanitizers, first $PREFIX_OPS ops of each trace =="
"$CXX" "${flags[@]}" "${sanitize[@]}" src/*.cpp -o build/allocsim_check
for gz in traces/*.trace.gz; do
    out="build/traces/$(basename "$gz" .gz)"
    if [ ! -s "$out" ] || [ "$gz" -nt "$out" ]; then
        gzip -dc "$gz" > "$out.tmp"
        mv "$out.tmp" "$out"
    fi
done
./build/allocsim_check --stats traces/stats.csv --max-ops "$PREFIX_OPS" --check-every 1 \
    build/test_results build/traces/*.trace

#!/usr/bin/env bash
# Compiles the simulator, replays every bundled trace through every policy,
# writes results/metrics.csv, results/fragmentation.csv, and results/summary.txt,
# then draws SVG charts into results/plots/. Takes no arguments.
set -euo pipefail
cd "$(dirname "$0")"

if command -v g++ >/dev/null 2>&1; then
    CXX=g++
elif command -v clang++ >/dev/null 2>&1; then
    CXX=clang++
else
    echo "run.sh: neither g++ nor clang++ was found" >&2
    exit 1
fi

mkdir -p build/traces results/plots

echo "== compiling with $CXX =="
"$CXX" -std=c++17 -Wall -Wextra -O2 -Isrc src/*.cpp -o build/allocsim

echo "== decompressing traces into build/traces =="
for gz in traces/*.trace.gz; do
    out="build/traces/$(basename "$gz" .gz)"
    if [ ! -s "$out" ] || [ "$gz" -nt "$out" ]; then
        gzip -dc "$gz" > "$out.tmp"
        mv "$out.tmp" "$out"
    fi
done

echo "== replaying =="
./build/allocsim --stats traces/stats.csv results build/traces/*.trace

# The charts are extra; a plotting failure must not fail the run.
echo "== plotting =="
if "$CXX" -std=c++17 -Wall -Wextra -O2 src/plot/plot_results.cpp -o build/plot_results &&
    ./build/plot_results results; then
    :
else
    echo "run.sh: plotting failed; the CSV results and summary are complete" >&2
fi

echo "Done. See results/summary.txt and results/plots/"

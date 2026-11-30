# Dynamic Memory Allocator Simulator (CE 6320, Group 7)

This project implements `malloc`, `free`, and `realloc` on a simulated heap and
compares free-block management policies by replaying real allocation traces
from [mimalloc-bench](https://github.com/daanx/mimalloc-bench).

## Directory structure

```
.
├── README.md
├── run.sh                   compiles, replays every trace through every policy,
│                            writes results/ and results/plots/ (the grading entry
│                            point, no arguments)
├── src/                     simulator sources
│   ├── main.cpp             allocsim driver: runs each trace x policy, writes results
│   ├── trace.h, trace.cpp   trace reader (strict parser) and stats.csv lookup
│   ├── replay.h, replay.cpp timed replay loop and metrics
│   ├── heap.h, heap.cpp     simulated heap: sbrk-style growth, boundary tags,
│   │                        split/coalesce primitives, heap checker (HEAP_CHECK)
│   ├── allocator.h, .cpp    common policy interface (init/malloc/free/realloc,
│   │                        stats counters) and make_allocator(name)
│   ├── free_list_allocator.h, .cpp  implicit, explicit (LIFO), segregated first fit
│   ├── rbtree_alloc.h, .cpp         red-black tree best fit
│   ├── block_table.h, .cpp  trace-ID map for the replay harness: a hash table
│   │                        with linear probing (trace ID to live-block record)
│   └── plot/plot_results.cpp  separate program: SVG charts from results/*.csv
├── tests/                   dev-only tests, NOT called by run.sh
│   ├── test_heap.cpp        heap tests (unit, checker negative, random stress)
│   ├── run_tests.sh         builds + runs the heap tests at -O2 and with ASan/UBSan
│   ├── test_free_list_allocator.cpp  free-list policy tests (unit, corruption, stress)
│   ├── run_allocator_tests.sh        builds + runs them at -O2 and with ASan/UBSan
│   ├── test_block_table.cpp          block table tests (unit, tombstones, resize, and
│   │                                 a random stress run checked against std::unordered_map)
│   ├── run_block_table_tests.sh      builds + runs them at -O2 and with ASan/UBSan
│   ├── test_rbtree_alloc.cpp         red-black tree policy tests (best fit, checker
│   │                                 corruption, random stress vs. brute-force best fit)
│   ├── run_rbtree_tests.sh           builds + runs them at -O2 and with ASan/UBSan
│   ├── test_replay.cpp               trace reader errors, stats.csv lookup, replay metrics
│   ├── run_replay_tests.sh           runs them, then heap-checked allocsim on trace prefixes
│   └── replay_allocator_trace.cpp    replays one trace through any policy with checks
├── traces/                  bundled workloads (input data for run.sh)
│   ├── *.trace.gz           one gzip'd text trace per benchmark
│   ├── stats.csv            statistics of the bundled (truncated) traces
│   └── stats_full.csv       statistics of the complete, untruncated runs
└── tools/                   dev-machine capture tooling, NOT called by run.sh
    ├── shim/alloctrace.c    LD_PRELOAD shim that logs malloc/free/realloc/...
    ├── convert/trace_convert.cpp  cleans raw traces, validates, computes stats
    ├── build_bench.sh       fetches + builds mimalloc-bench programs, redis, tools
    ├── capture.sh           runs each benchmark under the shim -> traces/*.trace.gz
    └── verify_traces.sh     strictly re-validates every bundled trace (portable)
```

`build/` (binaries, decompressed traces) and `results/` are generated and not
committed.

## How to run

```bash
bash run.sh
```

It needs bash, gzip, and g++ or clang++ with C++17, and takes no arguments.
It compiles `src/*.cpp` into `build/allocsim`, decompresses `traces/*.trace.gz`
into `build/traces/`, and replays every trace through the four policies
(`implicit`, `explicit`, `segregated`, `rbtree`). A full run takes about a
minute, most of it the implicit policy on larson1 and redis. The implicit
policy is skipped on alloc-test1, where it would take far longer, and is
reported as `n/a`. malloc-large needs about 550 MB of memory.

It writes three files:

- `results/summary.txt` has a table per trace with throughput, utilization,
  fragmentation, blocks examined per fit search, and heap size for each policy.
- `results/metrics.csv` has one row per trace and policy with every measured
  value, including the allocator counters and hash table probes.
- `results/fragmentation.csv` has about 200 heap samples per trace and policy
  (live bytes, heap bytes, free bytes, largest free block).

It then compiles `src/plot/plot_results.cpp` and draws seven SVG charts from
those CSVs into `results/plots/`. The plotter uses only the C++ standard
library, so no plotting tool is needed. If plotting fails, `run.sh` prints a
warning and still succeeds, because the CSVs and summary are already complete.
Open the SVGs in a browser. Hovering a mark shows its value, and the charts
follow the browser's light or dark mode.

| Chart | Shows |
|---|---|
| `utilization.svg`, `throughput.svg`, `fragmentation.svg`, `blocks_per_search.svg` | one panel per trace, one bar per policy |
| `probes_per_search.svg` | hash table probes per search, one bar per trace |
| `fragmentation_over_time.svg`, `heap_over_time.svg` | one panel per trace, one line per policy over the trace's ops |

To redraw the charts from existing results without replaying, run
`./build/plot_results results`.

The metrics are defined as follows:

- **Throughput** is ops per second over the replay loop only. The clock stops
  for trace parsing and fragmentation sampling. It includes the trace-ID hash
  table, which does identical work for every policy.
- **Utilization** is the peak of live requested bytes divided by the final heap
  size. The heap never shrinks, so the final size is the peak.
- **Fragmentation** is 1 - largest free block / total free bytes, from a walk
  over every heap block at about 200 evenly spaced points per trace.
- **Blocks per search** is the blocks or tree nodes a policy examines per fit
  search. **Probes per search** is the hash table slots visited per insert,
  lookup, or remove.

As a replay check, `allocsim` compares each run's op count, peak live bytes,
and peak live blocks with `traces/stats.csv`. These numbers depend only on the
trace, so any mismatch means a simulator bug. On a mismatch `run.sh` exits
nonzero and `summary.txt` says which trace failed.

## Running the tests

To run the tests on Linux or WSL with g++ or clang++:

```bash
bash tests/run_tests.sh              # heap only, default 100000 random stress ops
bash tests/run_allocator_tests.sh    # free-list policies
bash tests/run_block_table_tests.sh  # trace-ID hash table
bash tests/run_rbtree_tests.sh       # red-black tree policy
bash tests/run_replay_tests.sh       # trace reader, replay metrics, heap-checked prefixes
```

In `HEAP_CHECK` builds, the red-black tree's `check()` verifies the tree
itself as well as the heap. It checks (size, offset) order, parent links, a
black root, no red node with a red parent, equal black heights, the height
bound, and that the tree holds exactly the heap's free blocks.
`run_rbtree_tests.sh` corrupts the tree nine ways to show the checker catches
each one. It also compares every malloc in a 100,000-op random run against a
brute-force best-fit scan.

`run_replay_tests.sh` ends by building `allocsim` with `HEAP_CHECK` and the
sanitizers and replaying the first 10,000 ops of each trace with a full heap
check after every op. Pass a number to change the prefix length. The same
binary takes `--policy NAME`, `--max-ops N`, `--samples N`, and
`--check-every N` for debugging a single policy or trace.

The heap tests use no allocation policy. They call the heap's primitives
(`extend`, `split`, `set_alloc`, `coalesce`) directly and run the heap checker
after every operation.

To replay one bundled trace through a policy (`implicit`, `explicit`,
`segregated`, or `rbtree`) with heap checks and payload checks:

```bash
g++ -std=c++17 -O2 -DHEAP_CHECK -Isrc src/heap.cpp src/allocator.cpp src/free_list_allocator.cpp \
    src/rbtree_alloc.cpp tests/replay_allocator_trace.cpp -o build/replay
gzip -dc traces/redis.trace.gz | ./build/replay rbtree 0 0   # POLICY OP_LIMIT RESERVE_BYTES
```

malloc-large needs about 520 MB of simulated heap. Pass `805306368` as
`RESERVE_BYTES` for it so the vector doesn't double while growing.

## Simulated heap layout

The heap is a `std::vector<uint8_t>` that only grows, through `heap_extend`
(the `sbrk` analogue). Blocks are named by the **offset of their header**.
Block offsets and sizes are multiples of 16, and the minimum block is 32 B
(header + `prev` + `next` + footer).

```
0        8        16                                    brk-8      brk
| pro hdr| pro ftr| block | block | ... | block |  epilogue hdr  |
```

- Every block has a header and a footer, each storing `size | flags`. Bit 0
  means allocated; bit 1 means the previous block is allocated. Bit 1 is kept
  accurate now so that footer elimination can be added later.
- The payload starts at `offset + 8`. A free block keeps its explicit-list
  links at `offset + 8` (`prev`) and `offset + 16` (`next`).
- `coalesce(off, remove_free)` is policy-independent. It calls back for each
  free neighbour so the policy can unlink it before it is absorbed.

## Trace format (parsing contract)

Each `traces/<name>.trace.gz` decompresses (`gzip -dc`) to plain ASCII text,
one operation per line:

```
a <id> <size>              malloc(size). Also calloc (size = n*elem) and memalign-family
r <old_id> <size> <new_id> realloc(old, size) returned new_id (new_id == old_id: in place)
f <id>                     free(id)
```

- `<id>`: the pointer value from the captured run in lowercase hex, without `0x`
  (e.g. `5641a2b3c4d0`). It is only an identifier. Map it to your heap offset
  with the allocation-map hash table. An ID can appear again after it is
  freed, because the original allocator reused the address.
- `<size>`: requested payload bytes in decimal. `a` may have size `0`
  (`malloc(0)`); `r` always has size > 0.
- Exactly one space separates fields, every line ends in `\n`, and the file
  has no comments, headers, or blank lines.

The validator (`trace_convert --check`) enforces these guarantees on every
bundled trace:

- every `f <id>` and every `r <old_id> ...` names a currently live id;
- every `a <id>` and every `r ... <new_id>` (with `new_id != old_id`) names an
  id that is **not** live;
- blocks still live at the end are never freed. The program leaked them, or
  the trace was truncated. The simulator should leave them allocated.

So any unknown-ID free the simulator sees means a bug in the simulator, not in
the trace. The shim records alignment requests (`posix_memalign` etc.) as
plain `a` and drops the alignment. None of the bundled workloads depend on it.

Minimal C++ reader:

```cpp
char op; std::string id, nid; uint64_t sz;
while (in >> op) {
    if (op == 'a')      { in >> id >> sz; /* malloc */ }
    else if (op == 'r') { in >> id >> sz >> nid; /* realloc */ }
    else /* 'f' */      { in >> id; /* free */ }
}
// ids: std::stoull(id, nullptr, 16)
```

## Bundled workloads

Each trace is the **first 2,000,000 operations** of the run (malloc-large is
complete). `stats_full.csv` has the statistics of the full runs.

| trace | program (args as in mimalloc-bench `bench.sh`) | bundled ops | full-run ops | size p50 / p99 / max (B) | peak live (bundled) | character |
|---|---|---|---|---|---|---|
| cfrac | `cfrac 17545186520507317056371138836327483792789528` | 2.0M | 183M | 18 / 44 / 2608 | 10.7 KB, 218 blocks | tiny bignum objects, rapid churn |
| espresso | `espresso largest.espresso` | 2.0M | 66.7M | 48 / 840 / 55072 | 352 KB, 3894 blocks | logic minimizer (EDA), mixed sizes, some realloc |
| alloc-test1 | `alloc-test 1` | 2.0M | 100M | 9 / 440 / 4 MiB | 7.9 MB, 131071 blocks | random-position, Pareto-like sizes; large live set |
| larson1 | `larson 5 8 1000 5000 100 4141 1` | 2.0M | 95.7M | 503 / 990 / 73728 | 2.7 MB, 5006 blocks | server simulation, uniform 8–1000 B |
| redis | `redis-server` driven by `redis-benchmark -r 1000000 -n 100000 -P 16 lpush a 1 2 3 4 5 lrange a 1 5` | 2.0M | 3.3M | 26 / 7999 / 324096 | 4.9 MB, 13819 blocks | real server; 27% of ops are realloc (mostly in place) |
| malloc-large | `malloc-large` | 4001 | 4001 | 16 MB / 26 MB / 26 MB | 417 MB, 22 blocks | 5–25 MiB blocks; heap extension and big coalesces |

Notes:
- **malloc-large needs about 420 MB of simulated heap** if the heap is a real
  `std::vector<uint8_t>`. The grader's machine needs that much free memory.
- The 2M-op prefix of cfrac and alloc-test1 is mostly program start-up and
  ramp-up (alloc-test1 fills its 131K-slot table, then churns). Re-capture with
  a larger `MAX_OPS` if a longer steady state is needed.
- barnes (also in mimalloc-bench) is not bundled. It makes 20 allocations up
  front and never frees, so it doesn't exercise free-block management.
- We ran the multithreaded benchmarks (alloc-test, larson) with 1 thread. The
  shim's lock serializes the few calls redis makes from background threads.

## How the traces were captured (reproducibility)

Captured on Ubuntu 24.04 (WSL2), gcc 13, glibc malloc, mimalloc-bench commit
`37e0c534e17d98a073448cc3626e726afd5be046`, redis 6.2.7 built with `MALLOC=libc`
(otherwise its bundled jemalloc would bypass the shim). The build needs
neither sudo nor cmake.

```bash
bash tools/build_bench.sh          # clone/build into ~/alloctrace (WORK=... to change)
bash tools/capture.sh              # all benchmarks -> traces/*.trace.gz + stats
MAX_OPS=5000000 bash tools/capture.sh espresso   # re-capture one with a longer prefix
bash tools/verify_traces.sh        # re-check bundled traces (any machine with g++)
```

Each trace goes through four steps:

1. `LD_PRELOAD=alloctrace.so <program>` writes a raw trace.
2. `trace_convert` cleans the raw trace and truncates it. Cleaning drops frees
   of pointers allocated before the shim loaded, rewrites `realloc` of an
   unknown pointer as `a`, and inserts a free if the allocator hands out a
   live id again.
3. `trace_convert --check` re-validates the result in strict mode.
4. `gzip -9` compresses it.

The cleaning step changed nothing on any bundled workload. It found 0 unknown
frees and made 0 repairs.

The shim hooks `malloc`, `calloc`, `realloc`, `free`, `posix_memalign`,
`aligned_alloc`, `memalign`, `valloc`, and `pvalloc`. C++ `new` and `delete`
reach these through libstdc++. The hooks avoid stdio. They write records to a
1 MiB buffer and flush it with `write(2)`. A thread-local guard prevents
recursion, and a static arena serves `dlsym`'s bootstrap allocations. The shim
holds one global mutex across the real call and the log write, so the trace
order matches the real heap order. Output goes to `$ALLOCTRACE_OUT.<pid>`.

## Workload sources and licenses

The benchmark programs come from mimalloc-bench's `bench/` directory, and each
carries its own license (see the files there). cfrac and espresso are from
Grunwald, Zorn, and Henderson (PLDI 1993); larson is from Larson and Krishnan
(ISMM 1998); alloc-test and malloc-large were contributed to mimalloc-bench;
redis is BSD-3-Clause.

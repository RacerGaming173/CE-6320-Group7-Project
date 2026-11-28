# Free-list allocator handoff

The simulator has three free-list policies behind the common C++17 `Allocator`
interface.
Implicit first fit walks the physical heap. Explicit first fit walks a single
LIFO list of free blocks. Segregated first fit walks size-class lists, starting
with the smallest class that can satisfy the adjusted request. The policies share
the same block layout, growth rule, split threshold, coalescing, and realloc
behavior.

## Files and integration

| File | Role |
| --- | --- |
| `src/allocator.h`, `src/allocator.cpp` | Common `Allocator` interface for every policy, `AllocStats` counters, and `make_allocator(name)` |
| `src/free_list_allocator.h`, `src/free_list_allocator.cpp` | The three free-list policies, list management, and optional structural checks |
| `src/rbtree_alloc.h`, `src/rbtree_alloc.cpp` | Red-black tree best fit, behind the same interface |
| `src/heap.h`, `src/heap.cpp` | Heap, plus `absorb_next_free` and `is_allocated_block` |
| `tests/test_free_list_allocator.cpp`, `tests/run_allocator_tests.sh` | Deterministic, randomized, and sanitizer tests |
| `tests/replay_allocator_trace.cpp` | Correctness-only replay of bundled traces from standard input, for any policy |

Every policy derives from `Allocator` and works on header offsets only. The
replay harness owns the trace ID map. Construct one allocator per simulation
and keep its live header offsets in that map. A captured realloc can keep or
change its ID regardless of whether the simulator's offset changes. After a
successful nonzero realloc, update both the mapping key if needed and its
offset. Keep the old mapping after a failed realloc. Remove a mapping when its
allocation is freed. A recorded zero-size allocation still gets a mapping.

```cpp
#include "allocator.h"

std::unique_ptr<Allocator> allocator = make_allocator("segregated");
const uint64_t block = allocator->malloc(24);
if (block != Allocator::NIL) {
    allocator->payload_data(block)[0] = 42;
    if (!allocator->free(block)) { /* simulator bug: stop */ }
}
```

| API | Contract |
| --- | --- |
| `make_allocator(name)` | Returns `implicit`, `explicit`, `segregated`, or `rbtree`, or `nullptr` for an unknown name. |
| `init(reserve_bytes = 0)` | Discards allocations and statistics and restores the prologue and epilogue. The reservation sets host vector capacity. A failed reservation throws and leaves the current state intact. |
| `malloc(bytes)` | Returns an allocated header offset. A zero-byte request occupies a minimum-size block. Size overflow or failed heap growth returns `NIL`. |
| `free(block)` | Releases a live block and immediately coalesces. Returns `false` and changes nothing if `block` is not an allocated block, including `NIL`. The harness treats `false` as a simulator bug. |
| `realloc(block, bytes)` | Returns the resulting header offset. `realloc(NIL, bytes)` calls `malloc(bytes)`, including for zero bytes. For a live offset, zero bytes releases it and returns `NIL`. Failure for a positive request leaves the old allocation and data intact. |
| `payload_data(block)` | Requires a live header offset. Reacquire the pointer after any operation that might grow or reset the vector. |
| `heap()` | Read-only access to heap metadata, capacity per block, and extension counters. |
| `stats()` | `AllocStats` counters: mallocs, frees, reallocs, in-place reallocs, fit searches, blocks or tree nodes examined, and fit misses. |
| `check(error)` | Available when all translation units are compiled with `-DHEAP_CHECK`. Runs the heap checker and verifies the policy's free structure. |

`Heap::NIL` is the all-ones sentinel. Offset zero is the prologue. The API
expects a live header offset returned by the same allocator.
`Heap::is_allocated_block` rejects out-of-range or misaligned offsets, free
blocks, and implausible or mismatched tags. A rejected free returns `false`,
and a rejected realloc returns `NIL`. This constant-time check cannot
authenticate arbitrary aligned interior offsets or distinguish a stale offset
from an allocation that reused it. Callers should manage lifetimes through
their live ID map.

## Heap layout and invariants

The existing heap grows a `std::vector<uint8_t>`. The prologue occupies offsets
0 through 15, the first real header starts at 16, and the last word is an allocated
zero-size epilogue header. Real block sizes and header offsets are multiples of
16. Each block has an 8-byte header and an 8-byte footer containing its total
size and flags. Bit 0 marks the current block allocated and bit 1 records its
physical predecessor's allocation state. Payload begins 8 bytes after its header.
A 32-byte minimum leaves 16 bytes for two 8-byte list links when a block is free.

After each operation, real blocks fit within the heap, matching header and
footer tags describe a nonoverlapping sequence, and previous-allocation flags
match the physical neighbors. Adjacent free blocks are merged. Each free block
appears once in the relevant linked structure, and each list node is a free
physical block. For segregated lists, the node's size also determines its bin.
The checker collects actual free headers after `Heap::check` validates the
physical layout. It consumes each header once when walking the lists, checking
the backlink and bin before proceeding. Repeated, missing, allocated, and stale
entries fail the check.

## How the three policies find space

- **Implicit** starts at `Heap::FIRST_BLOCK`, advances by the size in each
  physical header, skips allocated blocks, and stops at the first fitting free
  block or the epilogue. There are no free-list links to maintain.
- **Explicit** starts at one free-list head and visits only free blocks. Inserting
  a free block at the head makes it the first candidate for subsequent
  allocations. Removing a known block reconnects its neighbors, updating the
  head if necessary. LIFO can reuse recently freed space, but a newly freed
  larger block can be picked ahead of a closer fit deeper in the list. The
  resulting fragmentation depends on the workload.
- **Segregated** uses the same LIFO list operations per bin. A binary search
  selects the first inclusive upper bound at least as large as the total block
  size. A request starts in that bin, compares actual block sizes in LIFO order
  and then moves upward through bins on a miss. This reduces the number of
  undersized blocks searched and can reserve larger blocks for larger requests.
  Selection within a bin still depends on insertion order.

The 23 bins have inclusive upper bounds of 32 B, 48 B, then powers of two from
64 B through 32 MiB, plus one open-ended bin. The first three bins distinguish
the three smallest aligned block sizes, common in the small-object traces.
Doubling then covers a wide range, including the roughly 25 MiB maximum block
size in `malloc-large`, with one table and one search rule. A request is rounded
to heap alignment only. Bin bounds index free blocks and do not determine the
allocated size.

## Allocation, free, and realloc walkthrough

1. **Allocation.** Check that adding the 16-byte overhead and rounding up to
   16-byte alignment cannot overflow. Use at least 32 bytes. Search the policy's
   free structure and unlink the selected block before modifying its tags. On
   a miss, grow the heap by the larger of 4 KiB and the requested block size
   minus any trailing free space, then coalesce the new segment with that
   trailing block. The 4 KiB minimum groups small requests, and subtracting the
   trailing space avoids requesting it twice for a large block. The shared
   `GROWTH_CHUNK` constant controls the minimum. Allocate from the front and
   split if at least 32 bytes remain.
2. **Free.** Clear the allocation flag. `Heap::coalesce` discovers the
   predecessor via its footer if the previous-allocation bit is clear and finds
   the successor by adding the current block size. Its callback unlinks each
   free neighbor before that neighbor's tags or links are absorbed. Insert the
   merged range once, using its new size for bin selection.
3. **Realloc.** A request that fits keeps its offset, splitting and coalescing
   any valid tail. For a larger request, use a sufficiently large free
   successor if present. Unlink it, call `Heap::absorb_next_free`, then split
   if possible. That primitive preserves the allocated block's predecessor bit
   and updates the resulting successor's bit. It leaves a free predecessor
   intact. Otherwise, allocate a replacement and reacquire both payload
   addresses before copying. Release the old block after the copy completes.

For example, on an empty heap `malloc(24)` adjusts 24 + 16 to a 48-byte
block. A 4,096-byte extension gives header offset 16 and payload offset 24.
The 4,048-byte remainder starts at header offset 64. `malloc(16)` then uses
a 32-byte block at 64, leaving a 4,016-byte tail at 96. Calling `free(16)`
leaves a 48-byte free block between the prologue and the allocated block at 64.
Calling `free(64)` merges the free predecessor and successor, restoring
one 4,096-byte free block at 16. In the explicit list the merged block becomes
the head. In the segregated lists it enters the 4,096-byte bin.

## Complexity

Let *n* be real physical blocks, *f* free physical blocks, *k* bins, *b* the
nodes examined in the starting bin, and *p* bytes copied on a moving realloc.
A nonempty larger bin has a fit at its head, because all sizes in that bin
exceed the starting bin's upper bound.

| Operation | Implicit | Explicit | Segregated |
| --- | --- | --- | --- |
| Find a fit, worst case | O(n) | O(f) | O(log k + k + b), with b ≤ f |
| Insert a free block | No list work | O(1) | O(log k) to classify, O(1) to link |
| Remove a known free block | No list work | O(1) | O(log k) worst case for a bin head, O(1) to unlink |
| Discover physical neighbors, split or merge tags | O(1) | O(1) | O(1) |
| Deallocation including free-structure maintenance | O(1) | O(1) | O(log k) |
| In-place realloc including free-structure maintenance | O(1) | O(1) | O(log k) |
| Moving realloc without vector growth | O(n + p) | O(f + p) | O(log k + k + b + p) |

Allocation combines the fit search, constant-time block placement, and
applicable link updates. A missed fit can also extend the vector. Extension
initializes the appended bytes and may copy the entire old vector on relocation.
For *g* appended bytes and *h* existing heap bytes the cost is O(g) without a
relocation and O(h + g) with one, plus free-structure maintenance. Reset can
release the old vector and reserve new capacity.

The common object stores a fixed array of 23 offsets (184 B). The implicit
policy uses none of the heads and the explicit policy uses one. Each explicit
or segregated free block uses 16 bytes of its existing payload for the two
links. All three share the same per-block tag overhead and minimum size. Debug
checks add O(n) physical validation, O(f) temporary hash storage for linked
policies, and expected O(f) visitation plus bin checks of O(k + f log k) for
the segregated policy. Compile without `HEAP_CHECK` for performance measurements.

## Build and validation

Run from the repository root with GCC or Clang and C++17.

```bash
bash tests/run_tests.sh
bash tests/run_allocator_tests.sh
bash tools/verify_traces.sh
```

GCC 14.2.0 ran the original heap suite before and after the allocator changes.
The optimized build passed 100,000 heap stress operations and the ASan plus
UBSan build passed 20,000, with seed 6320. Both passed the original deterministic
cases. Strict validation passed for all six bundled trace files.

The allocator suite passed its deterministic cases in both builds. They cover
splitting thresholds, coalescing cases, growth, failure preservation, realloc
and payload preservation, explicit unlink positions, every segregated boundary,
bin reclassification, and injected list corruption. The optimized build passed
100,000 random operations **per policy**. ASan plus UBSan passed 20,000 per policy
with no sanitizer findings. Both used seed `0x632007` and capped the live set at
96 records to keep per-operation invariant checks practical. The tests check
overlap when a block is added or resized, probe each live block every operation,
and verify full payload patterns when a block is used and at periodic sweeps.

| Build | Allocations | Frees | Reallocations | Per-policy total |
| --- | ---: | ---: | ---: | ---: |
| `-O2` with checks | 37,680 | 37,248 | 25,072 | 100,000 |
| `-O0 -g` with ASan and UBSan | 7,574 | 7,404 | 5,022 | 20,000 |

The allocator build used `-std=c++17 -Wall -Wextra -Werror`. Both production
translation units also compiled at `-O2` with those warnings and the checker
disabled.

### Bundled trace replay

```bash
mkdir -p build
g++ -std=c++17 -Wall -Wextra -Werror -O2 -DHEAP_CHECK -Isrc \
    src/*.cpp tests/replay_allocator_trace.cpp \
    -o build/replay_allocator_trace

set -o pipefail
for policy in implicit explicit segregated rbtree; do
    for trace in cfrac espresso alloc-test1 larson1 redis malloc-large; do
        reserve=0
        if [[ "$trace" == malloc-large ]]; then reserve=805306368; fi
        gzip -dc "traces/$trace.trace.gz" | ./build/replay_allocator_trace "$policy" 0 "$reserve" || exit 1
    done
done
```

A zero operation limit reads until EOF. A positive limit runs that many records.
The harness checks operation results and payload markers, validates heap and list
structure every 50,000 operations and at the end, and checks that the captured
live IDs map one-to-one to allocated simulated blocks. These counts refer to the
bundled files, which are truncated for all workloads except `malloc-large`.

| Trace | Implicit passed | Explicit passed | Segregated passed |
| --- | ---: | ---: | ---: |
| cfrac | 2,000,000 | 2,000,000 | 2,000,000 |
| espresso | 2,000,000 | 2,000,000 | 2,000,000 |
| alloc-test1 | 2,000,000 | 2,000,000 | 2,000,000 |
| larson1 | 2,000,000 | 2,000,000 | 2,000,000 |
| redis | 2,000,000 | 2,000,000 | 2,000,000 |
| malloc-large | 4,001 | 4,001 | 4,001 |

All 10,004,001 bundled operations passed for each policy. The full implicit
`alloc-test1` replay took about 51 seconds in this workspace after an initial
150,000-operation prefix check.

`malloc-large` peaked at about 417 MB live requested bytes in the captured
workload. Replay reserved 768 MiB of vector capacity for each policy to avoid
copying a large old host buffer during growth. Final logical heap sizes were
531,232,648 B (implicit), 542,899,960 B (explicit), and 518,198,248 B
(segregated). The other traces used the default reservation. The replay
checks correctness and does not measure allocator throughput.

## Limitations and team review

- The simulator is single-threaded and offset-based. The heap only grows during a
  simulation. Payload alignment and allocator behavior follow the existing heap
  and trace contracts.
- Realloc copies old payload capacity when it moves. Capacity can exceed the
  caller's prior request, so only the retained requested bytes are meaningful.
  Growth uses an existing sufficiently large free successor in place. Growing
  backwards or extending a live tail block in place would require additional
  placement rules.
- Agree on the provisional offset API, `NIL` and zero-size semantics, live-ID
  ownership, and a shared growth strategy before joining the benchmark or
  red-black tree policy. Review the 4 KiB growth minimum, bin boundaries, and
  LIFO order so subsequent comparisons document any changes.
- Review the additive `Heap::absorb_next_free` contract. It requires a real
  allocated block followed by a real free block. The policy unlinks that
  successor before calling it. The dedicated primitive test covers a free
  predecessor, data preservation, and successor tag updates.

// Replays a parsed trace through one allocation policy and measures it.
#pragma once

#include "allocator.h"
#include "block_table.h"
#include "trace.h"

#include <cstdint>
#include <vector>

struct ReplayOptions {
    uint64_t sample_every = 10000;    // ops between fragmentation samples; 0 means only at the end
    uint64_t table_capacity = 16;     // initial BlockTable capacity
    uint64_t record_capacity = 0;     // expected peak live blocks
    uint64_t check_every = 1;         // ops between heap checks, in HEAP_CHECK builds only
};

// The result of one heap walk. Fragmentation is 1 - largest_free / free_bytes,
// or 0 when the heap has no free space.
struct FragSample {
    uint64_t op;  // ops replayed so far
    uint64_t live_bytes;
    uint64_t heap_bytes;
    uint64_t free_bytes;
    uint64_t largest_free;
    double fragmentation() const {
        return free_bytes == 0 ? 0.0 : 1.0 - double(largest_free) / double(free_bytes);
    }
};

struct RunResult {
    uint64_t ops = 0;
    double seconds = 0;  // time in the replay loop, excluding parsing, sampling, and checks
    uint64_t peak_live_bytes = 0;
    uint64_t peak_live_blocks = 0;
    uint64_t heap_bytes = 0;  // the heap never shrinks, so this is also the peak
    double frag_mean = 0;
    double frag_final = 0;
    AllocStats alloc;
    uint64_t heap_extends = 0;
    BlockTable::ProbeStats table;

    double ops_per_sec() const { return seconds > 0 ? double(ops) / seconds : 0.0; }
    double utilization() const {
        return heap_bytes == 0 ? 0.0 : double(peak_live_bytes) / double(heap_bytes);
    }
    double blocks_per_search() const {
        return alloc.fit_searches == 0 ? 0.0 : double(alloc.blocks_examined) / double(alloc.fit_searches);
    }
    double probes_per_search() const {
        return table.searches == 0 ? 0.0 : double(table.probes) / double(table.searches);
    }
};

// Throws std::runtime_error naming the trace line on an unknown ID, a duplicate
// live ID, a failed allocation, or a rejected free. tools/verify_traces.sh has
// already validated the bundled traces, so each of these is a simulator bug.
RunResult replay(const std::vector<TraceOp>& ops, Allocator& allocator,
                 const ReplayOptions& options, std::vector<FragSample>& samples);

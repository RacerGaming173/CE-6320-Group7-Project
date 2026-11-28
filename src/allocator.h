// Common interface for every allocation policy. Blocks are named by header
// offset. The replay harness owns the trace-ID map and calls these methods,
// so policies can be swapped without other changes.
#pragma once

#include "heap.h"

#include <memory>
#include <string>

struct AllocStats {
    uint64_t mallocs = 0;
    uint64_t frees = 0;
    uint64_t reallocs = 0;
    uint64_t reallocs_in_place = 0;
    uint64_t fit_searches = 0;
    uint64_t blocks_examined = 0;  // blocks or tree nodes visited by fit searches
    uint64_t fit_misses = 0;       // searches that found nothing and grew the heap
};

class Allocator {
public:
    static constexpr uint64_t NIL = Heap::NIL;

    virtual ~Allocator() = default;
    virtual const char* name() const = 0;

    // Discards all allocations and statistics and starts an empty heap.
    virtual void init(uint64_t reserve_bytes = 0) = 0;
    // Returns the header offset of a block with at least bytes of payload, or
    // NIL on failure. A zero-byte request still gets a block.
    virtual uint64_t malloc(uint64_t bytes) = 0;
    // Returns false, changing nothing, if block is not an allocated block.
    // The harness treats false as a simulator bug.
    virtual bool free(uint64_t block) = 0;
    // realloc(NIL, n) is malloc(n); realloc(block, 0) frees block and returns NIL.
    // Keeps the payload prefix. Returns NIL on failure and leaves block allocated.
    virtual uint64_t realloc(uint64_t block, uint64_t bytes) = 0;

#ifdef HEAP_CHECK
    // Heap checker plus the policy's own free-structure checks.
    virtual bool check(std::string& err) const = 0;
#endif

    const Heap& heap() const { return heap_; }
    const AllocStats& stats() const { return stats_; }
    // Invalidated by any call that can grow the heap.
    uint8_t* payload_data(uint64_t block) { return heap_.data(Heap::payload(block)); }

protected:
    Heap heap_;
    AllocStats stats_;
};

// Policy names: implicit, explicit, segregated, rbtree. Returns nullptr for any other name.
std::unique_ptr<Allocator> make_allocator(const std::string& name);

#pragma once

#include "heap.h"

#include <array>
#include <cstddef>

// Simulated allocations are identified by block header offsets, or NIL on
// failure. The allocator owns the Heap and all of its metadata.
class FreeListAllocator {
public:
    enum class Policy { Implicit, Explicit, Segregated };
    static constexpr uint64_t NIL = Heap::NIL;
    static constexpr uint64_t GROWTH_CHUNK = 4096;

    explicit FreeListAllocator(Policy policy, std::size_t reserve_bytes = 0);

    // Discards all allocations. Reservation is a capacity hint for the vector.
    void reset(std::size_t reserve_bytes = 0);
    uint64_t allocate(uint64_t bytes);

    // Pass a live header offset from this instance, or NIL. Obvious invalid
    // offsets are rejected, but arbitrary interior/stale offsets are unsupported.
    void deallocate(uint64_t block);
    uint64_t reallocate(uint64_t block, uint64_t bytes);

    const Heap& heap() const { return heap_; }
    // Requires a live offset. Reacquire after operations that can grow the heap.
    uint8_t* payload_data(uint64_t block) { return heap_.data(Heap::payload(block)); }

#ifdef HEAP_CHECK
    bool check(std::string& error) const;
#endif

private:
    // Inclusive upper bounds on total block size (tags included).
    inline static constexpr std::array<uint64_t, 23> BIN_MAX = {
        32, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536,
        131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432, NIL
    };

    bool has_allocated_tags(uint64_t block) const;
    uint64_t extend_for(uint64_t block_size);
    void split_tail(uint64_t block, uint64_t block_size);
    uint64_t coalesce(uint64_t block);

    uint64_t find_fit(uint64_t block_size) const;
    uint64_t find_list_fit(uint64_t head, uint64_t block_size) const;
    static std::size_t size_class(uint64_t block_size);
    std::size_t list_index(uint64_t block) const;
    void insert_free(uint64_t block);
    void remove_free(uint64_t block);

    Policy policy_;
    Heap heap_;
    std::array<uint64_t, BIN_MAX.size()> heads_;
};

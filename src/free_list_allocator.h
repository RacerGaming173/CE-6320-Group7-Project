// First-fit policies over boundary-tagged blocks: implicit (walks every block),
// explicit (one LIFO free list), and segregated (one LIFO list per size class).
#pragma once

#include "allocator.h"

#include <array>
#include <cstddef>

class FreeListAllocator : public Allocator {
public:
    enum class Policy { Implicit, Explicit, Segregated };
    static constexpr uint64_t GROWTH_CHUNK = 4096;

    explicit FreeListAllocator(Policy policy, uint64_t reserve_bytes = 0);

    const char* name() const override;
    // A failed reservation throws and leaves the current heap intact.
    void init(uint64_t reserve_bytes = 0) override;
    uint64_t malloc(uint64_t bytes) override;
    bool free(uint64_t block) override;
    uint64_t realloc(uint64_t block, uint64_t bytes) override;

#ifdef HEAP_CHECK
    bool check(std::string& error) const override;
#endif

private:
    // Inclusive upper bounds on total block size (tags included).
    inline static constexpr std::array<uint64_t, 23> BIN_MAX = {
        32, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536,
        131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432, NIL
    };

    uint64_t alloc_block(uint64_t bytes);
    void release(uint64_t block);
    uint64_t extend_for(uint64_t block_size);
    void split_tail(uint64_t block, uint64_t block_size);
    uint64_t coalesce(uint64_t block);

    uint64_t find_fit(uint64_t block_size);
    uint64_t find_list_fit(uint64_t head, uint64_t block_size);
    static std::size_t size_class(uint64_t block_size);
    std::size_t list_index(uint64_t block) const;
    void insert_free(uint64_t block);
    void remove_free(uint64_t block);

    Policy policy_;
    std::array<uint64_t, BIN_MAX.size()> heads_;
};

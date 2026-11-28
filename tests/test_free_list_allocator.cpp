// Deterministic, corruption, and randomized tests for the three free-list policies.
#include "free_list_allocator.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>

using Policy = FreeListAllocator::Policy;
using Offset = uint64_t;

static constexpr Offset NIL = Allocator::NIL;
static constexpr uint64_t CHUNK = FreeListAllocator::GROWTH_CHUNK;

#define REQUIRE(condition)                                                      \
    do {                                                                        \
        if (!(condition))                                                       \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #condition); \
    } while (0)

static void check(const Allocator& allocator) {
    std::string error;
    if (!allocator.check(error)) throw std::runtime_error(error);
}

static Offset allocate(Allocator& allocator, uint64_t bytes) {
    const Offset block = allocator.malloc(bytes);
    REQUIRE(block != NIL);
    check(allocator);
    REQUIRE(allocator.heap().is_alloc(block));
    REQUIRE(allocator.heap().payload_capacity(block) >= bytes);
    return block;
}

static Offset take_block(Allocator& allocator, uint64_t size) {
    return allocate(allocator, size - Heap::OVERHEAD);
}

static void release(Allocator& allocator, Offset block) {
    REQUIRE(allocator.free(block));
    check(allocator);
}

static void expect_free(const Allocator& allocator, Offset block, uint64_t size) {
    REQUIRE(!allocator.heap().is_alloc(block));
    REQUIRE(allocator.heap().block_size(block) == size);
}

static void test_placement(Policy policy) {
    FreeListAllocator allocator(policy);
    const Heap& heap = allocator.heap();
    check(allocator);
    REQUIRE(heap.size() == Heap::INITIAL_SIZE && heap.epilogue() == Heap::FIRST_BLOCK);

    const Offset zero = allocate(allocator, 0);
    const Offset one = allocate(allocator, 1);
    REQUIRE(zero == Heap::FIRST_BLOCK && one == zero + Heap::MIN_BLOCK);
    REQUIRE(heap.block_size(zero) == Heap::MIN_BLOCK);
    REQUIRE(heap.block_size(one) == Heap::MIN_BLOCK);
    REQUIRE(Heap::block_of(Heap::payload(one)) == one);
    release(allocator, zero);
    REQUIRE(allocate(allocator, 8) == zero);

    for (uint64_t remainder : {uint64_t{0}, Heap::ALIGN, Heap::MIN_BLOCK}) {
        allocator.init();
        check(allocator);
        const Offset first = take_block(allocator, CHUNK - remainder);
        REQUIRE(first == Heap::FIRST_BLOCK);
        REQUIRE(heap.block_size(first) == (remainder < Heap::MIN_BLOCK ? CHUNK : CHUNK - remainder));
        if (remainder == Heap::MIN_BLOCK) {
            REQUIRE(allocate(allocator, 16) == first + CHUNK - remainder);
        }
        REQUIRE(heap.size() == Heap::INITIAL_SIZE + CHUNK);
    }
}

static void test_coalesce(Policy policy) {
    FreeListAllocator allocator(policy);
    for (bool free_left : {false, true}) {
        for (bool free_right : {false, true}) {
            allocator.init();
            allocate(allocator, 16);
            const Offset left = allocate(allocator, 16);
            const Offset middle = allocate(allocator, 16);
            const Offset right = allocate(allocator, 16);
            allocate(allocator, 16);

            if (free_left) release(allocator, left);
            if (free_right) release(allocator, right);
            release(allocator, middle);
            const Offset merged = free_left ? left : middle;
            const uint64_t size = Heap::MIN_BLOCK * (1 + free_left + free_right);
            expect_free(allocator, merged, size);
            REQUIRE(take_block(allocator, size) == merged);
        }
    }
}

static void test_extension(Policy policy) {
    FreeListAllocator allocator(policy);
    const Heap& heap = allocator.heap();
    take_block(allocator, CHUNK);
    const auto end = heap.epilogue();
    REQUIRE(allocate(allocator, 16) == end);
    REQUIRE(heap.size() == Heap::INITIAL_SIZE + 2 * CHUNK);

    allocator.init();
    const auto first = allocate(allocator, 16);
    const uint64_t large = 16 * 1024;
    const auto next = allocate(allocator, large);
    REQUIRE(next == first + Heap::MIN_BLOCK);
    REQUIRE(heap.size() == Heap::INITIAL_SIZE + Heap::MIN_BLOCK + Heap::block_size_for(large));
    release(allocator, first);
    release(allocator, next);
    expect_free(allocator, first, heap.size() - Heap::INITIAL_SIZE);

    allocator.init();
    constexpr uint64_t huge = 26 * 1024 * 1024;
    const auto big = allocate(allocator, huge);
    allocator.payload_data(big)[huge - 1] = 43;
    allocate(allocator, 16);
    REQUIRE(allocator.payload_data(big)[huge - 1] == 43);
    release(allocator, big);
    REQUIRE(allocate(allocator, huge) == big);
}

static uint8_t pattern(uint64_t stamp, uint64_t index) {
    return static_cast<uint8_t>(stamp + 37 * index + index / 251);
}

struct Live {
    Offset block;
    uint64_t bytes;
    uint64_t stamp;
};

static void fill(Allocator& allocator, const Live& live) {
    auto* data = allocator.payload_data(live.block);
    for (uint64_t i = 0; i < live.bytes; ++i) data[i] = pattern(live.stamp, i);
}

static void verify(Allocator& allocator, const Live& live, uint64_t bytes) {
    const auto* data = allocator.payload_data(live.block);
    for (uint64_t i = 0; i < bytes; ++i) REQUIRE(data[i] == pattern(live.stamp, i));
}

static void test_realloc(Policy policy) {
    FreeListAllocator allocator(policy);
    const Heap& heap = allocator.heap();
    const Offset left = allocate(allocator, 16);
    const Offset block = allocate(allocator, 160);
    const Offset right = allocate(allocator, 160);
    const Offset guard = allocate(allocator, 16);
    fill(allocator, {block, 160, 43});
    fill(allocator, {guard, 16, 21});
    release(allocator, left);
    release(allocator, right);

    REQUIRE(allocator.realloc(block, 144) == block);
    REQUIRE(heap.block_size(block) == 176);  // 16-byte remainder is too small
    verify(allocator, {block, 160, 43}, 144);
    REQUIRE(allocator.realloc(block, 160) == block); // back within current capacity
    check(allocator);
    verify(allocator, {block, 160, 43}, 144);
    REQUIRE(allocator.realloc(block, 32) == block);
    check(allocator);
    expect_free(allocator, block + 48, 304);  // shrink tail merged with right
    verify(allocator, {block, 32, 43}, 32);

    REQUIRE(allocator.realloc(block, 160) == block);
    check(allocator);
    expect_free(allocator, block + 176, 176); // growing leaves a new free tail
    expect_free(allocator, left, Heap::MIN_BLOCK);
    verify(allocator, {block, 32, 43}, 32);

    REQUIRE(allocator.realloc(block, 336) == block);
    REQUIRE(heap.block_size(block) == 352); // exact growth with a free predecessor
    check(allocator);
    fill(allocator, {block, 336, 111});
    const Offset moved = allocator.realloc(block, 64 * 1024);
    REQUIRE(moved != NIL && moved != block);
    check(allocator);
    verify(allocator, {moved, 336, 111}, 336);
    verify(allocator, {guard, 16, 21}, 16);
    expect_free(allocator, left, Heap::MIN_BLOCK + 352);
    REQUIRE(allocator.realloc(moved, 0) == NIL);
    check(allocator);
}

static void test_inputs(Policy policy) {
    FreeListAllocator allocator(policy);
    const Heap& heap = allocator.heap();
    const Offset zero = allocator.realloc(NIL, 0);
    const Offset block = allocator.realloc(NIL, 64);
    REQUIRE(zero != NIL && block != NIL && zero != block);
    REQUIRE(heap.block_size(zero) == Heap::MIN_BLOCK);
    std::memset(allocator.payload_data(block), 0, 64);
    const auto initial_size = heap.size();
    for (auto invalid : {NIL, Heap::PROLOGUE, heap.epilogue(), block + 1, block + 16}) {
        REQUIRE(!allocator.free(invalid));
        if (invalid != NIL) REQUIRE(allocator.realloc(invalid, 32) == NIL);
        check(allocator);
    }

    constexpr uint64_t max = std::numeric_limits<uint64_t>::max();
    // Exercise adjustment overflow, heap addition overflow, and vector max_size.
    for (auto bytes : {max, max - Heap::OVERHEAD, max - 63, uint64_t{1} << 63}) {
        REQUIRE(allocator.malloc(bytes) == NIL);
        REQUIRE(allocator.realloc(block, bytes) == NIL);
        REQUIRE(heap.size() == initial_size);
        REQUIRE(heap.is_alloc(block));
        for (std::size_t i = 0; i < 64; ++i) REQUIRE(allocator.payload_data(block)[i] == 0);
        check(allocator);
    }
    release(allocator, zero);
    REQUIRE(!allocator.free(zero)); // double free is rejected
    REQUIRE(allocator.realloc(zero, 16) == NIL);
    release(allocator, block);
    REQUIRE(allocator.realloc(block, 16) == NIL);
    check(allocator);
}

static void test_heap_absorb_successor() {
    Heap heap;
    const Offset left = heap.extend(320);
    const Offset block = heap.split(left, 64);
    const Offset next = heap.split(block, 64);
    const Offset guard = heap.split(next, 128);
    heap.set_alloc(block, true);
    heap.set_alloc(guard, true);
    std::memset(heap.data(Heap::payload(block)), 21, heap.payload_capacity(block));
    std::string error;
    REQUIRE(heap.check(error));
    heap.absorb_next_free(block);
    REQUIRE(heap.check(error));
    REQUIRE(!heap.is_alloc(left) && heap.block_size(left) == 64);
    REQUIRE(heap.is_alloc(block) && !heap.prev_alloc(block) && heap.block_size(block) == 192);
    REQUIRE(heap.next_block(block) == guard && heap.prev_alloc(guard));
    for (uint64_t i = 0; i < 48; ++i) REQUIRE(heap.data(Heap::payload(block))[i] == 21);
}

static void test_search_order(Policy policy) {
    FreeListAllocator allocator(policy);
    const auto first = take_block(allocator, 128);
    allocate(allocator, 16);
    const auto small = take_block(allocator, 64);
    allocate(allocator, 16);
    const auto last = take_block(allocator, 256);
    allocate(allocator, 16);

    release(allocator, first);
    release(allocator, small);
    release(allocator, last);
    const auto found = take_block(allocator, 64);
    if (policy == Policy::Implicit) REQUIRE(found == first);
    if (policy == Policy::Explicit) REQUIRE(found == last);
    if (policy == Policy::Segregated) REQUIRE(found == small);
}

static void test_explicit_unlink() {
    FreeListAllocator allocator(Policy::Explicit);
    std::vector<Offset> blocks;
    for (uint64_t size : {256, 192, 128, 64}) {
        blocks.push_back(take_block(allocator, size));
        allocate(allocator, 16); // prevent coalescing
    }
    const Heap& heap = allocator.heap();
    const auto tail = heap.prev_block(heap.epilogue());
    take_block(allocator, heap.block_size(tail)); // leave only the four test nodes
    for (auto block : blocks) release(allocator, block);
    REQUIRE(take_block(allocator, 64) == blocks[3]);  // head
    REQUIRE(take_block(allocator, 192) == blocks[1]); // middle
    REQUIRE(take_block(allocator, 256) == blocks[0]); // tail
    REQUIRE(take_block(allocator, 128) == blocks[2]); // sole node
}

static void test_bin_boundary(Allocator& allocator, uint64_t bound) {
    allocator.init();
    const Offset at_bound = take_block(allocator, bound);
    allocate(allocator, 16);
    const Offset above = take_block(allocator, bound + Heap::ALIGN);
    allocate(allocator, 16);
    release(allocator, at_bound);
    release(allocator, above);
    REQUIRE(take_block(allocator, bound) == at_bound);
    release(allocator, at_bound);
    REQUIRE(take_block(allocator, bound + Heap::ALIGN) == above);
}

static void test_segregated_bins() {
    FreeListAllocator allocator(Policy::Segregated);
    test_bin_boundary(allocator, 48);
    for (uint64_t bound = 32; bound <= 32 * 1024 * 1024; bound *= 2) {
        test_bin_boundary(allocator, bound);
    }

    allocator.init();
    const Offset small = take_block(allocator, 80);
    allocate(allocator, 16);
    const Offset large = take_block(allocator, 112);
    allocate(allocator, 16);
    release(allocator, large);
    release(allocator, small);
    REQUIRE(take_block(allocator, 96) == large); // skip too-small head in same bin

    allocator.init();
    const Offset first = take_block(allocator, 96);
    const Offset second = take_block(allocator, 48);
    allocate(allocator, 16);
    release(allocator, second);
    release(allocator, first); // 96 + 48 moves to the 256-byte bin
    expect_free(allocator, first, 144);
    REQUIRE(take_block(allocator, 64) == first);
    REQUIRE(take_block(allocator, 80) == first + 64); // split tail goes to 128-byte bin
}

static void test_checker() {
    FreeListAllocator allocator(Policy::Explicit);
    const Offset first = allocate(allocator, 16);
    const Offset guard = allocate(allocator, 16);
    release(allocator, first);
    // Inject corruption through the test's own allocator to exercise its checker.
    Heap& heap = const_cast<Heap&>(allocator.heap());
    const auto tail = heap.link_next(first);
    std::string error;
    heap.set_link_next(first, first);
    REQUIRE(!allocator.check(error)); // cycle
    heap.set_link_next(first, guard);
    REQUIRE(!allocator.check(error)); // allocated node
    heap.set_link_next(first, heap.epilogue() + 16);
    REQUIRE(!allocator.check(error)); // out-of-bounds node
    heap.set_link_next(first, NIL);
    REQUIRE(!allocator.check(error)); // missing free node
    heap.set_link_next(first, tail);
    heap.set_link_prev(tail, NIL);
    REQUIRE(!allocator.check(error)); // broken reciprocal link
    heap.set_link_prev(tail, first);
    check(allocator);

    FreeListAllocator segregated(Policy::Segregated);
    const Offset small = allocate(segregated, 16);
    const Offset neighbor = allocate(segregated, 64);
    allocate(segregated, 16);
    release(segregated, small);
    Heap& bins_heap = const_cast<Heap&>(segregated.heap());
    bins_heap.set_alloc(small, true);
    bins_heap.set_alloc(neighbor, false);
    bins_heap.absorb_next_free(small);
    bins_heap.set_alloc(small, false);
    REQUIRE(bins_heap.check(error));
    REQUIRE(!segregated.check(error)); // free block now in the wrong size class
}

static void record_live(Allocator& allocator, const std::vector<Live>& active, const Live& live) {
    const Heap& heap = allocator.heap();
    REQUIRE(heap.is_alloc(live.block));
    REQUIRE(heap.payload_capacity(live.block) >= live.bytes);
    for (const auto& other : active) {
        REQUIRE(heap.next_block(live.block) <= other.block || heap.next_block(other.block) <= live.block);
    }
    fill(allocator, live);
}

static constexpr uint64_t SEED = 0x632007;

static void stress(Policy policy, std::size_t operations) {
    FreeListAllocator allocator(policy);
    std::vector<Live> active;
    std::mt19937_64 random(SEED);
    std::size_t allocations = 0, frees = 0, reallocations = 0, peak = 0;
    auto random_size = [&]() -> uint64_t {
        if (random() % 64 == 0) return uint64_t{0};
        if (random() % 32 == 0) return 4096 + random() % 8192;
        return 1 + random() % 768;
    };

    for (std::size_t i = 0; i < operations; ++i) {
        try {
            const auto action = random() % 100;
            if (active.empty() || (action < 40 && active.size() < 96)) {
                const uint64_t bytes = random_size();
                const auto block = allocator.malloc(bytes);
                REQUIRE(block != NIL);
                const Live live{block, bytes, random()};
                record_live(allocator, active, live);
                active.push_back(live);
                ++allocations;
            } else {
                const auto index = random() % active.size();
                const Live old = active[index];
                verify(allocator, old, old.bytes);
                active[index] = active.back();
                active.pop_back();
                if (action < 75) {
                    REQUIRE(allocator.free(old.block));
                    ++frees;
                } else {
                    const uint64_t bytes = random_size();
                    const auto block = allocator.realloc(old.block, bytes);
                    if (bytes == 0) {
                        REQUIRE(block == NIL);
                    } else {
                        REQUIRE(block != NIL);
                        verify(allocator, {block, bytes, old.stamp}, std::min(bytes, old.bytes));
                        const Live live{block, bytes, random()};
                        record_live(allocator, active, live);
                        active.push_back(live);
                    }
                    ++reallocations;
                }
            }

            check(allocator);
            peak = std::max(peak, active.size());
            for (const auto& live : active) {
                REQUIRE(allocator.heap().is_alloc(live.block));
                REQUIRE(allocator.heap().payload_capacity(live.block) >= live.bytes);
                if (live.bytes != 0) {
                    const auto* data = allocator.payload_data(live.block);
                    REQUIRE(data[0] == pattern(live.stamp, 0));
                    REQUIRE(data[live.bytes - 1] == pattern(live.stamp, live.bytes - 1));
                }
                if (i % 128 == 0) verify(allocator, live, live.bytes);
            }
        } catch (const std::exception& failure) {
            throw std::runtime_error("stress operation " + std::to_string(i) + ": " + failure.what());
        }
    }

    for (const auto& live : active) {
        verify(allocator, live, live.bytes);
        release(allocator, live.block);
    }
    if (operations != 0) {
        expect_free(allocator, Heap::FIRST_BLOCK, allocator.heap().size() - Heap::INITIAL_SIZE);
    }
    std::printf("  %zu random ops (seed 0x%llx, %zu alloc, %zu free, %zu realloc, peak %zu live)\n",
                operations, static_cast<unsigned long long>(SEED), allocations, frees, reallocations, peak);
}

int main(int argc, char** argv) {
    const std::size_t operations = argc > 1 ? std::stoull(argv[1]) : 100000;
    constexpr Policy policies[] = {Policy::Implicit, Policy::Explicit, Policy::Segregated};
    constexpr const char* names[] = {"implicit", "explicit", "segregated"};
    const char* test = "Heap::absorb_next_free";
    try {
        test_heap_absorb_successor();
        for (std::size_t i = 0; i < 3; ++i) {
            std::printf("%s\n", names[i]);
            test = "placement"; test_placement(policies[i]);
            test = "coalescing"; test_coalesce(policies[i]);
            test = "extension"; test_extension(policies[i]);
            test = "realloc"; test_realloc(policies[i]);
            test = "invalid inputs and overflow"; test_inputs(policies[i]);
            test = "search order"; test_search_order(policies[i]);
            test = "stress"; stress(policies[i], operations);
        }
        test = "explicit unlink"; test_explicit_unlink();
        test = "segregated bins"; test_segregated_bins();
        test = "checker corruption detection"; test_checker();
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s failed at %s\n", test, failure.what());
        return EXIT_FAILURE;
    }
    std::puts("all free-list allocator tests passed");
}

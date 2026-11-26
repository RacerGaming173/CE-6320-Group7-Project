#include "free_list_allocator.h"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

#ifdef HEAP_CHECK
#include <unordered_set>
#endif

static uint64_t adjusted_size(uint64_t bytes) {
    // Heap::block_size_for adds both the tag overhead and the alignment mask.
    constexpr uint64_t max_request =
        std::numeric_limits<uint64_t>::max() - Heap::OVERHEAD - Heap::FLAG_MASK;
    return bytes > max_request ? Heap::NIL : Heap::block_size_for(bytes);
}

FreeListAllocator::FreeListAllocator(Policy policy, std::size_t reserve_bytes)
    : policy_(policy), heap_(reserve_bytes) {
    heads_.fill(NIL);
}

void FreeListAllocator::reset(std::size_t reserve_bytes) {
    // A failed reservation leaves the existing heap intact.
    Heap empty(reserve_bytes);
    heap_ = std::move(empty);
    heads_.fill(NIL);
}

uint64_t FreeListAllocator::find_fit(uint64_t block_size) const {
    if (policy_ == Policy::Explicit) return find_list_fit(heads_.front(), block_size);
    if (policy_ == Policy::Segregated) {
        for (std::size_t bin = size_class(block_size); bin < heads_.size(); ++bin) {
            const uint64_t block = find_list_fit(heads_[bin], block_size);
            if (block != NIL) return block;
        }
        return NIL;
    }

    for (uint64_t block = Heap::FIRST_BLOCK; !heap_.is_epilogue(block);
         block = heap_.next_block(block)) {
        if (!heap_.is_alloc(block) && heap_.block_size(block) >= block_size) return block;
    }
    return NIL;
}

uint64_t FreeListAllocator::find_list_fit(uint64_t head, uint64_t block_size) const {
    for (uint64_t block = head; block != NIL; block = heap_.link_next(block)) {
        if (heap_.block_size(block) >= block_size) return block;
    }
    return NIL;
}

std::size_t FreeListAllocator::size_class(uint64_t block_size) {
    return std::lower_bound(BIN_MAX.begin(), BIN_MAX.end(), block_size) - BIN_MAX.begin();
}

std::size_t FreeListAllocator::list_index(uint64_t block) const {
    return policy_ == Policy::Explicit ? 0 : size_class(heap_.block_size(block));
}

void FreeListAllocator::insert_free(uint64_t block) {
    if (policy_ == Policy::Implicit) return;
    uint64_t& head = heads_[list_index(block)];
    heap_.set_link_prev(block, NIL);
    heap_.set_link_next(block, head);
    if (head != NIL) heap_.set_link_prev(head, block);
    head = block;
}

void FreeListAllocator::remove_free(uint64_t block) {
    if (policy_ == Policy::Implicit) return;
    const uint64_t prev = heap_.link_prev(block);
    const uint64_t next = heap_.link_next(block);
    if (prev == NIL) heads_[list_index(block)] = next;
    else heap_.set_link_next(prev, next);
    if (next != NIL) heap_.set_link_prev(next, prev);
}

uint64_t FreeListAllocator::coalesce(uint64_t block) {
    return heap_.coalesce(block, [this](uint64_t neighbor) { remove_free(neighbor); });
}

uint64_t FreeListAllocator::extend_for(uint64_t block_size) {
    uint64_t trailing_size = 0;
    if (!heap_.prev_alloc(heap_.epilogue())) {
        trailing_size = heap_.block_size(heap_.prev_block(heap_.epilogue()));
    }
    // Every fit search considers the trailing block. On a miss it is too small.
    const uint64_t growth = std::max(GROWTH_CHUNK, block_size - trailing_size);
    if (growth > std::numeric_limits<std::size_t>::max() - heap_.size()) return NIL;

    uint64_t block;
    try {
        block = heap_.extend(growth);
    } catch (const std::length_error&) {
        return NIL;
    } catch (const std::bad_alloc&) {
        return NIL;
    }
    return coalesce(block);
}

void FreeListAllocator::split_tail(uint64_t block, uint64_t block_size) {
    if (heap_.block_size(block) - block_size < Heap::MIN_BLOCK) return;
    const uint64_t tail = heap_.split(block, block_size);
    insert_free(coalesce(tail));
}

uint64_t FreeListAllocator::allocate(uint64_t bytes) {
    const uint64_t block_size = adjusted_size(bytes);
    if (block_size == NIL) return NIL;

    uint64_t block = find_fit(block_size);
    if (block != NIL) {
        remove_free(block);
    } else {
        block = extend_for(block_size);
        if (block == NIL) return NIL;
    }

    heap_.set_alloc(block, true);
    split_tail(block, block_size);
    return block;
}

bool FreeListAllocator::has_allocated_tags(uint64_t block) const {
    if (block < Heap::FIRST_BLOCK || block >= heap_.epilogue() || block % Heap::ALIGN != 0) {
        return false;
    }
    const uint64_t tag = heap_.get(block);
    const uint64_t size = tag & ~Heap::FLAG_MASK;
    return (tag & Heap::ALLOC) && !(tag & Heap::FLAG_MASK & ~(Heap::ALLOC | Heap::PREV_ALLOC)) &&
           size >= Heap::MIN_BLOCK && size <= heap_.epilogue() - block &&
           heap_.get(block + size - Heap::WSIZE) == tag;
}

void FreeListAllocator::deallocate(uint64_t block) {
    if (!has_allocated_tags(block)) return;
    heap_.set_alloc(block, false);
    insert_free(coalesce(block));
}

uint64_t FreeListAllocator::reallocate(uint64_t block, uint64_t bytes) {
    if (block == NIL) return allocate(bytes);
    if (!has_allocated_tags(block)) return NIL;
    if (bytes == 0) {
        deallocate(block);
        return NIL;
    }

    const uint64_t block_size = adjusted_size(bytes);
    if (block_size == NIL) return NIL;

    const uint64_t old_size = heap_.block_size(block);
    if (block_size <= old_size) {
        split_tail(block, block_size);
        return block;
    }

    const uint64_t next = heap_.next_block(block);
    if (!heap_.is_alloc(next) && heap_.block_size(next) >= block_size - old_size) {
        remove_free(next);
        heap_.absorb_next_free(block);
        split_tail(block, block_size);
        return block;
    }

    const uint64_t replacement = allocate(bytes);
    if (replacement == NIL) return NIL;
    // Growth may relocate the vector, so resolve both payload addresses here.
    std::memcpy(payload_data(replacement), payload_data(block), old_size - Heap::OVERHEAD);
    deallocate(block);
    return replacement;
}

#ifdef HEAP_CHECK
bool FreeListAllocator::check(std::string& error) const {
    if (!heap_.check(error)) return false;
    if (policy_ == Policy::Implicit) return true;

    std::unordered_set<uint64_t> unvisited;
    for (uint64_t block = Heap::FIRST_BLOCK; !heap_.is_epilogue(block);
         block = heap_.next_block(block)) {
        if (!heap_.is_alloc(block)) unvisited.insert(block);
    }

    const std::size_t list_count = policy_ == Policy::Explicit ? 1 : heads_.size();
    for (std::size_t bin = 0; bin < list_count; ++bin) {
        uint64_t prev = NIL;
        for (uint64_t block = heads_[bin]; block != NIL; block = heap_.link_next(block)) {
            // Verify membership before reading links. A revisit is a cycle.
            if (unvisited.erase(block) != 1) {
                error = "duplicate or non-free block in list at block " + std::to_string(block);
                return false;
            }
            if (heap_.link_prev(block) != prev || list_index(block) != bin) {
                error = "invalid free-list link or bin at block " + std::to_string(block);
                return false;
            }
            prev = block;
        }
    }
    if (!unvisited.empty()) {
        error = "free block missing from the list at block " + std::to_string(*unvisited.begin());
        return false;
    }
    return true;
}
#endif

// Correctness-only replay of a strictly validated bundled trace from stdin, through
// the common Allocator interface. Unknown IDs and rejected frees are fatal.
#include "allocator.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>


struct Live {
    uint64_t block;
    uint64_t bytes;
    uint8_t mark;
};
using LiveIds = std::unordered_map<uint64_t, Live>;

static void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

static void mark_payload(Allocator& allocator, const Live& entry) {
    if (entry.bytes != 0) {
        auto* data = allocator.payload_data(entry.block);
        data[0] = entry.mark;
        data[entry.bytes - 1] = entry.mark ^ 0xff;
    }
}

static void verify_payload(Allocator& allocator, const Live& entry) {
    if (entry.bytes == 0) return;
    const auto* data = allocator.payload_data(entry.block);
    require(data[entry.bytes - 1] == (entry.mark ^ 0xff), "payload end changed");
    if (entry.bytes > 1) require(data[0] == entry.mark, "payload start changed");
}

static void validate(Allocator& allocator, const LiveIds& ids) {
    std::string error;
    if (!allocator.check(error)) throw std::runtime_error(error);

    std::unordered_set<uint64_t> allocated;
    const Heap& heap = allocator.heap();
    for (uint64_t block = Heap::FIRST_BLOCK; !heap.is_epilogue(block);
         block = heap.next_block(block)) {
        if (heap.is_alloc(block)) allocated.insert(block);
    }

    for (const auto& entry : ids) {
        const auto& live = entry.second;
        require(allocated.erase(live.block) == 1, "duplicate or nonallocated simulated block");
        require(heap.payload_capacity(live.block) >= live.bytes, "simulated block is too small");
        verify_payload(allocator, live);
    }
    require(allocated.empty(), "allocated block missing from the live ID map");
}

static uint64_t read_id() {
    uint64_t id;
    require(bool(std::cin >> std::hex >> id >> std::dec), "invalid trace ID");
    return id;
}

static uint64_t read_size() {
    uint64_t size;
    require(bool(std::cin >> size), "invalid trace size");
    return size;
}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "usage: replay_allocator_trace POLICY OP_LIMIT RESERVE_BYTES < trace\n"
                     "       POLICY is implicit, explicit, segregated, or rbtree\n"
                     "       OP_LIMIT=0 reads until EOF\n";
        return EXIT_FAILURE;
    }
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    uint64_t operations = 0;
    try {
        const auto limit = std::stoull(argv[2]);
        const auto policy = make_allocator(argv[1]);
        require(policy != nullptr, "unknown allocator policy");
        Allocator& allocator = *policy;
        allocator.init(std::stoull(argv[3]));
        LiveIds ids;
        char operation;
        while ((limit == 0 || operations < limit) && (std::cin >> operation)) {
            const uint64_t id = read_id();
            const uint8_t mark = static_cast<uint8_t>(id ^ operations);
            if (operation == 'a') {
                const auto size = read_size();
                const auto block = allocator.malloc(size);
                require(block != Allocator::NIL, "allocation failed");
                const Live entry{block, size, mark};
                require(ids.emplace(id, entry).second, "allocation ID already live");
                mark_payload(allocator, entry);
            } else if (operation == 'r' || operation == 'f') {
                const auto found = ids.find(id);
                require(found != ids.end(), "unknown live ID");
                const Live old = found->second;
                verify_payload(allocator, old);
                ids.erase(found);
                if (operation == 'f') {
                    require(allocator.free(old.block), "allocator rejected the free of a live block");
                } else {
                    const auto size = read_size();
                    const auto new_id = read_id();
                    require(size > 0, "invalid zero-size realloc in trace");
                    const auto block = allocator.realloc(old.block, size);
                    require(block != Allocator::NIL, "reallocation failed");
                    const auto* data = allocator.payload_data(block);
                    if (old.bytes == 1) require(data[0] == (old.mark ^ 0xff), "realloc lost data");
                    if (old.bytes > 1) require(data[0] == old.mark, "realloc lost prefix");
                    if (old.bytes > 1 && old.bytes <= size) {
                        require(data[old.bytes - 1] == (old.mark ^ 0xff), "realloc lost retained tail");
                    }
                    const Live entry{block, size, mark};
                    require(ids.emplace(new_id, entry).second, "realloc destination ID already live");
                    mark_payload(allocator, entry);
                }
            } else {
                throw std::runtime_error("unrecognized trace operation");
            }
            if (++operations % 50000 == 0) validate(allocator, ids);
        }
        require(limit == 0 ? std::cin.eof() && !std::cin.bad() : operations == limit,
                "trace ended before requested operation count or input failed");
        validate(allocator, ids);
        const AllocStats& s = allocator.stats();
        std::cout << allocator.name() << ": " << operations << " operations passed, " << ids.size()
                  << " live IDs, " << allocator.heap().size() << " B simulated heap, "
                  << (s.fit_searches ? double(s.blocks_examined) / s.fit_searches : 0.0)
                  << " blocks examined per fit search, " << s.reallocs_in_place << "/" << s.reallocs
                  << " reallocs in place\n";
    } catch (const std::exception& error) {
        std::cerr << argv[1] << " after " << operations << " operations: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}

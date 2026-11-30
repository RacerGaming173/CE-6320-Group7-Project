// Replay loop. Maps trace IDs to blocks, calls the policy, and records metrics.
#include "replay.h"

#include <chrono>
#include <stdexcept>
#include <string>

namespace {

// The block table maps a trace ID to an index into this array, which holds the
// block's offset and the requested size that utilization needs.
struct LiveRecord {
    uint64_t offset;
    uint64_t size;
};

class Records {
public:
    explicit Records(uint64_t capacity) { live_.reserve(capacity); }
    uint64_t add(uint64_t offset, uint64_t size) {
        if (free_.empty()) {
            live_.push_back({offset, size});
            return live_.size() - 1;
        }
        const uint64_t index = free_.back();
        free_.pop_back();
        live_[index] = {offset, size};
        return index;
    }
    LiveRecord& operator[](uint64_t index) { return live_[index]; }
    void release(uint64_t index) { free_.push_back(index); }

private:
    std::vector<LiveRecord> live_;
    std::vector<uint64_t> free_;
};

FragSample sample_heap(const Heap& heap, uint64_t op, uint64_t live_bytes) {
    FragSample s{op, live_bytes, heap.size(), 0, 0};
    for (uint64_t b = Heap::FIRST_BLOCK; !heap.is_epilogue(b); b = heap.next_block(b)) {
        if (heap.is_alloc(b)) continue;
        const uint64_t size = heap.block_size(b);
        s.free_bytes += size;
        if (size > s.largest_free) s.largest_free = size;
    }
    return s;
}

[[noreturn]] void fail(uint64_t op_index, const std::string& what) {
    throw std::runtime_error("trace line " + std::to_string(op_index + 1) + ": " + what);
}

}  // namespace

RunResult replay(const std::vector<TraceOp>& ops, Allocator& allocator,
                 const ReplayOptions& options, std::vector<FragSample>& samples) {
    using Clock = std::chrono::steady_clock;
    BlockTable table(options.table_capacity);
    Records records(options.record_capacity);
    RunResult r;
    uint64_t live_bytes = 0, live_blocks = 0;
    double frag_sum = 0;
    samples.clear();

    Clock::duration elapsed{};
    Clock::time_point start = Clock::now();
    for (uint64_t i = 0; i < ops.size(); ++i) {
        const TraceOp& op = ops[i];
        if (op.kind == TraceOp::Alloc) {
            const uint64_t block = allocator.malloc(op.size);
            if (block == Allocator::NIL) fail(i, "malloc failed");
            if (!table.insert(op.id, records.add(block, op.size))) fail(i, "id is already live");
            live_bytes += op.size;
            ++live_blocks;
        } else {
            const uint64_t index = table.lookup(op.id);
            if (index == BlockTable::NIL) fail(i, "unknown id");
            LiveRecord& rec = records[index];
            if (op.kind == TraceOp::Free) {
                if (!allocator.free(rec.offset)) fail(i, "allocator rejected the free");
                table.remove(op.id);
                records.release(index);
                live_bytes -= rec.size;
                --live_blocks;
            } else {
                const uint64_t block = allocator.realloc(rec.offset, op.size);
                if (block == Allocator::NIL) fail(i, "realloc failed");
                live_bytes = live_bytes - rec.size + op.size;
                rec = {block, op.size};
                if (op.new_id != op.id) {
                    table.remove(op.id);
                    if (!table.insert(op.new_id, index)) fail(i, "new id is already live");
                }
            }
        }
        if (live_bytes > r.peak_live_bytes) r.peak_live_bytes = live_bytes;
        if (live_blocks > r.peak_live_blocks) r.peak_live_blocks = live_blocks;

        const bool sample = options.sample_every != 0 && (i + 1) % options.sample_every == 0;
#ifdef HEAP_CHECK
        const bool check = options.check_every != 0 && (i + 1) % options.check_every == 0;
#else
        const bool check = false;
#endif
        if (sample || check) {
            elapsed += Clock::now() - start;
            if (sample) {
                samples.push_back(sample_heap(allocator.heap(), i + 1, live_bytes));
                frag_sum += samples.back().fragmentation();
            }
#ifdef HEAP_CHECK
            std::string err;
            if (check && !allocator.check(err)) fail(i, err);
#endif
            start = Clock::now();
        }
    }
    elapsed += Clock::now() - start;

    if (samples.empty() || samples.back().op != ops.size()) {
        samples.push_back(sample_heap(allocator.heap(), ops.size(), live_bytes));
        frag_sum += samples.back().fragmentation();
    }

    r.ops = ops.size();
    r.seconds = std::chrono::duration<double>(elapsed).count();
    r.heap_bytes = allocator.heap().size();
    r.frag_mean = frag_sum / double(samples.size());
    r.frag_final = samples.back().fragmentation();
    r.alloc = allocator.stats();
    r.heap_extends = allocator.heap().extend_calls();
    r.table = table.probe_stats();
    return r;
}

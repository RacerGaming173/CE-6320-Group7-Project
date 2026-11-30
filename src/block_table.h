// Trace-ID map for the replay harness. Maps each trace ID to a 64-bit value; the
// replay loop stores an index into its live-block records. Open addressing with
// linear probing, tombstone deletion, and a power-of-2 capacity.
#pragma once

#include <cstdint>
#include <vector>

class BlockTable {
public:
    static constexpr uint64_t NIL = ~0ull;

    explicit BlockTable(uint64_t initial_capacity = 16);

    // Maps id to a value. Returns false and changes nothing if id is already present.
    bool insert(uint64_t id, uint64_t offset);

    // Returns the value stored for id, or NIL if id is not in the table.
    uint64_t lookup(uint64_t id) const;

    // Replaces the value stored for an existing id. Returns false if not found.
    bool update(uint64_t id, uint64_t new_offset);

    // Removes id from the table. Returns false if not found.
    bool remove(uint64_t id);

    uint64_t size()  const { return size_; }
    bool     empty() const { return size_ == 0; }

    // One search per insert, lookup, update, or remove that reaches the slots,
    // and one probe per slot it visits. Rehashing during growth is not counted.
    struct ProbeStats {
        uint64_t searches = 0;
        uint64_t probes   = 0;
    };
    const ProbeStats& probe_stats() const { return probe_stats_; }

private:
    static constexpr uint64_t MIN_CAP = 16;

    enum class State : uint8_t { Empty, Occupied, Deleted };

    struct Slot {
        uint64_t key   = 0;
        uint64_t value = 0;
        State    state = State::Empty;
    };

    // MurmurHash3 finalizer. Pointer IDs are 16-byte aligned, so their low bits
    // are always zero; mixing all 64 bits spreads them across slots.
    static uint64_t mix(uint64_t k) {
        k ^= k >> 33;
        k *= 0xff51afd7ed558ccdULL;
        k ^= k >> 33;
        k *= 0xc4ceb9fe1a85ec53ULL;
        k ^= k >> 33;
        return k;
    }

    // Returns the index of the occupied slot with key (found=true), the first
    // deleted slot before an empty one, or the first empty slot (found=false).
    uint64_t find_slot(uint64_t key, bool& found) const;

    void grow();

    std::vector<Slot> slots_;
    uint64_t size_ = 0;
    uint64_t cap_  = 0;   // always a power of 2; equals slots_.size()
    mutable ProbeStats probe_stats_;  // mutable so the const find_slot can count
};

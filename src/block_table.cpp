#include "block_table.h"

BlockTable::BlockTable(uint64_t initial_capacity) {
    uint64_t cap = MIN_CAP;
    while (cap < initial_capacity) cap *= 2;
    cap_ = cap;
    slots_.assign(cap_, Slot{});
}

uint64_t BlockTable::find_slot(uint64_t key, bool& found) const {
    const uint64_t mask = cap_ - 1;
    uint64_t idx = mix(key) & mask;
    uint64_t first_dead = cap_;  // cap_ means "no tombstone seen yet"
    for (uint64_t i = 0; i < cap_; ++i) {
        const Slot& s = slots_[idx];
        if (s.state == State::Empty) {
            found = false;
            return first_dead < cap_ ? first_dead : idx;
        }
        if (s.state == State::Deleted) {
            if (first_dead == cap_) first_dead = idx;
        } else if (s.key == key) {
            found = true;
            return idx;
        }
        idx = (idx + 1) & mask;
    }
    // Unreachable when load factor is maintained below 0.75:
    // at least one Empty slot always exists before the loop exhausts.
    found = false;
    return first_dead < cap_ ? first_dead : cap_;
}

void BlockTable::grow() {
    const uint64_t new_cap = cap_ == 0 ? MIN_CAP : cap_ * 2;
    std::vector<Slot> old = std::move(slots_);
    slots_.assign(new_cap, Slot{});
    cap_ = new_cap;
    size_ = 0;
    for (const Slot& s : old) {
        if (s.state != State::Occupied) continue;
        bool found;
        uint64_t idx = find_slot(s.key, found);
        slots_[idx] = s;
        ++size_;
    }
}

bool BlockTable::insert(uint64_t id, uint64_t offset) {
    // Grow before probing so the invariant (at least one empty slot) holds.
    if (size_ * 4 >= cap_ * 3) grow();
    bool found;
    uint64_t idx = find_slot(id, found);
    if (found) return false;
    slots_[idx] = {id, offset, State::Occupied};
    ++size_;
    return true;
}

uint64_t BlockTable::lookup(uint64_t id) const {
    if (empty()) return NIL;
    bool found;
    uint64_t idx = find_slot(id, found);
    return found ? slots_[idx].value : NIL;
}

bool BlockTable::update(uint64_t id, uint64_t new_offset) {
    if (empty()) return false;
    bool found;
    uint64_t idx = find_slot(id, found);
    if (!found) return false;
    slots_[idx].value = new_offset;
    return true;
}

bool BlockTable::remove(uint64_t id) {
    if (empty()) return false;
    bool found;
    uint64_t idx = find_slot(id, found);
    if (!found) return false;
    slots_[idx].state = State::Deleted;
    --size_;
    return true;
}

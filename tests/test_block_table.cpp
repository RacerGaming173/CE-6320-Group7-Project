// Tests for BlockTable: insert, lookup, update, remove, missing IDs,
// NIL key, tombstone probe correctness, resize, and a stress comparison
// against std::unordered_map.
#include "block_table.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

static constexpr uint64_t NIL = BlockTable::NIL;

#define REQUIRE(condition)                                                      \
    do {                                                                        \
        if (!(condition))                                                       \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #condition); \
    } while (0)

static void test_insert_lookup() {
    BlockTable t;
    REQUIRE(t.empty());
    REQUIRE(t.size() == 0);
    REQUIRE(t.lookup(1) == NIL);

    REQUIRE(t.insert(1, 100));
    REQUIRE(t.size() == 1);
    REQUIRE(!t.empty());
    REQUIRE(t.lookup(1) == 100);

    REQUIRE(t.insert(2, 200));
    REQUIRE(t.size() == 2);
    REQUIRE(t.lookup(2) == 200);
    REQUIRE(t.lookup(1) == 100);  // existing entry intact

    REQUIRE(!t.insert(1, 300));   // a duplicate changes nothing
    REQUIRE(t.lookup(1) == 100);  // unchanged
    REQUIRE(t.size() == 2);
}

static void test_update() {
    BlockTable t;
    REQUIRE(!t.update(1, 999));  // empty table

    t.insert(1, 100);
    REQUIRE(t.update(1, 200));
    REQUIRE(t.lookup(1) == 200);

    REQUIRE(!t.update(2, 300));  // 2 not in table
    REQUIRE(t.lookup(1) == 200); // unchanged
    REQUIRE(t.size() == 1);
}

static void test_remove() {
    BlockTable t;
    REQUIRE(!t.remove(1));  // empty table

    t.insert(1, 100);
    t.insert(2, 200);
    REQUIRE(t.remove(1));
    REQUIRE(t.lookup(1) == NIL);
    REQUIRE(t.lookup(2) == 200);  // other entry intact
    REQUIRE(t.size() == 1);

    REQUIRE(!t.remove(1));        // already removed
    REQUIRE(t.remove(2));
    REQUIRE(t.empty());
    REQUIRE(t.size() == 0);
}

static void test_missing_ids() {
    BlockTable t;
    t.insert(42, 1000);

    REQUIRE(t.lookup(0)  == NIL);
    REQUIRE(t.lookup(43) == NIL);
    REQUIRE(t.lookup(99) == NIL);

    REQUIRE(!t.update(0,  1));
    REQUIRE(!t.update(43, 1));
    REQUIRE(!t.remove(0));
    REQUIRE(!t.remove(43));

    REQUIRE(t.size() == 1);  // t still has entry for 42
}

// The all-ones NIL value is a valid key. The table marks each slot with a state
// instead of reserving a sentinel key.
static void test_nil_key() {
    BlockTable t;
    REQUIRE(t.lookup(NIL) == NIL);   // a missing key returns NIL
    REQUIRE(t.insert(NIL, 48));
    REQUIRE(t.lookup(NIL) == 48);
    REQUIRE(!t.insert(NIL, 64));     // duplicate fails
    REQUIRE(t.lookup(NIL) == 48);    // unchanged

    REQUIRE(t.update(NIL, 64));
    REQUIRE(t.lookup(NIL) == 64);

    REQUIRE(t.remove(NIL));
    REQUIRE(t.lookup(NIL) == NIL);
    REQUIRE(t.empty());
}

// Tombstone slots must not stop lookup or update of entries that hash past them
// in the probe sequence.
static void test_tombstone_probe() {
    BlockTable t;
    for (uint64_t i = 0; i < 20; ++i) t.insert(i, i * 100);

    for (uint64_t i = 5; i < 15; ++i) REQUIRE(t.remove(i));

    for (uint64_t i = 0;  i < 5;  ++i) REQUIRE(t.lookup(i) == i * 100);
    for (uint64_t i = 5;  i < 15; ++i) REQUIRE(t.lookup(i) == NIL);
    for (uint64_t i = 15; i < 20; ++i) REQUIRE(t.lookup(i) == i * 100);
    REQUIRE(t.size() == 10);

    // Re-inserts land in tombstone slots.
    for (uint64_t i = 5; i < 15; ++i) {
        REQUIRE(t.insert(i, i * 200));
        REQUIRE(t.lookup(i) == i * 200);
    }
    REQUIRE(t.size() == 20);

    for (uint64_t i = 15; i < 20; ++i) {
        REQUIRE(t.update(i, i * 300));
        REQUIRE(t.lookup(i) == i * 300);
    }
}

// Enough entries to resize several times. Every entry must survive each resize.
static void test_resize() {
    BlockTable t;
    const uint64_t N = 1000;

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.insert(i, i * 16 + 16));
    REQUIRE(t.size() == N);

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i * 16 + 16);

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.update(i, i * 32 + 32));
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i * 32 + 32);

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.remove(i));
    REQUIRE(t.empty());

    // Every slot that was used is now a tombstone.
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.insert(i, i + 1));
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i + 1);
}

static void test_probe_counts() {
    BlockTable t;
    REQUIRE(t.lookup(7) == NIL);  // an empty table returns without searching
    REQUIRE(t.probe_stats().searches == 0 && t.probe_stats().probes == 0);

    REQUIRE(t.insert(1, 16));
    REQUIRE(t.probe_stats().searches == 1 && t.probe_stats().probes == 1);
    REQUIRE(t.lookup(1) == 16);
    REQUIRE(t.probe_stats().searches == 2 && t.probe_stats().probes == 2);

    // The 13th insert into 16 slots grows the table. Rehashing the 12 existing
    // entries must not count, so the insert adds exactly one search.
    for (uint64_t i = 2; i <= 12; ++i) REQUIRE(t.insert(i, i * 16));
    const BlockTable::ProbeStats before = t.probe_stats();
    REQUIRE(before.searches == 13 && before.probes >= 13);
    REQUIRE(t.insert(13, 13 * 16));
    REQUIRE(t.probe_stats().searches == before.searches + 1);
    REQUIRE(t.probe_stats().probes > before.probes);
    REQUIRE(t.probe_stats().probes <= before.probes + 14);
    for (uint64_t i = 1; i <= 13; ++i) REQUIRE(t.lookup(i) == i * 16);
}

// Cross-check every operation against std::unordered_map across random
// inserts, lookups, updates, and removes.
static void stress(uint64_t operations) {
    BlockTable t;
    std::unordered_map<uint64_t, uint64_t> ref;
    std::vector<uint64_t> ids;  // live IDs for sampling without scanning ref
    std::mt19937_64 rng(0xCE6320ULL);

    for (uint64_t op = 0; op < operations; ++op) {
        const uint64_t action = rng() % 4;
        if (ids.empty() || action == 0) {
            // The ID range is small, so some inserts are duplicates.
            const uint64_t id     = rng() % (operations / 4 + 16);
            const uint64_t offset = (rng() % 65536) * 16 + 16;
            const bool inserted   = t.insert(id, offset);
            if (ref.count(id)) {
                REQUIRE(!inserted);
            } else {
                REQUIRE(inserted);
                ref[id] = offset;
                ids.push_back(id);
            }
        } else if (action == 1) {
            const uint64_t id = ids[rng() % ids.size()];
            REQUIRE(t.lookup(id) == ref.at(id));
        } else if (action == 2) {
            const uint64_t id         = ids[rng() % ids.size()];
            const uint64_t new_offset = (rng() % 65536) * 16 + 16;
            REQUIRE(t.update(id, new_offset));
            ref[id] = new_offset;
        } else {
            const uint64_t pos = rng() % ids.size();
            const uint64_t id  = ids[pos];
            REQUIRE(t.remove(id));
            ref.erase(id);
            ids[pos] = ids.back();
            ids.pop_back();
        }
        REQUIRE(t.size() == ref.size());
    }

    for (const auto& [id, offset] : ref) REQUIRE(t.lookup(id) == offset);

    for (const uint64_t id : ids) REQUIRE(t.remove(id));
    REQUIRE(t.empty());

    std::printf("  %llu random ops (seed 0xCE6320)\n",
                static_cast<unsigned long long>(operations));
}

int main(int argc, char** argv) {
    const uint64_t operations = argc > 1 ? std::stoull(argv[1]) : 100000;
    const char* test = "?";
    try {
        test = "insert and lookup";   test_insert_lookup();
        test = "update";              test_update();
        test = "remove";              test_remove();
        test = "missing IDs";         test_missing_ids();
        test = "NIL key";             test_nil_key();
        test = "tombstone probe";     test_tombstone_probe();
        test = "resize";              test_resize();
        test = "probe counts";        test_probe_counts();
        test = "stress";              stress(operations);
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s failed at %s\n", test, failure.what());
        return EXIT_FAILURE;
    }
    std::puts("all block table tests passed");
    return EXIT_SUCCESS;
}

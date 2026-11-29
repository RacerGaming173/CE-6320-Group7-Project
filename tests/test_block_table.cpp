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

    REQUIRE(!t.insert(1, 300));   // duplicate: no-op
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

// NIL (all-ones) is a valid key: the table uses slot state, not key sentinels.
static void test_nil_key() {
    BlockTable t;
    REQUIRE(t.lookup(NIL) == NIL);   // absent → NIL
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

// Verify that deleted (tombstone) slots don't block lookup or update of
// entries that hash past them in the probe sequence.
static void test_tombstone_probe() {
    BlockTable t;
    // Insert 20 entries, then remove a contiguous run in the middle.
    for (uint64_t i = 0; i < 20; ++i) t.insert(i, i * 100);

    for (uint64_t i = 5; i < 15; ++i) REQUIRE(t.remove(i));

    for (uint64_t i = 0;  i < 5;  ++i) REQUIRE(t.lookup(i) == i * 100);
    for (uint64_t i = 5;  i < 15; ++i) REQUIRE(t.lookup(i) == NIL);
    for (uint64_t i = 15; i < 20; ++i) REQUIRE(t.lookup(i) == i * 100);
    REQUIRE(t.size() == 10);

    // Re-inserting into tombstoned slots should succeed and be visible.
    for (uint64_t i = 5; i < 15; ++i) {
        REQUIRE(t.insert(i, i * 200));
        REQUIRE(t.lookup(i) == i * 200);
    }
    REQUIRE(t.size() == 20);

    // Update through tombstoned slots.
    for (uint64_t i = 15; i < 20; ++i) {
        REQUIRE(t.update(i, i * 300));
        REQUIRE(t.lookup(i) == i * 300);
    }
}

// Insert enough entries to trigger multiple resizes and verify every entry
// survives and remains accessible afterward.
static void test_resize() {
    BlockTable t;
    const uint64_t N = 1000;

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.insert(i, i * 16 + 16));
    REQUIRE(t.size() == N);

    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i * 16 + 16);

    // Update all entries while the table is large.
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.update(i, i * 32 + 32));
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i * 32 + 32);

    // Remove all entries.
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.remove(i));
    REQUIRE(t.empty());

    // Re-insert after clearing to exercise post-tombstone behavior.
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.insert(i, i + 1));
    for (uint64_t i = 0; i < N; ++i) REQUIRE(t.lookup(i) == i + 1);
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
            // insert (may hit a duplicate; check both outcomes)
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
            // lookup a live ID
            const uint64_t id = ids[rng() % ids.size()];
            REQUIRE(t.lookup(id) == ref.at(id));
        } else if (action == 2) {
            // update a live ID
            const uint64_t id         = ids[rng() % ids.size()];
            const uint64_t new_offset = (rng() % 65536) * 16 + 16;
            REQUIRE(t.update(id, new_offset));
            ref[id] = new_offset;
        } else {
            // remove a live ID
            const uint64_t pos = rng() % ids.size();
            const uint64_t id  = ids[pos];
            REQUIRE(t.remove(id));
            ref.erase(id);
            ids[pos] = ids.back();
            ids.pop_back();
        }
        REQUIRE(t.size() == ref.size());
    }

    // Final cross-check: every ref entry is reachable.
    for (const auto& [id, offset] : ref) REQUIRE(t.lookup(id) == offset);

    // Clean up and verify empty.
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
        test = "stress";              stress(operations);
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s failed at %s\n", test, failure.what());
        return EXIT_FAILURE;
    }
    std::puts("all block table tests passed");
    return EXIT_SUCCESS;
}

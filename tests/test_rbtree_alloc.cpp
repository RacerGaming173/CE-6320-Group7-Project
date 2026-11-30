// Tests for the red-black tree best-fit policy: minimum block size, exact best
// fit with the offset tie-break, coalescing, realloc, rejected inputs, checker
// corruption detection, and a randomized run that compares every malloc with a
// brute-force best fit and runs the checker after every op.
//   test_rbtree_alloc [stress_ops]
#include "rbtree_alloc.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef HEAP_CHECK
#error "build tests with -DHEAP_CHECK"
#endif

using Offset = uint64_t;
static constexpr Offset NIL = Allocator::NIL;
static constexpr uint64_t MIN = RBTreeAlloc::RB_MIN;

#define REQUIRE(condition)                                                        \
    do {                                                                          \
        if (!(condition))                                                         \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #condition); \
    } while (0)

static void check(const RBTreeAlloc& a) {
    std::string err;
    if (!a.check(err)) throw std::runtime_error(err);
}

static Offset alloc(RBTreeAlloc& a, uint64_t bytes) {
    const Offset b = a.malloc(bytes);
    REQUIRE(b != NIL);
    check(a);
    REQUIRE(a.heap().is_alloc(b));
    REQUIRE(a.heap().payload_capacity(b) >= bytes);
    return b;
}

// Allocates a block of exactly block_size bytes (a multiple of 16, at least MIN).
static Offset take(RBTreeAlloc& a, uint64_t block_size) {
    return alloc(a, block_size - Heap::OVERHEAD);
}

static void release(RBTreeAlloc& a, Offset b) {
    REQUIRE(a.free(b));
    check(a);
}

static uint64_t rb_size(uint64_t bytes) { return std::max(MIN, Heap::block_size_for(bytes)); }

static void test_min_block() {
    RBTreeAlloc a;
    check(a);
    const Offset zero = alloc(a, 0);
    const Offset one = alloc(a, 1);
    REQUIRE(a.heap().block_size(zero) == MIN && a.heap().block_size(one) == MIN);
    REQUIRE(a.heap().block_size(alloc(a, MIN - Heap::OVERHEAD)) == MIN);
    REQUIRE(a.heap().block_size(alloc(a, MIN - Heap::OVERHEAD + 1)) == MIN + Heap::ALIGN);

    // A tail under MIN stays attached to the block instead of becoming a free node.
    const Offset big = take(a, 112);
    REQUIRE(a.realloc(big, 112 - Heap::OVERHEAD - 32) == big);
    REQUIRE(a.heap().block_size(big) == 112);
    REQUIRE(a.realloc(big, 64 - Heap::OVERHEAD) == big);
    REQUIRE(a.heap().block_size(big) == 64 && !a.heap().is_alloc(big + 64));
    check(a);
}

static void test_best_fit() {
    RBTreeAlloc a;
    std::vector<Offset> holes;
    for (uint64_t size : {160, 64, 96, 64, 256}) {
        holes.push_back(take(a, size));
        take(a, MIN);  // keeps the holes from coalescing
    }
    for (Offset h : holes) release(a, h);

    REQUIRE(take(a, 64) == holes[1]);   // two 64 B holes: the lower offset wins
    REQUIRE(take(a, 64) == holes[3]);
    REQUIRE(take(a, 80) == holes[2]);   // smallest hole that fits is 96 B
    REQUIRE(a.heap().block_size(holes[2]) == 96);  // a 16 B tail is too small to split off
    REQUIRE(take(a, 200 + 8) == holes[4]);  // 256 B hole, split into 208 + 48
    REQUIRE(!a.heap().is_alloc(holes[4] + 208) && a.heap().block_size(holes[4] + 208) == MIN);
    REQUIRE(take(a, 160) == holes[0]);  // exact fit
    REQUIRE(take(a, MIN) == holes[4] + 208);
}

static void test_coalesce() {
    for (bool free_left : {false, true}) {
        for (bool free_right : {false, true}) {
            RBTreeAlloc a;
            alloc(a, 16);
            const Offset left = alloc(a, 16);
            const Offset middle = alloc(a, 16);
            const Offset right = alloc(a, 16);
            alloc(a, 16);
            if (free_left) release(a, left);
            if (free_right) release(a, right);
            release(a, middle);
            const Offset merged = free_left ? left : middle;
            const uint64_t size = MIN * (1 + free_left + free_right);
            REQUIRE(!a.heap().is_alloc(merged) && a.heap().block_size(merged) == size);
            REQUIRE(take(a, size) == merged);
        }
    }
}

static void fill(RBTreeAlloc& a, Offset b, uint64_t n, uint8_t seed) {
    uint8_t* p = a.payload_data(b);
    for (uint64_t i = 0; i < n; ++i) p[i] = uint8_t(seed + i * 7);
}

static bool intact(RBTreeAlloc& a, Offset b, uint64_t n, uint8_t seed) {
    const uint8_t* p = a.payload_data(b);
    for (uint64_t i = 0; i < n; ++i)
        if (p[i] != uint8_t(seed + i * 7)) return false;
    return true;
}

static void test_realloc() {
    RBTreeAlloc a;
    const Offset b = alloc(a, 100);
    REQUIRE(a.heap().block_size(b) == 128);
    fill(a, b, 100, 3);
    const Offset guard = alloc(a, 16);

    REQUIRE(a.realloc(b, 40) == b);  // shrink in place, 64 B tail freed
    check(a);
    REQUIRE(a.heap().block_size(b) == 64 && !a.heap().is_alloc(b + 64));
    REQUIRE(intact(a, b, 40, 3));
    REQUIRE(a.stats().reallocs == 1 && a.stats().reallocs_in_place == 1);

    const Offset moved = a.realloc(b, 4000);  // growth always moves this policy's block
    REQUIRE(moved != NIL && moved != b);
    check(a);
    REQUIRE(intact(a, moved, 40, 3));
    REQUIRE(!a.heap().is_alloc(b));
    REQUIRE(a.heap().is_alloc(guard));

    const Offset fresh = a.realloc(NIL, 24);
    REQUIRE(fresh != NIL && a.heap().is_alloc(fresh));
    const uint64_t frees = a.stats().frees;
    REQUIRE(a.realloc(fresh, 0) == NIL);
    REQUIRE(!a.heap().is_alloc(fresh) && a.stats().frees == frees + 1);
    check(a);
}

static void test_rejected_inputs() {
    RBTreeAlloc a;
    const Offset b = alloc(a, 64);
    alloc(a, 16);
    for (Offset bad : {NIL, Heap::PROLOGUE, a.heap().epilogue(), b + 1, b + 16}) {
        REQUIRE(!a.free(bad));
        if (bad != NIL) REQUIRE(a.realloc(bad, 32) == NIL);  // realloc(NIL, n) is malloc(n)
        check(a);
    }
    release(a, b);
    REQUIRE(!a.free(b));  // double free
    REQUIRE(a.realloc(b, 32) == NIL);
    check(a);
}

// Tree fields live in the free block's payload: left, right, then parent | color.
struct Node {
    Offset left, right, parent;
    bool red;
};

static Node node(const Heap& h, Offset x) {
    const uint64_t pword = h.get(x + 3 * Heap::WSIZE);
    return {h.get(x + Heap::WSIZE), h.get(x + 2 * Heap::WSIZE), pword & ~1ull, bool(pword & 1)};
}

// Builds a tree of 15 free blocks of distinct sizes, separated by allocated guards.
static RBTreeAlloc tree_fixture(std::vector<Offset>& holes, std::vector<Offset>& guards) {
    RBTreeAlloc a;
    for (uint64_t i = 0; i < 15; ++i) {
        holes.push_back(take(a, MIN + 16 * ((i * 7) % 15)));
        guards.push_back(take(a, MIN));
    }
    for (Offset h : holes) release(a, h);
    return a;
}

static Offset find_root(const Heap& h, const std::vector<Offset>& holes) {
    for (Offset x : holes)
        if (node(h, x).parent == 0) return x;
    throw std::runtime_error("no root");
}

static void expect_corruption(const char* what, const std::string& needle,
                              const std::function<void(Heap&, const std::vector<Offset>&,
                                                       const std::vector<Offset>&, Offset)>& corrupt) {
    std::vector<Offset> holes, guards;
    RBTreeAlloc a = tree_fixture(holes, guards);
    check(a);
    Heap& h = const_cast<Heap&>(a.heap());
    corrupt(h, holes, guards, find_root(h, holes));
    std::string err;
    if (a.check(err)) throw std::runtime_error(std::string("checker missed: ") + what);
    if (err.find(needle) == std::string::npos)
        throw std::runtime_error(std::string("wrong message for ") + what + ": " + err);
}

static Offset some_leaf(const Heap& h, const std::vector<Offset>& holes) {
    for (Offset x : holes) {
        const Node n = node(h, x);
        if (n.left == 0 && n.right == 0) return x;
    }
    throw std::runtime_error("no leaf");
}

static void set_left(Heap& h, Offset x, Offset v) { h.put(x + Heap::WSIZE, v); }
static void set_pword(Heap& h, Offset x, uint64_t v) { h.put(x + 3 * Heap::WSIZE, v); }

static void test_checker_detects_corruption() {
    expect_corruption("red root", "is red", [](Heap& h, auto&, auto&, Offset root) {
        set_pword(h, root, 1);
    });
    expect_corruption("wrong parent", "parent link", [](Heap& h, auto& holes, auto&, Offset root) {
        const Offset leaf = some_leaf(h, holes);
        const Node n = node(h, leaf);
        Offset wrong = root;
        if (n.parent == root) wrong = holes[0] != root ? holes[0] : holes[1];
        set_pword(h, leaf, wrong | uint64_t(n.red));
    });
    expect_corruption("swapped children", "order", [](Heap& h, auto&, auto&, Offset root) {
        const Node n = node(h, root);
        h.put(root + Heap::WSIZE, n.right);
        h.put(root + 2 * Heap::WSIZE, n.left);
    });
    expect_corruption("cycle", "", [](Heap& h, auto& holes, auto&, Offset root) {
        set_left(h, some_leaf(h, holes), root);
    });
    expect_corruption("allocated node", "allocated block", [](Heap& h, auto& holes, auto& guards, Offset) {
        const Offset leaf = some_leaf(h, holes);
        set_left(h, leaf, guards[0]);
    });
    expect_corruption("wild link", "out of bounds", [](Heap& h, auto& holes, auto&, Offset) {
        set_left(h, some_leaf(h, holes), h.size() + 4096);
    });
    expect_corruption("stray parent bits", "stray low bits", [](Heap& h, auto& holes, auto&, Offset) {
        const Offset leaf = some_leaf(h, holes);
        set_pword(h, leaf, h.get(leaf + 3 * Heap::WSIZE) | 4);
    });
    expect_corruption("dropped leaf", "", [](Heap& h, auto& holes, auto&, Offset) {
        const Offset leaf = some_leaf(h, holes);
        const Offset parent = node(h, leaf).parent;
        if (node(h, parent).left == leaf) set_left(h, parent, 0);
        else h.put(parent + 2 * Heap::WSIZE, 0);
    });
    expect_corruption("recolored node", "", [](Heap& h, auto& holes, auto&, Offset) {
        // Flipping one node's color breaks the black-height or red-red rule.
        const Offset leaf = some_leaf(h, holes);
        set_pword(h, leaf, h.get(leaf + 3 * Heap::WSIZE) ^ 1);
    });
}

// Random malloc, free, and realloc with the checker after every op. Each malloc
// must return what a brute-force scan finds: the smallest free block that fits,
// with the lowest offset breaking ties.
static void stress(uint64_t ops) {
    struct Live {
        Offset block;
        uint64_t bytes;
        uint8_t seed;
    };
    std::mt19937_64 rng(0x632007);
    auto size = [&]() -> uint64_t {
        const uint64_t r = rng() % 100;
        if (r < 3) return 0;
        if (r < 70) return 1 + rng() % 96;
        if (r < 97) return 97 + rng() % 1024;
        return 2048 + rng() % 16384;
    };
    RBTreeAlloc a;
    std::vector<Live> live;
    uint64_t mallocs = 0, best_fit_checks = 0, frees = 0, reallocs = 0, moved = 0;

    for (uint64_t i = 0; i < ops; ++i) {
        try {
            const uint64_t action = rng() % 100;
            if (live.empty() || (action < 45 && live.size() < 200)) {
                const uint64_t bytes = size();
                const uint64_t need = rb_size(bytes);
                Offset best = NIL;
                const Heap& h = a.heap();
                for (Offset b = Heap::FIRST_BLOCK; !h.is_epilogue(b); b = h.next_block(b)) {
                    if (h.is_alloc(b) || h.block_size(b) < need) continue;
                    if (best == NIL || h.block_size(b) < h.block_size(best)) best = b;
                }
                const Offset b = alloc(a, bytes);
                if (best != NIL) {
                    REQUIRE(b == best);
                    ++best_fit_checks;
                }
                const Live l{b, bytes, uint8_t(rng())};
                fill(a, b, bytes, l.seed);
                live.push_back(l);
                ++mallocs;
            } else {
                const uint64_t k = rng() % live.size();
                const Live old = live[k];
                REQUIRE(intact(a, old.block, old.bytes, old.seed));
                if (action < 80) {
                    release(a, old.block);
                    live[k] = live.back();
                    live.pop_back();
                    ++frees;
                } else {
                    const uint64_t bytes = 1 + size();
                    // This policy shrinks in place and always moves to grow.
                    const bool fits = rb_size(bytes) <= a.heap().block_size(old.block);
                    const Offset b = a.realloc(old.block, bytes);
                    REQUIRE(b != NIL);
                    check(a);
                    REQUIRE(fits ? b == old.block : b != old.block);
                    REQUIRE(intact(a, b, std::min(bytes, old.bytes), old.seed));
                    live[k] = {b, bytes, uint8_t(rng())};
                    fill(a, b, bytes, live[k].seed);
                    ++reallocs;
                    moved += !fits;
                }
            }
        } catch (const std::exception& e) {
            throw std::runtime_error("stress op " + std::to_string(i) + ": " + e.what());
        }
    }
    for (const Live& l : live) {
        REQUIRE(intact(a, l.block, l.bytes, l.seed));
        release(a, l.block);
    }
    REQUIRE(!a.heap().is_alloc(Heap::FIRST_BLOCK) &&
            a.heap().block_size(Heap::FIRST_BLOCK) == a.heap().size() - Heap::INITIAL_SIZE);
    std::printf("  %llu random ops (%llu malloc, %llu checked against brute-force best fit, "
                "%llu free, %llu realloc, %llu moved)\n",
                (unsigned long long)ops, (unsigned long long)mallocs,
                (unsigned long long)best_fit_checks, (unsigned long long)frees,
                (unsigned long long)reallocs, (unsigned long long)moved);
}

int main(int argc, char** argv) {
    const uint64_t ops = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 100000;
    const char* test = "?";
    try {
        test = "minimum block";      test_min_block();
        test = "best fit";           test_best_fit();
        test = "coalescing";         test_coalesce();
        test = "realloc";            test_realloc();
        test = "rejected inputs";    test_rejected_inputs();
        test = "checker";            test_checker_detects_corruption();
        test = "stress";             stress(ops);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s failed at %s\n", test, e.what());
        return EXIT_FAILURE;
    }
    std::puts("all red-black tree allocator tests passed");
    return EXIT_SUCCESS;
}

// Red-black tree best-fit policy.
#include "rbtree_alloc.h"
#include <cstring>
#include <utility>
#ifdef HEAP_CHECK
#  include <unordered_set>
#  include <vector>
#endif

void RBTreeAlloc::rb_rotate_left(uint64_t x) {
    uint64_t y = rb_right(x);
    rb_set_right(x, rb_left(y));
    if (rb_left(y)) rb_set_par(rb_left(y), x);
    rb_set_par(y, rb_par(x));
    if (!rb_par(x))                     root_ = y;
    else if (x == rb_left(rb_par(x)))   rb_set_left (rb_par(x), y);
    else                                 rb_set_right(rb_par(x), y);
    rb_set_left(y, x);
    rb_set_par(x, y);
}

void RBTreeAlloc::rb_rotate_right(uint64_t x) {
    uint64_t y = rb_left(x);
    rb_set_left(x, rb_right(y));
    if (rb_right(y)) rb_set_par(rb_right(y), x);
    rb_set_par(y, rb_par(x));
    if (!rb_par(x))                     root_ = y;
    else if (x == rb_right(rb_par(x)))  rb_set_right(rb_par(x), y);
    else                                 rb_set_left (rb_par(x), y);
    rb_set_right(y, x);
    rb_set_par(x, y);
}

void RBTreeAlloc::rb_insert_fixup(uint64_t z) {
    while (rb_is_red(rb_par(z))) {
        uint64_t zp  = rb_par(z);
        uint64_t zpp = rb_par(zp);
        if (zp == rb_left(zpp)) {
            uint64_t y = rb_right(zpp);
            if (rb_is_red(y)) {
                rb_set_clr(zp,  false);
                rb_set_clr(y,   false);
                rb_set_clr(zpp, true);
                z = zpp;
            } else {
                if (z == rb_right(zp)) {
                    z   = zp;
                    rb_rotate_left(z);
                    zp  = rb_par(z);
                    zpp = rb_par(zp);
                }
                rb_set_clr(zp,  false);
                rb_set_clr(zpp, true);
                rb_rotate_right(zpp);
            }
        } else {
            uint64_t y = rb_left(zpp);
            if (rb_is_red(y)) {
                rb_set_clr(zp,  false);
                rb_set_clr(y,   false);
                rb_set_clr(zpp, true);
                z = zpp;
            } else {
                if (z == rb_left(zp)) {
                    z   = zp;
                    rb_rotate_right(z);
                    zp  = rb_par(z);
                    zpp = rb_par(zp);
                }
                rb_set_clr(zp,  false);
                rb_set_clr(zpp, true);
                rb_rotate_left(zpp);
            }
        }
    }
    rb_set_clr(root_, false);
}

void RBTreeAlloc::rb_insert(uint64_t off) {
    rb_init(off);
    uint64_t y      = TNULL;
    uint64_t x      = root_;
    uint64_t off_sz = heap_.block_size(off);
    while (x) {
        y = x;
        x = (rb_cmp(heap_.block_size(x), x, off_sz, off) > 0)
            ? rb_left(x) : rb_right(x);
    }
    rb_set_par(off, y);
    if (!y)
        root_ = off;
    else if (rb_cmp(heap_.block_size(y), y, off_sz, off) > 0)
        rb_set_left(y, off);
    else
        rb_set_right(y, off);
    rb_insert_fixup(off);
}

void RBTreeAlloc::rb_transplant(uint64_t u, uint64_t v) {
    uint64_t up = rb_par(u);
    if (!up)                        root_ = v;
    else if (u == rb_left(up))      rb_set_left (up, v);
    else                            rb_set_right(up, v);
    if (v) rb_set_par(v, up);
}

void RBTreeAlloc::rb_delete_fixup(uint64_t x, uint64_t xp) {
    while (x != root_ && rb_is_blk(x)) {
        if (x == rb_left(xp)) {
            uint64_t w = rb_right(xp);
            if (rb_is_red(w)) {
                rb_set_clr(w,  false);
                rb_set_clr(xp, true);
                rb_rotate_left(xp);
                w = rb_right(xp);
            }
            if (rb_is_blk(rb_left(w)) && rb_is_blk(rb_right(w))) {
                rb_set_clr(w, true);
                x  = xp;
                xp = rb_par(x);
            } else {
                if (rb_is_blk(rb_right(w))) {
                    rb_set_clr(rb_left(w), false);
                    rb_set_clr(w, true);
                    rb_rotate_right(w);
                    w = rb_right(xp);
                }
                rb_set_clr(w,           rb_is_red(xp));
                rb_set_clr(xp,          false);
                rb_set_clr(rb_right(w), false);
                rb_rotate_left(xp);
                x = root_;
            }
        } else {
            uint64_t w = rb_left(xp);
            if (rb_is_red(w)) {
                rb_set_clr(w,  false);
                rb_set_clr(xp, true);
                rb_rotate_right(xp);
                w = rb_left(xp);
            }
            if (rb_is_blk(rb_right(w)) && rb_is_blk(rb_left(w))) {
                rb_set_clr(w, true);
                x  = xp;
                xp = rb_par(x);
            } else {
                if (rb_is_blk(rb_left(w))) {
                    rb_set_clr(rb_right(w), false);
                    rb_set_clr(w, true);
                    rb_rotate_left(w);
                    w = rb_left(xp);
                }
                rb_set_clr(w,          rb_is_red(xp));
                rb_set_clr(xp,         false);
                rb_set_clr(rb_left(w), false);
                rb_rotate_right(xp);
                x = root_;
            }
        }
    }
    if (x) rb_set_clr(x, false);
}

void RBTreeAlloc::rb_delete(uint64_t off) {
    uint64_t y         = off;
    bool     y_was_red = rb_is_red(y);
    uint64_t x, xp;

    if (!rb_left(off)) {
        x  = rb_right(off);
        xp = rb_par(off);
        rb_transplant(off, x);
    } else if (!rb_right(off)) {
        x  = rb_left(off);
        xp = rb_par(off);
        rb_transplant(off, x);
    } else {
        y = rb_right(off);
        while (rb_left(y)) y = rb_left(y);
        y_was_red = rb_is_red(y);
        x         = rb_right(y);
        if (rb_par(y) == off) {
            xp = y;
        } else {
            xp = rb_par(y);
            rb_transplant(y, x);
            rb_set_right(y, rb_right(off));
            rb_set_par(rb_right(off), y);
        }
        rb_transplant(off, y);
        rb_set_left(y, rb_left(off));
        rb_set_par(rb_left(off), y);
        rb_set_clr(y, rb_is_red(off));
    }
    if (!y_was_red)
        rb_delete_fixup(x, xp);
}

uint64_t RBTreeAlloc::rb_best_fit(uint64_t min_size) {
    ++stats_.fit_searches;
    uint64_t best = TNULL;
    uint64_t x    = root_;
    while (x) {
        ++stats_.blocks_examined;
        if (heap_.block_size(x) >= min_size) {
            best = x;
            x = rb_left(x);
        } else {
            x = rb_right(x);
        }
    }
    return best;
}

void RBTreeAlloc::init(uint64_t reserve_bytes) {
    Heap fresh(reserve_bytes);
    heap_ = std::move(fresh);
    root_ = TNULL;
    stats_ = {};
}

uint64_t RBTreeAlloc::rb_split(uint64_t off, uint64_t sz) {
    if (heap_.block_size(off) < sz + RB_MIN) return TNULL;
    return heap_.split(off, sz);
}

uint64_t RBTreeAlloc::extend_heap(uint64_t min_sz) {
    if (min_sz < RB_MIN) min_sz = RB_MIN;
    uint64_t off = heap_.extend(min_sz);
    off = heap_.coalesce(off, [this](uint64_t nbr) { remove_free(nbr); });
    return off;
}

uint64_t RBTreeAlloc::alloc_block(uint64_t sz) {
    uint64_t off = rb_best_fit(sz);
    if (!off) {
        ++stats_.fit_misses;
        off = extend_heap(sz);
    } else {
        remove_free(off);
    }
    uint64_t tail = rb_split(off, sz);
    heap_.set_alloc(off, true);
    if (tail) add_free(tail);
    return off;
}

void RBTreeAlloc::release(uint64_t off) {
    heap_.set_alloc(off, false);
    off = heap_.coalesce(off, [this](uint64_t nbr) { remove_free(nbr); });
    add_free(off);
}

uint64_t RBTreeAlloc::malloc(uint64_t bytes) {
    ++stats_.mallocs;
    return alloc_block(asize(bytes));
}

bool RBTreeAlloc::free(uint64_t block) {
    if (!heap_.is_allocated_block(block)) return false;
    ++stats_.frees;
    release(block);
    return true;
}

uint64_t RBTreeAlloc::realloc(uint64_t block, uint64_t bytes) {
    if (block == NIL) return malloc(bytes);
    if (!heap_.is_allocated_block(block)) return NIL;
    if (bytes == 0) {
        free(block);
        return NIL;
    }
    ++stats_.reallocs;
    uint64_t sz     = asize(bytes);
    uint64_t cur_sz = heap_.block_size(block);

    if (sz <= cur_sz) {
        ++stats_.reallocs_in_place;
        uint64_t tail = rb_split(block, sz);
        if (tail) {
            tail = heap_.coalesce(tail, [this](uint64_t nbr) { remove_free(nbr); });
            add_free(tail);
        }
        return block;
    }

    uint64_t moved = alloc_block(sz);
    // Growth may relocate the vector, so take both payload pointers after it.
    std::memcpy(payload_data(moved), payload_data(block), cur_sz - Heap::OVERHEAD);
    release(block);
    return moved;
}

#ifdef HEAP_CHECK
int RBTreeAlloc::rb_verify(uint64_t x, uint64_t parent, bool parent_red, const Key* lo,
                           const Key* hi, int depth, VerifyState& st) const {
    if (x == TNULL) return 1;  // null leaves count as black
    auto fail = [&](const std::string& what) {
        *st.err = "rbtree: node @" + std::to_string(x) + ": " + what;
        return -1;
    };
    // Bounds come first, so a corrupt link never makes us read outside the heap.
    if (depth > st.max_depth) return fail("deeper than any red-black tree of this size");
    if (st.nodes.size() >= st.max_nodes) return fail("more tree nodes than free blocks (cycle?)");
    if (x < Heap::FIRST_BLOCK || x % Heap::ALIGN != 0 || x + RB_MIN > heap_.epilogue())
        return fail("offset is out of bounds or misaligned");
    if (heap_.is_alloc(x)) return fail("node is an allocated block");
    const uint64_t size = heap_.block_size(x);
    if (size < RB_MIN) return fail("block is smaller than RB_MIN");
    const uint64_t pword = heap_.get(x + 3 * Heap::WSIZE);
    if (pword & (Heap::ALIGN - 2)) return fail("parent word has stray low bits");  // bit 0 is color
    if (rb_par(x) != parent) return fail("parent link is wrong");
    const bool red = pword & 1;
    if (red && parent_red) return fail("red node has a red parent");
    if (lo && rb_cmp(size, x, lo->size, lo->off) <= 0) return fail("out of (size, offset) order");
    if (hi && rb_cmp(size, x, hi->size, hi->off) >= 0) return fail("out of (size, offset) order");
    st.nodes.push_back(x);

    const Key key{size, x};
    const int left = rb_verify(rb_left(x), x, red, lo, &key, depth + 1, st);
    if (left < 0) return -1;
    const int right = rb_verify(rb_right(x), x, red, &key, hi, depth + 1, st);
    if (right < 0) return -1;
    if (left != right) return fail("black heights of the two subtrees differ");
    return left + (red ? 0 : 1);
}

bool RBTreeAlloc::check(std::string& err) const {
    if (!heap_.check(err)) return false;
    uint64_t n_free = 0;
    for (uint64_t b = Heap::FIRST_BLOCK; !heap_.is_epilogue(b); b = heap_.next_block(b))
        if (!heap_.is_alloc(b)) ++n_free;

    // A red-black tree with n nodes has height at most 2 * log2(n + 1).
    int log2 = 0;
    for (uint64_t n = n_free + 1; n > 1; n >>= 1) ++log2;
    VerifyState st{2 * (log2 + 1), n_free, {}, &err};
    st.nodes.reserve(n_free);
    if (rb_verify(root_, TNULL, false, nullptr, nullptr, 1, st) < 0) return false;
    if (rb_is_red(root_)) {
        err = "rbtree: root @" + std::to_string(root_) + " is red";
        return false;
    }

    // Strict key order makes the nodes distinct, so matching the count and
    // membership means the tree holds exactly the free blocks.
    std::unordered_set<uint64_t> in_tree(st.nodes.begin(), st.nodes.end());
    return heap_.check(err, [&](uint64_t off) { return in_tree.count(off) > 0; },
                       st.nodes.size());
}
#endif

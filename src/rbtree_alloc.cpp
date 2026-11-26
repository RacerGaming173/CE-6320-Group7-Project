#include "rbtree_alloc.h"
#ifdef HEAP_CHECK
#  include <unordered_map>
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

uint64_t RBTreeAlloc::rb_best_fit(uint64_t min_size) const {
    uint64_t best = TNULL;
    uint64_t x    = root_;
    while (x) {
        if (heap_.block_size(x) >= min_size) {
            best = x;
            x = rb_left(x);
        } else {
            x = rb_right(x);
        }
    }
    return best;
}

void RBTreeAlloc::reset(uint64_t reserve_bytes) {
    heap_.reset(reserve_bytes);
    root_ = TNULL;
    id_map_.clear();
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

void RBTreeAlloc::do_alloc(uint64_t id, uint64_t req) {
    uint64_t sz  = asize(req);
    uint64_t off = rb_best_fit(sz);
    if (!off) {
        off = extend_heap(sz);
    } else {
        remove_free(off);
    }
    uint64_t tail = rb_split(off, sz);
    heap_.set_alloc(off, true);
    if (tail) add_free(tail);
    id_map_[id] = off;
}

void RBTreeAlloc::do_free(uint64_t id) {
    auto it = id_map_.find(id);
    if (it == id_map_.end()) return;
    uint64_t off = it->second;
    id_map_.erase(it);
    heap_.set_alloc(off, false);
    off = heap_.coalesce(off, [this](uint64_t nbr) { remove_free(nbr); });
    add_free(off);
}

void RBTreeAlloc::do_realloc(uint64_t old_id, uint64_t req, uint64_t new_id) {
    auto it = id_map_.find(old_id);
    if (it == id_map_.end()) return;
    uint64_t off    = it->second;
    uint64_t sz     = asize(req);
    uint64_t cur_sz = heap_.block_size(off);
    id_map_.erase(it);

    if (sz <= cur_sz) {
        uint64_t tail = rb_split(off, sz);
        if (tail) {
            tail = heap_.coalesce(tail, [this](uint64_t nbr) { remove_free(nbr); });
            add_free(tail);
        }
        id_map_[new_id] = off;
        return;
    }

    uint64_t new_off = rb_best_fit(sz);
    if (!new_off) {
        new_off = extend_heap(sz);
    } else {
        remove_free(new_off);
    }
    uint64_t tail = rb_split(new_off, sz);
    heap_.set_alloc(new_off, true);
    if (tail) add_free(tail);

    heap_.set_alloc(off, false);
    off = heap_.coalesce(off, [this](uint64_t nbr) { remove_free(nbr); });
    add_free(off);

    id_map_[new_id] = new_off;
}

#ifdef HEAP_CHECK
bool RBTreeAlloc::check(std::string& err) const {
    std::unordered_map<uint64_t, bool> in_tree;
    uint64_t tree_count = 0;
    std::vector<uint64_t> stk;
    if (root_) stk.push_back(root_);
    while (!stk.empty()) {
        uint64_t x = stk.back(); stk.pop_back();
        in_tree[x] = true;
        ++tree_count;
        if (rb_right(x)) stk.push_back(rb_right(x));
        if (rb_left(x))  stk.push_back(rb_left(x));
    }
    return heap_.check(err,
        [&](uint64_t off) { return in_tree.count(off) > 0; },
        tree_count);
}
#endif

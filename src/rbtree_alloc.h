#pragma once
#include "heap.h"
#include <cstdint>
#include <unordered_map>
#ifdef HEAP_CHECK
#  include <string>
#endif

class RBTreeAlloc {
public:
    static constexpr uint64_t RB_MIN = 6 * Heap::WSIZE;

    RBTreeAlloc() { reset(); }
    void reset(uint64_t reserve_bytes = 0);

    void do_alloc  (uint64_t id, uint64_t req);
    void do_free   (uint64_t id);
    void do_realloc(uint64_t old_id, uint64_t req, uint64_t new_id);

    const Heap& heap() const { return heap_; }

#ifdef HEAP_CHECK
    bool check(std::string& err) const;
#endif

private:
    static constexpr uint64_t TNULL = 0;

    Heap     heap_;
    uint64_t root_ = TNULL;
    std::unordered_map<uint64_t, uint64_t> id_map_;

    uint64_t rb_left (uint64_t x) const { return heap_.get(x +   Heap::WSIZE); }
    uint64_t rb_right(uint64_t x) const { return heap_.get(x + 2*Heap::WSIZE); }
    uint64_t rb_par  (uint64_t x) const { return heap_.get(x + 3*Heap::WSIZE) & ~1ULL; }
    bool rb_is_red   (uint64_t x) const { return x && (heap_.get(x + 3*Heap::WSIZE) & 1); }
    bool rb_is_blk   (uint64_t x) const { return !rb_is_red(x); }

    void rb_set_left (uint64_t x, uint64_t v) { heap_.put(x +   Heap::WSIZE, v); }
    void rb_set_right(uint64_t x, uint64_t v) { heap_.put(x + 2*Heap::WSIZE, v); }
    void rb_set_par_clr(uint64_t x, uint64_t p, bool red) {
        heap_.put(x + 3*Heap::WSIZE, p | (uint64_t)red);
    }
    void rb_set_par(uint64_t x, uint64_t p)   { rb_set_par_clr(x, p, rb_is_red(x)); }
    void rb_set_clr(uint64_t x, bool red)     { rb_set_par_clr(x, rb_par(x), red); }

    void rb_init(uint64_t x) {
        rb_set_left(x, TNULL);
        rb_set_right(x, TNULL);
        rb_set_par_clr(x, TNULL, true);
    }

    static int rb_cmp(uint64_t x_sz, uint64_t x_off, uint64_t sz, uint64_t off) {
        if (x_sz  != sz)  return x_sz  < sz  ? -1 : 1;
        if (x_off != off) return x_off < off ? -1 : 1;
        return 0;
    }

    void     rb_rotate_left (uint64_t x);
    void     rb_rotate_right(uint64_t x);
    void     rb_insert_fixup(uint64_t z);
    void     rb_delete_fixup(uint64_t x, uint64_t xp);
    void     rb_transplant  (uint64_t u, uint64_t v);
    void     rb_insert      (uint64_t off);
    void     rb_delete      (uint64_t off);
    uint64_t rb_best_fit    (uint64_t min_size) const;

    uint64_t asize(uint64_t req) const {
        uint64_t s = Heap::block_size_for(req);
        return s < RB_MIN ? RB_MIN : s;
    }
    uint64_t rb_split  (uint64_t off, uint64_t sz);
    void     add_free  (uint64_t off) { rb_insert(off); }
    void     remove_free(uint64_t off) { rb_delete(off); }
    uint64_t extend_heap(uint64_t min_sz);
};

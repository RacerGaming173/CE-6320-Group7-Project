// Builds an allocation policy by name for the replay harness.
#include "allocator.h"

#include "free_list_allocator.h"
#include "rbtree_alloc.h"

std::unique_ptr<Allocator> make_allocator(const std::string& name) {
    using Policy = FreeListAllocator::Policy;
    if (name == "implicit") return std::make_unique<FreeListAllocator>(Policy::Implicit);
    if (name == "explicit") return std::make_unique<FreeListAllocator>(Policy::Explicit);
    if (name == "segregated") return std::make_unique<FreeListAllocator>(Policy::Segregated);
    if (name == "rbtree") return std::make_unique<RBTreeAlloc>();
    return nullptr;
}

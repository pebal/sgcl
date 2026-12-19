//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/page_allocator.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page_allocator.h>
#include <sgcl/core/detail/types.h>

namespace sgcl::inline v1::detail {
    SGCL_COLD unsigned PageAllocator::_alloc_after_collection() noexcept {
        collect_for_allocation();
        auto count = Heap::instance().alloc_pages(_cache, CacheSize);
        if (!count) {
            out_of_managed_memory();
        }
        return count;
    }
}

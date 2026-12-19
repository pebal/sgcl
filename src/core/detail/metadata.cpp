//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/metadata.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/child_pointers.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/os.h>

#include <atomic>

namespace sgcl::inline v1::detail {
    SGCL_NOINLINE Metadata& Metadata::of_type(TypeRecord& r) {
        auto m = r.metadata.load(std::memory_order_acquire);
        if (m) {
            return *m;
        }
        auto mine = make(r.constants, ChildPointers::of_type(r));
        if (r.metadata.compare_exchange_strong(m, mine, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return *mine;
        }
        delete mine->header_slab;
        delete mine;
        return *m;
    }

    ChildPointers& ChildPointers::of_type(TypeRecord& r) {
        auto p = r.child_pointers.load(std::memory_order_acquire);
        if (p) {
            return *p;
        }
#if defined(SGCL_ASAN)
        auto mine = make(r.may_contain_tracked, r.constants.user_size, *r.constants.type, r.conservative);   // the object's words, not the redzone's
#else
        auto mine = make(r.may_contain_tracked, r.constants.object_size, *r.constants.type, r.conservative);
#endif
        if (r.child_pointers.compare_exchange_strong(p, mine, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return *mine;
        }
        delete mine;
        return *p;
    }

    Metadata& Metadata::of_pool(std::atomic<Metadata*>& published, const TypeConstants& c) {
        auto m = published.load(std::memory_order_acquire);
        if (m) {
            return *m;
        }
        auto mine = make(c, *ChildPointers::make(false, c.object_size, *c.type, false));
        if (published.compare_exchange_strong(m, mine, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return *mine;
        }
        delete &mine->child_pointers;
        delete mine->header_slab;
        delete mine;
        return *m;
    }
}

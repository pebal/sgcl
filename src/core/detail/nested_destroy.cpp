//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The work list of nested container destructions (sgcl/core/detail/nested_destroy.h,
// DESIGN 584)
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/tracked_ptr.h>

namespace sgcl::inline v1::detail {
    constinit thread_local unsigned nested_destroy_depth = 0;

    constinit thread_local DeferredDestroyOwner* deferred_destroy_owner = nullptr;

    DeferredDestroyOwner::DeferredDestroyOwner() noexcept
    : _depth(nested_destroy_depth) {
        deferred_destroy_owner = this;
        nested_destroy_depth = 0;
    }

    // One record at a time, rooted by `item` while it runs: unlinked first,
    // so that what it hands over goes in front of the rest
    DeferredDestroyOwner::~DeferredDestroyOwner() {
        tracked_ptr<DeferredDestroy> item;
        while (_head) {
            item = _head;
            _head = item->next;
            item->next = nullptr;
            item->run(item.get());
        }
        deferred_destroy_owner = nullptr;
        nested_destroy_depth = _depth;
    }

    void DeferredDestroyOwner::push(tracked_ptr<DeferredDestroy>& d) noexcept {
        d->next = _head;
        _head = d;
        d = nullptr;
    }
}

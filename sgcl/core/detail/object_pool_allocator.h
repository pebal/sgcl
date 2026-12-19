//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/object_pool_allocator_base.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/types.h>

#include <type_traits>

namespace sgcl::inline v1::detail {
    // The pool of T: its value type and free function. Never constructed:
    // a thread makes the pool's allocator as an ObjectPoolAllocatorBase
    // from T's Metadata (thread.h: _make_pool_allocator).
    template<class T>
    class ObjectPoolAllocator
    : public ObjectPoolAllocatorBase {
    public:
        using ValueType = typename TypeInfo<T>::Type;
        using IsPoolAllocator = std::true_type;

        // GC thread: one function for every pool (Metadata::free)
        static constexpr void (*free)(Page*) noexcept = &ObjectPoolAllocatorBase::free_pool_pages;
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>

#include <cassert>
#include <cstddef>

namespace sgcl::inline v1::io::detail {
    // The explicit stack of a walk whose depth the data chooses (a tree of
    // directories, the components of a pattern; DESIGN 545, 546): a level
    // is an element here, not a call, so the depth is bounded by the memory
    // and never by the thread's stack. The first N levels lie in the object
    // itself, on the caller's stack, the deeper ones in one block on the
    // heap (sgcl::detail::SmallVector). A level is plain data: indices into
    // what the walk keeps elsewhere (the listings in a vector, the paths),
    // never a tracked word, which the block, plain memory, would hide from
    // the collector.
    template<class T, size_t N = 16>
    class Levels {
    public:
        SGCL_INLINE_HOT bool empty() const noexcept {
            return _v.empty();
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _v.size();
        }

        SGCL_INLINE_HOT void push(const T& level) {
            _v.push_back(level);
        }

        // The innermost level; a push may move it
        SGCL_INLINE_HOT T& top() noexcept {
            assert(!_v.empty());
            return _v[_v.size() - 1];
        }

        SGCL_INLINE_HOT void pop() noexcept {
            assert(!_v.empty());
            _v.resize(_v.size() - 1);   // a shrink: no memory asked for, nothing thrown
        }

        SGCL_INLINE_HOT T& operator[](size_t i) noexcept {
            return _v[i];
        }

    private:
        sgcl::detail::SmallVector<T, N> _v;
    };
}

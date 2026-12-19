//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/small_vector.h>

#include <cstddef>

namespace sgcl::inline v1::detail {
    // An explicit stack of an expression's parser (XPath, JSONPath): its
    // first N entries in the parser's own object, so that a short
    // expression allocates nothing for its frames and operators, the rest
    // in one block that doubles. The stack's operations over SmallVector,
    // whose entries are plain data (DESIGN 549). Its sibling, whose levels
    // are frames that stay where they are and keep their room, is
    // FrameStack (frame_stack.h)
    template<class T, size_t N>
    class ParseStack : public SmallVector<T, N> {
        using Base = SmallVector<T, N>;

    public:
        T& back() noexcept {
            return (*this)[this->size() - 1];
        }

        const T& back() const noexcept {
            return (*this)[this->size() - 1];
        }

        // A new entry on top, value-initialised
        T& emplace_back() {
            this->push_back(T{});
            return back();
        }

        void pop_back() noexcept {
            this->resize(this->size() - 1);   // down: no allocation
        }
    };
}

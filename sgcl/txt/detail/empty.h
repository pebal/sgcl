//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT

namespace sgcl::inline v1::txt::detail {
    // An operation on an empty handle of txt (default-constructed: a
    // regex, a regex_set, a multi_searcher, a searcher, a fuzzy_pattern, a
    // css_selector) that its page does not define: the std::logic_error
    // naming the type with its module ("sgcl::txt::regex: an operation on
    // an empty handle (default-constructed)"), thrown at the call (DESIGN
    // 782, 1028). io's own form (io/detail/bind.h) lies in a module that
    // includes txt, so txt has this one of the same words. Out of line: an
    // operation pays one test of the word it loads anyway, and the throw's
    // code stays out of its body
    [[noreturn]] SGCL_API void used_empty(const char* type);

    // An empty handle given where it is kept (a regex_matches made of an
    // empty regex): the std::invalid_argument "sgcl::<type>: an empty
    // <what>", thrown at the call before anything is made (DESIGN 782
    // point 4)
    [[noreturn]] SGCL_API void refused_empty(const char* type, const char* what);

    // The word of a handle, or used_empty(type) when it holds nothing
    template<class W>
    SGCL_INLINE_HOT const W& held(const W& word, const char* type) {
        if (!word) [[unlikely]] {
            used_empty(type);
        }
        return word;
    }

    // The word of a handle kept, or refused_empty(type, what) when it holds
    // nothing
    template<class W>
    SGCL_INLINE_HOT const W& kept(const W& word, const char* type, const char* what) {
        if (!word) [[unlikely]] {
            refused_empty(type, what);
        }
        return word;
    }
}

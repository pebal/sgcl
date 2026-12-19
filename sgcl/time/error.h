//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/family.h>

#include <cstddef>

namespace sgcl::inline v1::time {
    // Why a text is not a date, or a file not a time zone:
    // a sentence and the byte of the input the reading stopped on. One
    // type of error for the whole module.
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        // The sentence kept with what a terminal or a log would act on, and
        // the bytes that are not UTF-8, written as \xHH (RULES 4 "Errors":
        // a sentence may quote the text read); unchanged, the same string
        SGCL_API explicit error(const string& message, size_t offset = 0) noexcept;

        // lint-rules-grep: ok the text is escaped where it is stored (the constructor, src/time/error.cpp, escape_controls)
        SGCL_INLINE_HOT string message() const noexcept {
            return _message;
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        // The same sentence at the same byte
        SGCL_INLINE_HOT friend bool operator==(const error& a, const error& b) noexcept {
            return a._offset == b._offset && a._message == b._message;
        }

    private:
        string _message;
        size_t _offset;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::error) == 16);
    static_assert(alignof(sgcl::time::error) == 8);
}
#endif
// ABI layout end

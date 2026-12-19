//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/collector.h>
#include <sgcl/core/detail/os.h>

namespace sgcl::inline v1::detail {
    // The deleter of unique_ptr (unique_ptr.h): the object's destructor runs
    // now, on the owner's thread, and the slot is left to the sweep in
    // state Destroyed (collector.h: delete_unique).
    struct UniqueDeleter {
        template<class T>
        SGCL_INLINE_HOT void operator()(T* p) noexcept {
            delete_unique(p);
        }
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/child_pointers.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/child_pointers.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>
#include <src/core/detail/child_pointers_debug.h>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <src/core/detail/library_settings.h>   // SGCL_DIAGNOSTICS

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    ChildPointers::ChildPointers(bool may_contain, size_t object_size, const std::type_info& type, bool conservative) noexcept
    : type(type)
    , conservative(conservative)
    , map(may_contain ? (object_size / sizeof(RawPointer) + 63) / 64 : 0)
    {
        auto count = may_contain ? object_size / sizeof(RawPointer) : 0;
        for (size_t i = 0; i < count; ++i) {
            map[i / 64].fetch_or(uint64_t(1) << (i % 64), std::memory_order_relaxed);
        }
        any.store(count != 0, std::memory_order_relaxed);
#if SGCL_DIAGNOSTICS
        debug = new ChildPointersDebug(map.size());   // the diagnostic build alone (DESIGN 670)
#endif
    }

    SGCL_NOINLINE ChildPointers* ChildPointers::make(bool may_contain, size_t object_size, const std::type_info& type, bool conservative) {
        return new ChildPointers(may_contain, object_size, type, conservative);
    }

    void ChildPointers::remove(size_t offset) noexcept {
        map[offset / 64].fetch_and(~(uint64_t(1) << (offset % 64)), std::memory_order_relaxed);
        bool left = false;
        for (auto& w : map) {
            left |= w.load(std::memory_order_relaxed) != 0;
        }
        any.store(left, std::memory_order_relaxed);
#if SGCL_DIAGNOSTICS
        debug->removed[offset / 64].fetch_or(uint64_t(1) << (offset % 64), std::memory_order_relaxed);
#endif
    }
}

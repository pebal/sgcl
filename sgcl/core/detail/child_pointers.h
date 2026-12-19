//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <typeinfo>
#include <vector>   // ChildPointers::map (member)

namespace sgcl::inline v1::detail {
    struct TypeRecord;   // metadata.h
    // The offsets the collector removed, which the diagnostic build of the
    // library reads back (src/core/detail/child_pointers_debug.h, DESIGN
    // 670): never a field that NDEBUG or a setting decides (DESIGN 571)
    struct ChildPointersDebug;

    // Where the pointers are in an object of one type: one bit per word of
    // the object, built by the collector by elimination. The map starts full
    // (every word may be a pointer); a word found holding a non-zero value
    // that is not a managed address proves its offset is data, and the
    // offset is removed for good. Pointer fields only ever hold null or a
    // managed address, so they never drop out; fields that are always zero
    // stay and cost a load per object. Owned and written by the collector
    // thread only, after construction.
    // Words are atomic because the sweep may run on several threads, each
    // removing offsets; readers take relaxed loads (a stale bit only means
    // one more zero read). A conservative type (type_info.h: Conservative)
    // keeps its map full for good: the collector does not remove offsets.
    struct ChildPointers {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(ChildPointers) == 56);
            static_assert(alignof(ChildPointers) == 8);
            static_assert(offsetof(ChildPointers, type) == 0);
            static_assert(offsetof(ChildPointers, conservative) == 8);
            static_assert(offsetof(ChildPointers, map) == 16);
            static_assert(offsetof(ChildPointers, any) == 40);
            static_assert(offsetof(ChildPointers, debug) == 48);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        SGCL_API ChildPointers(bool may_contain, size_t object_size, const std::type_info& type, bool conservative = false) noexcept;

        // The map of a type or of a pool, on the heap and never freed (the
        // Metadata that names it is not): one function for all of them
        SGCL_API SGCL_NOINLINE static ChildPointers* make(bool may_contain, size_t object_size, const std::type_info& type, bool conservative);

        // The map of a type, from its record, made on the type's first use
        // and published in the record by a CAS from null like the Metadata
        // (Metadata::of_type, which names it, and the ArrayMetadata of the
        // type's buffers, array_metadata.h): a loser deletes its own map,
        // which nothing has seen (metadata.cpp)
        SGCL_API SGCL_NOINLINE static ChildPointers& of_type(TypeRecord& r);

        SGCL_INLINE_HOT uint64_t word(size_t w) const noexcept {
            return map[w].load(std::memory_order_relaxed);
        }

        SGCL_API void remove(size_t offset) noexcept;

        const std::type_info& type;
        const bool conservative;                  // never an offset removed
        std::vector<std::atomic<uint64_t>> map;   // bit set: the word at that offset may hold a pointer
        std::atomic<bool> any = {false};          // some bit is still set
        ChildPointersDebug* debug = nullptr;      // the diagnostic build's (made with the map, never freed); null otherwise
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <mutex>   // HeaderSlab::_mutex (member), taken inline

namespace sgcl::inline v1::detail {
    // Fixed-size allocator for page headers of one type. Headers are taken by
    // mutator threads once per page and returned by the collector, so a mutex
    // is fine here; headers of one type end up in adjacent cache lines, which
    // marking appreciates. Memory is never returned to the system: the number
    // of headers is bounded by the number of pages ever in use at once.
    class HeaderSlab {
    public:
        static constexpr size_t Alignment = config::cache_line_size;
        static constexpr size_t BlockSize = 0x10000;

        SGCL_INLINE_HOT explicit HeaderSlab(size_t size) noexcept
        : _size((size + Alignment - 1) & ~(Alignment - 1)) {
        }

        // Out of line, all three: the class is one for every type, but its
        // functions inlined into each type's allocator were its code once
        // per type (the batch loop unrolled), 93 KB in a program of 117
        // managed types; they take a mutex once per page or per batch.
        SGCL_API SGCL_NOINLINE void* alloc();

        // Several at once for the per-thread caches: one lock per batch.
        SGCL_API SGCL_NOINLINE void alloc(void** out, unsigned count);

        SGCL_API SGCL_NOINLINE void free(void* p) noexcept;

        // A chain of headers linked through their first word, first to
        // last, under one lock (the collector: the headers of the pages a
        // cycle gave back, Page::release_all)
        SGCL_API SGCL_NOINLINE void free_chain(void* first, void* last) noexcept;

        static void link(void* p, void* next) noexcept {
            ((Node*)p)->next = (Node*)next;
        }

    private:
        struct Node {
            Node* next;
        };

        // Under the address sanitizer a header given back is unaddressable
        // past its link word until it is taken again: a read of a page's
        // header after the collector gave it back reads as a use after
        // free (tests/core/release.cpp), but for its first word, the
        // link, which overlays Page::metadata. Nothing in other builds.
        SGCL_INLINE_HOT void _poison([[maybe_unused]] Node* node) noexcept {
#if defined(SGCL_ASAN)
            SGCL_ASAN_POISON_FREED((char*)node + sizeof(Node), _size - sizeof(Node));
#endif
        }

        SGCL_API void* _alloc_locked();

        const size_t _size;
        std::mutex _mutex;
        Node* _free = nullptr;
        char* _next = nullptr;
        size_t _left = 0;
    };
}

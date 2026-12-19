//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/page.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/thread.h>   // IWYU pragma: keep (ensure_thread_registered, which BarrierRegion calls (types.h): its inline body)
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::detail {
    SGCL_NOINLINE Page::Page(Metadata* metadata, uintptr_t data) noexcept
    : metadata(metadata)
    , data(data)
    // A page with a single object (large objects included) maps every
    // interior pointer to index 0: multiplier 0 does that for free.
    , multiplier(metadata->object_count == 1 ? 0 : (1ull << 32 | 0x10000) / metadata->object_size)
    , object_size(metadata->object_size)
    , object_count(metadata->object_count)
    , is_array(metadata->is_array)
    , is_root_holder(metadata->is_root_holder)
    , flags_ptr((Flags*)((uintptr_t)states() + ((sizeof(std::atomic<State>) * metadata->object_count + sizeof(uintptr_t) - 1) & ~(sizeof(uintptr_t) - 1)))) {
        assert(metadata != nullptr);
        assert(data != 0);
        std::memset(this->states(), State::Reserved, object_count);
        std::memset(this->flags(), 0, sizeof(Flags) * this->flags_count());
        set_all_free();
    }

    void Page::set_all_free() noexcept {
        auto free = this->free_bits();
        auto count = flags_count();
        auto objects = object_count;
        for (unsigned i = 0; i < count; ++i) {
            auto valid = (i == count - 1 && objects % FlagBitCount) ? (Flag(1) << (objects % FlagBitCount)) - 1 : ~Flag(0);
            free[i] = valid;
        }
        auto summary = this->summary();
        auto words = summary_count();
        for (unsigned w = 0; w < words; ++w) {
            auto valid = (w == words - 1 && count % 64) ? (uint64_t(1) << (count % 64)) - 1 : ~uint64_t(0);
            summary[w] = valid;
        }
    }

    void Page::clear_flags(bool full) noexcept {
        auto flags = this->flags();
        auto count = flags_count();
        // The reachable bits are clear after every cycle: the marking
        // takes every bit it is given (collector.h: _mark_page). A full
        // cycle clears the marks; a young cycle reads nothing here.
        if (full) {
            for (unsigned i = 0; i < count; ++i) {
                flags[i].reachable = 0;
                flags[i].marked = 0;
            }
        } else {
#if !defined(NDEBUG)
            for (unsigned i = 0; i < count; ++i) {
                assert(flags[i].reachable == 0 && "a reachable bit left behind by the marking");
            }
#endif
        }
    }

#if (defined(SGCL_TSAN))
    SGCL_NO_SANITIZE void tsan::drop(const void* old) noexcept {
        if (old) {
            if (auto page = Heap::page_of_checked_acquire(old)) {
                auto data = page->data;
                auto index = ((uintptr_t)old - data) * page->multiplier >> 32;
                __tsan_release(tsan::key((const void*)(data + index * page->object_size)));
            }
        }
    }
#endif

    void Page::release_all(Page* const* pages, size_t count) noexcept {
        size_t i = 0;
        while (i < count) {
            auto slab = pages[i]->metadata->header_slab;
            void* first = pages[i];
            void* last = first;
            pages[i]->~Page();
            for (++i; i < count && pages[i]->metadata->header_slab == slab; ++i) {
                auto page = pages[i];
                page->~Page();
                HeaderSlab::link(last, page);
                last = page;
            }
            slab->free_chain(first, last);
        }
    }

    bool Page::dying(const void* p) noexcept {
        assert(p != nullptr);
        auto page = Page::page_of(p);
        auto index = page->index_of(p);
        auto& flag = page->flags()[flag_index_of(index)];
        auto mask = flag_mask_of(index);
        return (flag.registered & mask) && !(flag.marked & mask);
    }

    void Page::_set_reachable_slow(Page* page, std::atomic<State>& state) noexcept {
        BarrierRegion region;
        state.store(reachable_state_in_region(), std::memory_order_seq_cst);
        if (!page->state_updated.load(std::memory_order_seq_cst)) {
            page->state_updated.store(true, std::memory_order_release);
        }
    }
}

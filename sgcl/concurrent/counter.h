//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/concurrent/detail/thread_state.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A counter many threads add to at once, Java's LongAdder: the adds go
    // to cells of their own, each on a cache line of its own, so threads
    // that count together do not pass one line between their cores (an
    // atomic counter under 24 threads is a line in flight on every add);
    // value() sums the cells. Until two adds collide there are no cells:
    // the count is one word, added to with a compare-exchange, and the
    // first add that loses one makes the cells, as many as the processor
    // has threads (a power of two, up to 64), for good.
    //
    // A thread takes a cell by an index of its own, given out in turn the
    // first time it counts and kept for its life, so up to the number of
    // cells threads (the scheduler's workers among them) each have a cell
    // alone. value() is the sum at no single moment while adds go on, as
    // LongAdder's is; reset() takes each cell's count with an exchange and
    // loses no add.
    namespace detail {
        struct CounterCell {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(CounterCell) == 128);
                static_assert(alignof(CounterCell) == 8);
                static_assert(offsetof(CounterCell, value) == 0);
                static_assert(offsetof(CounterCell, _pad) == 8);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            std::atomic<int64_t> value = {0};
            unsigned char _pad[config::cache_line_size - sizeof(std::atomic<int64_t>)] = {};
        };

        // The thread's index, given out in turn at its first count (or its
        // first use of another striped structure of the module)
        SGCL_INLINE_HOT unsigned counter_index() noexcept {
            return thread_stripe_index();
        }

        // a + b in two's complement, through uint64_t: no signed overflow
        SGCL_INLINE_HOT constexpr int64_t counter_wrap(int64_t a, uint64_t b) noexcept {
            return int64_t(uint64_t(a) + b);
        }

        // -n in two's complement: INT64_MIN gives itself
        SGCL_INLINE_HOT constexpr int64_t counter_negated(int64_t n) noexcept {
            return int64_t(uint64_t(0) - uint64_t(n));
        }

        SGCL_INLINE_HOT size_t counter_cells() noexcept {
            unsigned n = std::thread::hardware_concurrency();
            return std::bit_ceil((size_t)std::clamp(n, 2u, 64u));
        }
    }

    class counter {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(counter) == 24);
            static_assert(alignof(counter) == 8);
            static_assert(offsetof(counter, _base) == 0);
            static_assert(offsetof(counter, _cells) == 8);
            static_assert(offsetof(counter, _cells_ptr) == 16);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        using Cells = dynamic_array<detail::CounterCell>;

    public:
        counter() noexcept = default;

        counter(const counter&) = delete;
        counter& operator=(const counter&) = delete;

        // n added (subtracted, when negative), in two's complement: the
        // sum wraps past INT64_MAX and INT64_MIN, as the cells' fetch_add
        // does, computed in uint64_t so that no path overflows a signed
        // integer
        SGCL_INLINE_HOT void add(int64_t n = 1) noexcept {
            Cells* cells = _cells_ptr.load(std::memory_order_acquire);
            if (!cells) [[likely]] {
                int64_t b = _base.load(std::memory_order_relaxed);
                if (_base.compare_exchange_weak(b, detail::counter_wrap(b, uint64_t(n)), std::memory_order_relaxed, std::memory_order_relaxed)) {
                    return;
                }
                cells = _grow();
            }
            (*cells)[detail::counter_index() & (cells->size() - 1)].value.fetch_add(n, std::memory_order_relaxed);
        }

        // n subtracted: the negation in uint64_t, so INT64_MIN is subtracted
        // as it is added (its negation is itself in two's complement)
        SGCL_INLINE_HOT void sub(int64_t n = 1) noexcept {
            add(detail::counter_negated(n));
        }

        SGCL_INLINE_HOT counter& operator+=(int64_t n) noexcept {
            add(n);
            return *this;
        }

        SGCL_INLINE_HOT counter& operator-=(int64_t n) noexcept {
            sub(n);
            return *this;
        }

        SGCL_INLINE_HOT counter& operator++() noexcept {
            add(1);
            return *this;
        }

        SGCL_INLINE_HOT counter& operator--() noexcept {
            add(-1);
            return *this;
        }

        // The sum of the adds
        SGCL_API int64_t value() const noexcept;

        // The sum taken, the count back to zero: every add counted either in
        // the sum returned or in what follows, none lost
        SGCL_API int64_t reset() noexcept;

        // The cells the adds are spread over: 0 until two adds collided
        SGCL_INLINE_HOT size_t cells() const noexcept {
            Cells* cells = _cells_ptr.load(std::memory_order_acquire);
            return cells ? cells->size() : 0;
        }

    private:
        // The cells made by the first add that collided; one of the threads
        // that make them at once puts its in, the others take that one
        SGCL_API Cells* _grow() noexcept;

        std::atomic<int64_t> _base = {0};
        atomic<tracked_ptr<Cells>> _cells;          // holds the cells
        std::atomic<Cells*> _cells_ptr = {nullptr}; // the same, read by the adds without a tracked pointer's load
    };
}

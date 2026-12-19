//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <vector>

namespace sgcl::inline v1::detail {
    // The explicit stack of a walk whose depth the data chooses (DESIGN 545,
    // 546): a level is a frame here, not a call, so the depth is bounded by
    // memory and not by the thread's stack. The frames of the first Inline
    // levels lie in the object itself (on the caller's stack: a shallow walk
    // allocates nothing for them), the deeper ones in blocks on the heap,
    // each twice the size of the one before. A frame stays where it is until
    // the stack ends, so a level may point at its parent's strings and an
    // element of a container being filled.
    //
    // A frame is made the first time its level is reached and kept for the
    // next push to that level, its strings' and containers' room with it:
    // push() hands back a frame in the state its last use left it, and the
    // walk sets what it reads. The frames hold no tracked word (the blocks
    // are plain memory the collector does not scan): what they point at is
    // kept by the values walked, or by the walk's own vector of tracked_ptr
    // beside the stack
    template<class F, size_t Inline>
    class FrameStack {
        static_assert(Inline > 0, "FrameStack of no inline frames");

    public:
        FrameStack() noexcept = default;
        FrameStack(const FrameStack&) = delete;
        FrameStack& operator=(const FrameStack&) = delete;

        ~FrameStack() {
            for (size_t i = 0; i < _built; ++i) {
                std::launder(reinterpret_cast<F*>(_inline) + i)->~F();
            }
        }

        // The frame of the next level
        SGCL_INLINE_HOT F& push() {
            F* f;
            if (_n < Inline) {
                f = reinterpret_cast<F*>(_inline) + _n;
                if (_n == _built) {
                    ::new (static_cast<void*>(f)) F();
                    ++_built;
                }
                f = std::launder(f);
            } else {
                f = _deep(_n);
            }
            ++_n;
            return *f;
        }

        SGCL_INLINE_HOT void pop() noexcept {
            --_n;
        }

        SGCL_INLINE_HOT F& top() noexcept {
            return at(_n - 1);
        }

        // The frame of level i (below size())
        SGCL_INLINE_HOT F& at(size_t i) noexcept {
            if (i < Inline) {
                return *std::launder(reinterpret_cast<F*>(_inline) + i);
            }
            const size_t q = i / Inline;   // block k holds levels Inline·2^k .. Inline·2^(k+1) - 1
            const size_t k = size_t(std::bit_width(q)) - 1;
            return _blocks[k][i - (Inline << k)];
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _n == 0;
        }

    private:
        // A level past the inline ones: its block made when it is first reached
        SGCL_NOINLINE F* _deep(size_t i) {
            const size_t q = i / Inline;
            const size_t k = size_t(std::bit_width(q)) - 1;
            if (k == _blocks.size()) {
                _blocks.push_back(std::make_unique<F[]>(Inline << k));
            }
            return &_blocks[k][i - (Inline << k)];
        }

        alignas(F) unsigned char _inline[sizeof(F) * Inline];
        std::vector<std::unique_ptr<F[]>> _blocks;
        size_t _n = 0;
        size_t _built = 0;   // the inline frames made
    };
}

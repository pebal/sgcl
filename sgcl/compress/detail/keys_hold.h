//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    // Who touches the keys of an archive's entry reader (zip's AES and
    // ZipCrypto keys, a 7z folder decoder's CBC state) now: the reader in a
    // read, or the archive's close() letting them go (DESIGN 1023 B2). A
    // read takes the hold for its whole length (a task's read across its
    // waits too) and gives it back; close() only tries it and never waits,
    // so it cannot hang on a read waiting for its source, nor on a task the
    // closing thread itself would have to run. The two sides meet as a pair
    // of sequentially consistent stores and loads: close() stores the
    // archive's `closed`, then tries the hold; a read gives the hold back,
    // then loads `closed`. Whichever comes second sees the other, so either
    // close() finds the hold free and lets the keys go itself, or the read
    // finds the archive closed after its hold and lets them go (RULES §14
    // pitfall 23). A read that finds close() in its short work waits for it
    // (parked): a few hundred bytes zeroed.
    class KeysHold {
    public:
        static constexpr uint8_t Free = 0;
        static constexpr uint8_t Reading = 1;
        static constexpr uint8_t Closing = 2;

        // The reader's: before it touches its keys
        SGCL_INLINE_HOT void enter() noexcept {
            uint8_t c = Free;
            if (!_state.compare_exchange_strong(c, Reading, std::memory_order_seq_cst)) [[unlikely]] {
                _enter_slow();
            }
        }

        // The reader's: its work on the keys done (then it loads `closed`)
        SGCL_INLINE_HOT void leave() noexcept {
            _state.store(Free, std::memory_order_seq_cst);
        }

        // close()'s: true when no read holds the keys, which are then
        // close()'s until end_close()
        SGCL_INLINE_HOT bool try_close() noexcept {
            uint8_t c = Free;
            return _state.compare_exchange_strong(c, Closing, std::memory_order_seq_cst);
        }

        SGCL_API void end_close() noexcept;

    private:
        SGCL_API void _enter_slow() noexcept;

        std::atomic<uint8_t> _state{Free};
    };
}

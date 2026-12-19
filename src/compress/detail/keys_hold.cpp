//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/compress/detail/keys_hold.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cstdint>
#include <thread>

namespace sgcl::inline v1::compress::detail {
    void KeysHold::end_close() noexcept {
        _state.store(Free, std::memory_order_seq_cst);
        _state.notify_all();
    }

    void KeysHold::_enter_slow() noexcept {
        uint8_t c = Free;
        while (!_state.compare_exchange_strong(c, Reading, std::memory_order_seq_cst)) {
            if (c == Closing) {
                // close() zeroing the keys: a few hundred bytes (parked: a block of the library's, RULES 3.15a)
                sgcl::detail::parked([this] { _state.wait(Closing, std::memory_order_seq_cst); });
            } else {
                std::this_thread::yield();   // another read of the same reader at once (the program's race): it ends without a wake
            }
            c = Free;
        }
    }
}

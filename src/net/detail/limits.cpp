//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/limits.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <src/net/detail/limits.h>

#include <atomic>

namespace sgcl::inline v1::net::detail {
    auto Admission::enter() noexcept -> async::task<bool> {
        if (try_enter()) {
            co_return true;
        }
        if (_closed.load(std::memory_order_acquire)) {
            co_return false;
        }
        (void)co_await _places.acquire();
        if (_closed.load(std::memory_order_acquire)) {
            _places.release();   // passed on: the next waiter wakes and sees the close too
            co_return false;
        }
        _active.fetch_add(1, std::memory_order_relaxed);
        co_return true;
    }
}

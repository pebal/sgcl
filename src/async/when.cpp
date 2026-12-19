//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/when.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/when.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <exception>

namespace sgcl::inline v1::async {
    task<> when_all(vector<task<>> ts) {
        std::exception_ptr error;
        for (auto& t : ts) {
            co_await detail::AwaitIntoVoid(t, error);
        }
        if (error) {
            std::rethrow_exception(error);
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void AwaitIntoVoid::await_resume() noexcept {
            try {
                _a.await_resume();
            } catch (...) {
                if (!_error) {
                    _error = std::current_exception();
                }
            }
        }

        task<size_t> first_finished(tracked_ptr<detail::ChannelState<Finished>> done) {
            auto [index, error] = *co_await done->receive();
            if (error) {
                std::rethrow_exception(error);
            }
            co_return index;
        }
    }
}

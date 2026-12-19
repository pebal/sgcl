//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/stream.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <src/net/http/detail/chunks.h>
#include <src/net/http/detail/h2/stream.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

namespace sgcl::inline v1::net::http::detail::h2 {
    auto StreamOwner::send_now(uint32_t id, const FieldBlock* block, bool headers_end, const BodyBuffer* data, bool end_stream) -> expected<size_t, io::error> {
        if (block) {
            if (auto r = send_headers(id, *block, headers_end); !r) {
                return unexpected(r.error());
            }
        }
        (void)data;
        (void)end_stream;
        return size_t(0);
    }

    void StreamState::stop_on_reset(async::stop_source s) {
        {
            std::lock_guard<std::mutex> g(_lock);
            if (!_reset) {
                _on_reset = s;
                return;
            }
        }
        s.request_stop();
    }

    auto StreamState::wait_end() noexcept -> async::task<expected<void, io::error>> {
        bool waited = false;
        for (;;) {
            optional<expected<void, io::error>> result;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (_reset) {
                    result.emplace(unexpected(_why ? *_why : stream_reset_error("read", _code)));
                } else if (_ended) {
                    result.emplace();
                } else if (_read_stopped) {
                    // stopped as a read is (stop_reading): a response's close()
                    // beside a body read to its length, its end still to come
                    // (package 1412, round 4)
                    result.emplace(unexpected(io::error(io::errc::closed, "read", "HTTP/2 stream")));
                }
            }
            if (result) {
                if (waited) {
                    _waiting_since.store(0, std::memory_order_relaxed);
                }
                co_return std::move(*result);
            }
            if (!waited) {
                waited = true;
                _waiting_since.store(_stamp(), std::memory_order_relaxed);   // the end waited for as a read
            }
            co_await readable.receive();
        }
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/mqtt/detail/link.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/mqtt/error.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/mqtt/detail/link.h>
#include <src/net/connection_state.h>
#include <src/net/detail/lent.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::net::mqtt::detail {
    auto MqttStreamLink::fill(sgcl::detail::CountedString& buf) noexcept -> async::task<expected<size_t, io::error>> {
        auto& impl = net::detail::ConnectionAccess::impl(_c);
        for (;;) {   // the bytes there now without a wait (net's try_read), the readiness waited for
            bool slow = false;
            auto t = impl.try_read(span<byte>(_block->data(), _block->size()), slow);
            if (slow) {
                auto r = co_await net::detail::async_lent_read(_c, span<byte>(_block->data(), _block->size()));
                if (r && *r) {
                    buf.append(reinterpret_cast<const char*>(_block->data()), *r);
                }
                co_return r;
            }
            if (!t) {
                co_return net::detail::fail(t);
            }
            if (*t) {
                buf.append(reinterpret_cast<const char*>(_block->data()), **t);
                co_return **t;
            }
            if (auto ready = co_await impl.raw_readable(); !ready) {
                co_return net::detail::fail(ready);
            }
        }
    }

    auto MqttStreamLink::send(span<const byte> data) noexcept -> async::task<expected<void, io::error>> {
        auto st = net::detail::ConnectionAccess::impl(_c).start_lent_write(data);
        expected<size_t, io::error> w = std::move(st.done);
        if (st.rest) {
            w = co_await std::move(*st.rest);
        }
        if (!w) {
            co_return net::detail::fail(w);
        }
        co_return expected<void, io::error>();
    }

    auto MqttWsLink::fill(sgcl::detail::CountedString& buf) noexcept -> async::task<expected<size_t, io::error>> {
        for (;;) {   // an empty message carries nothing: the next one
            auto m = co_await _ws.async_receive();
            if (!m) {
                if (m.error().code() == net::errc::websocket_closed) {
                    co_return size_t(0);
                }
                co_return net::detail::fail(m);
            }
            if (!m->binary) {
                co_return unexpected(mqtt_error(errc::malformed_packet, "mqtt", string("a text frame over WebSocket")));
            }
            if (!m->data.empty()) {
                buf.append(reinterpret_cast<const char*>(m->data.data()), m->data.size());
                co_return m->data.size();
            }
        }
    }

    auto MqttWsLink::send(span<const byte> data) noexcept -> async::task<expected<void, io::error>> {
        co_return co_await net::detail::async_lent_send(_ws, data);   // lent: the caller's bytes
    }

    auto MqttWsLink::send_secret(span<const byte> data) noexcept -> async::task<expected<void, io::error>> {
        co_return co_await net::detail::async_lent_send(_ws, data, true);   // lent; uncompressed, the frame's copies zeroed
    }
}

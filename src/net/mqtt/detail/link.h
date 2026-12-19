//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/ip.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <string>
#include <utility>

// What MQTT is carried over: a stream connection (TCP, TLS) or a
// WebSocket's binary messages (MQTT 5 §6, subprotocol "mqtt"); bytes in
// to a buffer, whole packets out
namespace sgcl::inline v1::net::mqtt::detail {
    using MqttBlock = array<std::byte, 16384>;

    class MqttLink {
    public:
        virtual ~MqttLink() = default;

        // More bytes appended to buf; 0 at the end
        virtual async::task<expected<size_t, io::error>> fill(sgcl::detail::CountedString& buf) noexcept = 0;

        // Packets written whole, in order (the caller holds the write lock);
        // the bytes lent to the write, the caller awaiting it
        virtual async::task<expected<void, io::error>> send(span<const byte> data) noexcept = 0;   // lint-rules-grep: ok the transport (a stream or a WebSocket) chosen at connect

        async::task<expected<void, io::error>> send(const std::string& data) noexcept {
            return send(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
        }

        // A packet carrying a secret (CONNECT with a password): the
        // transport's own copies of it zeroed when the write ends (DESIGN
        // 1033). A stream writes the caller's bytes where they lie, so the
        // default is send
        virtual async::task<expected<void, io::error>> send_secret(span<const byte> data) noexcept {   // lint-rules-grep: ok the transport (a stream or a WebSocket) chosen at connect
            return send(data);
        }

        virtual expected<void, io::error> close() noexcept = 0;

        virtual void read_deadline(time_point t) noexcept = 0;

        virtual endpoint remote() const noexcept = 0;
    };

    class MqttStreamLink final : public MqttLink {
    public:
        explicit MqttStreamLink(net::connection c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_API async::task<expected<size_t, io::error>> fill(sgcl::detail::CountedString& buf) noexcept override;

        SGCL_API async::task<expected<void, io::error>> send(span<const byte> data) noexcept override;

        using MqttLink::send;

        expected<void, io::error> close() noexcept override {
            return _c.close();
        }

        void read_deadline(time_point t) noexcept override {
            _c.set_read_deadline(t);
        }

        endpoint remote() const noexcept override {
            return _c.remote_endpoint();
        }

    private:
        net::connection _c;
        tracked_ptr<MqttBlock> _block = make_tracked<MqttBlock>();
    };

    class MqttWsLink final : public MqttLink {
    public:
        explicit MqttWsLink(http::websocket ws) noexcept
        : _ws(std::move(ws)) {
        }

        SGCL_API async::task<expected<size_t, io::error>> fill(sgcl::detail::CountedString& buf) noexcept override;

        SGCL_API async::task<expected<void, io::error>> send(span<const byte> data) noexcept override;

        SGCL_API async::task<expected<void, io::error>> send_secret(span<const byte> data) noexcept override;

        using MqttLink::send;

        expected<void, io::error> close() noexcept override {
            return _ws.connection().close();
        }

        void read_deadline(time_point t) noexcept override {
            _ws.connection().set_read_deadline(t);
        }

        endpoint remote() const noexcept override {
            return _ws.connection().remote_endpoint();
        }

    private:
        http::websocket _ws;
    };
}

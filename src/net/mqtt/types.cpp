//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mqtt/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/net/mqtt/types.h>
#include <src/net/detail/payload.h>

#include <string_view>

namespace sgcl::inline v1::net::mqtt {
    message::message(const string& topic, span<const byte> payload, mqtt::qos q, bool retain) noexcept
    : topic(topic)
    , payload(net::detail::payload_of(payload))
    , qos(q)
    , retain(retain) {
    }

    message::message(const string& topic, string_view payload, mqtt::qos q, bool retain) noexcept
    : topic(topic)
    , payload(net::detail::payload_of(std::string_view(payload)))
    , qos(q)
    , retain(retain) {
    }

    auto message::text() const -> string {
        return net::detail::payload_text(payload);
    }
}

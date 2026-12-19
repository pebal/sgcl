//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/duration.h>
#include <src/net/mqtt/detail/codec.h>
#include <sgcl/net/mqtt/types.h>

#include <cstdint>
#include <string_view>

// An application message and the PUBLISH that carries it, both ways
namespace sgcl::inline v1::net::mqtt::detail {
    inline uint32_t mqtt_seconds(duration d) noexcept {
        int64_t s = d.milliseconds() / 1000;
        return s <= 0 ? 0 : s > int64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(s);
    }

    // The properties of a message (PUBLISH's and a will's)
    SGCL_API void mqtt_props_of(const message& m, MqttProps& p);

    // Whether every field of a message fits its length on the wire: a
    // string or binary property at most 65535 bytes (§1.5.4, §1.5.6), the
    // payload with the rest under the largest packet (268435455). The
    // encoder refuses what does not (an empty packet); this tells it first
    SGCL_API bool mqtt_fields_fit(const message& m) noexcept;

    // The PUBLISH of a message; its payload a view of m's (m outlives the
    // packet: the caller encodes it while it holds m)
    SGCL_API MqttPacket mqtt_publish_of(const message& m);

    // The message a PUBLISH (or a will) carries; the topic given apart (an alias resolved)
    SGCL_API message mqtt_message_of(std::string_view topic, std::string_view payload, uint8_t qos, bool retain, const MqttProps& p);

    // 3.1.1's CONNACK return codes (§3.2.2.3) as MQTT 5's reason codes
    SGCL_API uint8_t mqtt_v3_reason(uint8_t code) noexcept;

    // MQTT 5's reason codes of a refused CONNECT as 3.1.1's return codes
    SGCL_API uint8_t mqtt_v3_code(uint8_t reason) noexcept;
}

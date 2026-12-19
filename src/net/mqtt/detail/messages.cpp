//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/mqtt/detail/messages.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/net/mqtt/types.h>
#include <src/net/mqtt/detail/codec.h>
#include <src/net/mqtt/detail/messages.h>
#include <src/net/detail/payload.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::mqtt::detail {
    void mqtt_props_of(const message& m, MqttProps& p) {
        if (m.utf8) {
            p.payload_format = 1;
        }
        if (uint32_t e = mqtt_seconds(m.expiry)) {
            p.message_expiry = e;
        }
        if (!m.content_type.empty()) {
            p.content_type = std::string(m.content_type.as_string_view());
            p.has_content_type = true;
        }
        if (!m.response_topic.empty()) {
            p.response_topic = std::string(m.response_topic.as_string_view());
            p.has_response_topic = true;
        }
        if (!m.correlation_data.empty()) {
            p.correlation_data.assign(reinterpret_cast<const char*>(m.correlation_data.data()), m.correlation_data.size());
            p.has_correlation_data = true;
        }
        for (auto& [k, v] : m.user_properties) {
            p.user.emplace_back(std::string(k.as_string_view()), std::string(v.as_string_view()));
        }
    }

    bool mqtt_fields_fit(const message& m) noexcept {
        constexpr size_t Max = 65535;
        if (m.topic.size() > Max || m.content_type.size() > Max || m.response_topic.size() > Max || m.correlation_data.size() > Max) {
            return false;
        }
        // each string or binary property its id and its length (3), a user property its id and two lengths (5)
        size_t total = m.topic.size() + m.content_type.size() + m.response_topic.size() + m.correlation_data.size() + m.payload.size() + 3 * 3;
        for (auto& [k, v] : m.user_properties) {
            if (k.size() > Max || v.size() > Max) {
                return false;
            }
            total += 5 + k.size() + v.size();
        }
        return total <= MqttWriter::MaxVarint - 64;   // the topic's length, the packet's identifier, the other properties and their length
    }

    MqttPacket mqtt_publish_of(const message& m) {
        MqttPacket p;
        p.type = packet::publish;
        p.qos = uint8_t(m.qos);
        p.retain = m.retain;
        p.topic = std::string(m.topic.as_string_view());
        p.payload = std::string_view(reinterpret_cast<const char*>(m.payload.data()), m.payload.size());   // a view of m's: m outlives the packet
        mqtt_props_of(m, p.props);
        return p;
    }

    message mqtt_message_of(std::string_view topic, std::string_view payload, uint8_t qos, bool retain, const MqttProps& p) {
        message m;
        m.topic = string(topic);
        m.payload = net::detail::payload_received(payload);   // a string of its own: text() gives it back, no copy
        m.qos = mqtt::qos(qos);
        m.retain = retain;
        m.utf8 = p.payload_format && *p.payload_format == 1;
        if (p.message_expiry) {
            m.expiry = std::chrono::seconds(*p.message_expiry);
        }
        if (p.has_content_type) {
            m.content_type = string(p.content_type);
        }
        if (p.has_response_topic) {
            m.response_topic = string(p.response_topic);
        }
        if (p.has_correlation_data) {
            m.correlation_data = net::detail::payload_received(std::string_view(p.correlation_data));
        }
        for (auto& [k, v] : p.user) {
            m.user_properties.push_back({string(k), string(v)});
        }
        for (uint32_t id : p.subscription_ids) {
            m.subscription_ids.push_back(id);
        }
        return m;
    }

    uint8_t mqtt_v3_reason(uint8_t code) noexcept {
        switch (code) {
            case 0: return 0x00;
            case 1: return 0x84;
            case 2: return 0x85;
            case 3: return 0x88;
            case 4: return 0x86;
            case 5: return 0x87;
        }
        return 0x80;
    }

    uint8_t mqtt_v3_code(uint8_t reason) noexcept {
        switch (reason) {
            case 0x00: return 0;
            case 0x84: return 1;
            case 0x85: return 2;
            case 0x86: return 4;
            case 0x87: return 5;
        }
        return 3;
    }
}

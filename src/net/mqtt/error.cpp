//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mqtt/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/mqtt/error.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::mqtt {
    const std::error_category& category() noexcept {
        static const detail::MqttCategory instance;
        return instance;
    }

    namespace detail {
        io::error mqtt_error(errc e, const string& op, uint8_t reason, std::string_view text) noexcept {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string p = "0x";
            p += hex[reason >> 4];
            p += hex[reason & 15];
            p += ' ';
            p += reason_text(reason);
            if (!text.empty()) {
                p += ": ";
                p.append(text);
            }
            return io::error(make_error_code(e), op, string(p));
        }
    }

    optional<uint8_t> reason_of(const io::error& e) noexcept {
        if (e.code().category() != category()) {
            return nullopt;
        }
        std::string_view p = e.path().as_string_view();
        if (p.size() < 4 || p[0] != '0' || p[1] != 'x') {
            return nullopt;
        }
        auto digit = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        };
        int hi = digit(p[2]), lo = digit(p[3]);
        if (hi < 0 || lo < 0) {
            return nullopt;
        }
        return uint8_t(hi * 16 + lo);
    }
}

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        auto MqttCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::refused: return "the server refused the connection";
                case errc::publish_refused: return "the publication was refused";
                case errc::subscribe_refused: return "the subscription was refused";
                case errc::disconnected: return "disconnected by the peer";
                case errc::malformed_packet: return "malformed MQTT packet";
                case errc::protocol_error: return "MQTT protocol error";
                case errc::packet_too_large: return "MQTT packet too large";
                case errc::quota_exceeded: return "MQTT quota exceeded";
                case errc::topic_invalid: return "invalid MQTT topic";
            }
            return "unknown mqtt error";
        }

        const char* reason_text(uint8_t r) noexcept {
            switch (r) {
                case 0x00: return "Success";
                case 0x01: return "Granted QoS 1";
                case 0x02: return "Granted QoS 2";
                case 0x04: return "Disconnect with Will Message";
                case 0x10: return "No matching subscribers";
                case 0x11: return "No subscription existed";
                case 0x18: return "Continue authentication";
                case 0x19: return "Re-authenticate";
                case 0x80: return "Unspecified error";
                case 0x81: return "Malformed Packet";
                case 0x82: return "Protocol Error";
                case 0x83: return "Implementation specific error";
                case 0x84: return "Unsupported Protocol Version";
                case 0x85: return "Client Identifier not valid";
                case 0x86: return "Bad User Name or Password";
                case 0x87: return "Not authorized";
                case 0x88: return "Server unavailable";
                case 0x89: return "Server busy";
                case 0x8A: return "Banned";
                case 0x8B: return "Server shutting down";
                case 0x8C: return "Bad authentication method";
                case 0x8D: return "Keep Alive timeout";
                case 0x8E: return "Session taken over";
                case 0x8F: return "Topic Filter invalid";
                case 0x90: return "Topic Name invalid";
                case 0x91: return "Packet Identifier in use";
                case 0x92: return "Packet Identifier not found";
                case 0x93: return "Receive Maximum exceeded";
                case 0x94: return "Topic Alias invalid";
                case 0x95: return "Packet too large";
                case 0x96: return "Message rate too high";
                case 0x97: return "Quota exceeded";
                case 0x98: return "Administrative action";
                case 0x99: return "Payload format invalid";
                case 0x9A: return "Retain not supported";
                case 0x9B: return "QoS not supported";
                case 0x9C: return "Use another server";
                case 0x9D: return "Server moved";
                case 0x9E: return "Shared Subscriptions not supported";
                case 0x9F: return "Connection rate exceeded";
                case 0xA0: return "Maximum connect time";
                case 0xA1: return "Subscription Identifiers not supported";
                case 0xA2: return "Wildcard Subscriptions not supported";
            }
            return "Unknown reason";
        }
    }
}

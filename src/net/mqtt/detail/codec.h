//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// MQTT's packets (MQTT 5.0 §2–§3, 3.1.1 §2–§3) read and written: the
// fixed header with its variable byte integer, the variable headers, the
// properties of MQTT 5 with the packets each may appear in, the payloads;
// topic names and filters checked and matched (§4.7)
namespace sgcl::inline v1::net::mqtt::detail {
    namespace packet {
        inline constexpr uint8_t connect = 1;
        inline constexpr uint8_t connack = 2;
        inline constexpr uint8_t publish = 3;
        inline constexpr uint8_t puback = 4;
        inline constexpr uint8_t pubrec = 5;
        inline constexpr uint8_t pubrel = 6;
        inline constexpr uint8_t pubcomp = 7;
        inline constexpr uint8_t subscribe = 8;
        inline constexpr uint8_t suback = 9;
        inline constexpr uint8_t unsubscribe = 10;
        inline constexpr uint8_t unsuback = 11;
        inline constexpr uint8_t pingreq = 12;
        inline constexpr uint8_t pingresp = 13;
        inline constexpr uint8_t disconnect = 14;
        inline constexpr uint8_t auth = 15;
    }

    // The properties of MQTT 5 (§2.2.2.2), each as its packets carry it
    struct MqttProps {
        optional<uint8_t> payload_format;           // 0x01
        optional<uint32_t> message_expiry;          // 0x02
        std::string content_type;                   // 0x03
        bool has_content_type = false;
        std::string response_topic;                 // 0x08
        bool has_response_topic = false;
        std::string correlation_data;               // 0x09
        bool has_correlation_data = false;
        std::vector<uint32_t> subscription_ids;     // 0x0B
        optional<uint32_t> session_expiry;          // 0x11
        std::string assigned_client_id;             // 0x12
        bool has_assigned_client_id = false;
        optional<uint16_t> server_keep_alive;       // 0x13
        std::string auth_method;                    // 0x15
        bool has_auth_method = false;
        std::string auth_data;                      // 0x16
        bool has_auth_data = false;
        optional<uint8_t> request_problem_info;     // 0x17
        optional<uint32_t> will_delay;              // 0x18
        optional<uint8_t> request_response_info;    // 0x19
        std::string response_info;                  // 0x1A
        bool has_response_info = false;
        std::string server_reference;               // 0x1C
        bool has_server_reference = false;
        std::string reason_string;                  // 0x1F
        bool has_reason_string = false;
        optional<uint16_t> receive_maximum;         // 0x21
        optional<uint16_t> topic_alias_maximum;     // 0x22
        optional<uint16_t> topic_alias;             // 0x23
        optional<uint8_t> maximum_qos;              // 0x24
        optional<uint8_t> retain_available;         // 0x25
        std::vector<pair<std::string, std::string>> user;        // 0x26
        optional<uint32_t> maximum_packet_size;     // 0x27
        optional<uint8_t> wildcard_available;       // 0x28
        optional<uint8_t> subscription_id_available; // 0x29
        optional<uint8_t> shared_available;         // 0x2A
    };

    // A subscription of a SUBSCRIBE, as it is on the wire
    struct MqttSub {
        std::string filter;
        uint8_t options = 0;   // qos | no_local << 2 | retain_as_published << 3 | retain_handling << 4
    };

    // One packet of any type, the fields of its type filled
    struct MqttPacket {
        uint8_t type = 0;
        uint8_t flags = 0;
        // CONNECT
        std::string protocol_name;
        uint8_t level = 5;
        bool clean_start = false;
        uint16_t keep_alive = 0;
        std::string client_id;
        bool has_will = false;
        uint8_t will_qos = 0;
        bool will_retain = false;
        MqttProps will_props;
        std::string will_topic;
        std::string will_payload;
        bool has_user = false;
        std::string user;
        bool has_password = false;
        crypto::secret_text password;   // CONNECT's: the client zeroes it once the packet is encoded, the broker once its hook has answered
        // CONNACK
        bool session_present = false;
        // the reason code of CONNACK, PUBACK, PUBREC, PUBREL, PUBCOMP, DISCONNECT, AUTH
        uint8_t reason = 0;
        // PUBLISH
        bool dup = false;
        uint8_t qos = 0;
        bool retain = false;
        std::string topic;
        // a view: of the body mqtt_decode read, or of the message's payload
        // (mqtt_publish_of); it lives as long as they do
        std::string_view payload;
        // the packet identifier of PUBLISH (QoS > 0), the acknowledgements, SUBSCRIBE, UNSUBSCRIBE and their acks
        uint16_t id = 0;
        // SUBSCRIBE
        std::vector<MqttSub> subs;
        // UNSUBSCRIBE
        std::vector<std::string> filters;
        // SUBACK, UNSUBACK
        std::vector<uint8_t> reasons;
        MqttProps props;
    };

    // ---- primitives

    // A field longer than its length's width (a string or binary data past
    // 65535 bytes, a variable byte integer past 268435455) is never written
    // cut: the writer is marked bad and mqtt_finish gives no packet (a
    // length that wrapped would let the field's tail be read as more
    // fields, MQTT 5 §1.5.4, §1.5.5)
    struct MqttWriter {
        std::string out;
        bool bad = false;

        void u8(uint8_t v) {
            out += char(v);
        }

        void u16(uint16_t v) {
            out += char(v >> 8);
            out += char(v);
        }

        void u32(uint32_t v) {
            out += char(v >> 24);
            out += char(v >> 16);
            out += char(v >> 8);
            out += char(v);
        }

        SGCL_API void varint(uint32_t v);

        SGCL_API void str(std::string_view s);

        static constexpr uint32_t MaxVarint = 268435455;   // four bytes of seven bits (§1.5.5)
    };

    inline size_t mqtt_varint_size(uint32_t v) noexcept {
        return v < 128 ? 1 : v < 16384 ? 2 : v < 2097152 ? 3 : 4;
    }

    struct MqttReader {
        std::string_view in;
        size_t at = 0;
        bool bad = false;

        size_t left() const noexcept {
            return in.size() - at;
        }

        uint8_t u8() noexcept {
            if (left() < 1) {
                bad = true;
                return 0;
            }
            return uint8_t(in[at++]);
        }

        uint16_t u16() noexcept {
            if (left() < 2) {
                bad = true;
                at = in.size();
                return 0;
            }
            uint16_t v = uint16_t(uint8_t(in[at]) << 8 | uint8_t(in[at + 1]));
            at += 2;
            return v;
        }

        uint32_t u32() noexcept {
            if (left() < 4) {
                bad = true;
                at = in.size();
                return 0;
            }
            uint32_t v = uint32_t(uint8_t(in[at])) << 24 | uint32_t(uint8_t(in[at + 1])) << 16 | uint32_t(uint8_t(in[at + 2])) << 8 | uint8_t(in[at + 3]);
            at += 4;
            return v;
        }

        SGCL_API uint32_t varint() noexcept;

        std::string_view bytes(size_t n) noexcept {
            if (left() < n) {
                bad = true;
                at = in.size();
                return {};
            }
            std::string_view v = in.substr(at, n);
            at += n;
            return v;
        }

        std::string_view str() noexcept {
            uint16_t n = u16();
            return bytes(n);
        }
    };

    // Well-formed UTF-8 without U+0000 and without the surrogates (§1.5.4)
    SGCL_API bool mqtt_utf8(std::string_view s) noexcept;

    // ---- topics (§4.7)

    // A topic name to publish to: not empty, no wildcard, UTF-8
    SGCL_API bool mqtt_topic_valid(std::string_view t) noexcept;

    // A topic filter: "+" alone in a level, "#" alone and last; a shared
    // subscription "$share/<group>/<filter>" with a group of no wildcard
    // and no "/"
    SGCL_API bool mqtt_filter_valid(std::string_view f) noexcept;

    // The filter of a shared subscription without its "$share/<group>/",
    // and the group; the filter as it is and "" otherwise
    SGCL_API std::string_view mqtt_share(std::string_view f, std::string_view* group = nullptr) noexcept;

    // Whether a topic matches a filter (§4.7.1, §4.7.2): "+" one level,
    // "#" the rest (the parent level too), a topic starting with "$" not
    // matched by a wildcard at the first level
    SGCL_API bool mqtt_match(std::string_view filter, std::string_view topic) noexcept;

    // ---- properties

    // The packets a property may be in (§2.2.2.2), a bit per packet type;
    // the will's properties are CONNECT's payload, bit 0
    SGCL_API uint32_t mqtt_prop_packets(uint8_t id) noexcept;

    // The properties of a packet of type `of` (0 for a will); false for a
    // property unknown, out of place, repeated or of a value out of range
    SGCL_API bool mqtt_read_props(MqttReader& r, uint8_t of, MqttProps& p) noexcept;

    SGCL_API void mqtt_write_props(MqttWriter& w, const MqttProps& p);

    // ---- framing

    // The fixed header of the packet at the buffer's front: 1 with its
    // whole size (header and body) and the header's size, 0 when it is not
    // whole yet, -1 for a remaining length of five bytes
    SGCL_API int mqtt_frame(std::string_view buf, size_t& header, size_t& total) noexcept;

    // ---- encoding

    // The packet whole: the fixed header before the body w holds; empty
    // (no packet) for a body with a field too long, or a body past the
    // largest remaining length (268435455)
    SGCL_API std::string mqtt_finish(uint8_t first, const MqttWriter& body);

    // The packet's bytes; empty when a field does not fit its length (a
    // string past 65535 bytes) or the packet is past 268435455 bytes: the
    // callers that send what a program gave refuse it (packet_too_large)
    SGCL_API std::string mqtt_encode(const MqttPacket& p, uint8_t level);

    // CONNECT's body up to its password (the last field, §3.1.3), which the
    // caller writes after it
    SGCL_API void mqtt_connect_body(MqttWriter& b, const MqttPacket& p, uint8_t level);

    // A client's CONNECT whole, in wiping storage sized once from its length
    // (the password inside: RULES 3.17, DESIGN 1017); empty as mqtt_encode
    // gives none
    SGCL_API crypto::secret_bytes mqtt_encode_connect(const MqttPacket& p, uint8_t level);

    // ---- decoding

    // A packet from its first byte and its body; false for one that breaks
    // the specification, the reason code to answer it with in `reason`
    // (0x81 malformed, 0x82 protocol error)
    SGCL_API bool mqtt_decode(uint8_t first, std::string_view body, uint8_t level, MqttPacket& p, uint8_t& reason) noexcept;
}

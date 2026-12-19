//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::mqtt {
    // The failures of MQTT that neither errno nor io names: a refusal of
    // the other side with its reason code (MQTT 5 §2.4; 3.1.1's CONNACK
    // return codes taken as their MQTT 5 equivalents), kept in the error's
    // path and read back by reason_of; a packet that breaks the
    // specification or comes out of place; a limit of either side
    enum class SGCL_TYPE_VISIBLE errc {
        refused = 1,          // CONNACK with a failure
        publish_refused,      // PUBACK, PUBREC or PUBCOMP with a failure
        subscribe_refused,    // SUBACK or UNSUBACK with a failure for every filter given
        disconnected,         // the other side sent DISCONNECT
        malformed_packet,     // a packet that breaks the specification
        protocol_error,       // a packet out of place
        packet_too_large,     // past the maximum packet size, or a field past its length (a string past 65535 bytes)
        quota_exceeded,       // past a quota: the receive maximum, the broker's of retained messages (broker::publish), its connections (broker::accept)
        topic_invalid         // a topic or a filter that may not be used
    };

    namespace detail {
        class MqttCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "mqtt";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "mqtt"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::mqtt::errc> : std::true_type {};

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        // The text of a reason code (MQTT 5 §2.4)
        SGCL_API const char* reason_text(uint8_t r) noexcept;

        // An error of a reason code: its path "0x87 Not authorized", and the
        // server's reason string after it when there is one
        SGCL_API io::error mqtt_error(errc e, const string& op, uint8_t reason, std::string_view text = {}) noexcept;

        inline io::error mqtt_error(errc e, const string& op, const string& what = {}) noexcept {
            return io::error(make_error_code(e), op, what);
        }
    }

    // The reason code an error of this category carries ("0x87 Not
    // authorized" in its path); nullopt for any other error
    SGCL_API optional<uint8_t> reason_of(const io::error& e) noexcept;
}

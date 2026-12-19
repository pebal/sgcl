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

#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::amqp {
    // AMQP's reply codes (0-9-1 §1.9, the constants of the specification)
    // by their values: the broker's refusal of a method, its close of a
    // channel or of the connection; past them the client's own failures
    enum class SGCL_TYPE_VISIBLE errc {
        content_too_large = 311,
        no_route = 312,
        no_consumers = 313,
        connection_forced = 320,
        invalid_path = 402,
        access_refused = 403,
        not_found = 404,
        resource_locked = 405,
        precondition_failed = 406,
        frame_error = 501,
        syntax_error = 502,
        command_invalid = 503,
        channel_error = 504,
        unexpected_frame = 505,
        resource_error = 506,
        not_allowed = 530,
        not_implemented = 540,
        internal_error = 541,
        malformed = 1000,      // a frame of the broker's that breaks the specification
        nacked                 // a publication the broker nacked (publisher confirms)
    };

    namespace detail {
        SGCL_API const char* amqp_code_text(int c) noexcept;

        class AmqpCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "amqp";
            }

            std::string message(int c) const noexcept override {
                return amqp_code_text(c);
            }
        };
    }

    // The category of errc, named "amqp"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::amqp::errc> : std::true_type {};

namespace sgcl::inline v1::net::amqp {
    namespace detail {
        // A reply of the broker's (channel.close, connection.close) as an
        // error: its code, the broker's text as the path
        inline io::error amqp_error(int code, const string& op, const string& text) noexcept {
            return io::error(error_code(code, category()), op, text);
        }

        inline io::error amqp_error(errc e, const string& op, const string& what = {}) noexcept {
            return io::error(make_error_code(e), op, what);
        }
    }
}

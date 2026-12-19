//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>

#include <sgcl/net/grpc/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <string>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        string encode_message(std::string_view text) {
            std::string out;
            out.reserve(text.size());
            for (char ch : text) {
                const uint8_t c = uint8_t(ch);
                if (c < 0x20 || c > 0x7e || c == '%') {
                    out += '%';
                    out += hex_digit(c >> 4);
                    out += hex_digit(c);
                } else {
                    out += ch;
                }
            }
            return string(std::string_view(out));
        }

        string decode_message(std::string_view text) {
            std::string out;
            out.reserve(text.size());
            for (size_t i = 0; i < text.size(); ++i) {
                if (text[i] == '%' && i + 2 < text.size()) {
                    const int hi = hex_value(text[i + 1]), lo = hex_value(text[i + 2]);
                    if (hi >= 0 && lo >= 0) {
                        out += char((hi << 4) | lo);
                        i += 2;
                        continue;
                    }
                }
                out += text[i];
            }
            return string(std::string_view(out));
        }

        string encode_timeout(duration d) {
            int64_t ns = d.nanoseconds();
            if (ns < 1) {
                ns = 1;
            }
            struct Unit {
                int64_t ns;
                char c;
            };
            static constexpr Unit units[] = {{1, 'n'}, {1000, 'u'}, {1000000, 'm'}, {1000000000, 'S'}, {60000000000, 'M'}, {3600000000000, 'H'}};
            for (auto& u : units) {
                const int64_t v = ns / u.ns + (ns % u.ns != 0);
                if (v < 100000000) {
                    return string::concat(std::to_string(v), std::string_view(&u.c, 1));
                }
            }
            return string("99999999H");
        }

        optional<duration> parse_timeout(std::string_view s) noexcept {
            if (s.size() < 2 || s.size() > 9) {
                return nullopt;
            }
            int64_t v = 0;
            for (size_t i = 0; i + 1 < s.size(); ++i) {
                const char c = s[i];
                if (c < '0' || c > '9') {
                    return nullopt;
                }
                v = v * 10 + (c - '0');
            }
            int64_t unit;
            switch (s.back()) {
                case 'H': unit = 3600000000000; break;
                case 'M': unit = 60000000000; break;
                case 'S': unit = 1000000000; break;
                case 'm': unit = 1000000; break;
                case 'u': unit = 1000; break;
                case 'n': unit = 1; break;
                default: return nullopt;
            }
            if (v > INT64_MAX / unit) {
                return duration::max();
            }
            return duration(std::chrono::nanoseconds(v * unit));
        }
    }
}

namespace sgcl::inline v1::net::grpc {
    string to_string(code c) {
        switch (c) {
            case code::ok: return "OK";
            case code::cancelled: return "CANCELLED";
            case code::unknown: return "UNKNOWN";
            case code::invalid_argument: return "INVALID_ARGUMENT";
            case code::deadline_exceeded: return "DEADLINE_EXCEEDED";
            case code::not_found: return "NOT_FOUND";
            case code::already_exists: return "ALREADY_EXISTS";
            case code::permission_denied: return "PERMISSION_DENIED";
            case code::resource_exhausted: return "RESOURCE_EXHAUSTED";
            case code::failed_precondition: return "FAILED_PRECONDITION";
            case code::aborted: return "ABORTED";
            case code::out_of_range: return "OUT_OF_RANGE";
            case code::unimplemented: return "UNIMPLEMENTED";
            case code::internal: return "INTERNAL";
            case code::unavailable: return "UNAVAILABLE";
            case code::data_loss: return "DATA_LOSS";
            case code::unauthenticated: return "UNAUTHENTICATED";
        }
        return string::concat("CODE(", std::to_string(int(c)), ")");
    }

    auto error::message() const -> string {
        if (_description.empty()) {
            return to_string(_code);
        }
        // grpc-message is the peer's text
        std::string m(to_string(_code).as_string_view());
        m += ": ";
        sgcl::detail::append_escaped_controls(m, _description.as_string_view());
        return string(m);
    }
}

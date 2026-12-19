//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/io/error.h>

#include <cstdint>
#include <string>
#include <system_error>

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto EncodingCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::syntax: return "syntax error";
                case errc::unexpected_end: return "unexpected end of input";
                case errc::invalid_character: return "invalid character";
                case errc::invalid_utf8: return "invalid UTF-8";
                case errc::invalid_escape: return "invalid escape sequence";
                case errc::depth_limit: return "nesting too deep";
                case errc::duplicate_key: return "duplicate key";
                case errc::out_of_range: return "value out of range";
                case errc::type_mismatch: return "type mismatch";
                case errc::missing_field: return "missing field";
                case errc::unknown_field: return "unknown field";
                case errc::unsupported_value: return "unsupported value";
                case errc::field_count: return "wrong number of fields";
                case errc::mismatched_tag: return "mismatched tag";
                case errc::undefined_entity: return "undefined entity";
                case errc::unsupported_encoding: return "unsupported encoding";
                case errc::io: return "input/output error";
                case errc::limit_exceeded: return "limit exceeded";
                case errc::invalid_value: return "invalid value";
            }
            return "unknown encoding error";
        }
    }

    const std::error_category& encoding_category() noexcept {
        static const detail::EncodingCategory instance;
        return instance;
    }

    auto error::message() const noexcept -> string {
        std::string m;
        if (_line) {
            m += std::to_string(_line);
            m += ':';
            m += std::to_string(_column);
        } else if (!_no_place) {
            m += "offset ";
            m += std::to_string(_offset);
        }
        if (!_path.empty()) {
            if (!m.empty()) {
                m += ' ';
            }
            sgcl::detail::append_escaped_controls(m, _path.as_string_view());
        }
        if (!m.empty()) {
            m += ": ";
        }
        if (!_detail.empty()) {
            sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
        } else {
            m += encoding_category().message(static_cast<int>(_code));
        }
        if (_io) {
            m += ": ";
            auto t = _io->message();
            m.append(t.data(), t.size());
        }
        return string(m);
    }

    namespace detail {
        io::error to_io_error(const error& e, const char* format) noexcept {
            if (e.io_error()) {
                return *e.io_error();
            }
            return io::error(make_error_code(e.code()), "decode", format);
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string quoted_byte(uint8_t b) noexcept {
            if (b >= 0x20 && b < 0x7F) {
                return std::string("'") + char(b) + "'";
            }
            static constexpr char Digits[] = "0123456789ABCDEF";
            return std::string("0x") + Digits[b >> 4] + Digits[b & 15];
        }
    }
}

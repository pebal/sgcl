//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/radix.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // A line of the text from at: its characters without the line
        // ending ([begin, end)) and where the next one starts
        struct PemLine {
            size_t begin;
            size_t end;
            size_t next;
        };

        SGCL_INLINE_HOT PemLine pem_line(std::string_view v, size_t at) noexcept {
            size_t nl = v.find('\n', at);
            size_t end = nl == std::string_view::npos ? v.size() : nl;
            size_t next = nl == std::string_view::npos ? v.size() : nl + 1;
            if (end > at && v[end - 1] == '\r') {
                --end;
            }
            return {at, end, next};
        }

        // The white space RFC 7468 lets a parser skip in the base64 of a
        // block: space, tab, the line endings, vertical tab, form feed
        SGCL_INLINE_HOT bool pem_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
        }

        // A header's name and value, and a line asked whether it is empty,
        // without the white space at their ends: all of pem_space, as Go's
        // bytes.TrimSpace takes it, so a '\r' too. With only space and tab
        // taken, a value ending in "\r\r" kept one '\r', which the writing
        // put before its "\n", and the next reading took as the line
        // ending's: the value lost a '\r' each round (codecs_fuzz)
        SGCL_API std::string_view pem_trim(std::string_view s) noexcept;

        // A label of RFC 7468 section 3: printable ASCII but '-', words
        // joined by one '-' or one space, or nothing: "CERTIFICATE",
        // "X509 CRL", "RSA PRIVATE KEY"
        SGCL_API bool pem_label(std::string_view s) noexcept;

        // The standard alphabet with its padding, strict: a key or a
        // certificate has one encoding
        inline constexpr Radix<6> PemBase64 {"base64", "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", '='};
    }

    // A PEM block (RFC 7468): a type, the bytes, and the headers of RFC 1421
    // that older encrypted keys carry (Proc-Type, DEK-Info), written as
    //
    //     -----BEGIN CERTIFICATE-----
    //     MIIB...(base64, lines of 64)
    //     -----END CERTIFICATE-----
    //
    // A value that holds its bytes and headers in managed containers, so it
    // lives where a tracked_ptr may. parse takes the first block of a text
    // and parse_all every one of them; the text around and between the
    // blocks is skipped (section 5.2 lets a file explain itself there).
    // A block that is there and malformed — a BEGIN with no END, an END of
    // another type, base64 that is not — is an error with its line and
    // column, not a block passed over, as Go's pem.Decode passes over it.
    class pem {
    public:
        using error = encoding::error;

        // The type must be a label of the RFC ("CERTIFICATE", "EC PRIVATE
        // KEY"); a header's name must not be empty, hold ':', white space
        // or a control character, or start with "-----"; a value must not
        // hold a control character (a tab inside it is one it may) or
        // start or end with white space: anything else would not read back
        // as it was written, and is invalid_argument
        SGCL_INLINE_HOT pem(const string& type, vector<byte> bytes)
        : _type(type), _bytes(std::move(bytes)) {
            _check();
        }

        SGCL_INLINE_HOT pem(const string& type, vector<byte> bytes, ordered_map<string, string> headers)
        : _type(type), _bytes(std::move(bytes)), _headers(std::move(headers)) {
            _check();
        }

        // A copy shares the type's string and copies the bytes and the
        // headers; a move takes all three and leaves the source empty in
        // every one (an empty type, no bytes, no headers), as a value is
        // after a move (RULES 4)
        pem(const pem&) = default;
        pem& operator=(const pem&) = default;

        SGCL_API pem(pem&& other) noexcept;
        SGCL_API pem& operator=(pem&& other) noexcept;

        SGCL_INLINE_HOT const string& type() const noexcept {
            return _type;
        }

        SGCL_INLINE_HOT const vector<byte>& bytes() const noexcept {
            return _bytes;
        }

        // In the order of the text; a name given twice keeps its last value
        SGCL_INLINE_HOT const ordered_map<string, string>& headers() const noexcept {
            return _headers;
        }

        // The block as section 3's strict grammar writes it: lines of 64
        // characters, "\n" at every end, Proc-Type first among the headers
        // (RFC 1421 wants it there) and the rest in their order, then an
        // empty line
        SGCL_API string to_string() const;

        // The first block of the text; a text with none is unexpected_end
        SGCL_INLINE_HOT static expected<pem, error> parse(string_view text) noexcept {
            size_t next = 0;
            auto r = _parse(text, 0, next);
            if (!r) {
                return unexpected<error>(std::move(r.error()));
            }
            if (!*r) {
                return unexpected<error>(error(errc::unexpected_end, text.size(), string("no PEM block")).locate(text));
            }
            return std::move(**r);
        }

        // The first block of a literal in the program: parse's value, or
        // bad_expected_access<encoding::error> with parse's message. Input
        // is parsed; a text the program itself wrote is constructed
        // (DESIGN 234)
        SGCL_INLINE_HOT explicit pem(string_view text)
        : pem(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit pem(const char (&text)[N])
        : pem(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        pem(std::nullptr_t) = delete;

        // Every block of the text, none for a text with none
        SGCL_API static expected<vector<pem>, error> parse_all(string_view text) noexcept;

    private:
        pem() noexcept = default;

        SGCL_API void _check() const;

        // The block that starts first at or after from, and where the text
        // after it starts; nullopt when there is none
        SGCL_API static expected<optional<pem>, error> _parse(string_view text, size_t from, size_t& next);

        string _type;
        vector<byte> _bytes;
        ordered_map<string, string> _headers;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::pem) == 88);
    static_assert(alignof(sgcl::encoding::pem) == 8);
}
#endif
// ABI layout end

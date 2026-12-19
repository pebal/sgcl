//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the MIME of sgcl/crypto/smime.h
// that its source reads and writes
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

namespace sgcl::inline v1::crypto::detail::smime {
    // Bare LF to CRLF, a CR alone kept: the input itself when it has no
    // bare LF (an entity written with CRLF, as S/MIME sends it), else the
    // canonical form written into storage
    SGCL_API std::string_view canonical(std::string_view in, std::string& storage);

    inline std::string lower(std::string_view s) {
        std::string out(s);
        for (auto& c : out) {
            c = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        return out;
    }

    // An entity's header fields (unfolded) and where its body starts
    struct Entity {
        std::string content_type;           // the type/subtype, lower case
        std::string content_type_field;     // the whole value, for its parameters
        std::string transfer_encoding;      // lower case
        size_t body = 0;
        bool ok = false;
        bool twice = false;                 // Content-Type or Content-Transfer-Encoding given twice: readers
                                            // that keep the first and the last would read two entities
    };

    SGCL_API Entity read_entity(std::string_view m);

    // A character of an unquoted parameter value: a token's (RFC 2045
    // §5.1) and, as mailers write them unquoted, the tspecials but those
    // that end a value or open a quoted string or a comment
    SGCL_INLINE_HOT constexpr bool value_byte(unsigned char c) noexcept {
        return c > 0x20 && c != 0x7F && c != ';' && c != '"' && c != '(' && c != ')';
    }

    // The value of the parameter `key` (lower case) of a Content-Type
    // value, read as RFC 2045 §5.1 has it: the type/subtype, then
    // `; name=value` each, the value a token or a quoted string (its quoted
    // pairs undone), white space and comments between them. Empty when the
    // field has no such parameter, has it twice or does not read: a quoted
    // value is skipped whole (protocol="x;boundary=y" names no boundary), so
    // that the boundary taken is the one every reader of MIME takes
    SGCL_API std::string param(std::string_view field, std::string_view key);

    // The bytes of a base64 body, the white space between its characters
    // (CR, LF, space, tab) skipped: decoded straight into a vector of the
    // size the characters give, no cleaned copy of the text made
    SGCL_API expected<vector<byte>, error> base64_body(std::string_view body);

    // The characters der takes in base64 lines of 64, each ended by CRLF,
    // and those lines written at o (the position after them returned)
    SGCL_API size_t base64_lines_size(size_t n) noexcept;

    SGCL_API char* put_base64_lines(char* o, span<const byte> der);

    // A message of the texts before, der in base64 lines and the text
    // after, written once into a vector of its exact size
    SGCL_API vector<byte> mime_out(std::initializer_list<std::string_view> before, span<const byte> der, std::string_view after);

    SGCL_API const char* micalg(x509::key_kind k) noexcept;
}

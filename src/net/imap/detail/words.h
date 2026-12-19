//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/detail/mail_text.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/txt/encoding.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The decodings the IMAP side needs of a message's text, over the ones of
// encoding::email: the encoded words of a header (RFC 2047) in UTF-8, a
// body's Content-Transfer-Encoding undone (base64, quoted-printable) for
// BINARY and for SEARCH BODY, a charset to UTF-8. SASL's base64 is net's
// constant-time helper's (src/net/detail/secret_base64.h, DESIGN 1582).
namespace sgcl::inline v1::net::imap::detail {
    // Quoted-printable (RFC 2045 §6.7) as encoding::quoted_printable
    // reads it leniently: an "=" of no meaning kept as it is
    inline void decode_quoted_printable(std::string_view s, std::string& out) {
        encoding::detail::QpDecoder d;
        d.lenient = true;
        d.feed(reinterpret_cast<const uint8_t*>(s.data()), s.size(), out);
        d.finish(out);
    }

    // Bytes in a charset as UTF-8: the conversion of encoding::email; a
    // charset it does not know, or bytes that are not the UTF-8 they claim
    // to be, read as UTF-8 with the invalid bytes replaced
    inline std::string to_utf8(std::string_view bytes, std::string_view charset) {
        std::string out;
        if (encoding::detail::mail_charset_to_utf8(bytes, charset, out) && valid_utf8(out)) {
            return out;
        }
        const span<const byte> b(reinterpret_cast<const byte*>(bytes.data()), bytes.size());
        string s = txt::decode(b, txt::encoding::utf8);
        return std::string(s.as_string_view());
    }

    // The encoded words of a header's value (RFC 2047) in UTF-8, as
    // encoding::email decodes them: the white space between two adjacent
    // encoded words dropped, adjacent words of one charset converted
    // together, a word of a charset not known left as it was written
    inline std::string decode_words(std::string_view s) {
        return encoding::detail::mail_decode_words(s);
    }
}

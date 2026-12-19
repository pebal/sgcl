//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/ct_text.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// The one place where net's lines and keys code a secret as text (DESIGN
// 1582): a credential's or a key's base64, base64url, base32 or hex, read or
// written by crypto's constant-time coder (src/crypto/detail/ct_text.h and
// jose's base64url), never by encoding's codecs, whose tables a secret's
// characters and values would index (DESIGN 1484, 1579). What chooses a
// branch is the text's structure alone: its length, the padding and where it
// stands. The forms accept and refuse what encoding's strict codecs do
// (tests/crypto/ct_text.cpp holds them equal, input by input), and the bytes
// lie in wiping storage (RULES 3.17)
namespace sgcl::inline v1::net::detail {
    // --- base64, RFC 4648 section 4, padded ---------------------------------

    // The characters of n bytes with the padding (n is a secret's size,
    // never near SIZE_MAX / 4)
    SGCL_INLINE_HOT constexpr size_t base64_secret_size(size_t n) noexcept {
        return (n + 2) / 3 * 4;
    }

    // The base64 of a secret at out (base64_secret_size(secret.size())
    // characters); what was written
    inline size_t encode_base64_secret(char* out, span<const byte> secret) noexcept {
        return crypto::detail::ct_text::base64_encode(reinterpret_cast<const unsigned char*>(secret.data()), secret.size(), out);
    }

    // The bytes of a base64 text (RFC 4648 section 4, padded, as
    // base64::standard.decode reads it, strictly: a line ending, bits past
    // the data and anything after the padding refused) into out: true and
    // the bytes, or false for text that is not base64 (out left empty, its
    // room wiped)
    inline bool decode_base64_secret(std::string_view text, crypto::secret_bytes& out) {
        out.resize((text.size() / 4 + (text.size() % 4 != 0)) * 3);
        size_t n = 0;
        const bool ok = crypto::detail::ct_text::base64_decode_strict(text.data(), text.size(), reinterpret_cast<unsigned char*>(out.as_span().data()), &n);
        out.resize(ok ? n : 0);
        return ok;
    }

    // A command line that carries a secret in base64 (an AUTH PLAIN line, an
    // answer of AUTH LOGIN, SCRAM's client-final): head, the base64 of the
    // secret (RFC 4648 section 4, padded), tail ("\r\n"), sized once and
    // written straight into a wiping buffer, the base64 never in a string
    // (RULES 3.17). The caller writes it from there and lets it go (zeroed)
    // once written
    inline crypto::secret_bytes base64_secret_line(std::string_view head, span<const byte> secret, std::string_view tail) {
        const size_t n = base64_secret_size(secret.size());
        crypto::secret_bytes out(head.size() + n + tail.size());
        char* at = reinterpret_cast<char*>(out.as_span().data());
        sgcl::detail::copy_bytes(at, head.data(), head.size());
        (void)encode_base64_secret(at + head.size(), secret);
        sgcl::detail::copy_bytes(at + head.size() + n, tail.data(), tail.size());
        return out;
    }

    // The same text as a view: the bytes are the characters
    inline std::string_view secret_view(const crypto::secret_bytes& b) noexcept {
        return std::string_view(reinterpret_cast<const char*>(b.as_span().data()), b.size());
    }

    // --- base64url, RFC 4648 section 5 --------------------------------------

    // The characters of n bytes without the padding
    SGCL_INLINE_HOT constexpr size_t base64url_secret_size(size_t n) noexcept {
        return crypto::detail::b64url_size(n);
    }

    // The base64url of a secret at out, without the padding
    // (base64url_secret_size(secret.size()) characters)
    inline void encode_base64url_secret(char* out, span<const byte> secret) noexcept {
        crypto::detail::b64url_encode(out, reinterpret_cast<const unsigned char*>(secret.data()), secret.size());
    }

    // The base64url of N random bytes as a string (a CSRF token, a PKCE
    // verifier, an OpenID state: the program's text, handed out as a
    // string by its API); the characters on the frame zeroed after
    template<size_t N>
    inline string base64url_text(const byte (&raw)[N]) {
        char text[crypto::detail::b64url_size(N)];
        encode_base64url_secret(text, span<const byte>(raw, N));
        string out(std::string_view(text, sizeof text));
        crypto::detail::secure_zero(text, sizeof text);
        return out;
    }

    // A base64url text without the padding (as base64::raw_url reads it,
    // strictly) or, failing that, with it (base64::url's, strictly), into a
    // secret_bytes; nullopt for neither or for an empty key
    inline optional<crypto::secret_bytes> decode_base64url_secret(std::string_view text) {
        const size_t n = text.size();
        crypto::secret_bytes out((n / 4 + (n % 4 != 0)) * 3);   // the padded bound, the larger
        unsigned char* o = reinterpret_cast<unsigned char*>(out.as_span().data());
        size_t written = 0;
        bool ok = false;
        if (const size_t raw = crypto::detail::b64url_decoded_size(n); raw != SIZE_MAX) {
            ok = crypto::detail::b64url_decode(o, text.data(), n);
            written = raw;
        }
        if (!ok) {
            ok = crypto::detail::ct_text::base64url_decode_strict(text.data(), n, o, &written);
        }
        if (!ok || written == 0) {
            return nullopt;
        }
        out.resize(written);
        return optional<crypto::secret_bytes>(std::move(out));
    }

    // --- base32, RFC 4648 section 6, without the padding ---------------------

    // The bytes of a base32 text without padding, as
    // base32::standard.without_padding() reads it, strictly (an NKEY seed),
    // into out: true and the bytes, or false (out left empty)
    inline bool decode_base32_secret(std::string_view text, crypto::secret_bytes& out) {
        out.resize(text.size() / 8 * 5 + text.size() % 8 * 5 / 8);
        size_t n = 0;
        const bool ok = crypto::detail::ct_text::base32_decode_strict(text.data(), text.size(), reinterpret_cast<unsigned char*>(out.as_span().data()), &n);
        out.resize(ok ? n : 0);
        return ok;
    }

    // --- hex, RFC 4648 section 8 ---------------------------------------------

    // The 2 * secret.size() lower-case digits of a secret at out (Digest's
    // HA1, RFC 7616)
    inline void encode_hex_secret(char* out, span<const byte> secret) noexcept {
        crypto::detail::ct_text::hex_encode(reinterpret_cast<const unsigned char*>(secret.data()), secret.size(), out);
    }
}

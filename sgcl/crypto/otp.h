//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>

// One-time passwords: HOTP (RFC 4226), a code of 6 to 10 digits from an
// HMAC of a counter under a shared secret, and TOTP (RFC 6238), the same
// with the counter the number of periods (30 seconds by default) since the
// Unix epoch: the codes of authenticator apps and of two-factor logins.
// otp_key is such a key as the apps take it, the otpauth:// URI of Google
// Authenticator's Key Uri Format that a QR code carries.
//
// A code is checked by computing every code of the window the options
// allow and comparing each with the one given in constant time, with no
// early exit; verify gives the counter or the time step that matched, which
// the server keeps: a TOTP step it has seen once is refused after (RFC 6238
// §5.2), an HOTP counter moves past the match (RFC 4226 §7.2).
namespace sgcl::inline v1::crypto {
    // The algorithm, the length of a code and, for TOTP, its period; how
    // far verify looks. sha1 is RFC 4226's and the apps' default; sha256
    // and sha512 are RFC 6238's others; any other id is std::invalid_argument
    struct otp_options {
        hash_id algorithm = hash_id::sha1;
        uint32_t digits = 6;    // 6 to 10
        uint32_t period = 30;   // TOTP: the seconds a code lives, 1 or more
        uint32_t skew = 1;      // verify: TOTP periods accepted either side of now; HOTP counters accepted ahead
    };

    namespace detail {
        SGCL_API void otp_check(const otp_options& o);

        // HOTP(K, C) of RFC 4226 §5.3 as a number below 10^digits: the HMAC of
        // the counter as 8 bytes big-endian, dynamically truncated to 31 bits
        SGCL_API uint32_t otp_value(span<const byte> secret, uint64_t counter, const otp_options& o) noexcept;

        SGCL_API string otp_text(uint32_t value, uint32_t digits);

        // A code given as text: its value, or -1 when it is not `digits`
        // decimal digits (the format is public: no need for constant time)
        SGCL_API int64_t otp_parse_code(string_view code, uint32_t digits) noexcept;

        // Every counter of [first, first + count) computed, the one whose
        // code is `given` kept, with no branch on the comparisons
        SGCL_API optional<uint64_t> otp_find(span<const byte> secret, uint64_t first, uint64_t count, int64_t given,
                                           const otp_options& o) noexcept;

        SGCL_API uint64_t totp_step(int64_t unix_seconds, uint32_t period);
    }

    // HOTP (RFC 4226): a code of a counter
    class hotp {
    public:
        // The code of counter under secret: `digits` decimal digits, leading
        // zeros kept. Options out of their ranges are std::invalid_argument
        SGCL_API static string generate(span<const byte> secret, uint64_t counter, const otp_options& o = {});

        // The counter of counter .. counter + skew whose code is `code`
        // (RFC 4226 §7.4's look-ahead), or nullopt; the server keeps the
        // match + 1 as its next counter. A code of another length or with
        // other characters than digits is nullopt
        [[nodiscard]] SGCL_API static optional<uint64_t> verify(span<const byte> secret, uint64_t counter, string_view code,
                                                       const otp_options& o = {});
    };

    // TOTP (RFC 6238): a code of the time, the counter the periods since
    // the Unix epoch
    class totp {
    public:
        // The code of now
        SGCL_API static string generate(span<const byte> secret, const otp_options& o = {});

        // The code of the time at; a time before the Unix epoch is
        // std::invalid_argument
        SGCL_API static string generate(span<const byte> secret, const time::datetime& at, const otp_options& o = {});

        // The time step of now - skew .. now + skew periods whose code is
        // `code`, or nullopt: the server refuses a step it has accepted
        // before (a code is good once). A code of another length or with
        // other characters than digits is nullopt
        [[nodiscard]] static optional<uint64_t> verify(span<const byte> secret, string_view code, const otp_options& o = {}) {
            return verify(secret, code, time::now(), o);
        }

        [[nodiscard]] SGCL_API static optional<uint64_t> verify(span<const byte> secret, string_view code,
                                                       const time::datetime& at, const otp_options& o = {});
    };

    enum class otp_type : uint8_t {
        hotp,
        totp
    };

    // A one-time-password key as an authenticator app takes it: Google
    // Authenticator's Key Uri Format,
    // otpauth://totp/Example:alice@example.com?secret=JBSWY3DPEHPK3PXP&issuer=Example,
    // the URI a QR code carries. Its fields are public; the secret is a
    // secret_bytes, so the key is move-only and clone() is its copy
    struct otp_key {
        otp_type type = otp_type::totp;
        secret_bytes secret;
        string issuer;
        string account;
        otp_options options;   // the skew is the server's, not in the URI
        uint64_t counter = 0;  // HOTP's next counter

        otp_key() = default;

        // The key of a URI: parse(uri).value(), a URI parse() refuses
        // throwing bad_expected_access<crypto::error> with its error
        explicit otp_key(string_view uri)
        : otp_key(parse(uri).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit otp_key(const char (&text)[N])
        : otp_key(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        otp_key(std::nullptr_t) = delete;

        otp_key(otp_key&&) noexcept = default;
        otp_key& operator=(otp_key&&) noexcept = default;
        otp_key(const otp_key&) = delete;
        otp_key& operator=(const otp_key&) = delete;

        SGCL_API otp_key clone() const;

        // A new TOTP key: 20 random bytes of secret (RFC 4226's 160 bits),
        // for the issuer and the account the app shows
        SGCL_API static otp_key generate(const string& issuer, const string& account, const otp_options& o = {});

        // The key of an otpauth:// URI: errc::malformed for a text that is not
        // one (the scheme, the label, a parameter, the base32 of the secret,
        // a number), errc::unsupported for another type than totp and hotp, an
        // algorithm other than SHA1, SHA256 and SHA512, digits outside 6 to 10
        SGCL_API static expected<otp_key, error> parse(string_view uri) noexcept;

        // The otpauth:// URI: the label issuer:account (the account alone
        // when there is no issuer), the secret in base32 without padding,
        // the issuer again, the algorithm, the digits and the period when
        // they are not the defaults, the counter of an HOTP key. The text
        // holds the secret, as the URI a QR code carries does, so it is a
        // secret_text, zeroed when it goes (RULES 3.17), read through
        // as_string_view() where it is used
        SGCL_API secret_text to_uri() const;

        // The code now (TOTP) or at the counter (HOTP)
        string code() const {
            return type == otp_type::totp ? totp::generate(secret, options) : hotp::generate(secret, counter, options);
        }

        // verify of totp or hotp with the key's secret, options and counter
        [[nodiscard]] optional<uint64_t> verify(string_view code) const {
            return type == otp_type::totp ? totp::verify(secret, code, options) : hotp::verify(secret, counter, code, options);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::otp_options) == 16);
    static_assert(alignof(sgcl::crypto::otp_options) == 4);
    static_assert(sizeof(sgcl::crypto::otp_key) == 136);
    static_assert(alignof(sgcl::crypto::otp_key) == 8);
}
#endif
// ABI layout end

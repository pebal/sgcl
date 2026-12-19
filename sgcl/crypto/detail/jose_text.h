//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The text under JOSE (RFC 7515-7519): base64url without padding in both
// directions, in constant time where the bytes are a secret, and a scanner
// that finds the members of a JSON object where they lie in the text, so
// that the private members of a JWK are decoded from the caller's bytes
// straight into a secret_bytes and never pass through managed memory (the
// public members go on to encoding::json, which validates them).
namespace sgcl::inline v1::crypto::detail {
    // --- base64url ---------------------------------------------------------

    // The value of one character of the alphabet of RFC 4648 §5 and whether
    // it is one, without a table or a branch on the character: each range
    // is a mask from the sign of a difference
    SGCL_INLINE_HOT uint32_t b64url_value(uint32_t c, uint32_t& bad) noexcept {
        // all ones when lo <= c <= hi (c below 256): neither difference wraps
        auto in = [c](uint32_t lo, uint32_t hi) noexcept {
            return (((c - lo) | (hi - c)) >> 31) - 1u;
        };
        const uint32_t upper = in('A', 'Z');
        const uint32_t lower = in('a', 'z');
        const uint32_t digit = in('0', '9');
        const uint32_t minus = in('-', '-');
        const uint32_t under = in('_', '_');
        const uint32_t v = (upper & (c - 'A')) | (lower & (c - 'a' + 26)) | (digit & (c - '0' + 52)) | (minus & 62u) | (under & 63u);
        bad |= ~(upper | lower | digit | minus | under) & 1u;
        return v;
    }

    // The character of a value 0..63, without a table: 'A' + v moved on at
    // 26, 52, 62 and 63 by masks (the sums taken modulo 256)
    SGCL_INLINE_HOT char b64url_char(uint32_t v) noexcept {
        auto from = [v](uint32_t n) noexcept {
            return ((v - n) >> 31) - 1u;   // all ones when v >= n
        };
        uint32_t c = v + 'A';
        c += from(26) & uint32_t('a' - 'A' - 26);
        c += from(52) & uint32_t('0' - 'a' - 26 + 256);
        c += from(62) & uint32_t('-' - '0' - 10 + 256);
        c += from(63) & uint32_t('_' - '-' - 1);
        return static_cast<char>(c & 0xFF);
    }

    SGCL_INLINE_HOT constexpr size_t b64url_size(size_t n) noexcept {
        return n / 3 * 4 + (n % 3 == 0 ? 0 : n % 3 + 1);
    }

    // The length a text of n characters decodes to; SIZE_MAX for a length
    // no base64url without padding has (4k + 1)
    SGCL_INLINE_HOT constexpr size_t b64url_decoded_size(size_t n) noexcept {
        return n % 4 == 1 ? SIZE_MAX : n / 4 * 3 + (n % 4 == 0 ? 0 : n % 4 - 1);
    }

    // n bytes as base64url into out (b64url_size(n) characters), every
    // character made without a table: the bytes may be a secret
    SGCL_API void b64url_encode(char* out, const unsigned char* in, size_t n) noexcept;

    // base64url without padding decoded into out (b64url_decoded_size(n)
    // bytes): false for a character outside the alphabet, a length of 4k +
    // 1, or bits left over that are not zero (the strict, canonical form).
    // Every character goes through the same steps, the verdict is read once
    // at the end: the text may be a secret
    SGCL_API bool b64url_decode(unsigned char* out, const char* in, size_t n) noexcept;

    // Public bytes as a base64url string
    SGCL_API string b64url(span<const byte> data);

    // Public text decoded; nullopt for anything but strict base64url
    SGCL_API optional<vector<byte>> b64url_bytes(std::string_view text) noexcept;

    // Secret text decoded into a secret_bytes; nullopt as above
    SGCL_API optional<secret_bytes> b64url_secret(std::string_view text) noexcept;

    // --- a writer of text that holds a secret -----------------------------

    // Characters appended into a secret_bytes, which zeroes every block it
    // lets go of when it grows
    class SecretText {
    public:
        SGCL_INLINE_HOT void put(std::string_view s) noexcept {
            _room(s.size());
            sgcl::detail::copy_bytes(_buf.as_span().data() + _n, s.data(), s.size());
            _n += s.size();
        }

        SGCL_INLINE_HOT void put_b64(span<const byte> data) noexcept {
            const size_t k = b64url_size(data.size());
            _room(k);
            b64url_encode(reinterpret_cast<char*>(_buf.as_span().data()) + _n, reinterpret_cast<const unsigned char*>(data.data()), data.size());
            _n += k;
        }

        SGCL_INLINE_HOT secret_bytes take() noexcept {
            _buf.resize(_n);
            return std::move(_buf);
        }

    private:
        secret_bytes _buf;
        size_t _n = 0;

        SGCL_INLINE_HOT void _room(size_t k) noexcept {
            if (_n + k > _buf.size()) {
                size_t c = _buf.size() < 256 ? 256 : _buf.size();
                while (c < _n + k) {
                    c *= 2;
                }
                _buf.resize(c);
            }
        }
    };

    // --- the members of a JSON object, where they lie ---------------------

    // One member: its key decoded (keys are not secrets), its value's text
    // as it stands, and the first character of the value ('"' a string,
    // '{' an object, '[' an array, anything else a literal or a number)
    struct JsonPlace {
        std::string key;
        std::string_view key_text;   // with its quotes, as written
        std::string_view value;      // as written, a string with its quotes
        char kind = 0;
    };

    class JsonPlaces {
    public:
        static constexpr int max_depth = 64;

        // The members of the one object that is the whole text (white space
        // around it); false for anything else, a key given twice included
        // (the private members of a key must have one meaning). The keys
        // are checked through an index once all are read (their strings no
        // longer move): linear in the members, however many the text has
        SGCL_API static bool read(std::string_view text, std::vector<JsonPlace>& out) noexcept;

        // The values of an array's text, as written; false for anything else
        SGCL_API static bool elements(std::string_view text, std::vector<std::string_view>& out) noexcept;

        // The characters of a string value without its quotes, when it has
        // no escape (what every base64url member is); nullopt otherwise
        SGCL_API static optional<std::string_view> plain_string(std::string_view value) noexcept;

    private:
        const char* _p;
        const char* _end;

        explicit JsonPlaces(std::string_view t) noexcept
        : _p(t.data()), _end(t.data() + t.size()) {
        }

        SGCL_INLINE_HOT void _ws() noexcept {
            while (_p != _end && (*_p == ' ' || *_p == '\t' || *_p == '\n' || *_p == '\r')) {
                ++_p;
            }
        }

        SGCL_API bool _object_members(std::vector<JsonPlace>& out) noexcept;

        // A string; its characters decoded into key when one is asked (a
        // key: \uXXXX of the Basic Multilingual Plane and of a surrogate
        // pair as UTF-8). A value's string is passed over: encoding::json
        // reads the public ones, the private ones are base64url without
        // escapes. The comparisons are with '"', '\\' and the control
        // characters, the same verdict for every character of base64url
        SGCL_API bool _string(std::string* key) noexcept;

        SGCL_API bool _hex4(uint32_t& v) noexcept;

        SGCL_API static void _utf8(std::string& s, uint32_t cp) noexcept;

        // Any value, passed over; a literal or a number is the run of the
        // characters they are made of (encoding::json judges it later)
        SGCL_API bool _value(int depth) noexcept;
    };
}

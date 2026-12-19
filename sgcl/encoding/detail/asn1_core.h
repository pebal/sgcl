//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>

// The rules of X.690 that every reader of ASN.1 in the library shares: the
// header of an element (the tag and the length, BER's forms and DER's one),
// an OBJECT IDENTIFIER's arcs, an INTEGER's shortest form, the character sets
// of the restricted strings, and the two times (UTCTime and GeneralizedTime,
// X.680 §46-47, X.690 §11.7-11.8). encoding::asn1 reads with them, and so does
// crypto's DER reader of keys and certificates. Plain functions over bytes,
// no allocation, nothing thrown.
namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // Why a header or a content is not what X.690 allows, the words of the
    // error built from it
    enum class Asn1Fault : uint8_t {
        none,
        end,                    // the header or the content runs past the input
        long_tag,               // a tag number past 2^28
        tag_not_minimal,        // a high-tag-number form for a number under 31, or a leading 0x80
        length_reserved,        // the length byte 0xFF
        length_too_long,        // a length of more than eight bytes
        length_not_minimal,     // DER: a long form where the short does, or a leading zero byte
        indefinite_in_der,      // DER: the indefinite form
        indefinite_primitive    // the indefinite form on a primitive element
    };

    SGCL_API const char* asn1_fault_text(Asn1Fault f) noexcept;

    // The header of one element: the class (the top two bits of the first
    // byte), constructed or not, the tag's number, the bytes of the
    // header, and the content's length (none when indefinite)
    struct Asn1Header {
        uint8_t cls = 0;
        bool constructed = false;
        bool indefinite = false;
        uint8_t size = 0;      // the bytes of the tag and the length
        uint32_t number = 0;
        size_t length = 0;     // the content's bytes; 0 when indefinite
    };

    // The header at p (n bytes left): false with the fault for what X.690
    // does not allow — in DER (ber false) also a length not in its shortest
    // form and the indefinite length. The content's length is checked
    // against the n bytes; an indefinite one is not (its end is found by
    // the walk)
    SGCL_API bool asn1_header_full(const uint8_t* p, size_t n, bool ber, Asn1Header& h, Asn1Fault& fault) noexcept;

    // Inline the common header (per element of a walk): a tag number
    // below 31 in its one byte and a length below 128 in one byte, which
    // fits the n bytes; anything else (and every fault) the full decoder
    SGCL_INLINE_HOT bool asn1_header(const uint8_t* p, size_t n, bool ber, Asn1Header& h, Asn1Fault& fault) noexcept {
        if (n >= 2 && (p[0] & 0x1F) != 0x1F && p[1] < 0x80 && p[1] <= n - 2) {
            const uint8_t b = p[0];
            h.cls = uint8_t(b >> 6);
            h.constructed = (b & 0x20) != 0;
            h.indefinite = false;
            h.size = 2;
            h.number = b & 0x1F;
            h.length = p[1];
            return true;
        }
        return asn1_header_full(p, n, ber, h, fault);
    }

    // The header of an element known good (one the walk of a parse took),
    // read without a check
    SGCL_INLINE_HOT Asn1Header asn1_trusted_header(const uint8_t* p) noexcept {
        Asn1Header h;
        uint8_t b = p[0];
        h.cls = uint8_t(b >> 6);
        h.constructed = (b & 0x20) != 0;
        size_t at = 1;
        uint32_t number = b & 0x1F;
        if (number == 0x1F) {
            number = 0;
            uint8_t c;
            do {
                c = p[at++];
                number = number << 7 | (c & 0x7F);
            } while (c & 0x80);
        }
        uint8_t l = p[at++];
        size_t length = l;
        if (l & 0x80) {
            size_t k = l & 0x7F;
            length = 0;
            for (size_t i = 0; i < k; ++i) {
                length = length << 8 | p[at + i];
            }
            at += k;
        }
        h.number = number;
        h.size = uint8_t(at);
        h.length = length;
        return h;
    }

    // The bytes DER's header of a tag number and a content length takes
    SGCL_INLINE_HOT size_t asn1_header_size(uint32_t number, size_t length) noexcept {
        size_t s = 2;
        if (number >= 31) {
            for (uint32_t v = number; v != 0; v >>= 7) {
                ++s;
            }
        }
        if (length >= 0x80) {
            for (size_t v = length; v != 0; v >>= 8) {
                ++s;
            }
        }
        return s;
    }

    // DER's header written at out (asn1_header_size bytes); the first
    // byte's class and constructed bit from first (its low five bits are
    // the number's or 0x1F)
    SGCL_API uint8_t* asn1_put_header(uint8_t* out, uint8_t cls, bool constructed, uint32_t number, size_t length) noexcept;

    // An OBJECT IDENTIFIER's (or a RELATIVE-OID's) content: at least one
    // byte, every arc in its shortest form (no leading 0x80), the last byte
    // ending an arc; an arc of more than max_arc_bytes bytes refused (0:
    // any size, as 2.25.<a UUID> has 128 bits)
    SGCL_API bool asn1_oid_valid(const uint8_t* p, size_t n, unsigned max_arc_bytes = 0) noexcept;

    // An INTEGER's (or ENUMERATED's) content: at least one byte, the first
    // nine bits not all equal (X.690 §8.3.2, in BER as in DER)
    SGCL_INLINE_HOT bool asn1_integer_valid(const uint8_t* p, size_t n) noexcept {
        return n != 0 && !(n > 1 && ((p[0] == 0x00 && (p[1] & 0x80) == 0) || (p[0] == 0xFF && (p[1] & 0x80) != 0)));
    }

    // A BIT STRING's content: the count of unused bits first, 0 to 7, 0 for
    // no bits; in DER the unused bits zero
    SGCL_INLINE_HOT bool asn1_bit_string_valid(const uint8_t* p, size_t n, bool ber) noexcept {
        return n != 0 && p[0] <= 7 && (n > 1 || p[0] == 0) && (ber || n == 1 || (p[n - 1] & ((1u << p[0]) - 1)) == 0);
    }

    // The character sets of the restricted strings (X.680 §41): each byte
    // checked by a table, no branch a byte
    struct Asn1CharSets {
        // bit 0: PrintableString, bit 1: NumericString, bit 2: VisibleString,
        // bit 3: IA5String
        uint8_t table[256] = {};

        constexpr Asn1CharSets() noexcept {
            for (int c = 0; c < 0x80; ++c) {
                table[c] |= 8;
            }
            for (int c = 0x20; c < 0x7F; ++c) {
                table[c] |= 4;
            }
            for (int c = '0'; c <= '9'; ++c) {
                table[c] |= 2;
            }
            table[int(' ')] |= 2;
            for (int c = 'A'; c <= 'Z'; ++c) {
                table[c] |= 1;
            }
            for (int c = 'a'; c <= 'z'; ++c) {
                table[c] |= 1;
            }
            for (int c = '0'; c <= '9'; ++c) {
                table[c] |= 1;
            }
            for (char c : {' ', '\'', '(', ')', '+', ',', '-', '.', '/', ':', '=', '?'}) {
                table[uint8_t(c)] |= 1;
            }
        }
    };

    inline constexpr Asn1CharSets asn1_char_sets{};

    inline constexpr uint8_t Asn1Printable = 1;
    inline constexpr uint8_t Asn1Numeric = 2;
    inline constexpr uint8_t Asn1Visible = 4;
    inline constexpr uint8_t Asn1Ia5 = 8;

    // The first byte of p outside the set, or n when every one is in it:
    // the whole run ANDed (no branch a byte), then the place found only
    // when it failed
    SGCL_API size_t asn1_outside_set(const uint8_t* p, size_t n, uint8_t set) noexcept;

    // A time of UTCTime or GeneralizedTime: the seconds since 1970 of the
    // instant, the nanoseconds below them, and the offset of the zone the
    // text gives (in seconds east of UTC; has_offset false for Z and for
    // BER's local time, which is read as UTC)
    struct Asn1Time {
        int64_t seconds = 0;
        uint32_t nanoseconds = 0;
        int32_t offset = 0;
        bool has_offset = false;
    };

    SGCL_INLINE_HOT bool asn1_digit(uint8_t c) noexcept {
        return uint8_t(c - '0') < 10;
    }

    SGCL_INLINE_HOT int asn1_two(const uint8_t* p) noexcept {
        return (p[0] - '0') * 10 + (p[1] - '0');
    }

    // The days from 1970-01-01 to a date of the civil calendar
    SGCL_INLINE_HOT int64_t asn1_days_from_civil(int64_t year, int month, int day) noexcept {
        int64_t y = month <= 2 ? year - 1 : year;
        int64_t era = (y >= 0 ? y : y - 399) / 400;
        int64_t yoe = y - era * 400;
        int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
        int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + doe - 719468;
    }

    SGCL_INLINE_HOT bool asn1_date_valid(int64_t year, int month, int day) noexcept {
        static constexpr int days_in[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        return month >= 1 && month <= 12 && day >= 1 && day <= days_in[month - 1] + (month == 2 && leap ? 1 : 0);
    }

    // The time of a UTCTime (utc true) or a GeneralizedTime. DER (X.690
    // §11.7-11.8): YYMMDDHHMMSSZ and YYYYMMDDHHMMSS[.f]Z, a fraction with no
    // trailing zero. BER (X.680 §46-47) besides: UTCTime without its
    // seconds and with an offset (+hhmm, -hhmm); GeneralizedTime down to
    // the hour, a fraction of the last field given (hour, minute or second)
    // after '.' or ',', Z, an offset (+hh or +hhmm) or nothing (local time,
    // read as UTC). The years of a UTCTime are 1950 to 2049 (RFC 5280). No
    // second 60
    SGCL_API bool asn1_time(bool utc, const uint8_t* p, size_t n, bool ber, Asn1Time& out) noexcept;
}

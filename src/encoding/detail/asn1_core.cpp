//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/asn1_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/encoding/detail/asn1_core.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding::detail {
    const char* asn1_fault_text(Asn1Fault f) noexcept {
        switch (f) {
            case Asn1Fault::none: return "";
            case Asn1Fault::end: return "unexpected end of input";
            case Asn1Fault::long_tag: return "a tag number past 2^28";
            case Asn1Fault::tag_not_minimal: return "a tag number not in its shortest form";
            case Asn1Fault::length_reserved: return "the reserved length 0xFF";
            case Asn1Fault::length_too_long: return "a length of more than eight bytes";
            case Asn1Fault::length_not_minimal: return "a length not in its shortest form, which DER requires";
            case Asn1Fault::indefinite_in_der: return "an indefinite length, which DER does not allow";
            case Asn1Fault::indefinite_primitive: return "an indefinite length on a primitive element";
        }
        return "";
    }

    bool asn1_header_full(const uint8_t* p, size_t n, bool ber, Asn1Header& h, Asn1Fault& fault) noexcept {
        if (n < 2) {
            fault = Asn1Fault::end;
            return false;
        }
        uint8_t b = p[0];
        h.cls = uint8_t(b >> 6);
        h.constructed = (b & 0x20) != 0;
        size_t at = 1;
        uint32_t number = b & 0x1F;
        if (number == 0x1F) {
            // the high-tag-number form: base 128, the first byte not 0x80,
            // at most four bytes (28 bits), and a number of 31 or more
            number = 0;
            for (;;) {
                if (at >= n) {
                    fault = Asn1Fault::end;
                    return false;
                }
                if (at == 5) {
                    fault = Asn1Fault::long_tag;
                    return false;
                }
                uint8_t c = p[at++];
                if (at == 2 && c == 0x80) {
                    fault = Asn1Fault::tag_not_minimal;
                    return false;
                }
                number = number << 7 | (c & 0x7F);
                if ((c & 0x80) == 0) {
                    break;
                }
            }
            if (number < 31) {
                fault = Asn1Fault::tag_not_minimal;
                return false;
            }
        }
        if (at >= n) {
            fault = Asn1Fault::end;
            return false;
        }
        uint8_t l = p[at++];
        size_t length = l;
        bool indefinite = false;
        if (l == 0x80) {
            if (!ber) {
                fault = Asn1Fault::indefinite_in_der;
                return false;
            }
            if (!h.constructed) {
                fault = Asn1Fault::indefinite_primitive;
                return false;
            }
            indefinite = true;
            length = 0;
        } else if (l > 0x80) {
            if (l == 0xFF) {
                fault = Asn1Fault::length_reserved;
                return false;
            }
            size_t k = l & 0x7F;
            if (k > n - at) {
                fault = Asn1Fault::end;
                return false;
            }
            if (!ber && p[at] == 0) {
                fault = Asn1Fault::length_not_minimal;
                return false;
            }
            // leading zero bytes of BER's lengths skipped: AD and OpenLDAP
            // write four bytes always (0x84 00 00 00 05)
            size_t i = 0;
            while (i < k && p[at + i] == 0) {
                ++i;
            }
            if (k - i > 8) {
                fault = Asn1Fault::length_too_long;
                return false;
            }
            length = 0;
            for (; i < k; ++i) {
                length = length << 8 | p[at + i];
            }
            at += k;
            if (!ber && length < 0x80) {
                fault = Asn1Fault::length_not_minimal;
                return false;
            }
        }
        if (!indefinite && length > n - at) {
            fault = Asn1Fault::end;
            return false;
        }
        h.number = number;
        h.indefinite = indefinite;
        h.size = uint8_t(at);
        h.length = length;
        return true;
    }

    uint8_t* asn1_put_header(uint8_t* out, uint8_t cls, bool constructed, uint32_t number, size_t length) noexcept {
        uint8_t first = uint8_t(cls << 6 | (constructed ? 0x20 : 0));
        if (number < 31) {
            *out++ = uint8_t(first | number);
        } else {
            *out++ = uint8_t(first | 0x1F);
            int shift = 28;
            while (shift > 0 && (number >> shift) == 0) {
                shift -= 7;
            }
            for (; shift > 0; shift -= 7) {
                *out++ = uint8_t(0x80 | ((number >> shift) & 0x7F));
            }
            *out++ = uint8_t(number & 0x7F);
        }
        if (length < 0x80) {
            *out++ = uint8_t(length);
        } else {
            int k = 0;
            for (size_t v = length; v != 0; v >>= 8) {
                ++k;
            }
            *out++ = uint8_t(0x80 | k);
            for (int i = k - 1; i >= 0; --i) {
                *out++ = uint8_t(length >> (8 * i));
            }
        }
        return out;
    }

    bool asn1_oid_valid(const uint8_t* p, size_t n, unsigned max_arc_bytes) noexcept {
        if (n == 0 || (p[n - 1] & 0x80) != 0) {
            return false;
        }
        bool start = true;
        unsigned bytes = 0;
        for (size_t i = 0; i < n; ++i) {
            if (start && p[i] == 0x80) {
                return false;
            }
            ++bytes;
            if (max_arc_bytes && bytes > max_arc_bytes) {
                return false;
            }
            start = (p[i] & 0x80) == 0;
            if (start) {
                bytes = 0;
            }
        }
        return true;
    }

    size_t asn1_outside_set(const uint8_t* p, size_t n, uint8_t set) noexcept {
        uint8_t all = set;
        for (size_t i = 0; i < n; ++i) {
            all &= asn1_char_sets.table[p[i]];
        }
        if (all) {
            return n;
        }
        for (size_t i = 0; i < n; ++i) {
            if (!(asn1_char_sets.table[p[i]] & set)) {
                return i;
            }
        }
        return n;
    }

    bool asn1_time(bool utc, const uint8_t* p, size_t n, bool ber, Asn1Time& out) noexcept {
        size_t at = 0;
        auto digits = [&](size_t k) {
            if (n - at < k) {
                return false;
            }
            for (size_t i = 0; i < k; ++i) {
                if (!asn1_digit(p[at + i])) {
                    return false;
                }
            }
            return true;
        };
        int64_t year;
        if (utc) {
            if (!digits(2)) {
                return false;
            }
            year = asn1_two(p);
            year += year < 50 ? 2000 : 1900;
            at = 2;
        } else {
            if (!digits(4)) {
                return false;
            }
            year = asn1_two(p) * 100 + asn1_two(p + 2);
            at = 4;
        }
        if (!digits(6)) {
            return false;
        }
        int month = asn1_two(p + at), day = asn1_two(p + at + 2), hour = asn1_two(p + at + 4);
        at += 6;
        int minute = 0, second = 0;
        int last = 0;   // the field a fraction belongs to: 0 hour, 1 minute, 2 second
        bool has_minute = digits(2);
        if (has_minute) {
            minute = asn1_two(p + at);
            at += 2;
            last = 1;
            if (digits(2)) {
                second = asn1_two(p + at);
                at += 2;
                last = 2;
            }
        }
        if (utc && !has_minute) {
            return false;
        }
        if (!ber && last != 2) {
            return false;
        }
        // the fraction, GeneralizedTime's alone
        uint64_t fraction = 0;   // in units of 10^-18 of the last field
        if (!utc && at < n && (p[at] == '.' || (ber && p[at] == ','))) {
            if (!ber && last != 2) {
                return false;
            }
            ++at;
            size_t first = at;
            uint64_t scale = 100000000000000000ull;
            while (at < n && asn1_digit(p[at])) {
                if (scale) {
                    fraction += uint64_t(p[at] - '0') * scale;
                    scale /= 10;
                }
                ++at;
            }
            if (at == first || (!ber && p[at - 1] == '0')) {
                return false;   // no digit, or DER's trailing zero
            }
        }
        // the zone
        int32_t offset = 0;
        bool has_offset = false;
        if (at < n && p[at] == 'Z') {
            ++at;
        } else if (ber && at < n && (p[at] == '+' || p[at] == '-')) {
            int sign = p[at] == '-' ? -1 : 1;
            ++at;
            if (!digits(2)) {
                return false;
            }
            int oh = asn1_two(p + at);
            at += 2;
            int om = 0;
            if (digits(2)) {
                om = asn1_two(p + at);
                at += 2;
            } else if (utc) {
                return false;   // UTCTime's offset is hhmm
            }
            if (oh > 23 || om > 59) {
                return false;
            }
            offset = sign * (oh * 3600 + om * 60);
            has_offset = true;
        } else if (!ber || utc) {
            return false;   // DER ends in Z; a UTCTime always has a zone
        }
        if (at != n) {
            return false;
        }
        if (!asn1_date_valid(year, month, day) || hour > 23 || minute > 59 || second > 59) {
            return false;
        }
        int64_t seconds = asn1_days_from_civil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
        // the fraction of the last field, in nanoseconds: 10^-18 units of
        // an hour, a minute or a second
        uint64_t unit = last == 0 ? 3600 : last == 1 ? 60 : 1;
        unsigned __int128 ns = (unsigned __int128)fraction * unit / 1000000000ull;
        seconds += int64_t(ns / 1000000000ull);
        out.seconds = seconds - offset;
        out.nanoseconds = uint32_t(ns % 1000000000ull);
        out.offset = offset;
        out.has_offset = has_offset;
        return true;
    }
}

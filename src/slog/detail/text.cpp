//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/detail/text.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/txt/properties.h>
#include <src/core/detail/text_simd.h>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace sgcl::inline v1::slog::detail {
    SGCL_NOINLINE void Buf::_grow(size_t need) noexcept {
        size_t cap = _cap ? _cap * 2 : 256;
        while (cap < need) {
            cap *= 2;
        }
        char* p = static_cast<char*>(std::realloc(_p, cap));
        if (!p) [[unlikely]] {
            sgcl::detail::os::memory_refused("a log line", cap);
        }
        _p = p;
        _cap = cap;
    }
}

namespace sgcl::inline v1::slog::detail {
    namespace {
        namespace ts = sgcl::detail::text_simd;

        // The scans of the handlers' texts, sixteen bytes a step: the first
        // byte QuoteKinds does not pass (a control, a space, '=', '"', 0x80
        // and above), the end of a run text_escaped copies as it is (a
        // control, '"', '\\', DEL and above), and of one json_escaped
        // copies (a control, '"', '\\', 0x80 and above)
        SGCL_ALWAYS_INLINE const char* quoting_stop(const char* p, const char* end) noexcept {
#if defined(SGCL_TEXT_SIMD)
            auto vector = [](ts::Bytes16 v) { return v.below(0x21) | v.eq('=') | v.eq('"') | v.high(); };
#else
            auto vector = nullptr;
#endif
            return ts::find_if(p, end, vector, [](uint8_t b) { return QuoteKinds.v[b] != 0; });
        }

        SGCL_ALWAYS_INLINE const char* text_plain_end(const char* p, const char* end) noexcept {
#if defined(SGCL_TEXT_SIMD)
            auto vector = [](ts::Bytes16 v) { return v.below(0x20) | v.at_least(0x7F) | v.eq('"') | v.eq('\\'); };
#else
            auto vector = nullptr;
#endif
            return ts::find_if(p, end, vector, [](uint8_t b) { return b < 0x20 || b >= 0x7F || b == '"' || b == '\\'; });
        }

        SGCL_ALWAYS_INLINE const char* json_plain_end(const char* p, const char* end) noexcept {
#if defined(SGCL_TEXT_SIMD)
            auto vector = [](ts::Bytes16 v) { return v.below(0x20) | v.high() | v.eq('"') | v.eq('\\'); };
#else
            auto vector = nullptr;
#endif
            return ts::find_if(p, end, vector, [](uint8_t b) { return b < 0x20 || b >= 0x80 || b == '"' || b == '\\'; });
        }
    }

    namespace {
        // The forms of the three below for a text under sixteen bytes (keys, short
        // values: most of a record), one byte at a time: the block scans cost
        // text_info3 4 % over them
        SGCL_ALWAYS_INLINE bool text_needs_quoting_short(const char* s, size_t n) noexcept {
            if (n == 0) {
                return true;
            }
            const std::string_view text(s, n);
            for (size_t i = 0; i < n;) {
                uint8_t k = QuoteKinds.v[(unsigned char)s[i]];
                if (k == 0) [[likely]] {
                    ++i;
                    continue;
                }
                if (k == 1) {
                    return true;
                }
                auto [c, w] = utf8::decode(text, i);
                if (c == utf8::replacement || unicode::is_space(c) || !txt::is_printable(c)) {
                    return true;
                }
                i += w;
            }
            return false;
        }

        SGCL_ALWAYS_INLINE void text_escaped_short(Buf& b, const char* s, size_t n) noexcept {
            const std::string_view text(s, n);
            for (size_t i = 0; i < n;) {
                unsigned char u = (unsigned char)s[i];
                if (u < 0x80) {
                    size_t j = i;
                    while (j < n && (unsigned char)s[j] >= 0x20 && (unsigned char)s[j] < 0x7f && s[j] != '"' && s[j] != '\\') {
                        ++j;
                    }
                    if (j != i) {
                        b.put(s + i, j - i);
                        i = j;
                        continue;
                    }
                    char* o = b.reserve(4);
                    switch (u) {
                        case '"': o[0] = '\\'; o[1] = '"'; b.commit(2); break;
                        case '\\': o[0] = '\\'; o[1] = '\\'; b.commit(2); break;
                        case '\a': o[0] = '\\'; o[1] = 'a'; b.commit(2); break;
                        case '\b': o[0] = '\\'; o[1] = 'b'; b.commit(2); break;
                        case '\f': o[0] = '\\'; o[1] = 'f'; b.commit(2); break;
                        case '\n': o[0] = '\\'; o[1] = 'n'; b.commit(2); break;
                        case '\r': o[0] = '\\'; o[1] = 'r'; b.commit(2); break;
                        case '\t': o[0] = '\\'; o[1] = 't'; b.commit(2); break;
                        case '\v': o[0] = '\\'; o[1] = 'v'; b.commit(2); break;
                        default:
                            o[0] = '\\';
                            o[1] = 'x';
                            o[2] = LowerHex[u >> 4];
                            o[3] = LowerHex[u & 15];
                            b.commit(4);
                    }
                    ++i;
                    continue;
                }
                auto [c, w] = utf8::decode(text, i);
                if (c == utf8::replacement && w == 1) {
                    char* o = b.reserve(4);
                    o[0] = '\\';
                    o[1] = 'x';
                    o[2] = LowerHex[u >> 4];
                    o[3] = LowerHex[u & 15];
                    b.commit(4);
                    i += 1;
                    continue;
                }
                if (txt::is_printable(c)) {
                    b.put(s + i, w);
                } else if (c < 0x10000) {
                    char* o = b.reserve(6);
                    o[0] = '\\';
                    o[1] = 'u';
                    for (int k = 0; k < 4; ++k) {
                        o[2 + k] = LowerHex[(c >> (12 - 4 * k)) & 15];
                    }
                    b.commit(6);
                } else {
                    char* o = b.reserve(10);
                    o[0] = '\\';
                    o[1] = 'U';
                    for (int k = 0; k < 8; ++k) {
                        o[2 + k] = LowerHex[(c >> (28 - 4 * k)) & 15];
                    }
                    b.commit(10);
                }
                i += w;
            }
        }

        SGCL_ALWAYS_INLINE void json_escaped_short(Buf& b, const char* s, size_t n, bool marshal) noexcept {
            const std::string_view text(s, n);
            size_t i = 0;
            size_t start = 0;
            while (i < n) {
                unsigned char u = (unsigned char)s[i];
                if (u >= 0x20 && u != '"' && u != '\\' && u < 0x80) {
                    ++i;
                    continue;
                }
                if (u >= 0x80) {
                    auto [c, w] = utf8::decode(text, i);
                    if (c == utf8::replacement && w == 1) {
                        b.put(s + start, i - start);
                        b.put("\xEF\xBF\xBD", 3);
                        i += 1;
                        start = i;
                        continue;
                    }
                    if (c == 0x2028 || c == 0x2029) {
                        b.put(s + start, i - start);
                        b.put(c == 0x2028 ? "\\u2028" : "\\u2029", 6);
                        i += w;
                        start = i;
                        continue;
                    }
                    i += w;
                    continue;
                }
                b.put(s + start, i - start);
                char* o = b.reserve(6);
                switch (u) {
                    case '"': o[0] = '\\'; o[1] = '"'; b.commit(2); break;
                    case '\\': o[0] = '\\'; o[1] = '\\'; b.commit(2); break;
                    case '\n': o[0] = '\\'; o[1] = 'n'; b.commit(2); break;
                    case '\r': o[0] = '\\'; o[1] = 'r'; b.commit(2); break;
                    case '\t': o[0] = '\\'; o[1] = 't'; b.commit(2); break;
                    default:
                        if (marshal && (u == '\b' || u == '\f')) {
                            o[0] = '\\';
                            o[1] = u == '\b' ? 'b' : 'f';
                            b.commit(2);
                        } else {
                            o[0] = '\\';
                            o[1] = 'u';
                            o[2] = '0';
                            o[3] = '0';
                            o[4] = LowerHex[u >> 4];
                            o[5] = LowerHex[u & 15];
                            b.commit(6);
                        }
                }
                ++i;
                start = i;
            }
            b.put(s + start, i - start);
        }

    }

    bool text_needs_quoting(const char* s, size_t n) noexcept {
        if (n < 16) {
            return text_needs_quoting_short(s, n);
        }
        if (n == 0) {
            return true;
        }
        const std::string_view text(s, n);
        for (size_t i = 0; i < n;) {
            i = size_t(quoting_stop(s + i, s + n) - s);
            if (i == n) {
                break;
            }
            uint8_t k = QuoteKinds.v[(unsigned char)s[i]];
            if (k == 1) {
                return true;
            }
            auto [c, w] = utf8::decode(text, i);
            if (c == utf8::replacement || unicode::is_space(c) || !txt::is_printable(c)) {
                return true;
            }
            i += w;
        }
        return false;
    }

    void text_escaped(Buf& b, const char* s, size_t n) noexcept {
        if (n < 16) {
            return text_escaped_short(b, s, n);
        }
        const std::string_view text(s, n);
        for (size_t i = 0; i < n;) {
            unsigned char u = (unsigned char)s[i];
            if (u < 0x80) {
                size_t j = size_t(text_plain_end(s + i, s + n) - s);
                if (j != i) {
                    b.put(s + i, j - i);
                    i = j;
                    continue;
                }
                char* o = b.reserve(4);
                switch (u) {
                    case '"': o[0] = '\\'; o[1] = '"'; b.commit(2); break;
                    case '\\': o[0] = '\\'; o[1] = '\\'; b.commit(2); break;
                    case '\a': o[0] = '\\'; o[1] = 'a'; b.commit(2); break;
                    case '\b': o[0] = '\\'; o[1] = 'b'; b.commit(2); break;
                    case '\f': o[0] = '\\'; o[1] = 'f'; b.commit(2); break;
                    case '\n': o[0] = '\\'; o[1] = 'n'; b.commit(2); break;
                    case '\r': o[0] = '\\'; o[1] = 'r'; b.commit(2); break;
                    case '\t': o[0] = '\\'; o[1] = 't'; b.commit(2); break;
                    case '\v': o[0] = '\\'; o[1] = 'v'; b.commit(2); break;
                    default:
                        o[0] = '\\';
                        o[1] = 'x';
                        o[2] = LowerHex[u >> 4];
                        o[3] = LowerHex[u & 15];
                        b.commit(4);
                }
                ++i;
                continue;
            }
            auto [c, w] = utf8::decode(text, i);
            if (c == utf8::replacement && w == 1) {
                char* o = b.reserve(4);
                o[0] = '\\';
                o[1] = 'x';
                o[2] = LowerHex[u >> 4];
                o[3] = LowerHex[u & 15];
                b.commit(4);
                i += 1;
                continue;
            }
            if (txt::is_printable(c)) {
                b.put(s + i, w);
            } else if (c < 0x10000) {
                char* o = b.reserve(6);
                o[0] = '\\';
                o[1] = 'u';
                for (int k = 0; k < 4; ++k) {
                    o[2 + k] = LowerHex[(c >> (12 - 4 * k)) & 15];
                }
                b.commit(6);
            } else {
                char* o = b.reserve(10);
                o[0] = '\\';
                o[1] = 'U';
                for (int k = 0; k < 8; ++k) {
                    o[2 + k] = LowerHex[(c >> (28 - 4 * k)) & 15];
                }
                b.commit(10);
            }
            i += w;
        }
    }

    void json_escaped(Buf& b, const char* s, size_t n, bool marshal) noexcept {
        if (n < 16) {
            return json_escaped_short(b, s, n, marshal);
        }
        const std::string_view text(s, n);
        size_t i = 0;
        size_t start = 0;
        while (i < n) {
            i = size_t(json_plain_end(s + i, s + n) - s);
            if (i == n) {
                break;
            }
            unsigned char u = (unsigned char)s[i];
            if (u >= 0x80) {
                auto [c, w] = utf8::decode(text, i);
                if (c == utf8::replacement && w == 1) {
                    b.put(s + start, i - start);
                    b.put("\xEF\xBF\xBD", 3);
                    i += 1;
                    start = i;
                    continue;
                }
                if (c == 0x2028 || c == 0x2029) {
                    b.put(s + start, i - start);
                    b.put(c == 0x2028 ? "\\u2028" : "\\u2029", 6);
                    i += w;
                    start = i;
                    continue;
                }
                i += w;
                continue;
            }
            b.put(s + start, i - start);
            char* o = b.reserve(6);
            switch (u) {
                case '"': o[0] = '\\'; o[1] = '"'; b.commit(2); break;
                case '\\': o[0] = '\\'; o[1] = '\\'; b.commit(2); break;
                case '\n': o[0] = '\\'; o[1] = 'n'; b.commit(2); break;
                case '\r': o[0] = '\\'; o[1] = 'r'; b.commit(2); break;
                case '\t': o[0] = '\\'; o[1] = 't'; b.commit(2); break;
                default:
                    if (marshal && (u == '\b' || u == '\f')) {
                        o[0] = '\\';
                        o[1] = u == '\b' ? 'b' : 'f';
                        b.commit(2);
                    } else {
                        o[0] = '\\';
                        o[1] = 'u';
                        o[2] = '0';
                        o[3] = '0';
                        o[4] = LowerHex[u >> 4];
                        o[5] = LowerHex[u & 15];
                        b.commit(6);
                    }
            }
            ++i;
            start = i;
        }
        b.put(s + start, i - start);
    }

    void put_uint(Buf& b, uint64_t v) noexcept {
        char* o = b.reserve(20);
        char digits[20];
        int k = 0;
        do {
            digits[k++] = char('0' + v % 10);
            v /= 10;
        } while (v);
        for (int i = 0; i < k; ++i) {
            o[i] = digits[k - 1 - i];
        }
        b.commit(size_t(k));
    }

    Digits shortest_digits(double x) noexcept {
        Digits r;
        char buf[40];
        auto res = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::scientific);
        const char* q = buf;
        for (; q != res.ptr && *q != 'e'; ++q) {
            if (*q != '.') {
                r.d[r.count++] = *q;
            }
        }
        int e10 = 0;
        if (q != res.ptr) {
            ++q;
            bool minus = *q == '-';
            if (*q == '-' || *q == '+') {
                ++q;
            }
            for (; q != res.ptr; ++q) {
                e10 = e10 * 10 + (*q - '0');
            }
            if (minus) {
                e10 = -e10;
            }
        }
        while (r.count > 1 && r.d[r.count - 1] == '0') {
            --r.count;
        }
        r.point = e10 + 1;
        return r;
    }

    char* put_exponent_form(char* o, const Digits& g, bool pad_exponent) noexcept {
        *o++ = g.d[0];
        if (g.count > 1) {
            *o++ = '.';
            sgcl::detail::copy_bytes(o, g.d + 1, size_t(g.count - 1));
            o += g.count - 1;
        }
        int e = g.point - 1;
        *o++ = 'e';
        *o++ = e < 0 ? '-' : '+';
        unsigned a = unsigned(e < 0 ? -e : e);
        if (a >= 100) {
            *o++ = char('0' + a / 100);
            *o++ = char('0' + a / 10 % 10);
            *o++ = char('0' + a % 10);
        } else if (a >= 10 || pad_exponent) {
            *o++ = char('0' + a / 10);
            *o++ = char('0' + a % 10);
        } else {
            *o++ = char('0' + a);
        }
        return o;
    }

    char* put_fixed_form(char* o, const Digits& g) noexcept {
        if (g.point <= 0) {
            *o++ = '0';
            *o++ = '.';
            for (int z = 0; z < -g.point; ++z) {
                *o++ = '0';
            }
            sgcl::detail::copy_bytes(o, g.d, size_t(g.count));
            return o + g.count;
        }
        if (g.point >= g.count) {
            sgcl::detail::copy_bytes(o, g.d, size_t(g.count));
            o += g.count;
            for (int z = g.count; z < g.point; ++z) {
                *o++ = '0';
            }
            return o;
        }
        sgcl::detail::copy_bytes(o, g.d, size_t(g.point));
        o += g.point;
        *o++ = '.';
        sgcl::detail::copy_bytes(o, g.d + g.point, size_t(g.count - g.point));
        return o + (g.count - g.point);
    }

    size_t float_text(char* out, double x) noexcept {
        char* o = out;
        if (std::isnan(x)) {
            std::memcpy(o, "NaN", 3);
            return 3;
        }
        if (std::isinf(x)) {
            std::memcpy(o, x < 0 ? "-Inf" : "+Inf", 4);
            return 4;
        }
        if (std::signbit(x)) {
            *o++ = '-';
            x = -x;
        }
        if (x == 0) {
            *o++ = '0';
            return size_t(o - out);
        }
        Digits g = shortest_digits(x);
        int e = g.point - 1;
        if (e < -4 || e >= 6) {
            o = put_exponent_form(o, g, true);
        } else {
            o = put_fixed_form(o, g);
        }
        return size_t(o - out);
    }

    size_t float_json(char* out, double x) noexcept {
        char* o = out;
        if (std::signbit(x)) {
            *o++ = '-';
            x = -x;
        }
        if (x == 0) {
            *o++ = '0';
            return size_t(o - out);
        }
        Digits g = shortest_digits(x);
        if (x < 1e-6 || x >= 1e21) {
            o = put_exponent_form(o, g, false);
        } else {
            o = put_fixed_form(o, g);
        }
        return size_t(o - out);
    }

    char* put_decimal(char* o, uint64_t u, int digits) noexcept {
        uint64_t scale = 1;
        for (int i = 0; i < digits; ++i) {
            scale *= 10;
        }
        uint64_t whole = u / scale;
        uint64_t fraction = u % scale;
        char buf[20];
        int k = 0;
        do {
            buf[k++] = char('0' + whole % 10);
            whole /= 10;
        } while (whole);
        while (k) {
            *o++ = buf[--k];
        }
        if (fraction) {
            while (fraction % 10 == 0) {
                fraction /= 10;
                --digits;
            }
            *o++ = '.';
            for (int i = digits - 1; i >= 0; --i) {
                o[i] = char('0' + fraction % 10);
                fraction /= 10;
            }
            o += digits;
        }
        return o;
    }

    size_t duration_text(char* out, int64_t ns) noexcept {
        char* o = out;
        if (ns == 0) {
            o[0] = '0';
            o[1] = 's';
            return 2;
        }
        if (ns < 0) {
            *o++ = '-';
        }
        uint64_t u = ns < 0 ? uint64_t(0) - uint64_t(ns) : uint64_t(ns);
        if (u < 1000) {
            o = put_decimal(o, u, 0);
            *o++ = 'n';
        } else if (u < 1000000) {
            o = put_decimal(o, u, 3);
            *o++ = '\xC2';
            *o++ = '\xB5';
        } else if (u < 1000000000) {
            o = put_decimal(o, u, 6);
            *o++ = 'm';
        } else {
            uint64_t seconds = u / 1000000000;
            uint64_t hours = seconds / 3600;
            uint64_t minutes = seconds / 60 % 60;
            if (hours) {
                o = put_decimal(o, hours, 0);
                *o++ = 'h';
            }
            if (hours || minutes) {
                o = put_decimal(o, minutes, 0);
                *o++ = 'm';
            }
            o = put_decimal(o, (seconds % 60) * 1000000000 + u % 1000000000, 9);
        }
        *o++ = 's';
        return size_t(o - out);
    }

    void put_digits(char* o, uint64_t v, int width) noexcept {
        for (int i = width - 1; i >= 0; --i) {
            o[i] = char('0' + v % 10);
            v /= 10;
        }
    }

    void civil_of(int64_t days, int& year, unsigned& month, unsigned& day) noexcept {
        days += 719468;
        const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
        const unsigned doe = unsigned(days - era * 146097);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        day = doy - (153 * mp + 2) / 5 + 1;
        month = mp < 10 ? mp + 3 : mp - 9;
        year = int(int64_t(yoe) + era * 400 + (month <= 2));
    }

    void put_wall(char* o, int64_t ns, int32_t offset) noexcept {
        int64_t s = floor_div(ns, 1000000000) + offset;
        int64_t days = floor_div(s, 86400);
        int64_t sod = s - days * 86400;
        int year;
        unsigned month, day;
        civil_of(days, year, month, day);
        put_digits(o, uint64_t(year), 4);
        o[4] = '-';
        put_digits(o + 5, month, 2);
        o[7] = '-';
        put_digits(o + 8, day, 2);
        o[10] = 'T';
        put_digits(o + 11, uint64_t(sod / 3600), 2);
        o[13] = ':';
        put_digits(o + 14, uint64_t(sod / 60 % 60), 2);
        o[16] = ':';
        put_digits(o + 17, uint64_t(sod % 60), 2);
    }

    char* put_offset(char* o, int32_t offset) noexcept {
        if (offset == 0) {
            *o++ = 'Z';
            return o;
        }
        *o++ = offset < 0 ? '-' : '+';
        int32_t a = offset < 0 ? -offset : offset;
        put_digits(o, uint64_t(a / 3600), 2);
        o[2] = ':';
        put_digits(o + 3, uint64_t(a / 60 % 60), 2);
        return o + 5;
    }

    size_t time_text(char* out, int64_t ns, int32_t offset) noexcept {
        put_wall(out, ns, offset);
        char* o = out + 19;
        int64_t fraction = ns - floor_div(ns, 1000000000) * 1000000000;
        *o++ = '.';
        put_digits(o, uint64_t(fraction / 1000000), 3);
        o += 3;
        o = put_offset(o, offset);
        return size_t(o - out);
    }

    size_t time_json(char* out, int64_t ns, int32_t offset) noexcept {
        put_wall(out, ns, offset);
        char* o = out + 19;
        int64_t fraction = ns - floor_div(ns, 1000000000) * 1000000000;
        if (fraction) {
            int digits = 9;
            while (fraction % 10 == 0) {
                fraction /= 10;
                --digits;
            }
            *o++ = '.';
            put_digits(o, uint64_t(fraction), digits);
            o += digits;
        }
        o = put_offset(o, offset);
        return size_t(o - out);
    }
}

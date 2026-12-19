//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

// The pieces of a line of slog: a growing buffer of plain memory and the
// texts of the values, each as Go's log/slog writes it, byte for byte (the
// oracle is tools/slog_oracle.go): the quoting of the text handler
// (strconv.Quote), the escaping of the JSON handler and of a value
// json.Marshal writes, the numbers of %v and of JSON, a duration, a time.
namespace sgcl::inline v1::slog::detail {
    // Bytes grown by doubling, in plain memory: the line a record is
    // assembled in, the attributes a logger renders once. Never holds a
    // tracked word, so it may lie in a thread_local (DESIGN 283, the
    // auditor's condition 2).
    class Buf {
    public:
        Buf() noexcept = default;
        Buf(const Buf&) = delete;
        Buf& operator=(const Buf&) = delete;

        SGCL_INLINE_HOT ~Buf() {
            std::free(_p);
        }

        SGCL_INLINE_HOT char* data() noexcept {
            return _p;
        }

        SGCL_INLINE_HOT const char* data() const noexcept {
            return _p;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _cap;
        }

        SGCL_INLINE_HOT std::string_view view() const noexcept {
            return std::string_view(_p, _n);
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _n = 0;
        }

        // The room of a record past `keep` bytes given back, after the
        // record (DESIGN 561 (2)): a thread that once logged a value of
        // megabytes does not hold them in its buffers for the rest of its
        // life; the next record grows a new one. One compare a record
        SGCL_INLINE_HOT void release_above(size_t keep) noexcept {
            if (_cap > keep) [[unlikely]] {
                std::free(_p);
                _p = nullptr;
                _n = 0;
                _cap = 0;
            }
        }

        // Back to the first n bytes (a group that came out empty)
        SGCL_INLINE_HOT void resize_down(size_t n) noexcept {
            _n = n;
        }

        // Room for k more bytes, at the end: the caller writes there and
        // then says how many it wrote (commit). The members that grow
        // cannot throw: a failed realloc ends the program (os::memory_refused)
        SGCL_INLINE_HOT char* reserve(size_t k) noexcept {
            if (_cap - _n < k) [[unlikely]] {
                _grow(_n + k);
            }
            return _p + _n;
        }

        SGCL_INLINE_HOT void commit(size_t k) noexcept {
            _n += k;
        }

        SGCL_INLINE_HOT void put(char c) noexcept {
            if (_n == _cap) [[unlikely]] {
                _grow(_n + 1);
            }
            _p[_n++] = c;
        }

        SGCL_INLINE_HOT void put(const char* s, size_t k) noexcept {
            if (_cap - _n < k) [[unlikely]] {
                _grow(_n + k);
            }
            if (k) {
                sgcl::detail::copy_bytes(_p + _n, s, k);
            }
            _n += k;
        }

        SGCL_INLINE_HOT void put(std::string_view s) noexcept {
            put(s.data(), s.size());
        }

        SGCL_INLINE_HOT char back() const noexcept {
            return _p[_n - 1];
        }

    private:
        SGCL_API SGCL_NOINLINE void _grow(size_t need) noexcept;

        char* _p = nullptr;
        size_t _n = 0;
        size_t _cap = 0;
    };

    inline constexpr char LowerHex[] = "0123456789abcdef";

    // A byte of text as the quoting of the text handler sees it: 0 needs
    // no quoting, 1 needs it (a space, '=', '"', a control), 2 is the
    // start of a sequence of more bytes, which is decoded. The backslash
    // and DEL alone are safe (slog asks JSON's set of safe bytes, which
    // has both): each is escaped only once a text is quoted for another
    // reason, as slog does
    struct QuoteTable {
        uint8_t v[256];

        constexpr QuoteTable() noexcept : v() {
            for (int c = 0; c < 256; ++c) {
                uint8_t k = 0;
                if (c >= 0x80) {
                    k = 2;
                } else if (c < 0x20 || c == ' ' || c == '=' || c == '"') {
                    k = 1;
                }
                v[c] = k;
            }
        }
    };

    inline constexpr QuoteTable QuoteKinds{};

    // Whether the text handler writes s in quotes: empty, or a byte or a
    // code point above that is not safe as it is — an ASCII control, a
    // space, '=', '"', an invalid sequence of UTF-8 (and the replacement
    // character itself), a white space of Unicode, a code point Go's
    // unicode.IsPrint refuses
    SGCL_API bool text_needs_quoting(const char* s, size_t n) noexcept;

    // The inside of Go's strconv.Quote: '"' and '\\' escaped, a printable
    // code point as it is, \a \b \f \n \r \t \v, an ASCII control and DEL
    // as \xHH, a byte of invalid UTF-8 as \xHH, any other code point as
    // \uHHHH or \UHHHHHHHH
    SGCL_API void text_escaped(Buf& b, const char* s, size_t n) noexcept;

    // A text as the text handler writes it: as it is, or in quotes
    SGCL_INLINE_HOT void text_string(Buf& b, const char* s, size_t n) noexcept {
        if (!text_needs_quoting(s, n)) {
            b.put(s, n);
            return;
        }
        b.put('"');
        text_escaped(b, s, n);
        b.put('"');
    }

    // The inside of a JSON string. slog's own escaping for the strings of
    // its attributes (short: \" \\ \n \r \t; every other control \u00hh),
    // json.Marshal's for a string inside a value it writes (`marshal`:
    // \b and \f short as well). Both write an invalid byte of UTF-8 as
    // the replacement character, U+2028 and U+2029 as escapes, DEL and
    // everything else as it is, and neither escapes <, > or &
    SGCL_API void json_escaped(Buf& b, const char* s, size_t n, bool marshal = false) noexcept;

    SGCL_INLINE_HOT void json_string(Buf& b, const char* s, size_t n, bool marshal = false) noexcept {
        b.put('"');
        json_escaped(b, s, n, marshal);
        b.put('"');
    }

    SGCL_API void put_uint(Buf& b, uint64_t v) noexcept;

    SGCL_INLINE_HOT void put_int(Buf& b, int64_t v) noexcept {
        if (v < 0) {
            b.put('-');
            put_uint(b, uint64_t(0) - uint64_t(v));
        } else {
            put_uint(b, uint64_t(v));
        }
    }

    // The shortest digits that read back as x (x finite, above zero) and
    // the decimal exponent of the first: x = 0.d1d2... * 10^point
    struct Digits {
        char d[20];
        int count = 0;
        int point = 0;
    };

    SGCL_API Digits shortest_digits(double x) noexcept;

    // %e of the shortest digits: d.ddde+XX, the exponent of two digits at least
    SGCL_API char* put_exponent_form(char* o, const Digits& g, bool pad_exponent) noexcept;

    // %f of the shortest digits, no more places than they need
    SGCL_API char* put_fixed_form(char* o, const Digits& g) noexcept;

    // The most bytes a number of the two forms below takes: a sign, 17
    // digits, a point and an exponent, or the 308 zeros of 1.8e308 fixed
    inline constexpr size_t FloatTextSize = 330;

    // x as Go's %v writes a float64 (strconv 'g', shortest): the exponent
    // form below 1e-4 and from 1e+06 up (1e+06, 1.234567e+06), fixed
    // between; NaN, +Inf, -Inf, -0
    SGCL_API size_t float_text(char* out, double x) noexcept;

    // x as json.Marshal writes a float64 (x finite): fixed from 1e-6 to
    // below 1e21, the exponent form outside it with the exponent's
    // leading zero dropped (1e-7, 1e+21)
    SGCL_API size_t float_json(char* out, double x) noexcept;

    // The integer u / 10^digits and its fraction of `digits` places, the
    // trailing zeros of the fraction dropped (and the point, when nothing
    // is left of it)
    SGCL_API char* put_decimal(char* o, uint64_t u, int digits) noexcept;

    inline constexpr size_t DurationTextSize = 32;

    // A duration as Go's Duration.String writes it: "0s", "1ns", "1.5µs",
    // "1.5ms", "1.5s", "1h30m0s"
    SGCL_API size_t duration_text(char* out, int64_t ns) noexcept;

    SGCL_API void put_digits(char* o, uint64_t v, int width) noexcept;

    // The civil date of a day counted from 1970-01-01 (the proleptic
    // Gregorian calendar, by eras of 400 years)
    SGCL_API void civil_of(int64_t days, int& year, unsigned& month, unsigned& day) noexcept;

    SGCL_INLINE_HOT int64_t floor_div(int64_t a, int64_t b) noexcept {
        int64_t q = a / b;
        return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
    }

    // "2026-09-28T14:05:01" of the wall clock at `offset` seconds east of
    // UTC: 19 bytes. A datetime of the library lies between 1677 and 2262,
    // so the year has four digits
    SGCL_API void put_wall(char* o, int64_t ns, int32_t offset) noexcept;

    // "Z", or "+02:00"
    SGCL_API char* put_offset(char* o, int32_t offset) noexcept;

    inline constexpr size_t TimeTextSize = 40;

    // The time of the text handler: RFC 3339 with exactly three places
    // of the second, truncated ("2026-09-28T14:05:01.123+02:00")
    SGCL_API size_t time_text(char* out, int64_t ns, int32_t offset) noexcept;

    // The time of the JSON handler: RFC 3339 with the nanoseconds, the
    // trailing zeros dropped (Go's RFC3339Nano)
    SGCL_API size_t time_json(char* out, int64_t ns, int32_t offset) noexcept;
}

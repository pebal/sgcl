//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // The searches of the text formats: the first byte that ends the plain
    // part of a JSON string, a CSV field or the text, an attribute's value
    // or a comment of XML. A search loop with an early exit, which the
    // compiler does not vectorise by itself: sixteen bytes a step through
    // the shared kernels of src/core/detail/text_simd.h (NEON on arm64,
    // SSE2 on x86-64), a byte loop elsewhere. Each returns the first such
    // byte, or end. The word helpers below are the eight-byte steps of
    // the scans that stay in headers (the digits of a number).

    // load_word: core/detail/json_number.h

    inline constexpr uint64_t Ones = 0x0101010101010101ull;
    inline constexpr uint64_t Highs = 0x8080808080808080ull;

    // The high bit of each byte of w that is zero. Exact for the lowest
    // such byte; a byte above it may be flagged by the borrow, which the
    // searches never look at (they take the lowest bit)
    SGCL_INLINE_HOT constexpr uint64_t zero_bytes(uint64_t w) noexcept {
        return (w - Ones) & ~w & Highs;
    }

    // The high bit of each byte of w under n (n <= 128), with the same
    // exactness at the lowest one
    SGCL_INLINE_HOT constexpr uint64_t bytes_below(uint64_t w, uint8_t n) noexcept {
        return (w - Ones * n) & ~w & Highs;
    }

    SGCL_INLINE_HOT constexpr uint64_t bytes_equal(uint64_t w, char c) noexcept {
        return zero_bytes(w ^ (Ones * uint8_t(c)));
    }

    SGCL_INLINE_HOT const char* first_flagged(const char* p, uint64_t mask) noexcept {
        return p + (std::countr_zero(mask) >> 3);
    }

    // The plain part of a JSON string: the first byte that is '"', '\\',
    // under 0x20 or 0x80 and above
    SGCL_API const char* json_string_stop(const char* p, const char* end) noexcept;

    // The end of the plain part of a JSON string that holds UTF-8: the
    // first byte that is '"', '\\' or under 0x20 (the bytes from 0x80 up
    // are the run's, which the caller checks whole)
    SGCL_API const char* json_string_end(const char* p, const char* end) noexcept;

    // The first of four bytes: a CSV field's separator, quote, '\n' and
    // '\r' (a quoted field asks for its quote alone, passing it four times)
    SGCL_API const char* find_any_of(const char* p, const char* end, char a, char b, char c, char d) noexcept;

    // The runs of XML (sgcl/encoding/detail/xml_names.h, XmlBytes): the
    // first byte that is not XmlText (character data: < & ] and the
    // controls but tab and line feed, 0x80 and up), not XmlValue (an
    // attribute's value: < & " ' and the controls, 0x80 and up), or not
    // XmlPlain (a comment, a CDATA section or an instruction: - ? ] and
    // the controls but tab and line feed, 0x80 and up)
    SGCL_API const char* xml_text_stop(const char* p, const char* end) noexcept;
    SGCL_API const char* xml_value_stop(const char* p, const char* end) noexcept;
    SGCL_API const char* xml_plain_stop(const char* p, const char* end) noexcept;

    // The end of a run of XML text that holds UTF-8: the first byte that
    // is < & ] or a control but tab and line feed, or 0xEF (the lead byte
    // of U+FFFE and U+FFFF, which XML does not allow: the caller looks at
    // that character alone)
    SGCL_API const char* xml_text_end(const char* p, const char* end) noexcept;

    // The end of the run [p, r) of UTF-8 that a stream's data ends in: r,
    // or the lead byte of a sequence that r cuts (the rest comes with the
    // next piece), so that the run before it is checked whole
    SGCL_INLINE_HOT const char* utf8_whole_end(const char* p, const char* r) noexcept {
        const char* q = r;
        int continuations = 0;
        while (continuations < 3 && q != p && (uint8_t(q[-1]) & 0xC0) == 0x80) {
            --q;
            ++continuations;
        }
        if (q == p || uint8_t(q[-1]) < 0xC0) {
            return r;
        }
        const auto lead = uint8_t(q[-1]);
        const int width = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        return width > continuations + 1 ? q - 1 : r;
    }
}

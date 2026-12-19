//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The searches of sgcl/encoding/detail/text_scan.h on the shared kernels of
// src/core/detail/text_simd.h: each is a compare set over sixteen bytes and
// the same test of one byte (find_if's two forms, which must agree)
#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/detail/text_scan.h>
#include <src/core/detail/text_simd.h>

#include <cstdint>

// The vector form of a scan, or nothing on a target with neither NEON nor SSE2
#if defined(SGCL_TEXT_SIMD)
#define SGCL_SCAN_VECTOR(...) [&]([[maybe_unused]] text_simd::Bytes16 v) { return __VA_ARGS__; }
#else
#define SGCL_SCAN_VECTOR(...) nullptr
#endif

namespace sgcl::inline v1::encoding::detail {
    namespace text_simd = sgcl::detail::text_simd;

    namespace {
        // A control character but tab and line feed: what XML text keeps out
        SGCL_INLINE_HOT bool xml_control(uint8_t b) noexcept {
            return b < 0x20 && b != '\t' && b != '\n';
        }
    }

    const char* json_string_stop(const char* p, const char* end) noexcept {
        return text_simd::find_if(p, end, SGCL_SCAN_VECTOR(v.eq('"') | v.eq('\\') | v.below_or_high(0x20)),
                                  [](uint8_t b) { return b == '"' || b == '\\' || b < 0x20 || b >= 0x80; });
    }

    const char* json_string_end(const char* p, const char* end) noexcept {
        return text_simd::find_if(p, end, SGCL_SCAN_VECTOR(v.eq('"') | v.eq('\\') | v.below(0x20)),
                                  [](uint8_t b) { return b == '"' || b == '\\' || b < 0x20; });
    }

    const char* find_any_of(const char* p, const char* end, char a, char b, char c, char d) noexcept {
        return text_simd::find_first_of(p, end, text_simd::small_set(a, b, c, d));
    }

    const char* xml_text_stop(const char* p, const char* end) noexcept {
        return text_simd::find_if(
            p, end,
            SGCL_SCAN_VECTOR(v.below_or_high(0x20).but_not(v.eq('\t') | v.eq('\n')) | v.eq('<') | v.eq('&') | v.eq(']')),
            [](uint8_t b) { return xml_control(b) || b >= 0x80 || b == '<' || b == '&' || b == ']'; });
    }

    const char* xml_value_stop(const char* p, const char* end) noexcept {
        return text_simd::find_if(
            p, end, SGCL_SCAN_VECTOR(v.below_or_high(0x20) | v.eq('<') | v.eq('&') | v.eq('"') | v.eq('\'')),
            [](uint8_t b) { return b < 0x20 || b >= 0x80 || b == '<' || b == '&' || b == '"' || b == '\''; });
    }

    const char* xml_plain_stop(const char* p, const char* end) noexcept {
        return text_simd::find_if(
            p, end,
            SGCL_SCAN_VECTOR(v.below_or_high(0x20).but_not(v.eq('\t') | v.eq('\n')) | v.eq('-') | v.eq('?') | v.eq(']')),
            [](uint8_t b) { return xml_control(b) || b >= 0x80 || b == '-' || b == '?' || b == ']'; });
    }

    const char* xml_text_end(const char* p, const char* end) noexcept {
        return text_simd::find_if(
            p, end,
            SGCL_SCAN_VECTOR(v.below(0x20).but_not(v.eq('\t') | v.eq('\n')) | v.eq('<') | v.eq('&') | v.eq(']') | v.eq(0xEF)),
            [](uint8_t b) { return xml_control(b) || b == '<' || b == '&' || b == ']' || b == 0xEF; });
    }
}

#undef SGCL_SCAN_VECTOR

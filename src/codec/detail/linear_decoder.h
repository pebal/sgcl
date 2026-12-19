//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/barcode.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Reading the linear symbologies along lines across their bars: EAN-13,
// UPC-A, EAN-8 and UPC-E (ISO/IEC 15420), Code 128 and GS1-128 (ISO/IEC
// 15417), Interleaved 2 of 5 (ISO/IEC 16390). Each character decoded by its
// edge-to-similar-edge distances (a bar and the next space, a space and the
// next bar: the sums ink spread does not change), its widths breaking the
// ties; checks verified, quiet zones required, and the short symbols read on
// two lines before they count.
namespace sgcl::inline v1::codec::detail {
    // What one line read of one symbol
    struct LinearHit {
        BarcodeKind kind = BarcodeKind::code128;
        std::string text;            // what text() shows
        std::string data;            // the bytes
        bool gs1 = false;
        std::vector<int> values;     // Code 128's symbol values, start to stop
        std::string raw;             // Code 39's characters as printed (its check too)
        ScanPoint from, to;          // the first bar's edge and the last bar's
        double module = 0;
        int line = 0, region = -1;
        std::string add_on;
    };

    // A set of the kinds a reading looks for, one bit each
    using LinearKinds = uint64_t;

    SGCL_INLINE_HOT bool linear_wants(LinearKinds k, BarcodeKind kind) noexcept {
        return (k >> unsigned(kind)) & 1;
    }

    SGCL_INLINE_HOT constexpr LinearKinds linear_bit(BarcodeKind kind) noexcept {
        return LinearKinds(1) << unsigned(kind);
    }

    // The kinds read along lines across bars
    SGCL_INLINE_HOT constexpr LinearKinds linear_line_kinds() noexcept {
        return linear_bit(BarcodeKind::code128) | linear_bit(BarcodeKind::gs1_128) | linear_bit(BarcodeKind::ean13) |
               linear_bit(BarcodeKind::ean8) | linear_bit(BarcodeKind::upca) | linear_bit(BarcodeKind::upce) | linear_bit(BarcodeKind::itf) |
               linear_bit(BarcodeKind::code39) | linear_bit(BarcodeKind::code93) | linear_bit(BarcodeKind::codabar) |
               linear_bit(BarcodeKind::databar) | linear_bit(BarcodeKind::databar_expanded);
    }

    // ---- character tables, made from the writer's ------------------------

    struct LinearPattern {
        uint8_t n = 0;           // elements
        float w[9] = {};         // widths in modules
    };

    SGCL_INLINE_HOT LinearPattern linear_pattern_of_digits(const char* widths) noexcept {
        LinearPattern p;
        for (const char* c = widths; *c && p.n < 9; ++c) {
            p.w[p.n++] = float(*c - '0');
        }
        return p;
    }

    // A run-length pattern of a string of 0 and 1
    SGCL_API LinearPattern linear_pattern_of_bits(const std::string& bits);

    // How far measured widths are from a pattern scaled to them: their
    // edge-to-similar-edge distances first, their widths half as much
    SGCL_INLINE_HOT double linear_error(const float* w, const LinearPattern& p, float modules) noexcept {
        float total = 0;
        for (int i = 0; i < p.n; ++i) {
            total += w[i];
        }
        if (total <= 0) {
            return 1e9;
        }
        const float k = modules / total;
        double e = 0;
        for (int i = 0; i + 1 < p.n; ++i) {
            const double t = (w[i] + w[i + 1]) * k - (p.w[i] + p.w[i + 1]);
            e += t * t;
        }
        for (int i = 0; i < p.n; ++i) {
            const double t = w[i] * k - p.w[i];
            e += 0.5 * t * t;
        }
        return e;
    }

    struct EanTables {
        LinearPattern l[10], g[10];

        SGCL_API EanTables();
    };

    inline const EanTables& ean_tables() {
        static const EanTables t;
        return t;
    }

    // A digit of four elements: its value and its set ('L', 'G'), or -1
    SGCL_API int ean_digit_of(const float* w, bool g_allowed, char& set) noexcept;

    // An EAN/UPC symbol's module from its whole width, 0 when its elements
    // or the light before it do not fit one
    SGCL_API float ean_module(const float* w, int elements, int modules) noexcept;

    // A digit's four elements 7 modules within a fifth
    SGCL_API bool ean_digit_width(const float* w, float u) noexcept;

    // Whether elements are each about one unit
    SGCL_INLINE_HOT bool linear_unit(const float* w, int n, float u) noexcept {
        for (int i = 0; i < n; ++i) {
            if (w[i] < 0.35f * u || w[i] > 1.9f * u) {
                return false;
            }
        }
        return true;
    }

    // ---- EAN and UPC -------------------------------------------------------

    // An EAN-13 / UPC-A at dark element i: the text and the elements it took
    SGCL_API bool ean13_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    SGCL_API bool ean8_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    SGCL_API bool upce_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    // ---- Code 128 ----------------------------------------------------------

    struct Code128Tables {
        LinearPattern p[107];

        Code128Tables() {
            for (int v = 0; v < 107; ++v) {
                p[v] = linear_pattern_of_digits(Code128Patterns[v]);
            }
        }
    };

    inline const Code128Tables& code128_tables() {
        static const Code128Tables t;
        return t;
    }

    SGCL_API int code128_value_of(const float* w) noexcept;

    // The values of a symbol into its bytes, by the code sets, the shift,
    // FNC1 and FNC4; false for an order the standard does not allow
    SGCL_API bool code128_bytes(const std::vector<int>& values, std::string& out, bool& gs1);

    SGCL_API bool code128_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    // ---- Interleaved 2 of 5 -----------------------------------------------

    SGCL_API bool itf_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    // ---- wide and narrow: Code 39, Codabar ---------------------------------

    // n elements of which `wide` are wide (any count in [lo_wide, hi_wide]):
    // a bit set for each wide one, the first element the highest; the
    // narrow width
    SGCL_API bool linear_wide(const float* w, int n, int lo_wide, int hi_wide, uint32_t& bits, float& narrow) noexcept;

    SGCL_API bool code39_at(const std::vector<float>& w, size_t i, const Code39Options& o, LinearHit& hit, size_t& end);

    SGCL_API bool codabar_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    // ---- Code 93 -----------------------------------------------------------

    struct Code93Tables {
        LinearPattern p[48];

        SGCL_API Code93Tables();
    };

    SGCL_API int code93_value_of(const float* w) noexcept;

    SGCL_API bool code93_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end);

    // ---- EAN add-ons -------------------------------------------------------

    // An add-on after a symbol whose last bar is element `end`: a gap of 7
    // to 12 modules, the guard 1-1-2, two or five digits apart by 1-1
    SGCL_API bool ean_add_on_at(const std::vector<float>& w, size_t end, float u, std::string& out, size_t& last);

    // ---- lines and agreement ----------------------------------------------

    // Every symbol one line's elements hold, read forwards
    SGCL_API void linear_line(const ScanElements& e, LinearKinds kinds, const Code39Options& code39, int line, int region,
                            std::vector<LinearHit>& hits);

    // How many lines a kind needs to agree
    SGCL_INLINE_HOT int linear_agreement(BarcodeKind k) noexcept {
        return k == BarcodeKind::ean8 || k == BarcodeKind::upce || k == BarcodeKind::itf || k == BarcodeKind::code39 ||
                       k == BarcodeKind::codabar
                   ? 2
                   : 1;
    }

    // The symbol a group of agreeing hits read, rebuilt by its writer
    SGCL_API bool linear_rebuild(const LinearHit& h, BarcodeSymbol& s);

    // Hits into symbols: the same kind and text near each other, enough
    // lines of them; the add-on the most lines of a group read (a line that
    // missed it reads the same symbol). Each comparison charged to the budget
    SGCL_API void linear_group(std::vector<LinearHit>& hits, double scale, ScanBudget& budget, std::vector<BarcodeRead>& results);

    // The linear symbols of one pass: its regions' lines and the plain
    // rows and columns, each line both ways
    SGCL_API void linear_scan(const ScanPass& pass, LinearKinds kinds, const Code39Options& code39, bool fast, std::vector<BarcodeRead>& results);
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/qr.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// QR code reading, ISO/IEC 18004:2015 (Model 2): the finder patterns found
// by their 1:1:3:1:1 runs and cross-checked in three more directions,
// triples of them that make a symbol's three corners, the version from
// their distance (and the version information's BCH code from version 7),
// the alignment patterns located from their predictions, the modules
// sampled through the projective map of the grid (cell by cell between the
// alignment patterns), the format information's BCH code, the codewords in
// the writer's order, Reed–Solomon in their blocks, the segments of every
// mode. A mirror image is read by its transposed grid.
namespace sgcl::inline v1::codec::detail {
    struct QrRead {
        QrSymbol symbol;
        ScanFound found;
    };

    // A finder pattern: its centre, its module, the rows that found it
    using QrFinder = ScanCentre;

    // Five runs dark-light-dark-light-dark in 1:1:3:1:1, a tolerance of 0.7
    // module for the ones and 1.5 for the three
    SGCL_INLINE_HOT bool qr_finder_ratio(const uint32_t* r, double& module) noexcept {
        const uint32_t total = r[0] + r[1] + r[2] + r[3] + r[4];
        if (total < 7) {
            return false;
        }
        const double m = total / 7.0, t = m * 0.7;
        module = m;
        return std::fabs(r[0] - m) < t && std::fabs(r[1] - m) < t && std::fabs(r[2] - 3 * m) < 1.5 * m && std::fabs(r[3] - m) < t &&
               std::fabs(r[4] - m) < t;
    }

    // The five runs through a dark point along a direction (the centre run
    // measured both ways), and how far along the direction the centre run's
    // middle lies from the point; false when a run is longer than `limit`
    SGCL_API bool qr_cross_runs(const ScanBits& b, int x, int y, int dx, int dy, int limit, uint32_t (&runs)[5], double& offset) noexcept;

    // The finder patterns of a bit matrix
    SGCL_API std::vector<QrFinder> qr_finders(const ScanBits& b);

    // The alignment pattern nearest a prediction, within a radius: a dark
    // module ringed by light and dark, each a module, across and down, its
    // 5 × 5 modules checked on the symbol's axes `ax`, `ay` (a module each);
    // the window's pixels charged to the budget
    SGCL_API bool qr_alignment(const ScanBits& b, ScanPoint at, double module, double radius, ScanPoint ax, ScanPoint ay, ScanBudget& budget,
                               ScanPoint& out);

    // The 15-bit format word nearest the bits read (distance <= 3): the
    // level's and the mask's five bits, -1 for none
    SGCL_API int qr_format_decode(uint32_t bits, int& distance) noexcept;

    // The version nearest 18 bits of version information (distance <= 3), 0 for none
    SGCL_API int qr_version_decode(uint32_t bits) noexcept;

    // The map of a symbol's modules into the image: one projective map, or
    // one for each cell between the alignment patterns
    struct QrGrid {
        ScanTransform global;
        std::vector<double> axis;              // the control coordinates along each axis
        std::vector<ScanTransform> cells;      // (n - 1)² maps, row by row

        SGCL_API ScanPoint map(double mx, double my) const noexcept;
    };

    // The modules of a grid of `dim`, sampled: the bit at each centre, the
    // majority of five points round it where a module is three pixels or more
    SGCL_API std::vector<uint8_t> qr_sample(const ScanBits& b, const QrGrid& g, int dim, double module);

    // The segments of the data codewords into `found`; false for a stream
    // that breaks the standard, `unsupported` for Hanzi mode
    SGCL_API bool qr_parse(const std::vector<uint8_t>& data, int version, ScanFound& found, bool& unsupported);

    // The protection codewords of a version and level kept back from
    // correction (ISO 18004 table 9's p)
    SGCL_INLINE_HOT int qr_misdecode(int version, QrLevel level) noexcept {
        if (version == 1) {
            return level == QrLevel::low ? 3 : level == QrLevel::medium ? 2 : 1;
        }
        if (version == 2 && level == QrLevel::low) {
            return 2;
        }
        if (version == 3 && level == QrLevel::low) {
            return 1;
        }
        return 0;
    }

    // A symbol of version v sampled on its grid: its format, its codewords
    // corrected, its segments; false when any of these fails (`located`
    // once the format has been read)
    SGCL_API bool qr_decode_grid(const std::vector<uint8_t>& m, int v, QrRead& out, bool& located, bool& unsupported);

    // A symbol whose finders are tl, tr, bl (in the symbol's own order; a
    // mirror image passes tr and bl swapped)
    SGCL_API bool qr_attempt(const ScanBits& b, const QrFinder& tl, const QrFinder& tr, const QrFinder& bl, ScanBudget& budget, QrRead& out,
                           bool& located, bool& unsupported);

    // The cells of ring `ring` round the cell (cx, cy) of a grid of cols x
    // rows, each once, by the ring's four sides: its top and bottom rows,
    // then its left and right columns between them; those past the grid's
    // edge left out. visit(x, y) for each; returns the steps walked, one a
    // cell: 8 x ring at most (1 for ring 0), so that the search for a
    // finder's neighbours walks what it charges to the budget (DESIGN 1009)
    template<class Visit>
    uint64_t qr_ring(int cx, int cy, int ring, int cols, int rows, Visit&& visit) {
        if (ring == 0) {
            if (cx >= 0 && cy >= 0 && cx < cols && cy < rows) {
                visit(cx, cy);
                return 1;
            }
            return 0;
        }
        uint64_t steps = 0;
        const int x0 = std::max(cx - ring, 0), x1 = std::min(cx + ring, cols - 1);
        for (const int y : {cy - ring, cy + ring}) {
            if (y >= 0 && y < rows) {
                for (int x = x0; x <= x1; ++x, ++steps) {
                    visit(x, y);
                }
            }
        }
        const int y0 = std::max(cy - ring + 1, 0), y1 = std::min(cy + ring - 1, rows - 1);
        for (const int x : {cx - ring, cx + ring}) {
            if (x >= 0 && x < cols) {
                for (int y = y0; y <= y1; ++y, ++steps) {
                    visit(x, y);
                }
            }
        }
        return steps;
    }

    // Every QR code of one pass's bits, the ones nearest the centre tried
    // first; at most `want` (0: all)
    SGCL_API void qr_scan(const ScanPass& pass, size_t want, std::vector<QrRead>& results, ScanStatus& status, std::vector<QrFinder>& alone);
}

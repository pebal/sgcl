//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// Data Matrix ECC 200 reading (ISO/IEC 16022): the dark components of the
// bit matrix, the convex hull of each cut to a quadrilateral, the corner of
// two solid sides (the L) and the two alternating ones (the clock tracks)
// opposite it, the modules counted along the tracks, the fourth corner
// placed where the fixed patterns match best, the modules sampled through
// the projective map, the codewords by the writer's placement read
// backwards, Reed–Solomon in their blocks, the encodations (ASCII, C40,
// Text, X12, EDIFACT, Base256) with FNC1, structured append, macros and ECI.
namespace sgcl::inline v1::codec::detail {
    // A row of a group of components: its row and its first and last dark
    // pixels there
    struct ScanExtent {
        uint32_t row, lo, hi;
    };

    // The dark components of a bit matrix large enough to be a symbol, each
    // with the components inside its box: each group's extent on each of
    // its rows, for its hull. A run is 12 bytes and its label 4 (a
    // component's box is kept for its root alone), a group's row 12 bytes;
    // the grid of the large boxes is charged to the budget
    SGCL_API std::vector<std::vector<ScanExtent>> scan_components(const ScanBits& b, uint32_t min_side, ScanBudget& budget);

    // The convex hull, counterclockwise in the plane (clockwise on a screen)
    SGCL_API std::vector<ScanPoint> scan_hull(std::vector<ScanPoint> p);

    // A convex polygon cut to four vertices: the vertex whose triangle with
    // its neighbours is the smallest dropped, again and again
    SGCL_API bool scan_quad(std::vector<ScanPoint> h, ScanPoint (&q)[4]);

    // Whether a module of a size is a fixed pattern's: 1 dark, 0 light, -1 data
    SGCL_API int datamatrix_fixed(const DataMatrixSize& z, unsigned x, unsigned y) noexcept;

    // ---- the encodations ---------------------------------------------------

    // The data codewords into `found`; false for a stream the standard does
    // not allow
    SGCL_API bool datamatrix_parse(const std::vector<unsigned>& cw, ScanFound& found);

    // The data codewords of sampled modules: the regions' insides into the
    // mapping matrix, the codewords by the placement, the blocks corrected
    SGCL_API bool datamatrix_codewords_of(const std::vector<uint8_t>& m, const DataMatrixSize& z, std::vector<unsigned>& data);

    // The fraction of dark samples along a segment, and its runs
    SGCL_API void scan_segment(const ScanBits& b, ScanPoint p0, ScanPoint p1, double& dark, int& runs);

    // One quadrilateral: the L at one corner, the tracks opposite, a size
    // whose fixed patterns match, the codewords corrected, the data parsed
    SGCL_API bool datamatrix_attempt(const ScanBits& b, const ScanPoint (&q)[4], ScanBudget& budget, BarcodeRead& out, bool& located);

    // Every Data Matrix of one pass's bits, the largest components first
    SGCL_API void datamatrix_scan(const ScanPass& pass, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status);
}

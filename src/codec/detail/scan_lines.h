//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <utility>
#include <vector>

// Reading across bars: where in an image bars are (tiles whose gradients
// all point one way), lines across them, and along a line the widths of its
// bars and spaces from the edges of its gray profile, each edge placed
// between pixels where the profile's slope peaks — blur that merges a
// narrow space in a thresholded line keeps its edges here.
namespace sgcl::inline v1::codec::detail {
    // A line's elements: widths in pixels, the first light (the margin
    // before the first bar, from the line's start), alternating; and where
    // each element starts, as a distance along the line
    struct ScanElements {
        ScanPoint from, to;
        std::vector<float> widths;
        std::vector<float> starts;

        ScanPoint at(double distance) const noexcept {
            const double len = scan_distance(from, to);
            return len > 0 ? from + (to - from) * (distance / len) : from;
        }

        // The same line read the other way
        SGCL_API ScanElements reversed() const;
    };

    // The elements along a line of the luminance (dark low, or high when
    // inverted); `fine` places edges by the slope between neighbouring
    // samples (modules of one or two pixels, more sensitive to noise)
    SGCL_API void scan_line_elements(const ScanLuma& l, ScanPoint a, ScanPoint b, bool inverted, ScanElements& out, bool fine = false);

    // A region of bars: its centre, the direction across the bars, its
    // extent across and along them
    struct ScanRegion {
        ScanPoint centre;
        ScanPoint across;   // unit
        double length = 0, height = 0;
    };

    // Tiles of 16 pixels whose gradients are strong and point one way (the
    // structure tensor's coherence over 0.7), joined while their directions
    // agree within 10 degrees
    SGCL_API std::vector<ScanRegion> scan_regions(const ScanLuma& l);

    // The ends of a line through p in direction d, clipped to the image
    SGCL_API bool scan_clip(const ScanLuma& l, ScanPoint p, ScanPoint d, double half, ScanPoint& a, ScanPoint& b) noexcept;

    // The lines a pass reads: across each region (at least five, an eighth
    // of its height apart, a quarter longer each way), and rows and columns
    // over the whole image every 1/16 (1/8 when fast)
    SGCL_API std::vector<std::pair<ScanPoint, ScanPoint>> scan_line_set(const ScanLuma& l, const std::vector<ScanRegion>& regions, bool fast);
}

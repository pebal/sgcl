//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Aztec reading (ISO/IEC 24778): the bullseye found by its runs of equal
// length round a dark centre, cross-checked down and on the diagonals; the
// corners of its outermost ring give the first map, the orientation marks
// the turn and the mirror, the mode message (corrected over GF(16)) the
// layers and the data words; the full form's reference grid sharpens the
// map square by square outwards; the layers read by the writer's own order,
// corrected over GF(2^size), un-stuffed, decoded through the five modes,
// binary shift and FLG(n).
namespace sgcl::inline v1::codec::detail {
    // A bullseye's centre, its module, the rows that found it
    using AztecCentre = ScanCentre;

    // Seven runs light, dark, light, DARK, light, dark, light of about one
    // length, with dark either side: the bullseye's middle
    SGCL_INLINE_HOT bool aztec_core(const uint32_t* r, double& module) noexcept {
        const uint32_t total = r[0] + r[1] + r[2] + r[3] + r[4] + r[5] + r[6];
        if (total < 7) {
            return false;
        }
        const double m = total / 7.0, t = m * 0.5 + 0.5;
        module = m;
        for (int i = 0; i < 7; ++i) {
            if (std::fabs(r[i] - m) > t) {
                return false;
            }
        }
        return true;
    }

    // The runs through a dark point both ways along a direction: the centre
    // run measured both ways, `k` runs each side; false past `limit`
    SGCL_API bool aztec_cross(const ScanBits& b, int x, int y, int dx, int dy, int limit, int k, std::vector<uint32_t>& runs, double& offset);

    SGCL_API std::vector<AztecCentre> aztec_centres(const ScanBits& b);

    // The middle of the run at ring `ring` (counted from the centre, 0 the
    // centre; odd rings light, even dark) along a direction from the centre
    SGCL_API bool aztec_ring_point(const ScanBits& b, double cx, double cy, double dx, double dy, int ring, double module, ScanPoint& out);

    // The orientation marks of the twelve corner modules of the mode
    // message's ring (ring r), in the symbol's own coordinates round the
    // centre: dark three at the top left, two at the top right, one at the
    // bottom right
    struct AztecMark {
        int x, y;
        bool dark;
    };

    SGCL_API void aztec_marks(int r, AztecMark (&m)[12]) noexcept;

    // Symbol coordinates round the centre to the sampled frame's: mirrored
    // (x and y swapped), then turned a quarter `turn` times
    SGCL_INLINE_HOT ScanPoint aztec_orient(double x, double y, int turn, bool mirror) noexcept {
        if (mirror) {
            std::swap(x, y);
        }
        for (int i = 0; i < turn; ++i) {
            const double t = x;
            x = -y;
            y = t;
        }
        return {x, y};
    }

    // The data words' bits into characters, through the modes and shifts
    SGCL_API bool aztec_parse(const std::vector<uint8_t>& bits, ScanFound& found);

    // One bullseye: its rings' corners, the orientation, the mode message,
    // the grid sharpened, the layers, the words, the data
    SGCL_API bool aztec_attempt(const ScanBits& b, const AztecCentre& c, ScanBudget& budget, BarcodeRead& out, bool& located);

    SGCL_API void aztec_scan(const ScanPass& pass, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status);
}

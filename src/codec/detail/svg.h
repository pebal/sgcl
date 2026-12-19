//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <src/core/detail/string_builder.h>

#include <cstddef>
#include <cstdint>

// The SVG of a symbol (qr::to_svg, barcode::to_svg): a light rectangle of
// w x h units and one path of the dark runs, written straight into a string
// by detail::StringBuilder, sized once at a bound of the output (DESIGN 1009)
namespace sgcl::inline v1::codec::detail {
    // The head and the tail of the document with its four numbers at 20
    // digits each (141 characters and 80)
    inline constexpr size_t SvgHeadAndTail = 256;

    // The decimal digits of v
    constexpr size_t svg_digits(uint64_t v) noexcept {
        size_t n = 1;
        for (; v >= 10; v /= 10) {
            ++n;
        }
        return n;
    }

    // The document up to the dark path's data
    inline void svg_head(sgcl::detail::StringBuilder& out, uint64_t w, uint64_t h) {
        out.append("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 ");
        out.append(w);
        out.append(' ');
        out.append(h);
        out.append("\" shape-rendering=\"crispEdges\"><path fill=\"#ffffff\" d=\"M0 0h");
        out.append(w);
        out.append('v');
        out.append(h);
        out.append("H0z\"/><path fill=\"#000000\" d=\"");
    }

    // A dark run of n modules at (x, y), tall units tall:
    // "M<x> <y>h<n>v<tall>h-<n>z"
    inline void svg_run(sgcl::detail::StringBuilder& out, uint64_t x, uint64_t y, uint32_t n, uint64_t tall) {
        out.append('M');
        out.append(x);
        out.append(' ');
        out.append(y);
        out.append('h');
        out.append(n);
        out.append('v');
        out.append(tall);
        out.append("h-");
        out.append(n);
        out.append('z');
    }
}

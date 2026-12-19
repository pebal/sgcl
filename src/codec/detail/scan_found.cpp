//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/scan_found.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/eci.h>
#include <src/codec/detail/scan_found.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::codec::detail {
    void ScanFound::add(std::string_view bytes, int eci) {
        if (!pieces.empty() && pieces.back().eci == eci) {
            pieces.back().bytes += bytes;
        } else {
            pieces.push_back({std::string(bytes), eci});
        }
    }

    auto ScanFound::text() const -> std::string {
        if (has_shown) {
            return shown;
        }
        if (gs1) {
            std::string out;
            if (gs1_bracketed(data(), out)) {
                return out;
            }
        }
        return eci_text(pieces);
    }

    void ScanCentres::add(double x, double y, double module) {
        const int c = _class_of(module);
        const double reach = _reach * module;
        for (int k = std::max(0, c - 1); k <= std::min(Classes - 1, c + 1); ++k) {
            Grid& g = _grid(k);
            const int span = int(std::ceil(reach / g.cell)) + 1;   // a cell more: a centre's mean moves
            const int cx = int(x / g.cell), cy = int(y / g.cell);
            for (int yy = std::max(0, cy - span); yy <= std::min(int(g.rows) - 1, cy + span); ++yy) {
                for (int xx = std::max(0, cx - span); xx <= std::min(int(g.cols) - 1, cx + span); ++xx) {
                    for (uint32_t i = g.head[size_t(yy) * g.cols + size_t(xx)]; i; i = _next[i - 1]) {
                        ScanCentre& f = centres[i - 1];
                        if (std::fabs(f.x - x) < reach && std::fabs(f.y - y) < reach && f.module < 2 * module && module < 2 * f.module) {
                            f.x = float((f.x * f.count + x) / (f.count + 1));
                            f.y = float((f.y * f.count + y) / (f.count + 1));
                            f.module = float((f.module * f.count + module) / (f.count + 1));
                            ++f.count;
                            return;
                        }
                    }
                }
            }
        }
        Grid& g = _grid(c);
        const size_t cell = size_t(std::clamp(int(y / g.cell), 0, int(g.rows) - 1)) * g.cols + size_t(std::clamp(int(x / g.cell), 0, int(g.cols) - 1));
        centres.push_back({float(x), float(y), float(module), 1});
        _next.push_back(g.head[cell]);
        g.head[cell] = uint32_t(centres.size());
    }

    auto ScanCentres::_grid(int k) -> Grid& {
        Grid& g = _grids[size_t(k)];
        if (g.head.empty()) {
            g.cell = std::max(8.0, _reach * std::ldexp(1.0, k));
            g.cols = uint32_t(_width / g.cell) + 1;
            g.rows = uint32_t(_height / g.cell) + 1;
            g.head.assign(size_t(g.cols) * g.rows, 0);
        }
        return g;
    }

    bool ScanBitReader::read(int n, uint32_t& v) noexcept {
        if (size_t(n) > left()) {
            return false;
        }
        v = 0;
        for (int i = 0; i < n; ++i, ++_at) {
            v = v << 1 | ((_bytes[_at >> 3] >> (7 - (_at & 7))) & 1);
        }
        return true;
    }
}

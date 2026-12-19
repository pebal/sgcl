//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/scan_lines.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    auto ScanElements::reversed() const -> ScanElements {
        ScanElements r;
        r.from = to;
        r.to = from;
        const double len = scan_distance(from, to);
        r.widths.assign(widths.rbegin(), widths.rend());
        r.starts.resize(starts.size());
        for (size_t i = 0; i < starts.size(); ++i) {
            const size_t j = starts.size() - 1 - i;
            r.starts[i] = float(len - (starts[j] + widths[j]));
        }
        // the first element must be light: a line ending on a bar
        // gives a light element of 0 first
        if (widths.size() % 2 == 0) {
            r.widths.insert(r.widths.begin(), 0.0f);
            r.starts.insert(r.starts.begin(), 0.0f);
        }
        return r;
    }

    void scan_line_elements(const ScanLuma& l, ScanPoint a, ScanPoint b, bool inverted, ScanElements& out, bool fine) {
        out.from = a;
        out.to = b;
        out.widths.clear();
        out.starts.clear();
        const double len = scan_distance(a, b);
        const int n = int(len);
        if (n < 8) {
            return;
        }
        std::vector<float> p(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            const ScanPoint q = a + (b - a) * ((i + 0.5) / len);
            const double v = l.sample(q.x, q.y);
            p[size_t(i)] = float(inverted ? 255 - v : v);
        }
        // the slope: by default across a sample's two neighbours (noise
        // halved, an edge of two samples and more kept); `fine`, between
        // neighbouring samples (g[i] between i - 1 and i: an element of one
        // sample, a module of one or two pixels, keeps its two edges)
        std::vector<float> g(size_t(n), 0.0f);
        if (fine) {
            for (int i = 1; i < n; ++i) {
                g[size_t(i)] = p[size_t(i)] - p[size_t(i - 1)];
            }
        } else {
            for (int i = 1; i + 1 < n; ++i) {
                g[size_t(i)] = (p[size_t(i + 1)] - p[size_t(i - 1)]) * 0.5f;
            }
        }
        constexpr int W = 24;
        std::vector<float> threshold(static_cast<size_t>(n));
        {
            // the range over a window, by blocks of W
            const int blocks = (n + W - 1) / W;
            std::vector<float> lo(size_t(blocks), 255), hi(size_t(blocks), 0);
            for (int i = 0; i < n; ++i) {
                lo[size_t(i / W)] = std::min(lo[size_t(i / W)], p[size_t(i)]);
                hi[size_t(i / W)] = std::max(hi[size_t(i / W)], p[size_t(i)]);
            }
            for (int i = 0; i < n; ++i) {
                const int k = i / W;
                float a0 = lo[size_t(k)], a1 = hi[size_t(k)];
                if (k > 0) {
                    a0 = std::min(a0, lo[size_t(k - 1)]);
                    a1 = std::max(a1, hi[size_t(k - 1)]);
                }
                if (k + 1 < blocks) {
                    a0 = std::min(a0, lo[size_t(k + 1)]);
                    a1 = std::max(a1, hi[size_t(k + 1)]);
                }
                threshold[size_t(i)] = std::max(4.0f, (a1 - a0) * 0.12f);
            }
        }
        // edges: peaks of |slope| above the threshold, alternating in sign,
        // placed by a parabola through the peak and its neighbours
        struct Edge {
            float at;
            float strength;   // signed: negative a fall (light to dark)
        };
        std::vector<Edge> edges;
        for (int i = 1; i + 1 < n; ++i) {
            const float s = g[size_t(i)];
            const float m = std::fabs(s);
            float y0 = std::fabs(g[size_t(i - 1)]), y2 = std::fabs(g[size_t(i + 1)]);
            if (fine) {
                // the neighbours of the peak's own sign (a neighbour of the
                // other sign is the next edge, an element of one sample,
                // which a stronger edge beside it must not hide)
                const bool down = std::signbit(s);
                y0 = std::signbit(g[size_t(i - 1)]) == down ? y0 : 0.0f;
                y2 = std::signbit(g[size_t(i + 1)]) == down ? y2 : 0.0f;
            }
            if (m < threshold[size_t(i)] || m < y0 || m < y2) {
                continue;
            }
            if (m == y0 && i > 1 && (fine || std::signbit(g[size_t(i - 1)]) == std::signbit(s))) {
                continue;   // a flat top: its first
            }
            // placed by the parabola through them (the central slope's peak
            // half a sample on)
            const float den = y0 - 2 * m + y2;
            const float off = den != 0 ? 0.5f * (y0 - y2) / den : 0.0f;
            const Edge e{float(i) + std::clamp(off, -0.5f, 0.5f) + (fine ? 0.0f : 0.5f), s};
            if (!edges.empty() && std::signbit(edges.back().strength) == std::signbit(s)) {
                if (m > std::fabs(edges.back().strength)) {
                    edges.back() = e;   // two of one sign: the stronger
                }
                continue;
            }
            edges.push_back(e);
        }
        // the elements: light before the first fall
        if (!edges.empty() && edges.front().strength > 0) {
            edges.erase(edges.begin());   // a rise first: the line started on a bar
        }
        float last = 0;
        for (const Edge& e : edges) {
            out.starts.push_back(last);
            out.widths.push_back(e.at - last);
            last = e.at;
        }
        out.starts.push_back(last);
        out.widths.push_back(float(n) - last);
    }

    std::vector<ScanRegion> scan_regions(const ScanLuma& l) {
        constexpr uint32_t T = 16;
        const uint32_t tw = l.width / T, th = l.height / T;
        std::vector<double> angle(size_t(tw) * th, 0);
        std::vector<uint8_t> bar(size_t(tw) * th, 0);
        for (uint32_t ty = 0; ty < th; ++ty) {
            for (uint32_t tx = 0; tx < tw; ++tx) {
                int64_t jxx = 0, jyy = 0, jxy = 0;
                for (uint32_t y = ty * T + 1; y + 1 < (ty + 1) * T && y + 1 < l.height; y += 2) {
                    const uint8_t* r = l.pixels.data() + size_t(y) * l.width;
                    const uint8_t* up = r - l.width;
                    const uint8_t* down = r + l.width;
                    for (uint32_t x = tx * T + 1; x + 1 < (tx + 1) * T && x + 1 < l.width; ++x) {
                        const int gx = int(r[x + 1]) - int(r[x - 1]);
                        const int gy = int(down[x]) - int(up[x]);
                        jxx += gx * gx;
                        jyy += gy * gy;
                        jxy += gx * gy;
                    }
                }
                const double e = double(jxx + jyy);
                if (e < 128.0 * 400) {
                    continue;   // little edge in it
                }
                const double coherence = std::sqrt(double(jxx - jyy) * double(jxx - jyy) + 4.0 * double(jxy) * double(jxy)) / e;
                if (coherence < 0.7) {
                    continue;
                }
                bar[size_t(ty) * tw + tx] = 1;
                angle[size_t(ty) * tw + tx] = 0.5 * std::atan2(2.0 * double(jxy), double(jxx - jyy));
            }
        }
        std::vector<ScanRegion> out;
        std::vector<uint8_t> seen(bar.size(), 0);
        std::vector<uint32_t> stack, members;
        auto close = [](double a, double b) {
            constexpr double Pi = std::numbers::pi;
            double d = std::fmod(std::fabs(a - b), Pi);
            return std::min(d, Pi - d) < 10 * Pi / 180;
        };
        for (uint32_t i = 0; i < bar.size(); ++i) {
            if (!bar[i] || seen[i]) {
                continue;
            }
            members.clear();
            stack.assign(1, i);
            seen[i] = 1;
            while (!stack.empty()) {
                const uint32_t k = stack.back();
                stack.pop_back();
                members.push_back(k);
                const int kx = int(k % tw), ky = int(k / tw);
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = kx + dx, ny = ky + dy;
                        if (nx < 0 || ny < 0 || nx >= int(tw) || ny >= int(th)) {
                            continue;
                        }
                        const uint32_t j = uint32_t(ny) * tw + uint32_t(nx);
                        if (bar[j] && !seen[j] && close(angle[j], angle[i])) {
                            seen[j] = 1;
                            stack.push_back(j);
                        }
                    }
                }
            }
            // the mean direction (of the doubled angles), the extent
            double c2 = 0, s2 = 0, cx = 0, cy = 0;
            for (uint32_t k : members) {
                c2 += std::cos(2 * angle[k]);
                s2 += std::sin(2 * angle[k]);
                cx += (k % tw) * T + T / 2.0;
                cy += (k / tw) * T + T / 2.0;
            }
            cx /= double(members.size());
            cy /= double(members.size());
            const double a = 0.5 * std::atan2(s2, c2);
            const ScanPoint across{std::cos(a), std::sin(a)}, along{-across.y, across.x};
            double lo = 0, hi = 0, lo2 = 0, hi2 = 0;
            for (uint32_t k : members) {
                const ScanPoint p{(k % tw) * T + T / 2.0 - cx, (k / tw) * T + T / 2.0 - cy};
                lo = std::min(lo, scan_dot(p, across));
                hi = std::max(hi, scan_dot(p, across));
                lo2 = std::min(lo2, scan_dot(p, along));
                hi2 = std::max(hi2, scan_dot(p, along));
            }
            ScanRegion r;
            r.across = across;
            r.centre = ScanPoint{cx, cy} + across * ((lo + hi) / 2) + along * ((lo2 + hi2) / 2);
            r.length = hi - lo + T;
            r.height = hi2 - lo2 + T;
            out.push_back(r);
        }
        return out;
    }

    bool scan_clip(const ScanLuma& l, ScanPoint p, ScanPoint d, double half, ScanPoint& a, ScanPoint& b) noexcept {
        double t0 = -half, t1 = half;
        const double lo[2] = {0, 0}, hi[2] = {double(l.width), double(l.height)};
        const double pp[2] = {p.x, p.y}, dd[2] = {d.x, d.y};
        for (int k = 0; k < 2; ++k) {
            if (std::fabs(dd[k]) < 1e-12) {
                if (pp[k] < lo[k] || pp[k] >= hi[k]) {
                    return false;
                }
                continue;
            }
            double ta = (lo[k] - pp[k]) / dd[k], tb = (hi[k] - 0.001 - pp[k]) / dd[k];
            if (ta > tb) {
                std::swap(ta, tb);
            }
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
        }
        if (t1 - t0 < 8) {
            return false;
        }
        a = p + d * t0;
        b = p + d * t1;
        return true;
    }

    std::vector<std::pair<ScanPoint, ScanPoint>> scan_line_set(const ScanLuma& l, const std::vector<ScanRegion>& regions, bool fast) {
        std::vector<std::pair<ScanPoint, ScanPoint>> lines;
        for (const ScanRegion& r : regions) {
            const ScanPoint along{-r.across.y, r.across.x};
            const int count = std::max(5, std::min(32, int(r.height / 4)));
            for (int i = 0; i < count; ++i) {
                const double off = (i + 0.5) / count - 0.5;
                const ScanPoint p = r.centre + along * (off * r.height * 0.9);
                ScanPoint a, b;
                if (scan_clip(l, p, r.across, r.length * 0.75 + 24, a, b)) {
                    lines.push_back({a, b});
                }
            }
        }
        const int parts = fast ? 8 : 16;
        for (int i = 1; i < parts; ++i) {
            const double y = l.height * double(i) / parts, x = l.width * double(i) / parts;
            lines.push_back({{0, y}, {double(l.width), y}});
            lines.push_back({{x, 0}, {x, double(l.height)}});
        }
        return lines;
    }
}

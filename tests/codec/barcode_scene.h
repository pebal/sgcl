//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The scenes of the reading tests and benchmarks: symbols made by the
// module's own writers placed on a background with controlled distortion —
// turned, tilted (a perspective of two angles), bent round a cylinder,
// blurred, unevenly lit, of low contrast, noisy, through JPEG, mirrored,
// inverted, damaged — each a seeded, repeatable image with its ground truth
// (the data, the corners). Rendered 4 × 4 samples a pixel, so that edges are
// grey as a camera sees them. Test code: no part of the library.
#pragma once

#include <sgcl/codec/codec.h>
#include <src/codec/detail/scan_geometry.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace codec_scene {
    using sgcl::codec::detail::ScanPoint;
    using sgcl::codec::detail::ScanTransform;

    // A symbol's modules: width × height, 1 dark; the light margin it needs;
    // a linear symbol's rows (its bars' height) in modules
    struct Modules {
        uint32_t width = 0, height = 0;
        std::vector<uint8_t> dark;
        uint32_t quiet = 4;
        std::string data;   // the ground truth
        std::string kind;

        bool at(int x, int y) const noexcept {
            return x >= 0 && y >= 0 && uint32_t(x) < width && uint32_t(y) < height && dark[size_t(y) * width + uint32_t(x)];
        }
    };

    inline Modules of(const sgcl::codec::qr& q, const std::string& data) {
        Modules m;
        m.width = m.height = q.size();
        m.dark.resize(size_t(m.width) * m.height);
        for (uint32_t y = 0; y < m.height; ++y) {
            for (uint32_t x = 0; x < m.width; ++x) {
                m.dark[size_t(y) * m.width + x] = q.dark(x, y);
            }
        }
        m.quiet = q.micro() ? 2 : 4;
        m.data = data;
        m.kind = q.micro() ? "microqr" : "qr";
        return m;
    }

    inline Modules of(const sgcl::codec::barcode& b, const std::string& data, const std::string& kind, uint32_t bar_height = 0) {
        Modules m;
        m.width = b.width();
        const uint32_t rows = b.linear() ? (bar_height ? bar_height : std::max<uint32_t>(32, b.width() / 4)) : b.height();
        m.height = rows;
        m.dark.resize(size_t(m.width) * m.height);
        for (uint32_t y = 0; y < m.height; ++y) {
            for (uint32_t x = 0; x < m.width; ++x) {
                m.dark[size_t(y) * m.width + x] = b.dark(x, b.linear() ? 0 : y);
            }
        }
        m.quiet = std::max<uint32_t>(b.quiet_zone(), 2);
        m.data = data;
        m.kind = kind;
        return m;
    }

    // What is done to a symbol and to the image
    struct Distortion {
        double module = 4;          // pixels a module
        double angle = 0;           // degrees, in the image's plane
        double tilt_x = 0;          // degrees: the symbol leaning back (about its horizontal axis)
        double tilt_y = 0;          // degrees: turned about its vertical axis
        double cylinder = 0;        // the radius of a bottle it is wrapped round, in symbol widths (0: flat)
        double blur = 0;            // Gaussian sigma, in modules
        double noise = 0;           // Gaussian sigma, in levels
        double contrast = 1;        // 1: black on white; 0.2: dark grey on light grey
        double gradient = 1;        // the light's ratio across the image (4: one side four times the other)
        bool shadow = false;        // a band of shadow across the symbol
        int jpeg = 0;               // the quality of a JPEG round trip (0: none)
        double damage = 0;          // the share of modules turned to the other colour, in blots
        bool invert = false;        // light on dark
        bool mirror = false;        // the symbol mirrored
        double cx = 0.5, cy = 0.5;  // the symbol's centre, as a share of the image
        int background = 0;         // 0 flat paper, 1 a gradient, 2 printed-page strokes, 3 photo-like noise
        uint32_t seed = 1;
    };

    // The symbol plane (modules, the quiet zone included, origin at the
    // symbol's top left) to the image: tilt by a perspective of the plane's
    // corners, then turn, scale and place
    inline ScanTransform placement(const Modules& m, const Distortion& d, uint32_t iw, uint32_t ih) {
        const double w = m.width * d.module, h = m.height * d.module;
        constexpr double Pi = std::numbers::pi;
        const double ax = d.tilt_x * Pi / 180, ay = d.tilt_y * Pi / 180, an = d.angle * Pi / 180;
        const double f = 2.5 * std::max(w, h);   // the camera's distance
        const ScanPoint corners[4] = {{-w / 2, -h / 2}, {w / 2, -h / 2}, {w / 2, h / 2}, {-w / 2, h / 2}};
        ScanPoint to[4];
        for (int i = 0; i < 4; ++i) {
            // rotate in 3D: about x (lean back), then about y
            double x = corners[i].x, y = corners[i].y, z = 0;
            double y2 = y * std::cos(ax) - z * std::sin(ax), z2 = y * std::sin(ax) + z * std::cos(ax);
            double x3 = x * std::cos(ay) + z2 * std::sin(ay), z3 = -x * std::sin(ay) + z2 * std::cos(ay);
            const double s = f / (f + z3);
            const double px = x3 * s, py = y2 * s;
            to[i] = {px * std::cos(an) - py * std::sin(an) + iw * d.cx, px * std::sin(an) + py * std::cos(an) + ih * d.cy};
        }
        const ScanPoint from[4] = {{0, 0}, {double(m.width), 0}, {double(m.width), double(m.height)}, {0, double(m.height)}};
        return ScanTransform::quad_to_quad(from, to);
    }

    // The symbol's own corners in the image (the modules' outer corners)
    inline std::vector<ScanPoint> corners(const Modules& m, const Distortion& d, uint32_t iw, uint32_t ih) {
        const ScanTransform t = placement(m, d, iw, ih);
        return {t.apply(0, 0), t.apply(m.width, 0), t.apply(m.width, m.height), t.apply(0, m.height)};
    }

    inline void gaussian_blur(std::vector<double>& p, uint32_t w, uint32_t h, double sigma) {
        if (sigma <= 0.05) {
            return;
        }
        const int r = int(std::ceil(sigma * 3));
        std::vector<double> k(size_t(2 * r + 1));
        double sum = 0;
        for (int i = -r; i <= r; ++i) {
            k[size_t(i + r)] = std::exp(-0.5 * i * i / (sigma * sigma));
            sum += k[size_t(i + r)];
        }
        for (auto& v : k) {
            v /= sum;
        }
        std::vector<double> t(p.size());
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                double a = 0;
                for (int i = -r; i <= r; ++i) {
                    const int xx = std::clamp(int(x) + i, 0, int(w) - 1);
                    a += p[size_t(y) * w + size_t(xx)] * k[size_t(i + r)];
                }
                t[size_t(y) * w + x] = a;
            }
        }
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                double a = 0;
                for (int i = -r; i <= r; ++i) {
                    const int yy = std::clamp(int(y) + i, 0, int(h) - 1);
                    a += t[size_t(yy) * w + x] * k[size_t(i + r)];
                }
                p[size_t(y) * w + x] = a;
            }
        }
    }

    // The scene: symbols (each with its distortion's geometry) over the
    // background, then what is done to the whole image by `d`
    inline sgcl::codec::image render(const std::vector<std::pair<Modules, Distortion>>& symbols, uint32_t iw, uint32_t ih, const Distortion& d) {
        std::mt19937 rng(d.seed);
        const double ink = 128 - 127 * d.contrast, paper = 128 + 127 * d.contrast;
        std::vector<double> p(size_t(iw) * ih, paper);
        // the background
        if (d.background == 1) {
            for (uint32_t y = 0; y < ih; ++y) {
                for (uint32_t x = 0; x < iw; ++x) {
                    p[size_t(y) * iw + x] = paper - 60.0 * d.contrast * x / iw;
                }
            }
        } else if (d.background == 2) {
            std::uniform_int_distribution<int> px(0, int(iw) - 1), py(0, int(ih) - 1), len(3, 14);
            for (int k = 0; k < int(iw * ih / 400); ++k) {
                const int x0 = px(rng), y0 = py(rng), n = len(rng);
                for (int i = 0; i < n; ++i) {
                    for (int t = 0; t < 2; ++t) {
                        const int x = std::min(int(iw) - 1, x0 + i), y = std::min(int(ih) - 1, y0 + t);
                        p[size_t(y) * iw + size_t(x)] = ink;
                    }
                }
            }
        } else if (d.background == 3) {
            std::normal_distribution<double> n(0, 30);
            std::vector<double> coarse(size_t(iw / 8 + 2) * (ih / 8 + 2));
            for (auto& c : coarse) {
                c = n(rng);
            }
            for (uint32_t y = 0; y < ih; ++y) {
                for (uint32_t x = 0; x < iw; ++x) {
                    p[size_t(y) * iw + x] = std::clamp(paper - 40 + coarse[size_t(y / 8) * (iw / 8 + 2) + x / 8], 0.0, 255.0);
                }
            }
        }
        // each symbol: its modules (damaged, mirrored), sampled 4 × 4 a pixel
        for (const auto& [sym, g] : symbols) {
            Modules m = sym;
            if (g.mirror) {
                for (uint32_t y = 0; y < m.height; ++y) {
                    std::reverse(m.dark.begin() + ptrdiff_t(size_t(y) * m.width), m.dark.begin() + ptrdiff_t(size_t(y + 1) * m.width));
                }
            }
            if (g.damage > 0) {
                // blots of 2 × 2 modules turned to the other colour
                std::uniform_int_distribution<int> bx(0, int(m.width) - 1), by(0, int(m.height) - 1);
                const int blots = int(g.damage * m.width * m.height / 4);
                for (int k = 0; k < blots; ++k) {
                    const int x0 = bx(rng), y0 = by(rng);
                    for (int dy = 0; dy < 2; ++dy) {
                        for (int dx = 0; dx < 2; ++dx) {
                            const int x = x0 + dx, y = y0 + dy;
                            if (uint32_t(x) < m.width && uint32_t(y) < m.height) {
                                auto& v = m.dark[size_t(y) * m.width + size_t(x)];
                                v = uint8_t(!v);
                            }
                        }
                    }
                }
            }
            // the plane with the quiet zone round the modules
            Modules framed;
            framed.width = m.width + 2 * m.quiet;
            framed.height = m.height + 2 * m.quiet;
            const ScanTransform to_image = placement(framed, g, iw, ih);
            const ScanTransform to_plane = to_image.inverse();
            // the image's pixels the plane covers
            double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
            for (const auto& c : {to_image.apply(0, 0), to_image.apply(framed.width, 0), to_image.apply(framed.width, framed.height),
                                  to_image.apply(0, framed.height)}) {
                x0 = std::min(x0, c.x);
                x1 = std::max(x1, c.x);
                y0 = std::min(y0, c.y);
                y1 = std::max(y1, c.y);
            }
            const int ix0 = std::max(0, int(x0) - 2), ix1 = std::min(int(iw) - 1, int(x1) + 2);
            const int iy0 = std::max(0, int(y0) - 2), iy1 = std::min(int(ih) - 1, int(y1) + 2);
            const double radius = g.cylinder * framed.width;
            for (int y = iy0; y <= iy1; ++y) {
                for (int x = ix0; x <= ix1; ++x) {
                    double acc = 0;
                    int inside = 0;
                    for (int sy = 0; sy < 4; ++sy) {
                        for (int sx = 0; sx < 4; ++sx) {
                            ScanPoint q = to_plane.apply(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4);
                            if (radius > 0) {
                                // the visible position of a point on the cylinder, back to the surface
                                const double u = (q.x - framed.width / 2.0) / radius;
                                if (std::fabs(u) >= 1) {
                                    continue;
                                }
                                q.x = framed.width / 2.0 + radius * std::asin(u);
                            }
                            if (q.x < 0 || q.y < 0 || q.x >= framed.width || q.y >= framed.height) {
                                continue;
                            }
                            ++inside;
                            acc += m.at(int(std::floor(q.x)) - int(m.quiet), int(std::floor(q.y)) - int(m.quiet)) ? ink : paper;
                        }
                    }
                    if (inside) {
                        double& v = p[size_t(y) * iw + size_t(x)];
                        v = (acc + v * (16 - inside)) / 16;
                    }
                }
            }
        }
        gaussian_blur(p, iw, ih, d.blur * d.module);
        // the light: a gradient across, a band of shadow
        if (d.gradient != 1 || d.shadow) {
            for (uint32_t y = 0; y < ih; ++y) {
                for (uint32_t x = 0; x < iw; ++x) {
                    double f = 1 / d.gradient + (1 - 1 / d.gradient) * double(x) / iw;
                    if (d.shadow && std::fabs(double(y) - ih * 0.45) < ih * 0.08) {
                        f *= 0.45;
                    }
                    p[size_t(y) * iw + x] *= f;
                }
            }
        }
        if (d.noise > 0) {
            std::normal_distribution<double> n(0, d.noise);
            for (auto& v : p) {
                v += n(rng);
            }
        }
        sgcl::codec::image out(iw, ih, sgcl::codec::pixel_format::gray8);
        for (uint32_t y = 0; y < ih; ++y) {
            auto row = out.row(y);
            for (uint32_t x = 0; x < iw; ++x) {
                double v = std::clamp(p[size_t(y) * iw + x], 0.0, 255.0);
                if (d.invert) {
                    v = 255 - v;
                }
                row[x] = sgcl::byte(uint8_t(std::lround(v)));
            }
        }
        if (d.jpeg > 0) {
            sgcl::codec::jpeg::options o;
            o.quality = d.jpeg;
            auto bytes = sgcl::codec::jpeg::encode(out, o);
            if (bytes) {
                auto back = sgcl::codec::decode(*bytes);
                if (back) {
                    out = back->convert(sgcl::codec::pixel_format::gray8);
                }
            }
        }
        return out;
    }

    // One symbol in a scene of iw × ih
    inline sgcl::codec::image render(const Modules& m, uint32_t iw, uint32_t ih, const Distortion& d) {
        return render({{m, d}}, iw, ih, d);
    }
}

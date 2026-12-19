//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/qr_micro.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/qr.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/qr_decoder.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/qr_micro.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    QrMicroCapacity qr_micro_capacity(int v, QrLevel l) noexcept {
        switch (v) {
            case 1: return l == QrLevel::detection ? QrMicroCapacity{20, 2} : QrMicroCapacity{0, 0};
            case 2: return l == QrLevel::low ? QrMicroCapacity{40, 5} : l == QrLevel::medium ? QrMicroCapacity{32, 6} : QrMicroCapacity{0, 0};
            case 3: return l == QrLevel::low ? QrMicroCapacity{84, 6} : l == QrLevel::medium ? QrMicroCapacity{68, 8} : QrMicroCapacity{0, 0};
            case 4:
                return l == QrLevel::low ? QrMicroCapacity{128, 8}
                     : l == QrLevel::medium ? QrMicroCapacity{112, 10}
                     : l == QrLevel::quartile ? QrMicroCapacity{80, 14}
                                              : QrMicroCapacity{0, 0};
            default: return {0, 0};
        }
    }

    int qr_micro_number(int v, QrLevel l) noexcept {
        switch (v) {
            case 1: return 0;
            case 2: return l == QrLevel::low ? 1 : 2;
            case 3: return l == QrLevel::low ? 3 : 4;
            default: return l == QrLevel::low ? 5 : l == QrLevel::medium ? 6 : 7;
        }
    }

    void qr_micro_of_number(int n, int& v, QrLevel& l) noexcept {
        static constexpr int Versions[8] = {1, 2, 2, 3, 3, 4, 4, 4};
        static constexpr QrLevel Levels[8] = {QrLevel::detection, QrLevel::low, QrLevel::medium, QrLevel::low,
                                              QrLevel::medium,    QrLevel::low, QrLevel::medium, QrLevel::quartile};
        v = Versions[n];
        l = Levels[n];
    }

    std::vector<uint32_t> qr_micro_positions(int size) {
        std::vector<uint32_t> out;
        int pass = 0;
        for (int right = size - 1; right >= 1; right -= 2, ++pass) {
            for (int v = 0; v < size; ++v) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = pass % 2 == 0;
                    const int y = upward ? size - 1 - v : v;
                    if (x >= 1 && !qr_micro_function(x, y)) {
                        out.push_back(uint32_t(y * size + x));
                    }
                }
            }
        }
        return out;
    }

    void qr_micro_build(QrSymbol& s, const std::vector<uint8_t>& data, int v, QrLevel l, int forced_mask) {
        const int size = 9 + 2 * v;   // M1 11 × 11 … M4 17 × 17
        const QrMicroCapacity cap = qr_micro_capacity(v, l);
        const bool half = cap.data_bits % 8 != 0;
        // the check words: the generator with roots a^0..a^(n-1)
        std::vector<uint8_t> g = qr_rs_generator(cap.ecc);
        std::vector<uint8_t> ecc(size_t(cap.ecc));
        qr_rs_remainder(data.data(), data.size(), g, ecc.data());
        // the bit stream: the data's bits (the half codeword's four), the checks
        std::vector<uint8_t> bits;
        for (size_t i = 0; i < data.size(); ++i) {
            const int n = half && i + 1 == data.size() ? 4 : 8;
            for (int k = 7; k >= 8 - n; --k) {
                bits.push_back(uint8_t((data[i] >> k) & 1));
            }
        }
        for (uint8_t e : ecc) {
            for (int k = 7; k >= 0; --k) {
                bits.push_back(uint8_t((e >> k) & 1));
            }
        }
        s.micro = true;
        s.version = v;
        s.level = l;
        s.size = size;
        std::vector<uint8_t> base(size_t(size) * size, 0);
        // the finder, its separator light
        for (int y = 0; y < 7; ++y) {
            for (int x = 0; x < 7; ++x) {
                const int d = std::max(std::abs(x - 3), std::abs(y - 3));
                base[size_t(y) * size + x] = uint8_t(d != 2);
            }
        }
        // the timing patterns
        for (int i = 8; i < size; ++i) {
            base[size_t(i)] = uint8_t(i % 2 == 0);
            base[size_t(i) * size] = uint8_t(i % 2 == 0);
        }
        const std::vector<uint32_t> at = qr_micro_positions(size);
        for (size_t i = 0; i < bits.size() && i < at.size(); ++i) {
            base[at[i]] = bits[i];
        }
        auto masked = [&](int m) {
            std::vector<uint8_t> d = base;
            for (uint32_t p : at) {
                const int x = int(p % uint32_t(size)), y = int(p / uint32_t(size));
                d[p] ^= uint8_t(qr_micro_flips(m, x, y));
            }
            const uint32_t f = qr_micro_format(qr_micro_number(v, l), m);
            for (int i = 0; i < 15; ++i) {
                int x, y;
                qr_micro_format_at(i, x, y);
                d[size_t(y) * size + x] = uint8_t((f >> i) & 1);
            }
            return d;
        };
        int mask = forced_mask;
        if (mask < 0) {
            // the darkest edges: the smaller of the right column's and the
            // bottom row's dark modules × 16 and the larger
            long best = -1;
            for (int m = 0; m < 4; ++m) {
                const std::vector<uint8_t> d = masked(m);
                long right = 0, bottom = 0;
                for (int i = 1; i < size; ++i) {
                    right += d[size_t(i) * size + size - 1];
                    bottom += d[size_t(size - 1) * size + i];
                }
                const long score = std::min(right, bottom) * 16 + std::max(right, bottom);
                if (score > best) {
                    best = score;
                    mask = m;
                }
            }
        }
        s.mask = mask;
        s.dark = masked(mask);
    }

    long long qr_micro_bits_of(const std::vector<QrSegment>& segs, int v) noexcept {
        long long n = 0;
        for (const auto& g : segs) {
            const int cb = qr_micro_count_bits(g.mode, v);
            if (g.mode == QrMode::eci || cb == 0 || g.count >= (1u << cb)) {
                return -1;
            }
            n += qr_micro_mode_bits(v) + cb + static_cast<long long>(g.bits.size());
        }
        return n;
    }

    std::vector<uint8_t> qr_micro_codewords(const std::vector<QrSegment>& segs, int v, QrLevel l) {
        const QrMicroCapacity cap = qr_micro_capacity(v, l);
        std::vector<bool> stream;
        for (const auto& g : segs) {
            static constexpr uint32_t Indicator[4] = {0, 1, 2, 3};
            qr_append(stream, Indicator[int(g.mode)], qr_micro_mode_bits(v));
            qr_append(stream, g.count, qr_micro_count_bits(g.mode, v));
            stream.insert(stream.end(), g.bits.begin(), g.bits.end());
        }
        const size_t capacity = size_t(cap.data_bits);
        const int terminator = 2 * v + 1;
        qr_append(stream, 0, int(std::min<size_t>(size_t(terminator), capacity - stream.size())));
        // to a codeword boundary (the half codeword's four bits too)
        while (stream.size() < capacity && (stream.size() % 8) && !(capacity % 8 && stream.size() == capacity - 4)) {
            stream.push_back(false);
        }
        for (uint32_t pad = 0xEC; stream.size() + 8 <= capacity; pad ^= 0xEC ^ 0x11) {
            qr_append(stream, pad, 8);
        }
        while (stream.size() < capacity) {
            stream.push_back(false);   // the half codeword's pad: 0000
        }
        std::vector<uint8_t> data((capacity + 7) / 8, 0);
        for (size_t i = 0; i < capacity; ++i) {
            data[i >> 3] = uint8_t(data[i >> 3] | (stream[i] ? 0x80 >> (i & 7) : 0));
        }
        return data;
    }

    bool qr_micro_parse(const std::vector<uint8_t>& data, int data_bits, int v, ScanFound& found) {
        ScanBitReader r(data);
        size_t used = 0;
        static constexpr char Alnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
        auto take = [&](int n, uint32_t& x) {
            if (used + size_t(n) > size_t(data_bits) || !r.read(n, x)) {
                return false;
            }
            used += size_t(n);
            return true;
        };
        const int mb = qr_micro_mode_bits(v);
        while (true) {
            // the terminator, or what is left too short for a segment's header
            if (size_t(data_bits) - used < size_t(mb + qr_micro_count_bits(QrMode::numeric, v))) {
                break;
            }
            uint32_t mode = 0;
            if (mb && !take(mb, mode)) {
                break;
            }
            static constexpr QrMode Modes[4] = {QrMode::numeric, QrMode::alphanumeric, QrMode::byte, QrMode::kanji};
            const QrMode m = Modes[mode & 3];
            const int cb = qr_micro_count_bits(m, v);
            uint32_t count;
            if (!cb || !take(cb, count)) {
                return false;
            }
            if (count == 0) {
                if (mode == 0) {
                    break;   // the terminator's zeros
                }
                continue;
            }
            std::string s;
            switch (m) {
                case QrMode::numeric:
                    for (uint32_t k = 0; k < count; k += 3) {
                        const uint32_t n = std::min<uint32_t>(3, count - k);
                        uint32_t x;
                        if (!take(int(n * 3 + 1), x) || x >= (n == 3 ? 1000u : n == 2 ? 100u : 10u)) {
                            return false;
                        }
                        char d[3];
                        for (int t = int(n) - 1; t >= 0; --t) {
                            d[t] = char('0' + x % 10);
                            x /= 10;
                        }
                        s.append(d, n);
                    }
                    found.add(s, -1);
                    break;
                case QrMode::alphanumeric:
                    for (uint32_t k = 0; k < count; k += 2) {
                        uint32_t x;
                        if (k + 1 < count) {
                            if (!take(11, x) || x >= 45 * 45) {
                                return false;
                            }
                            s += Alnum[x / 45];
                            s += Alnum[x % 45];
                        } else {
                            if (!take(6, x) || x >= 45) {
                                return false;
                            }
                            s += Alnum[x];
                        }
                    }
                    found.add(s, -1);
                    break;
                case QrMode::byte:
                    for (uint32_t k = 0; k < count; ++k) {
                        uint32_t x;
                        if (!take(8, x)) {
                            return false;
                        }
                        s += char(x);
                    }
                    found.add(s, -1);
                    break;
                default:
                    for (uint32_t k = 0; k < count; ++k) {
                        uint32_t x;
                        if (!take(13, x)) {
                            return false;
                        }
                        const uint32_t c = qr_kanji_sjis(x);
                        s += char(c >> 8);
                        s += char(c & 0xFF);
                    }
                    found.add(s, 20);
                    break;
            }
        }
        return true;
    }

    bool qr_micro_decode_grid(const std::vector<uint8_t>& m, int size, QrRead& out) {
        auto at = [&](int x, int y) { return uint32_t(m[size_t(y) * size + x]); };
        uint32_t f = 0;
        for (int i = 0; i < 15; ++i) {
            int x, y;
            qr_micro_format_at(i, x, y);
            f |= at(x, y) << i;
        }
        int best = -1, distance = 16;
        for (int number = 0; number < 8; ++number) {
            for (int mask = 0; mask < 4; ++mask) {
                const int d = std::popcount(qr_micro_format(number, mask) ^ f);
                if (d < distance) {
                    distance = d;
                    best = number << 2 | mask;
                }
            }
        }
        if (distance > 3) {
            return false;
        }
        int v;
        QrLevel l;
        qr_micro_of_number(best >> 2, v, l);
        const int mask = best & 3;
        if (9 + 2 * v != size) {
            return false;
        }
        const QrMicroCapacity cap = qr_micro_capacity(v, l);
        const bool half = cap.data_bits % 8 != 0;
        const size_t data_words = size_t(cap.data_bits + 7) / 8;
        const std::vector<uint32_t> positions = qr_micro_positions(size);
        std::vector<unsigned> words(data_words + size_t(cap.ecc), 0);
        size_t bit = 0;
        auto next = [&]() {
            const uint32_t p = positions[bit++];
            const int x = int(p % uint32_t(size)), y = int(p / uint32_t(size));
            return at(x, y) ^ uint32_t(qr_micro_flips(mask, x, y));
        };
        for (size_t i = 0; i < words.size(); ++i) {
            const int n = half && i + 1 == data_words ? 4 : 8;
            unsigned w = 0;
            for (int k = 0; k < n; ++k) {
                if (bit >= positions.size()) {
                    return false;
                }
                w = w << 1 | next();
            }
            words[i] = n == 4 ? w << 4 : w;
        }
        static const std::vector<size_t> none;
        // M1 only detects: its two words must be right as they are
        const size_t limit = v == 1 ? 0 : size_t(cap.ecc);
        if (rs_correct(gf_qr(), words, size_t(cap.ecc), 0, none, limit) < 0) {
            return false;
        }
        std::vector<uint8_t> data(data_words);
        for (size_t i = 0; i < data_words; ++i) {
            data[i] = uint8_t(words[i]);
        }
        ScanFound found;
        if (!qr_micro_parse(data, cap.data_bits, v, found)) {
            return false;
        }
        qr_micro_build(out.symbol, data, v, l, mask);
        out.found = std::move(found);
        return true;
    }

    bool qr_micro_attempt(const ScanBits& b, const QrFinder& f, ScanBudget& budget, QrRead& out, bool& located) {
        const ScanPoint c{f.x, f.y};
        const double m = f.module;
        static constexpr int Turns[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int t = 0; t < 4; ++t) {
            for (int mirror = 0; mirror < 2; ++mirror) {
                const ScanPoint ux{Turns[t][0] * m, Turns[t][1] * m};
                ScanPoint uy{-ux.y, ux.x};
                if (mirror) {
                    uy = uy * -1;
                }
                // module (x, y) centre, the finder's centre at (3.5, 3.5)
                auto point = [&](double x, double y) { return c + ux * (x - 3.5) + uy * (y - 3.5); };
                auto dark = [&](double x, double y) {
                    const ScanPoint p = point(x, y);
                    return b.get(int(std::floor(p.x)), int(std::floor(p.y)));
                };
                for (int size = 17; size >= 11; size -= 2) {
                    bool ok = !dark(size + 0.5, 0.5) && !dark(0.5, size + 0.5);
                    for (int i = 8; i < size && ok; ++i) {
                        ok = dark(i + 0.5, 0.5) == (i % 2 == 0) && dark(0.5, i + 0.5) == (i % 2 == 0);
                    }
                    if (!ok) {
                        continue;
                    }
                    if (!budget.spend(uint64_t(size) * size + 64)) {
                        return false;
                    }
                    // the map: the finder's centre, the timing patterns' last dark modules, the affine corner
                    const double e = size - 1 + 0.5;
                    const ScanPoint from[4] = {{3.5, 3.5}, {e, 0.5}, {e, e}, {0.5, e}};
                    const ScanPoint to[4] = {point(3.5, 3.5), point(e, 0.5), point(e, e), point(0.5, e)};
                    const ScanTransform map = ScanTransform::quad_to_quad(from, to);
                    std::vector<uint8_t> grid(size_t(size) * size);
                    for (int y = 0; y < size; ++y) {
                        for (int x = 0; x < size; ++x) {
                            const ScanPoint p = map.apply(x + 0.5, y + 0.5);
                            grid[size_t(y) * size + x] = uint8_t(b.get(int(std::floor(p.x)), int(std::floor(p.y))));
                        }
                    }
                    located = true;
                    if (qr_micro_decode_grid(grid, size, out)) {
                        out.found.corners[0] = map.apply(0, 0);
                        out.found.corners[1] = map.apply(size, 0);
                        out.found.corners[2] = map.apply(size, size);
                        out.found.corners[3] = map.apply(0, size);
                        return true;
                    }
                }
            }
        }
        return false;
    }

    std::vector<QrRead> qr_read(const ScanLuma& luma, bool fast, size_t want, ScanStatus& status) {
        std::vector<QrRead> results;
        ScanBudget budget(scan_budget_of(luma), luma.width, luma.height);
        scan_cascade(luma, fast, budget, [&](const ScanPass& p) {
            std::vector<QrFinder> alone;
            qr_scan(p, want, results, status, alone);
            for (const QrFinder& f : alone) {
                if (want && results.size() >= want) {
                    break;
                }
                QrRead r;
                bool located = false;
                if (!qr_micro_attempt(*p.bits, f, budget, r, located)) {
                    continue;   // a lone finder is no evidence of a damaged symbol
                }
                for (auto& c : r.found.corners) {
                    c = c * p.scale;
                }
                if (!scan_seen(results, r.found.centre(), r.found.size(), budget)) {
                    results.push_back(std::move(r));
                }
            }
            return !results.empty();
        });
        return results;
    }
}

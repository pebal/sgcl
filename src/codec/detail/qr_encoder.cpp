//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/qr_encoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/qr.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/qr_kanji.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    int qr_kanji(uint32_t c) noexcept {
        const auto* first = std::begin(QrKanjiTable);
        const auto* last = std::end(QrKanjiTable);
        const auto* it = std::lower_bound(first, last, c, [](const QrKanji& k, uint32_t v) { return k.code_point < v; });
        return it != last && it->code_point == c ? int(it->value) : -1;
    }

    std::vector<QrSegment> qr_segments(const std::string_view& text, const std::vector<QrChar>& chars, int version, bool kanji) {
        const size_t n = chars.size();
        constexpr int Modes = 4;
        constexpr uint32_t Infinite = 0x3FFFFFFF;
        std::vector<std::array<uint32_t, Modes>> cost(n);
        std::vector<std::array<uint8_t, Modes>> from(n);
        uint32_t header[Modes];
        for (int m = 0; m < Modes; ++m) {
            header[m] = uint32_t(4 + qr_count_bits(QrMode(m), version)) * 6;
        }
        for (size_t i = 0; i < n; ++i) {
            const uint32_t c = chars[i].code_point;
            uint32_t each[Modes] = {Infinite, Infinite, uint32_t(chars[i].length) * 48, Infinite};
            if (c >= '0' && c <= '9') {
                each[0] = 20;
            }
            if (qr_alnum(c) >= 0) {
                each[1] = 33;
            }
            if (kanji && chars[i].length > 1 && qr_kanji(c) >= 0) {
                each[3] = 78;
            }
            for (int m = 0; m < Modes; ++m) {
                if (each[m] == Infinite) {
                    cost[i][m] = Infinite;
                    continue;
                }
                if (i == 0) {
                    cost[i][m] = header[m] + each[m];
                    from[i][m] = uint8_t(m);
                    continue;
                }
                uint32_t best = Infinite;
                uint8_t via = 0;
                for (int k = 0; k < Modes; ++k) {
                    if (cost[i - 1][k] == Infinite) {
                        continue;
                    }
                    // the same mode goes on; another ends here, its bits
                    // whole, and this one starts with its header
                    const uint32_t c2 = k == m ? cost[i - 1][k] : (cost[i - 1][k] + 5) / 6 * 6 + header[m];
                    if (c2 < best) {
                        best = c2;
                        via = uint8_t(k);
                    }
                }
                cost[i][m] = best + each[m];
                from[i][m] = via;
            }
        }
        std::vector<QrSegment> out;
        if (n == 0) {
            return out;
        }
        // the cheapest end, then back to the start
        int m = 0;
        for (int k = 1; k < Modes; ++k) {
            if ((cost[n - 1][k] + 5) / 6 < (cost[n - 1][m] + 5) / 6) {
                m = k;
            }
        }
        std::vector<uint8_t> modes(n);
        for (size_t i = n; i-- > 0;) {
            modes[i] = uint8_t(m);
            m = from[i][m];
        }
        // the runs of one mode, encoded
        for (size_t i = 0; i < n;) {
            size_t j = i;
            while (j < n && modes[j] == modes[i]) {
                ++j;
            }
            QrSegment s{QrMode(modes[i]), 0, {}};
            switch (s.mode) {
                case QrMode::numeric:
                    s.count = uint32_t(j - i);
                    for (size_t k = i; k < j; k += 3) {
                        const size_t len = std::min<size_t>(3, j - k);
                        uint32_t v = 0;
                        for (size_t t = 0; t < len; ++t) {
                            v = v * 10 + (chars[k + t].code_point - '0');
                        }
                        qr_append(s.bits, v, int(len * 3 + 1));
                    }
                    break;
                case QrMode::alphanumeric:
                    s.count = uint32_t(j - i);
                    for (size_t k = i; k < j; k += 2) {
                        if (k + 1 < j) {
                            qr_append(s.bits, uint32_t(qr_alnum(chars[k].code_point) * 45 + qr_alnum(chars[k + 1].code_point)), 11);
                        } else {
                            qr_append(s.bits, uint32_t(qr_alnum(chars[k].code_point)), 6);
                        }
                    }
                    break;
                case QrMode::byte:
                    for (size_t k = i; k < j; ++k) {
                        for (uint32_t t = 0; t < chars[k].length; ++t) {
                            qr_append(s.bits, uint8_t(text[chars[k].at + t]), 8);
                            ++s.count;
                        }
                    }
                    break;
                default:
                    s.count = uint32_t(j - i);
                    for (size_t k = i; k < j; ++k) {
                        qr_append(s.bits, uint32_t(qr_kanji(chars[k].code_point)), 13);
                    }
                    break;
            }
            out.push_back(std::move(s));
            i = j;
        }
        return out;
    }

    long long qr_bits_of(const std::vector<QrSegment>& segs, int version) noexcept {
        long long n = 0;
        for (const auto& s : segs) {
            if (s.mode == QrMode::eci) {
                n += 4 + static_cast<long long>(s.bits.size());
                continue;
            }
            const int cb = qr_count_bits(s.mode, version);
            if (s.count >= (1u << cb)) {
                return -1;
            }
            n += 4 + cb + static_cast<long long>(s.bits.size());
        }
        return n;
    }

    std::vector<uint8_t> qr_rs_generator(int n) {
        std::vector<uint8_t> g(size_t(n), 0);
        g[size_t(n) - 1] = 1;
        uint8_t root = 1;
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                g[size_t(j)] = qr_gf_mul(g[size_t(j)], root);
                if (j + 1 < n) {
                    g[size_t(j)] ^= g[size_t(j) + 1];
                }
            }
            root = qr_gf_mul(root, 0x02);
        }
        return g;
    }

    void qr_rs_remainder(const uint8_t* data, size_t n, const std::vector<uint8_t>& g, uint8_t* out) noexcept {
        const size_t d = g.size();
        std::fill(out, out + d, uint8_t(0));
        for (size_t i = 0; i < n; ++i) {
            const uint8_t factor = data[i] ^ out[0];
            std::copy(out + 1, out + d, out);
            out[d - 1] = 0;
            for (size_t j = 0; j < d; ++j) {
                out[j] ^= qr_gf_mul(g[j], factor);
            }
        }
    }

    void QrSymbol::build(const std::vector<uint8_t>& data, int v, QrLevel l, int forced_mask) {
        version = v;
        level = l;
        micro = false;
        size = 17 + 4 * v;
        dark.assign(size_t(size) * size, 0);
        _function.assign(size_t(size) * size, 0);
        _function_patterns();
        const std::vector<uint8_t> all = _interleaved(data);
        _place(all);
        // the data modules and where each falls in the masks' period
        // (x mod 6, y mod 12 decide every pattern)
        _data.clear();
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const size_t at = size_t(y) * size + size_t(x);
                if (!_function[at]) {
                    _data.push_back(uint32_t(at) << 7 | uint32_t(y % 12) << 3 | uint32_t(x % 6));
                }
            }
        }
        if (forced_mask >= 0) {
            mask = forced_mask;
        } else {
            const std::vector<uint8_t> unmasked = dark;
            long best = -1;
            for (int m = 0; m < 8; ++m) {
                _apply_mask(m);
                _format(m);
                const long p = penalty();
                if (best < 0 || p < best) {
                    best = p;
                    mask = m;
                }
                dark = unmasked;
            }
        }
        _apply_mask(mask);
        _format(mask);
    }

    long QrSymbol::penalty() const {
        const size_t n = size_t(size);
        // the columns as rows, so that both passes read memory in order
        std::vector<uint8_t> columns(n * n);
        for (size_t y = 0; y < n; ++y) {
            for (size_t x = 0; x < n; ++x) {
                columns[x * n + y] = dark[y * n + x];
            }
        }
        long result = 0;
        const std::vector<uint8_t>* passes[2] = {&dark, &columns};
        for (const std::vector<uint8_t>* lines : passes) {
            for (size_t a = 0; a < n; ++a) {
                const uint8_t* line = lines->data() + a * n;
                // N1: runs; N3 in a window of the last 15 modules, the
                // newest in bit 0: a core 1011101 that ends 4 modules
                // back with 0000 after it, or one that ends here with
                // 0000 before it, once when both
                uint32_t window = 0;
                size_t run = 1;
                for (size_t i = 0; i < n; ++i) {
                    const uint8_t c = line[i];
                    if (i > 0) {
                        if (c == line[i - 1]) {
                            ++run;
                        } else {
                            if (run >= 5) {
                                result += long(run) - 2;
                            }
                            run = 1;
                        }
                    }
                    window = (window << 1 | c) & 0x7FFF;
                    // the core ending here, light before it
                    const bool before = i >= 10 && (window & 0x7FF) == 0x05D;
                    // the core ending 4 back, light after it
                    const bool after = i >= 10 && (window & 0x7FF) == 0x5D0;
                    const bool both = i >= 14 && window == 0x05D0;
                    result += (long(before) + long(after) - long(both)) * 40;
                }
                if (run >= 5) {
                    result += long(run) - 2;
                }
            }
        }
        // N2: blocks of 2 x 2 of one color
        for (size_t y = 0; y + 1 < n; ++y) {
            const uint8_t* r0 = dark.data() + y * n;
            const uint8_t* r1 = r0 + n;
            for (size_t x = 0; x + 1 < n; ++x) {
                const unsigned sum = unsigned(r0[x]) + r0[x + 1] + r1[x] + r1[x + 1];
                result += (sum == 0 || sum == 4) ? 3 : 0;
            }
        }
        // N4
        long dark_count = 0;
        for (uint8_t d : dark) {
            dark_count += d;
        }
        const long total = long(n * n);
        result += std::labs(dark_count * 20 - total * 10) / total * 10;
        return result;
    }

    void QrSymbol::_finder(int cx, int cy) noexcept {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int x = cx + dx, y = cy + dy;
                if (x < 0 || y < 0 || x >= size || y >= size) {
                    continue;
                }
                const int dist = std::max(std::abs(dx), std::abs(dy));
                _set(x, y, dist != 2 && dist != 4);
            }
        }
    }

    void QrSymbol::_alignment(int cx, int cy) noexcept {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                _set(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
            }
        }
    }

    auto QrSymbol::_alignment_positions() const -> std::vector<int> {
        std::vector<int> out;
        if (version == 1) {
            return out;
        }
        const int count = version / 7 + 2;
        const int step = (version * 8 + count * 3 + 5) / (count * 4 - 4) * 2;
        out.resize(size_t(count));
        out[0] = 6;
        for (int i = count - 1, pos = size - 7; i >= 1; --i, pos -= step) {
            out[size_t(i)] = pos;
        }
        return out;
    }

    void QrSymbol::_function_patterns() {
        // timing patterns
        for (int i = 0; i < size; ++i) {
            _set(6, i, i % 2 == 0);
            _set(i, 6, i % 2 == 0);
        }
        // finders with their separators
        _finder(3, 3);
        _finder(size - 4, 3);
        _finder(3, size - 4);
        // alignment patterns, but where a finder is
        const std::vector<int> pos = _alignment_positions();
        const size_t n = pos.size();
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0)) {
                    continue;
                }
                _alignment(pos[i], pos[j]);
            }
        }
        // the format areas reserved (written last) and the version
        _format(0);
        _version();
    }

    void QrSymbol::_format(int m) noexcept {
        static constexpr int level_bits[4] = {1, 0, 3, 2};
        const uint32_t data = uint32_t(level_bits[int(level)]) << 3 | uint32_t(m);
        uint32_t rem = data;
        for (int i = 0; i < 10; ++i) {
            rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        }
        const uint32_t bits = ((data << 10) | rem) ^ 0x5412;
        auto bit = [&](int i) { return ((bits >> i) & 1) != 0; };
        // around the top left finder
        for (int i = 0; i <= 5; ++i) {
            _set(8, i, bit(i));
        }
        _set(8, 7, bit(6));
        _set(8, 8, bit(7));
        _set(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) {
            _set(14 - i, 8, bit(i));
        }
        // the copy beside the other two
        for (int i = 0; i < 8; ++i) {
            _set(size - 1 - i, 8, bit(i));
        }
        for (int i = 8; i < 15; ++i) {
            _set(8, size - 15 + i, bit(i));
        }
        _set(8, size - 8, true);   // the dark module
    }

    void QrSymbol::_version() noexcept {
        if (version < 7) {
            return;
        }
        uint32_t rem = uint32_t(version);
        for (int i = 0; i < 12; ++i) {
            rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        }
        const uint32_t bits = uint32_t(version) << 12 | rem;
        for (int i = 0; i < 18; ++i) {
            const bool b = ((bits >> i) & 1) != 0;
            const int a = size - 11 + i % 3, c = i / 3;
            _set(a, c, b);
            _set(c, a, b);
        }
    }

    auto QrSymbol::_interleaved(const std::vector<uint8_t>& data) const -> std::vector<uint8_t> {
        const int blocks = QrTables::blocks[int(level)][version];
        const int ecc = QrTables::ecc_per_block[int(level)][version];
        const int raw = qr_raw_modules(version) / 8;
        const int short_blocks = blocks - raw % blocks;
        const int short_len = raw / blocks;   // codewords of a short block, ecc included
        const std::vector<uint8_t> g = qr_rs_generator(ecc);
        std::vector<std::vector<uint8_t>> parts(static_cast<size_t>(blocks));
        size_t k = 0;
        for (int i = 0; i < blocks; ++i) {
            const size_t len = size_t(short_len - ecc + (i < short_blocks ? 0 : 1));
            std::vector<uint8_t>& b = parts[size_t(i)];
            b.assign(data.begin() + ptrdiff_t(k), data.begin() + ptrdiff_t(k + len));
            k += len;
            std::vector<uint8_t> e(static_cast<size_t>(ecc));
            qr_rs_remainder(b.data(), b.size(), g, e.data());
            if (i < short_blocks) {
                b.push_back(0);   // a gap where the long blocks have one more data codeword
            }
            b.insert(b.end(), e.begin(), e.end());
        }
        std::vector<uint8_t> out;
        out.reserve(size_t(raw));
        for (size_t i = 0; i < parts[0].size(); ++i) {
            for (int j = 0; j < blocks; ++j) {
                if (i != size_t(short_len - ecc) || j >= short_blocks) {
                    out.push_back(parts[size_t(j)][i]);
                }
            }
        }
        return out;
    }

    void QrSymbol::_place(const std::vector<uint8_t>& codewords) noexcept {
        size_t i = 0;
        const size_t total = codewords.size() * 8;
        for (int right = size - 1; right >= 1; right -= 2) {
            if (right == 6) {
                right = 5;
            }
            for (int v = 0; v < size; ++v) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size - 1 - v : v;
                    if (_function[size_t(y) * size + size_t(x)]) {
                        continue;
                    }
                    if (i < total) {
                        dark[size_t(y) * size + size_t(x)] = (codewords[i >> 3] >> (7 - (i & 7))) & 1;
                        ++i;
                    }
                }
            }
        }
    }

    void QrSymbol::_apply_mask(int m) noexcept {
        static constexpr MaskTable table;
        const uint8_t* f = table.flips[m];
        for (uint32_t d : _data) {
            dark[d >> 7] ^= f[d & 0x7F];
        }
    }

    void QrSymbol::layout(int v) {
        version = v;
        size = 17 + 4 * v;
        micro = false;
        dark.assign(size_t(size) * size, 0);
        _function.assign(size_t(size) * size, 0);
        _function_patterns();
    }

    auto QrSymbol::data_positions() const -> std::vector<uint32_t> {
        std::vector<uint32_t> out;
        out.reserve(size_t(qr_raw_modules(version)));
        for (int right = size - 1; right >= 1; right -= 2) {
            if (right == 6) {
                right = 5;
            }
            for (int v = 0; v < size; ++v) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size - 1 - v : v;
                    if (!_function[size_t(y) * size + size_t(x)]) {
                        out.push_back(uint32_t(y * size + x));
                    }
                }
            }
        }
        return out;
    }
}

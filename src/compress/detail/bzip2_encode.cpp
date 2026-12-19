//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/bzip2_encode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bzip2_encode.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    void bzip2_sais(const int32_t* s, int32_t* sa, int32_t n, int32_t k) noexcept {
        std::vector<uint8_t> stype(static_cast<size_t>(n));   // 1: S, 0: L
        stype[size_t(n - 1)] = 1;
        for (int32_t i = n - 2; i >= 0; --i) {
            stype[size_t(i)] = s[i] < s[i + 1] || (s[i] == s[i + 1] && stype[size_t(i + 1)]);
        }
        auto lms = [&](int32_t i) noexcept { return i > 0 && stype[size_t(i)] && !stype[size_t(i - 1)]; };
        std::vector<int32_t> count(size_t(k) + 1, 0);
        for (int32_t i = 0; i < n; ++i) {
            ++count[size_t(s[i])];
        }
        std::vector<int32_t> bucket(static_cast<size_t>(k));
        auto starts = [&]() noexcept {
            int32_t sum = 0;
            for (int32_t c = 0; c < k; ++c) {
                bucket[size_t(c)] = sum;
                sum += count[size_t(c)];
            }
        };
        auto ends = [&]() noexcept {
            int32_t sum = 0;
            for (int32_t c = 0; c < k; ++c) {
                sum += count[size_t(c)];
                bucket[size_t(c)] = sum;
            }
        };
        auto induce = [&]() noexcept {
            starts();
            for (int32_t i = 0; i < n; ++i) {
                const int32_t j = sa[i] - 1;
                if (sa[i] > 0 && !stype[size_t(j)]) {
                    sa[bucket[size_t(s[j])]++] = j;
                }
            }
            ends();
            for (int32_t i = n - 1; i >= 0; --i) {
                const int32_t j = sa[i] - 1;
                if (sa[i] > 0 && stype[size_t(j)]) {
                    sa[--bucket[size_t(s[j])]] = j;
                }
            }
        };
        // the LMS suffixes at their buckets' ends, induced: the LMS substrings sorted
        std::fill(sa, sa + n, -1);
        ends();
        for (int32_t i = 1; i < n; ++i) {
            if (lms(i)) {
                sa[--bucket[size_t(s[i])]] = i;
            }
        }
        induce();
        // the sorted LMS substrings to the front, named
        int32_t n1 = 0;
        for (int32_t i = 0; i < n; ++i) {
            if (lms(sa[i])) {
                sa[n1++] = sa[i];
            }
        }
        std::fill(sa + n1, sa + n, -1);
        int32_t names = 0;
        int32_t prev = -1;
        for (int32_t i = 0; i < n1; ++i) {
            const int32_t pos = sa[i];
            bool differ = false;
            for (int32_t d = 0; d < n; ++d) {
                if (prev == -1 || s[pos + d] != s[prev + d] || stype[size_t(pos + d)] != stype[size_t(prev + d)]) {
                    differ = true;
                    break;
                }
                if (d > 0 && (lms(pos + d) || lms(prev + d))) {
                    break;
                }
            }
            if (differ) {
                ++names;
                prev = pos;
            }
            sa[n1 + pos / 2] = names - 1;
        }
        for (int32_t i = n - 1, j = n - 1; i >= n1; --i) {
            if (sa[i] >= 0) {
                sa[j--] = sa[i];
            }
        }
        // the reduced string's suffixes sorted: by recursion, or at once
        int32_t* const s1 = sa + n - n1;
        if (names < n1) {
            std::vector<int32_t> copy(s1, s1 + n1);
            // the reduced string is at most half of this one (no two LMS
            // positions are neighbours: n1 <= n / 2), and the first string
            // at most twice the largest block and its end, 2 × 899981 + 1 <
            // 2^21 (bzip2_bwt): 20 calls under the first at most, a frame
            // of a few words (the vectors' memory is the heap's), whatever
            // the data; 128 KB: CompressRecursionRows.Bzip2SuffixSortOnASmallStack
            // rules-lint: ok depth <= 21 levels: each level at most half the last, the first < 2^21 symbols (a level-9 block twice)
            bzip2_sais(copy.data(), sa, n1, names);
        } else {
            for (int32_t i = 0; i < n1; ++i) {
                sa[s1[i]] = i;
            }
        }
        // the LMS suffixes in their order, induced into the whole
        for (int32_t i = 1, j = 0; i < n; ++i) {
            if (lms(i)) {
                s1[j++] = i;
            }
        }
        for (int32_t i = 0; i < n1; ++i) {
            sa[i] = s1[sa[i]];
        }
        std::fill(sa + n1, sa + n, -1);
        ends();
        for (int32_t i = n1 - 1; i >= 0; --i) {
            const int32_t j = sa[i];
            sa[i] = -1;
            sa[--bucket[size_t(s[j])]] = j;
        }
        induce();
    }

    int32_t bzip2_least_rotation(const uint8_t* tt, int32_t n, std::vector<int32_t>& f) noexcept {
        f.assign(size_t(2 * n), -1);
        int32_t k = 0;
        for (int32_t j = 1; j < 2 * n; ++j) {
            const uint8_t sj = tt[j];
            int32_t i = f[size_t(j - k - 1)];
            while (i != -1 && sj != tt[k + i + 1]) {
                if (sj < tt[k + i + 1]) {
                    k = j - i - 1;
                }
                i = f[size_t(i)];
            }
            if (sj != tt[k + i + 1]) {   // i == -1
                if (sj < tt[k]) {
                    k = j;
                }
                f[size_t(j - k)] = -1;
            } else {
                f[size_t(j - k)] = i + 1;
            }
        }
        return k % n;
    }

    uint32_t bzip2_bwt(const uint8_t* block, int32_t n, uint8_t* last, std::vector<int32_t>& s, std::vector<int32_t>& sa,
                              std::vector<uint8_t>& tt) noexcept {
        tt.resize(size_t(2 * n) + 1);
        std::copy(block, block + n, tt.data());
        std::copy(block, block + n, tt.data() + n);
        const int32_t r = bzip2_least_rotation(tt.data(), n, sa);
        const uint8_t* const w = tt.data() + r;   // the turned block, w[0, n) (and on, for the doubled form)
        // whether the turned block is a power of a shorter word: its least
        // period (the length less its longest border, by the prefix
        // function) divides it
        bool periodic = false;
        {
            std::vector<int32_t>& pi = s;   // borrowed before it holds the string
            pi.assign(size_t(n), 0);
            for (int32_t i = 1; i < n; ++i) {
                int32_t k = pi[size_t(i - 1)];
                const uint8_t c = w[i];
                while (k > 0 && c != w[k]) {
                    k = pi[size_t(k - 1)];
                }
                if (c == w[k]) {
                    ++k;
                }
                pi[size_t(i)] = k;
            }
            const int32_t period = n - pi[size_t(n - 1)];
            periodic = period < n && n % period == 0;
        }
        const int32_t copies = periodic ? 2 : 1;
        const int32_t m = copies * n + 1;
        s.resize(size_t(m));
        sa.resize(size_t(m));
        for (int32_t c = 0; c < copies; ++c) {
            for (int32_t i = 0; i < n; ++i) {
                s[size_t(c * n + i)] = int32_t(w[i]) + 1;
            }
        }
        s[size_t(m - 1)] = 0;
        bzip2_sais(s.data(), sa.data(), m, 257);
        uint32_t orig = 0;
        int32_t k = 0;
        const int32_t back = n - r;   // the rotation from 0 of the block is w's from back (mod n)
        for (int32_t i = 0; i < m; ++i) {
            const int32_t q = sa[size_t(i)];
            if (q < n) {
                if (q == back % n) {
                    orig = uint32_t(k);
                }
                last[k++] = w[q == 0 ? n - 1 : q - 1];
            }
        }
        return orig;
    }

    void Bzip2BitWriter::align() noexcept {
        while (bits >= 8) {
            bits -= 8;
            buf.push_back(uint8_t(acc >> bits));
        }
        if (bits) {
            buf.push_back(uint8_t(acc << (8 - bits)));
            bits = 0;
        }
        acc = 0;
    }

    void Bzip2Encoder::reset() noexcept {
        if (_error) {
            return;
        }
        _w = Bzip2BitWriter {};
        _size = 0;
        _run = 0;
        _crc = 0xFFFFFFFFu;
        _open = false;
        _any = false;
        _stream_crc = 0;
    }

    void Bzip2Encoder::_begin_stream() noexcept {
        _w.add('B', 8);
        _w.add('Z', 8);
        _w.add('h', 8);
        _w.add(uint32_t('0' + _level), 8);
        _open = true;
        _any = true;
        _stream_crc = 0;
    }

    void Bzip2Encoder::_grow() noexcept {
        const size_t room = std::min(_max, std::max(_room * 2, size_t(4) << 10));
        std::unique_ptr<uint8_t[]> b(new uint8_t[room + 8]);
        if (_size) {
            sgcl::detail::copy_bytes(b.get(), _block.get(), _size);
        }
        _block = std::move(b);
        _room = room;
    }
}

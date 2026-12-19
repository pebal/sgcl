//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's part of sgcl/txt/distance.h (DESIGN 571 second addendum: only
// the public API under sgcl/): the units of a text and the bit-parallel rows
// the measures run on (src/txt/distance.cpp; the fuzz harness checks them)
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/txt/distance.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt::detail::distance {
    // The units of a text: its bytes, when they are the units (asked
    // for, or a text of ASCII), else its code points decoded
    struct Units {
        const unsigned char* bytes = nullptr;
        std::vector<char32_t> points;
        size_t size = 0;
        bool wide = false;
    };

    SGCL_API void units_of(std::string_view s, bool wide, Units& u);

    // The rows of bits of the pattern: for a unit, the bit of each
    // place of the pattern where it stands, one word per 64 places
    template<class U>
    class Masks;

    template<>
    class Masks<unsigned char> {
    public:
        Masks(const unsigned char* p, size_t m)
        : _words((m + 63) / 64) {
            if (_words == 1) {
                std::fill(std::begin(_one), std::end(_one), uint64_t(0));
                for (size_t i = 0; i < m; ++i) {
                    _one[p[i]] |= uint64_t(1) << i;
                }
                return;
            }
            // a pattern of up to 256 bytes: a row for every byte value, 8 KB
            // at most, read without the map (DESIGN 813: the map's load a
            // byte of the text cost lines of 100 to 200 bytes 7-9 %; ABAB,
            // load 13: bench_distance lines lcs 626.6 -> 589.8 ns,
            // levenshtein 982.7 -> 890.8, osa 1024 -> 950.5)
            if (_words <= DirectWords) {
                _direct = true;
                _rows.assign(256 * _words, 0);
                for (size_t i = 0; i < m; ++i) {
                    _rows[size_t(p[i]) * _words + i / 64] |= uint64_t(1) << (i % 64);
                }
                return;
            }
            // a longer one: a row for each byte the pattern has and one of
            // zeros (row 0) for the rest (close-txt T17: a row for every byte
            // value was 32 bytes a byte of the pattern, whatever bytes it had)
            std::fill(std::begin(_row_of), std::end(_row_of), uint16_t(0));
            size_t rows = 1;
            for (size_t i = 0; i < m; ++i) {
                if (!_row_of[p[i]]) {
                    _row_of[p[i]] = uint16_t(rows++);
                }
            }
            _rows.assign(rows * _words, 0);
            for (size_t i = 0; i < m; ++i) {
                _rows[size_t(_row_of[p[i]]) * _words + i / 64] |= uint64_t(1) << (i % 64);
            }
        }

        const uint64_t* row(unsigned char c) const noexcept {
            if (_words == 1) {
                return &_one[c];
            }
            if (_direct) {
                return &_rows[size_t(c) * _words];
            }
            return &_rows[size_t(_row_of[c]) * _words];
        }

    private:
        static constexpr size_t DirectWords = 4;
        size_t _words;
        bool _direct = false;
        union {
            uint64_t _one[256];           // a pattern of one word: no allocation
            uint16_t _row_of[256];        // a longer one: each byte's row
        };
        std::vector<uint64_t> _rows;
    };

    // Of code points the rows go to the units that stand in the
    // pattern most often, as many as a budget of max(1 MB, 16 bytes a
    // unit of the pattern) holds; the rest keep where they stand and
    // are laid into a row of their own when the text asks for them.
    // A row for every slot of the hash table was (cap + 1) × words
    // words, 820 MB zero-filled for two Polish texts of 50 000 code
    // points and quadratic in the pattern for any (the audit of
    // 2026-10-09, txt-unicode 8). What is laid is fewer places than a
    // row has words — a unit past the budget stands at most m / 128
    // times — so the time stays a word a block a unit of the text.
    template<>
    class Masks<char32_t> {
    public:
        Masks(const char32_t* p, size_t m)
        : _words((m + 63) / 64) {
            size_t cap = 16;
            while (cap < 2 * m + 2) {
                cap <<= 1;
            }
            _mask = cap - 1;
            _slots.assign(cap, Slot{});
            size_t distinct = 0;
            for (size_t i = 0; i < m; ++i) {
                Slot& s = _slots[slot(p[i])];
                if (s.key == Empty) {
                    s.key = p[i];
                    s.id = uint32_t(distinct++);
                }
            }
            const size_t budget = std::max<size_t>(size_t(1) << 20, 16 * m) / (8 * std::max<size_t>(_words, 1));
            if (distinct <= budget) {
                // Every unit gets a row, its number as it was met: the
                // table and the rows, nothing counted or ordered. A
                // short word, a line, a page of one script: two
                // allocations, as before the budget (the review of
                // 2026-10-10).
                _rows.assign((distinct + 2) * _words, 0);
                for (size_t i = 0; i < m; ++i) {
                    _rows[_slots[slot(p[i])].id * _words + i / 64] |= uint64_t(1) << (i % 64);
                }
            } else {
                _lay_units(p, m, distinct, budget);
            }
            _laid[0] = _rows.data() + (_rows.size() / _words - 2) * _words;
            _laid[1] = _laid[0] + _words;
        }

        const uint64_t* row(char32_t c) noexcept {
            const Slot& s = _slots[slot(c)];
            if (s.key != c) {
                return _lay(nullptr);    // a unit the pattern has not: a row of zeros
            }
            if (_units.empty()) {
                return &_rows[s.id * _words];
            }
            Unit& u = _units[s.id];
            if (u.dense) {
                return &_rows[u.at * _words];
            }
            return _lay(&u);
        }

    private:
        static constexpr char32_t Empty = 0xFFFFFFFF;

        // The units are at most the code points and the 128 bytes
        // that stand for themselves, so a number fits in 32 bits and a
        // slot in 8 bytes
        struct Slot {
            char32_t key = Empty;
            uint32_t id = 0;             // the unit's number, as it was first met
        };

        struct Unit {
            size_t at = 0;               // its row, or where its places begin
            size_t size = 0;             // how many places
            bool dense = false;
        };

        size_t _words;
        size_t _mask = 0;
        std::vector<Slot> _slots;
        std::vector<Unit> _units;        // only past the budget: none when every unit has a row
        std::vector<uint64_t> _rows;
        std::vector<size_t> _places;
        uint64_t* _laid[2] = {};         // the last two rows
        const Unit* _in_laid[2] = {};    // whose places each holds; none: zeros
        size_t _handed = 0;              // the one handed out last

        // More distinct units than the budget has rows for: the most
        // frequent get them, the rest keep where they stand
        SGCL_NOINLINE void _lay_units(const char32_t* p, size_t m, size_t distinct, size_t budget) {
            _units.resize(distinct);
            for (size_t i = 0; i < m; ++i) {
                ++_units[_slots[slot(p[i])].id].size;
            }
            std::vector<size_t> order(distinct);
            for (size_t id = 0; id < distinct; ++id) {
                order[id] = id;
            }
            std::nth_element(order.begin(), order.begin() + ptrdiff_t(budget), order.end(),
                             [&](size_t a, size_t b) { return _units[a].size > _units[b].size; });
            size_t rows = 0, places = 0;
            for (size_t k = 0; k < distinct; ++k) {
                Unit& u = _units[order[k]];
                u.dense = k < budget;
                u.at = u.dense ? rows++ : places;
                places += u.dense ? 0 : u.size;
                u.size = 0;              // counted again as the places are written
            }
            // the last two rows: where a unit without one is laid, in
            // turns, so that the row handed out before stays as it was
            // for one more call (the transpositions read it)
            _rows.assign((rows + 2) * _words, 0);
            _places.resize(places);
            for (size_t i = 0; i < m; ++i) {
                Unit& u = _units[_slots[slot(p[i])].id];
                if (u.dense) {
                    _rows[u.at * _words + i / 64] |= uint64_t(1) << (i % 64);
                } else {
                    _places[u.at + u.size++] = i;
                }
            }
        }

        // The places of u in one of the last two rows: the one that
        // holds them already, or the one not handed out last, its
        // places taken out first
        const uint64_t* _lay(const Unit* u) noexcept {
            for (size_t k = 0; k < 2; ++k) {
                if (_in_laid[k] == u) {
                    _handed = k;
                    return _laid[k];
                }
            }
            size_t k = 1 - _handed;
            if (const Unit* old = _in_laid[k]) {
                for (size_t j = 0; j < old->size; ++j) {
                    _laid[k][_places[old->at + j] / 64] = 0;
                }
            }
            if (u) {
                for (size_t j = 0; j < u->size; ++j) {
                    size_t i = _places[u->at + j];
                    _laid[k][i / 64] |= uint64_t(1) << (i % 64);
                }
            }
            _in_laid[k] = u;
            _handed = k;
            return _laid[k];
        }

        size_t slot(char32_t c) const noexcept {
            size_t s = (size_t(c) * 0x9E3779B97F4A7C15ull) >> 32 & _mask;
            while (_slots[s].key != Empty && _slots[s].key != c) {
                s = (s + 1) & _mask;
            }
            return s;
        }
    };

    // Levenshtein by Myers' blocks: the vertical deltas of each column
    // of the table as two words a block (+1 and -1), the horizontal delta
    // carried from block to block; p the shorter
    template<class U>
    size_t levenshtein_bits(const U* p, size_t m, const U* t, size_t n) {
        Masks<U> pm(p, m);
        size_t words = (m + 63) / 64;
        uint64_t high = uint64_t(1) << ((m - 1) % 64);
        size_t score = m;
        if (words == 1) {
            uint64_t vp = ~uint64_t(0), vn = 0;
            for (size_t j = 0; j < n; ++j) {
                uint64_t eq = pm.row(t[j])[0];
                uint64_t xv = eq | vn;
                uint64_t xh = (((eq & vp) + vp) ^ vp) | eq;
                uint64_t hp = vn | ~(xh | vp);
                uint64_t hn = vp & xh;
                score += (hp & high) ? 1 : 0;
                score -= (hn & high) ? 1 : 0;
                hp = (hp << 1) | 1;
                hn <<= 1;
                vp = hn | ~(xv | hp);
                vn = hp & xv;
            }
            return score;
        }
        std::vector<uint64_t> vps(words, ~uint64_t(0)), vns(words, 0);
        for (size_t j = 0; j < n; ++j) {
            const uint64_t* eqs = pm.row(t[j]);
            int h = 1;   // the top row grows by one a column
            for (size_t b = 0; b < words; ++b) {
                uint64_t vp = vps[b], vn = vns[b], eq = eqs[b];
                uint64_t xv = eq | vn;
                if (h < 0) {
                    eq |= 1;
                }
                uint64_t xh = (((eq & vp) + vp) ^ vp) | eq;
                uint64_t hp = vn | ~(xh | vp);
                uint64_t hn = vp & xh;
                uint64_t top = b + 1 == words ? high : uint64_t(1) << 63;
                int out = (hp & top) ? 1 : (hn & top) ? -1 : 0;
                hp <<= 1;
                hn <<= 1;
                if (h < 0) {
                    hn |= 1;
                } else if (h > 0) {
                    hp |= 1;
                }
                vps[b] = hn | ~(xv | hp);
                vns[b] = hp & xv;
                h = out;
            }
            score = size_t(long(score) + h);
        }
        return score;
    }

    // The longest common subsequence: a zero bit for each place of p in
    // it, S + (S & Eq) | S - (S & Eq) a step (Allison and Dix, Hyyrö)
    template<class U>
    size_t lcs_bits(const U* p, size_t m, const U* t, size_t n) {
        Masks<U> pm(p, m);
        size_t words = (m + 63) / 64;
        std::vector<uint64_t> s(words, ~uint64_t(0));
        for (size_t j = 0; j < n; ++j) {
            const uint64_t* eqs = pm.row(t[j]);
            uint64_t carry = 0;
            for (size_t b = 0; b < words; ++b) {
                uint64_t x = s[b], u = x & eqs[b];
                uint64_t sum = x + u;
                uint64_t c1 = sum < x;
                sum += carry;
                uint64_t c2 = sum < carry;
                carry = c1 | c2;
                s[b] = sum | (x - u);
            }
        }
        size_t zeros = 0;
        for (size_t b = 0; b < words; ++b) {
            uint64_t live = b + 1 == words && m % 64 ? (uint64_t(1) << (m % 64)) - 1 : ~uint64_t(0);
            zeros += size_t(std::popcount(~s[b] & live));
        }
        return zeros;
    }

    // The optimal string alignment (Hyyrö 2003): the Levenshtein step
    // with the transpositions of the column before, the bit of a
    // transposition carried from word to word like the deltas
    template<class U>
    size_t osa_bits(const U* p, size_t m, const U* t, size_t n) {
        Masks<U> pm(p, m);
        size_t words = (m + 63) / 64;
        uint64_t high = uint64_t(1) << ((m - 1) % 64);
        size_t score = m;
        if (words == 1) {
            uint64_t vp = ~uint64_t(0), vn = 0, d0 = 0, before = 0;
            for (size_t j = 0; j < n; ++j) {
                uint64_t eq = pm.row(t[j])[0];
                uint64_t tr = (((~d0) & eq) << 1) & before;
                d0 = (((eq & vp) + vp) ^ vp) | eq | vn | tr;
                uint64_t hp = vn | ~(d0 | vp);
                uint64_t hn = d0 & vp;
                score += (hp & high) ? 1 : 0;
                score -= (hn & high) ? 1 : 0;
                hp = (hp << 1) | 1;
                hn <<= 1;
                vp = hn | ~(d0 | hp);
                vn = hp & d0;
                before = eq;
            }
            return score;
        }
        std::vector<uint64_t> vps(words, ~uint64_t(0)), vns(words, 0), d0s(words, 0);
        const uint64_t* before = nullptr;   // the row of the column before
        for (size_t j = 0; j < n; ++j) {
            const uint64_t* eqs = pm.row(t[j]);
            uint64_t hp_in = 1, hn_in = 0, tr_in = 0;
            for (size_t b = 0; b < words; ++b) {
                uint64_t eq = eqs[b], vp = vps[b], vn = vns[b];
                uint64_t x = (~d0s[b]) & eq;
                uint64_t tr = before ? ((x << 1) | tr_in) & before[b] : 0;
                tr_in = x >> 63;
                uint64_t xe = eq | hn_in;
                uint64_t d0 = (((xe & vp) + vp) ^ vp) | xe | vn | tr;
                uint64_t hp = vn | ~(d0 | vp);
                uint64_t hn = d0 & vp;
                uint64_t top = b + 1 == words ? high : uint64_t(1) << 63;
                uint64_t hp_out = (hp & top) ? 1 : 0, hn_out = (hn & top) ? 1 : 0;
                hp = (hp << 1) | hp_in;
                hn = (hn << 1) | hn_in;
                vps[b] = hn | ~(d0 | hp);
                vns[b] = hp & d0;
                d0s[b] = d0;
                hp_in = hp_out;
                hn_in = hn_out;
            }
            score = score + hp_in - hn_in;
            before = eqs;
        }
        return score;
    }

    // The last row each unit stood on: a table of the bytes, a small
    // open-addressing map of the code points
    template<class U>
    class LastRow;

    template<>
    class LastRow<unsigned char> {
    public:
        size_t get(unsigned char c) const noexcept {
            return _rows[c];
        }

        void set(unsigned char c, size_t i) noexcept {
            _rows[c] = i;
        }

    private:
        size_t _rows[256] = {};
    };

    template<>
    class LastRow<char32_t> {
    public:
        LastRow()
        : _keys(16, Empty)
        , _rows(16, 0) {
        }

        size_t get(char32_t c) const noexcept {
            size_t s = slot(c);
            return _keys[s] == c ? _rows[s] : 0;
        }

        void set(char32_t c, size_t i) {
            size_t s = slot(c);
            if (_keys[s] != c) {
                if (2 * (_used + 1) > _keys.size()) {
                    grow();
                    s = slot(c);
                }
                _keys[s] = c;
                ++_used;
            }
            _rows[s] = i;
        }

    private:
        static constexpr char32_t Empty = 0xFFFFFFFF;
        std::vector<char32_t> _keys;
        std::vector<size_t> _rows;
        size_t _used = 0;

        size_t slot(char32_t c) const noexcept {
            size_t mask = _keys.size() - 1;
            size_t s = (size_t(c) * 0x9E3779B97F4A7C15ull) >> 32 & mask;
            while (_keys[s] != Empty && _keys[s] != c) {
                s = (s + 1) & mask;
            }
            return s;
        }

        void grow() {
            std::vector<char32_t> keys(_keys.size() * 2, Empty);
            std::vector<size_t> rows(_keys.size() * 2, 0);
            std::swap(keys, _keys);
            std::swap(rows, _rows);
            for (size_t k = 0; k < keys.size(); ++k) {
                if (keys[k] != Empty) {
                    size_t s = slot(keys[k]);
                    _keys[s] = keys[k];
                    _rows[s] = rows[k];
                }
            }
        }
    };

    // Damerau's distance without the restriction (Lowrance and Wagner
    // 1975) in linear memory: a transposition is only ever worth taking
    // where one of its two sides is next to its end (Zhao and Sahni
    // 2019), so the table needs, besides the row before, the row before
    // that at the column of each match and the value of two rows up
    // where the row last matched
    template<class U>
    size_t damerau_rows(const U* a, size_t n, const U* b, size_t m) {
        const size_t big = n + m + 1;
        // the rows i - 2, i - 1 and i; column j at index j + 1, index 0 the column before the first
        std::vector<size_t> r2(m + 2, big), r1(m + 2), r(m + 2);
        r1[0] = big;
        for (size_t j = 0; j <= m; ++j) {
            r1[j + 1] = j;
        }
        // of each column j, at its last match (row k): the row k - 1 two columns left
        std::vector<size_t> fr(m + 2, big);
        LastRow<U> last;   // the last row (from 1) each unit of a stood on
        for (size_t i = 1; i <= n; ++i) {
            r[0] = big;
            r[1] = i;
            size_t l = 0;          // the last column of this row where b matched a[i - 1]
            size_t two_up = big;   // the row i - 2 a column left of that match
            for (size_t j = 1; j <= m; ++j) {
                bool same = a[i - 1] == b[j - 1];
                size_t v = std::min({r1[j] + (same ? 0 : 1), r[j] + 1, r1[j + 1] + 1});
                if (same) {
                    l = j;
                    fr[j + 1] = r1[j - 1];
                    two_up = r2[j];
                } else if (l > 0) {
                    size_t k = last.get(b[j - 1]);
                    if (k > 0) {
                        if (j - l == 1) {
                            v = std::min(v, fr[j + 1] + (i - k));
                        } else if (i - k == 1) {
                            v = std::min(v, two_up + (j - l));
                        }
                    }
                }
                r[j + 1] = v;
            }
            last.set(a[i - 1], i);
            std::swap(r2, r1);   // r2: the row i - 1
            std::swap(r1, r);    // r1: the row i; r: the row i - 2, written over next
        }
        return r1[m + 1];
    }

    template<class U>
    size_t measure(Measure what, const U* a, size_t n, const U* b, size_t m) {
        // the common ends are in every alignment
        size_t front = 0;
        while (front < n && front < m && a[front] == b[front]) {
            ++front;
        }
        size_t back = 0;
        while (back < n - front && back < m - front && a[n - 1 - back] == b[m - 1 - back]) {
            ++back;
        }
        a += front;
        b += front;
        n -= front + back;
        m -= front + back;
        if (what == Measure::lcs) {
            if (n == 0 || m == 0) {
                return front + back;
            }
            return front + back + (n <= m ? lcs_bits(a, n, b, m) : lcs_bits(b, m, a, n));
        }
        if (n == 0 || m == 0) {
            return n + m;
        }
        if (n > m) {
            std::swap(a, b);
            std::swap(n, m);
        }
        switch (what) {
            case Measure::levenshtein:
                return levenshtein_bits(a, n, b, m);
            case Measure::osa:
                return osa_bits(a, n, b, m);
            default:
                return damerau_rows(a, n, b, m);
        }
    }

    template<class U>
    double jaro_of(const U* a, size_t n, const U* b, size_t m) {
        if (n == 0 && m == 0) {
            return 1.0;
        }
        if (n == 0 || m == 0) {
            return 0.0;
        }
        size_t window = std::max(n, m) / 2;
        window = window > 0 ? window - 1 : 0;
        std::vector<char> fa(n, 0), fb(m, 0);
        size_t matches = 0;
        for (size_t i = 0; i < n; ++i) {
            size_t lo = i > window ? i - window : 0, hi = std::min(m, i + window + 1);
            for (size_t j = lo; j < hi; ++j) {
                if (!fb[j] && a[i] == b[j]) {
                    fa[i] = fb[j] = 1;
                    ++matches;
                    break;
                }
            }
        }
        if (matches == 0) {
            return 0.0;
        }
        size_t half = 0;   // matched units out of order, each transposition counted twice
        for (size_t i = 0, k = 0; i < n; ++i) {
            if (fa[i]) {
                while (!fb[k]) {
                    ++k;
                }
                half += a[i] != b[k];
                ++k;
            }
        }
        double mm = double(matches);
        return (mm / double(n) + mm / double(m) + (mm - double(half) / 2) / mm) / 3;
    }
}

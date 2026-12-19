//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/brotli_encode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/brotli_decode.h>
#include <sgcl/compress/detail/brotli_dictionary.h>
#include <sgcl/compress/detail/brotli_encode.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    void BrotliBitWriter::settle() noexcept {
        reserve(8);
        while (bits >= 8) {
            buf[used++] = uint8_t(acc);
            acc >>= 8;
            bits -= 8;
        }
    }

    void BrotliBitWriter::bytes(const uint8_t* p, size_t n) noexcept {
        align();
        reserve(n);
        sgcl::detail::copy_bytes(buf.data() + used, p, n);
        used += n;
    }

    void brotli_codes(const uint8_t* lengths, unsigned alphabet, uint16_t* codes) noexcept {
        unsigned counts[16] = {};
        for (unsigned s = 0; s < alphabet; ++s) {
            ++counts[lengths[s]];
        }
        counts[0] = 0;
        unsigned next[16];
        unsigned code = 0;
        for (unsigned l = 1; l < 16; ++l) {
            code = (code + counts[l - 1]) << 1;
            next[l] = code;
        }
        for (unsigned s = 0; s < alphabet; ++s) {
            const unsigned l = lengths[s];
            codes[s] = l ? uint16_t(brotli_reverse(next[l]++, l)) : 0;
        }
    }

    void BrotliCode::build(const uint32_t* counts, unsigned n) noexcept {
        alphabet = n;
        used = 0;
        for (unsigned s = 0; s < n; ++s) {
            if (counts[s]) {
                ++used;
                single = s;
            }
        }
        if (used <= 1) {
            std::fill(lengths, lengths + n, uint8_t(0));
            std::fill(codes, codes + n, uint16_t(0));
            return;
        }
        huf_lengths_n<704>(counts, n, 15, lengths);
        brotli_codes(lengths, n, codes);
    }

    uint64_t BrotliCode::cost(const uint32_t* counts) const noexcept {
        uint64_t bits = 0;
        for (unsigned s = 0; s < alphabet; ++s) {
            bits += uint64_t(counts[s]) * lengths[s];
        }
        return bits;
    }

    void brotli_write_code(BrotliBitWriter& w, BrotliCode& c) noexcept {
        unsigned bits = 0;
        while ((1u << bits) < c.alphabet) {
            ++bits;
        }
        if (c.used <= 4) {
            unsigned sym[4];
            unsigned k = 0;
            if (c.used <= 1) {
                sym[k++] = c.single;
            } else {
                for (unsigned s = 0; s < c.alphabet; ++s) {
                    if (c.lengths[s]) {
                        sym[k++] = s;
                    }
                }
                // shortest first; the ones of a length in order (the decoder's
                // canonical codes are by symbol within a length)
                std::stable_sort(sym, sym + k, [&](unsigned a, unsigned b) { return c.lengths[a] < c.lengths[b]; });
            }
            // the lengths a simple code gives, and the codes for them
            if (k == 4 && c.lengths[sym[0]] == 1) {
                c.lengths[sym[0]] = 1;
                c.lengths[sym[1]] = 2;
                c.lengths[sym[2]] = 3;
                c.lengths[sym[3]] = 3;
            } else if (k == 4) {
                for (unsigned i = 0; i < 4; ++i) {
                    c.lengths[sym[i]] = 2;
                }
            } else if (k == 3) {
                c.lengths[sym[0]] = 1;
                c.lengths[sym[1]] = 2;
                c.lengths[sym[2]] = 2;
            } else if (k == 2) {
                c.lengths[sym[0]] = 1;
                c.lengths[sym[1]] = 1;
            } else {
                c.lengths[sym[0]] = 0;
            }
            if (k >= 2) {
                brotli_codes(c.lengths, c.alphabet, c.codes);
            }
            w.add(1, 2);
            w.add(k - 1, 2);
            for (unsigned i = 0; i < k; ++i) {
                w.add(sym[i], bits);
            }
            if (k == 4) {
                w.add(c.lengths[sym[0]] == 1 ? 1 : 0, 1);
            }
            return;
        }
        // the lengths as code-length symbols: 0..15 as they are, 16 a run of
        // the last non-zero length, 17 a run of zeros (each with its extra bits)
        unsigned n = c.alphabet;
        while (n > 0 && c.lengths[n - 1] == 0) {
            --n;
        }
        std::vector<uint8_t> syms;
        std::vector<uint8_t> extra;
        syms.reserve(n);
        extra.reserve(n);
        unsigned prev = 8;
        auto runs = [&](unsigned value, unsigned count) {
            if (value == 0) {
                if (count < 3) {
                    for (unsigned i = 0; i < count; ++i) {
                        syms.push_back(0);
                        extra.push_back(0);
                    }
                    return;
                }
                // chained 17s: count - 3 = 8 * (1 + the count before) + extra
                uint8_t s[16], e[16];
                unsigned k = 0;
                uint32_t r = count - 3;
                for (;;) {
                    s[k] = 17;
                    e[k++] = uint8_t(r & 7);
                    r >>= 3;
                    if (r == 0) {
                        break;
                    }
                    --r;
                }
                while (k) {
                    --k;
                    syms.push_back(s[k]);
                    extra.push_back(e[k]);
                }
                return;
            }
            if (value != prev) {
                syms.push_back(uint8_t(value));
                extra.push_back(0);
                prev = value;
                --count;
            }
            if (count < 3) {
                for (unsigned i = 0; i < count; ++i) {
                    syms.push_back(uint8_t(value));
                    extra.push_back(0);
                }
                return;
            }
            uint8_t s[16], e[16];
            unsigned k = 0;
            uint32_t r = count - 3;
            for (;;) {
                s[k] = 16;
                e[k++] = uint8_t(r & 3);
                r >>= 2;
                if (r == 0) {
                    break;
                }
                --r;
            }
            while (k) {
                --k;
                syms.push_back(s[k]);
                extra.push_back(e[k]);
            }
        };
        for (unsigned i = 0; i < n;) {
            unsigned j = i + 1;
            while (j < n && c.lengths[j] == c.lengths[i]) {
                ++j;
            }
            runs(c.lengths[i], j - i);
            i = j;
        }
        // the code-length code
        uint32_t counts[18] = {};
        for (auto s : syms) {
            ++counts[s];
        }
        uint8_t cl[18];
        unsigned cl_used = 0;
        unsigned cl_single = 0;
        for (unsigned s = 0; s < 18; ++s) {
            if (counts[s]) {
                ++cl_used;
                cl_single = s;
            }
        }
        if (cl_used == 1) {
            std::fill(cl, cl + 18, uint8_t(0));
            cl[cl_single] = 1;   // written as the one length; read as a symbol of no bits
        } else {
            huf_lengths_n<18>(counts, 18, 5, cl);
        }
        uint16_t cl_codes[18];
        brotli_codes(cl, 18, cl_codes);
        // HSKIP: the leading code lengths of the order that are zero (0, 2 or 3)
        unsigned hskip = 0;
        if (cl[BrotliCodeLengthOrder[0]] == 0 && cl[BrotliCodeLengthOrder[1]] == 0) {
            hskip = cl[BrotliCodeLengthOrder[2]] == 0 ? 3 : 2;
        }
        // the lengths up to the last that is not zero: the reader stops
        // there because the code space is full. A code of one symbol never
        // fills it (RFC 7932, 3.5: the reader goes on until all 18 are
        // read), so then all 18 are written, as libbrotli writes them
        unsigned last = 17;
        if (cl_used != 1) {
            while (last > 0 && cl[BrotliCodeLengthOrder[last]] == 0) {
                --last;
            }
        }
        w.add(hskip, 2);
        // the fixed code of the code-length code lengths (by length value:
        // the bits as read, and their count)
        static constexpr uint8_t fixed_code[6] = {0, 7, 3, 2, 1, 15};
        static constexpr uint8_t fixed_len[6] = {2, 4, 3, 2, 2, 4};
        for (unsigned i = hskip; i <= last; ++i) {
            const unsigned l = cl[BrotliCodeLengthOrder[i]];
            w.add(fixed_code[l], fixed_len[l]);
        }
        if (cl_used == 1) {
            cl[cl_single] = 0;   // a code of one symbol: no bits for it
        }
        for (size_t i = 0; i < syms.size(); ++i) {
            const unsigned s = syms[i];
            w.add(cl_codes[s], cl[s]);
            if (s == 16) {
                w.add(extra[i], 2);
            } else if (s == 17) {
                w.add(extra[i], 3);
            }
        }
    }

    void brotli_write_wbits(BrotliBitWriter& w, unsigned wbits) noexcept {
        if (wbits == 16) {
            w.add(0, 1);
        } else if (wbits == 17) {
            w.add(1, 7);
        } else if (wbits > 17) {
            w.add(1 | ((wbits - 17) << 1), 4);
        } else {
            w.add(1 | ((wbits - 8) << 4), 7);
        }
    }

    float brotli_nlogn(uint32_t n) noexcept {
        static const auto table = [] {
            std::unique_ptr<float[]> t(new float[4096]);
            t[0] = 0;
            for (uint32_t i = 1; i < 4096; ++i) {
                t[i] = float(double(i) * std::log2(double(i)));
            }
            return t;
        }();
        return n < 4096 ? table[n] : float(double(n) * std::log2(double(n)));
    }

    unsigned brotli_cluster(const uint32_t* counts, unsigned most, uint8_t* map) noexcept {
        struct Cluster {
            uint32_t h[256];
            uint64_t has[4];
            float cost;
            bool alive;
        };
        // the cost of the sum of a and b (b may be a), over the symbols of either
        auto cost_of = [](const Cluster& a, const Cluster& b) noexcept {
            uint32_t total = 0;
            unsigned used = 0;
            float sum = 0;
            for (unsigned w = 0; w < 4; ++w) {
                uint64_t m = a.has[w] | b.has[w];
                while (m) {
                    const unsigned k = w * 64 + unsigned(std::countr_zero(m));
                    m &= m - 1;
                    const uint32_t v = &a == &b ? a.h[k] : a.h[k] + b.h[k];
                    total += v;
                    ++used;
                    sum += brotli_nlogn(v);
                }
            }
            if (used <= 1) {
                return 12.0f;
            }
            return brotli_nlogn(total) - sum + 20.0f + 5.0f * float(used);
        };
        std::vector<Cluster> c(64);
        int owner[64];
        unsigned live = 0;
        for (unsigned x = 0; x < 64; ++x) {
            const uint32_t* h = counts + size_t(x) * 256;
            std::copy(h, h + 256, c[x].h);
            for (unsigned w = 0; w < 4; ++w) {
                uint64_t m = 0;
                for (unsigned b = 0; b < 64; ++b) {
                    m |= uint64_t(h[w * 64 + b] != 0) << b;
                }
                c[x].has[w] = m;
            }
            const bool any = (c[x].has[0] | c[x].has[1] | c[x].has[2] | c[x].has[3]) != 0;
            c[x].alive = any;
            c[x].cost = any ? cost_of(c[x], c[x]) : 0;
            owner[x] = int(x);
            live += any;
        }
        if (live <= 1) {
            std::fill(map, map + 64, uint8_t(0));
            return 1;
        }
        // the cost change of merging a and b
        auto delta = [&](unsigned a, unsigned b) noexcept {
            return cost_of(c[a], c[b]) - c[a].cost - c[b].cost;
        };
        std::vector<float> d(64 * 64, 0);
        for (unsigned a = 0; a < 64; ++a) {
            for (unsigned b = a + 1; b < 64; ++b) {
                if (c[a].alive && c[b].alive) {
                    d[a * 64 + b] = delta(a, b);
                }
            }
        }
        for (;;) {
            float best = 1e30f;
            unsigned ba = 0, bb = 0;
            for (unsigned a = 0; a < 64; ++a) {
                if (!c[a].alive) {
                    continue;
                }
                for (unsigned b = a + 1; b < 64; ++b) {
                    if (c[b].alive && d[a * 64 + b] < best) {
                        best = d[a * 64 + b];
                        ba = a;
                        bb = b;
                    }
                }
            }
            if (best >= 0 && live <= most) {
                break;
            }
            for (unsigned k = 0; k < 256; ++k) {
                c[ba].h[k] += c[bb].h[k];
            }
            for (unsigned w = 0; w < 4; ++w) {
                c[ba].has[w] |= c[bb].has[w];
            }
            c[ba].cost = cost_of(c[ba], c[ba]);
            c[bb].alive = false;
            --live;
            for (unsigned x = 0; x < 64; ++x) {
                if (owner[x] == int(bb)) {
                    owner[x] = int(ba);
                }
            }
            for (unsigned x = 0; x < 64; ++x) {
                if (x != ba && c[x].alive) {
                    const float v = delta(std::min(x, ba), std::max(x, ba));
                    d[std::min(x, ba) * 64 + std::max(x, ba)] = v;
                }
            }
            if (live == 1) {
                break;
            }
        }
        // the trees numbered in the order the contexts meet them; an empty
        // context goes with tree 0
        int number[64];
        std::fill(number, number + 64, -1);
        unsigned trees = 0;
        for (unsigned x = 0; x < 64; ++x) {
            if (!c[owner[x]].alive) {
                continue;
            }
            const unsigned o = unsigned(owner[x]);
            bool empty = true;
            for (unsigned b = 0; b < 256 && empty; ++b) {
                empty = counts[size_t(x) * 256 + b] == 0;
            }
            if (empty) {
                continue;
            }
            if (number[o] < 0) {
                number[o] = int(trees++);
            }
        }
        for (unsigned x = 0; x < 64; ++x) {
            bool empty = true;
            for (unsigned b = 0; b < 256 && empty; ++b) {
                empty = counts[size_t(x) * 256 + b] == 0;
            }
            map[x] = empty ? 0 : uint8_t(number[owner[x]]);
        }
        return std::max(trees, 1u);
    }

    void brotli_write_var8(BrotliBitWriter& w, unsigned v) noexcept {
        if (v == 0) {
            w.add(0, 1);
            return;
        }
        const unsigned nbits = unsigned(31 - std::countl_zero(v));
        w.add(1, 1);
        w.add(nbits, 3);
        w.add(v - (1u << nbits), nbits);
    }

    void brotli_write_map(BrotliBitWriter& w, const uint8_t* map, size_t size, unsigned trees) noexcept {
        brotli_write_var8(w, trees - 1);
        // move to front
        std::vector<uint8_t> v(size);
        uint8_t mtf[256];
        for (unsigned k = 0; k < 256; ++k) {
            mtf[k] = uint8_t(k);
        }
        for (size_t i = 0; i < size; ++i) {
            unsigned idx = 0;
            while (mtf[idx] != map[i]) {
                ++idx;
            }
            v[i] = uint8_t(idx);
            const uint8_t value = mtf[idx];
            for (unsigned k = idx; k > 0; --k) {
                mtf[k] = mtf[k - 1];
            }
            mtf[0] = value;
        }
        // runs of zeros: RLEMAX from the longest
        size_t longest = 0;
        for (size_t i = 0; i < size;) {
            if (v[i] != 0) {
                ++i;
                continue;
            }
            size_t j = i;
            while (j < size && v[j] == 0) {
                ++j;
            }
            longest = std::max(longest, j - i);
            i = j;
        }
        unsigned rle = 0;
        if (longest >= 2) {
            rle = std::min(16u, unsigned(63 - std::countl_zero(uint64_t(longest))));
        }
        // the symbols: 0 one zero, 1..rle a run of 2^k + extra zeros, else value + rle
        std::vector<uint16_t> sym;
        std::vector<uint32_t> extra;
        for (size_t i = 0; i < size;) {
            if (v[i] != 0) {
                sym.push_back(uint16_t(v[i] + rle));
                extra.push_back(0);
                ++i;
                continue;
            }
            size_t j = i;
            while (j < size && v[j] == 0) {
                ++j;
            }
            size_t run = j - i;
            while (run) {
                if (run == 1 || rle == 0) {
                    sym.push_back(0);
                    extra.push_back(0);
                    --run;
                    continue;
                }
                const unsigned k = std::min(rle, unsigned(63 - std::countl_zero(uint64_t(run))));
                const size_t take = std::min(run, (size_t(1) << (k + 1)) - 1);
                sym.push_back(uint16_t(k));
                extra.push_back(uint32_t(take - (size_t(1) << k)));
                run -= take;
            }
            i = j;
        }
        std::vector<uint32_t> counts(trees + rle, 0);
        for (auto x : sym) {
            ++counts[x];
        }
        BrotliCode code;
        code.build(counts.data(), trees + rle);
        if (rle) {
            w.add(1, 1);
            w.add(rle - 1, 4);
        } else {
            w.add(0, 1);
        }
        brotli_write_code(w, code);
        for (size_t i = 0; i < sym.size(); ++i) {
            code.put(w, sym[i]);
            if (sym[i] >= 1 && sym[i] <= rle) {
                w.add(extra[i], sym[i]);
            }
        }
        w.add(1, 1);   // IMTF
    }

    BrotliWords::BrotliWords() noexcept : head(size_t(1) << Bits, ~0u) {
        for (uint32_t i = 0; i < BrotliDictionarySize; ++i) {
            bytes[i] = brotli_dictionary_byte(i);
        }
        for (unsigned len = 4; len <= 24; ++len) {
            const uint32_t count = uint32_t(1) << BrotliDictionaryBits[len];
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t h = hash(bytes + BrotliDictionaryOffsets[len] + i * len);
                next.push_back(head[h]);
                head[h] = uint32_t(entry.size());
                entry.push_back(len << 24 | i);
            }
        }
    }

    const BrotliWords& BrotliWords::get() noexcept {
        static const auto w = std::make_unique<BrotliWords>();
        return *w;
    }

    unsigned BrotliWords::find(const uint8_t* p, size_t avail, uint32_t& index, unsigned& transform) const noexcept {
        if (avail < 4) {
            return 0;
        }
        unsigned best = 0;
        for (uint32_t e = head[hash(p)]; e != ~0u; e = next[e]) {
            const unsigned len = entry[e] >> 24;
            const uint32_t i = entry[e] & 0xFFFFFF;
            if (len > avail || len + 1 <= best) {
                continue;
            }
            if (std::memcmp(bytes + BrotliDictionaryOffsets[len] + i * len, p, len) != 0) {
                continue;
            }
            const bool space = len < avail && p[len] == ' ';
            const unsigned made = len + (space ? 1 : 0);
            if (made > best) {
                best = made;
                index = i;
                transform = space ? 1 : 0;
            }
        }
        return best;
    }

    ZstdParams brotli_params(int quality, uint64_t size, unsigned window_log) noexcept {
        static constexpr int levels[12] = {-2, 1, 2, 3, 5, 6, 7, 8, 10, 12, 16, 22};
        ZstdParams p = zstd_params(levels[std::clamp(quality, 0, 11)], size, window_log);
        p.window_trim = 16;
        // the optimal parser of 10 and 11 prices with zstd's counts, two bits
        // more a sequence and no cap on a code's price (DESIGN 1488, over the
        // corpus of zstd_opt.cpp's parse note against the counts learn() took
        // twice: the geometric mean 0.0 and -0.05 %, every stream within
        // +0.18 %; with zstd's 0 bits and a cap of 6 bits +0.13 and -0.39 %,
        // prose up to +0.4 and +0.7 %, 3000 lines of a page +1.9 and +5.0 %;
        // with the two bits and that cap those lines +2.0 and +5.0 %)
        p.sequence_price = 512;
        p.capped_code_prices = false;
        return p;
    }

    BrotliEngine::BrotliEngine(const BrotliSettings& s, uint64_t size_hint, unsigned stream_log) noexcept
    : _s(s) {
        _params = brotli_params(s.quality, size_hint, s.window_log);
        _stream_log = std::max(stream_log, _params.window_log);
        _matcher.configure(_params);
        _block_log = block_log(s.quality);
        if (s.quality >= 10) {
            // the optimal parser's prices are zstd's: a lazy parse beside
            // it, the smaller meta-block of the two kept
            _alt = std::make_unique<ZstdMatcher>();
            _alt->configure(_lazy_params(size_hint));
        }
    }

    void BrotliEngine::grow(uint64_t size_hint, MatchOrigin o, const uint8_t* to) noexcept {
        _params = brotli_params(_s.quality, size_hint, _s.window_log);
        _matcher.configure(_params);
        if (to - o.at >= 8) {
            _matcher.load(o, to);
        }
        if (_alt) {
            _alt->configure(_lazy_params(size_hint));
            if (to - o.at >= 8) {
                _alt->load(o, to);
            }
        }
    }

    void BrotliEngine::flush(BrotliBitWriter& w) noexcept {
        w.reserve(16);
        w.add(0, 1);      // ISLAST
        w.add(3, 2);      // MNIBBLES: metadata
        w.add(0, 1);      // reserved
        w.add(0, 2);      // MSKIPBYTES: none
        w.align();
    }

    void BrotliEngine::reset() noexcept {
        _matcher.reset();
        if (_alt) {
            _alt->reset();
        }
        _rep_alt[0] = 1;
        _rep_alt[1] = 4;
        _rep_alt[2] = 8;
        _next = 0;
        _rep[0] = 1;
        _rep[1] = 4;
        _rep[2] = 8;
        _ring[0] = 4;
        _ring[1] = 16;
        _ring[2] = 15;
        _ring[3] = 11;
        _ring_at = 0;
    }

    uint32_t BrotliEngine::shift(uint32_t delta) noexcept {
        const uint32_t align = uint32_t(1) << _matcher.params().chain_log;
        delta &= ~(align - 1);
        _matcher.shift(delta);
        if (_alt) {
            _alt->shift(delta);
        }
        _next -= std::min(_next, delta);
        return delta;
    }

    uint32_t BrotliEngine::room(size_t n, size_t keep) noexcept {
        if (uint64_t(_next) + n + ZstdBlockMax >= ZstdMatcher::rebase_at) {
            const uint32_t align = uint32_t(1) << _matcher.params().chain_log;
            const uint32_t delta = (_next > keep ? _next - uint32_t(keep) : 0) & ~(align - 1);
            _matcher.shift(delta);
            if (_alt) {
                _alt->shift(delta);
            }
            _next -= delta;
        }
        return _next;
    }

    auto BrotliEngine::_lazy_params(uint64_t size_hint) const noexcept -> ZstdParams {
        ZstdParams lazy = zstd_params(12, size_hint, _s.window_log);
        lazy.window_log = _params.window_log;
        lazy.hash_log = std::min(lazy.hash_log, lazy.window_log + 1);
        lazy.chain_log = std::min(lazy.chain_log, lazy.window_log + 1);
        lazy.window_trim = 16;
        return lazy;
    }

    void BrotliEngine::_parse(ZstdMatcher& m, uint32_t (&zrep)[3], std::vector<BrotliCommand>& out, MatchOrigin o,
                                     const uint8_t* src, size_t n) noexcept {
        out.clear();
        size_t at = 0;
        uint32_t pending = 0;   // literals before the next command
        // (a parse no longer than a block nor the window, as zstd's blocks
        // are; the matcher measures the window from each position, so a
        // piece reaches the window before it, the pieces before included)
        const size_t most = std::min(ZstdBlockMax, (size_t(1) << _params.window_log) - 16);
        while (at < n) {
            const size_t k = std::min(most, n - at);
            if (k > _parse_room) {
                _parse_room = std::min(ZstdBlockMax, std::max(k, _parse_room * 2));
                _seqs.reset(new ZstdSequence[_parse_room / 3 + 1]);
                _lits.reset(new uint8_t[_parse_room + ZstdOutSlack]);
            }
            ZstdSink sink {_seqs.get(), _lits.get()};
            uint32_t rep[3] = {zrep[0], zrep[1], zrep[2]};
            m.parse(o, src + at, k, rep, sink);
            const size_t count = size_t(sink.seq - _seqs.get());
            size_t covered = 0;
            for (size_t i = 0; i < count; ++i) {
                const ZstdSequence& q = _seqs[i];
                uint32_t o;
                if (q.value > 3) {
                    o = q.value - 3;
                } else if (q.literals) {
                    o = zrep[q.value - 1];
                } else {
                    o = q.value == 3 ? zrep[0] - 1 : zrep[q.value];
                }
                zstd_update_rep(zrep, o, q.literals);
                out.push_back({pending + q.literals, q.length, o});
                pending = 0;
                covered += q.literals + q.length;
            }
            pending += uint32_t(k - covered);
            at += k;
            const uint32_t end = o.of(src + at);
            if (end > _next) {
                _next = end;
            }
        }
        if (pending) {
            out.push_back({pending, 0, 0});
        }
    }

    void BrotliEngine::_words(std::vector<BrotliCommand>& commands, const uint8_t* src, size_t before) noexcept {
        const BrotliWords& dict = BrotliWords::get();
        const size_t window = this->window();
        std::vector<BrotliCommand> out;
        out.reserve(commands.size() + 16);
        const uint8_t* p = src;
        size_t at = before;   // the stream's position of p
        bool any = false;
        for (const BrotliCommand& c : commands) {
            uint32_t from = 0;   // the literals of c not yet given out
            uint32_t i = 0;
            auto letter = [](uint8_t b) noexcept { return uint8_t((b | 0x20) - 'a') < 26 || b >= 0x80; };
            while (c.insert >= 4 && i + 4 <= c.insert) {
                // words begin where a word of the data does
                if ((i > 0 || at > 0) && letter(p[ptrdiff_t(i) - 1]) && letter(p[i])) {
                    ++i;
                    continue;
                }
                uint32_t index = 0;
                unsigned transform = 0;
                const unsigned len = dict.find(p + i, c.insert - i, index, transform);
                if (len == 0) {
                    ++i;
                    continue;
                }
                const unsigned word_len = len - transform;   // the word's own length
                const uint64_t max_distance = std::min<uint64_t>(window, at + i);
                const uint64_t id = uint64_t(index) | (uint64_t(transform) << BrotliDictionaryBits[word_len]);
                const uint64_t d = max_distance + 1 + id;
                const unsigned nbits = unsigned(63 - std::countl_zero(d + 3)) - 1;
                if (6 * len <= 18 + nbits || d > 0x3FFFFFF) {
                    ++i;
                    continue;
                }
                out.push_back({i - from, word_len, uint32_t(d), true, uint8_t(transform)});
                i += len;
                from = i;
                any = true;
            }
            if (c.insert > from || c.copy) {   // (literals that all went into words: no command left)
                out.push_back({c.insert - from, c.copy, c.distance, c.word, c.more});
            }
            p += c.insert + c.copy + c.more;
            at += c.insert + c.copy + c.more;
        }
        if (any) {
            commands.swap(out);
        }
    }

    void BrotliEngine::compress(BrotliBitWriter& w, MatchOrigin o, size_t before, const uint8_t* src, size_t n, bool last) noexcept {
        if (n == 0) {
            if (last) {
                finish(w);
            }
            return;
        }
        _parse(_matcher, _rep, _commands, o, src, n);
        if (_s.quality >= 2) {
            _words(_commands, src, before);
        }
        w.reserve(2 * (n + n / 8 + (size_t(1) << 16)));   // the tables and the bytes, or the bytes stored
        if (!_alt) {
            _write(w, _commands, src, n, before, last);
            return;
        }
        // the two parses written in turn from the same point; the smaller kept
        _parse(*_alt, _rep_alt, _commands_alt, o, src, n);
        _words(_commands_alt, src, before);
        const BrotliBitWriter::Mark m = w.mark();
        uint32_t ring[4] = {_ring[0], _ring[1], _ring[2], _ring[3]};
        const unsigned ring_at = _ring_at;
        _write(w, _commands, src, n, before, last);
        const size_t first = w.size_bits();
        w.restore(m);
        std::copy(ring, ring + 4, _ring);
        _ring_at = ring_at;
        _write(w, _commands_alt, src, n, before, last);
        if (first < w.size_bits()) {
            w.restore(m);
            std::copy(ring, ring + 4, _ring);
            _ring_at = ring_at;
            _write(w, _commands, src, n, before, last);
        }
    }

    void BrotliEngine::_write(BrotliBitWriter& w, const std::vector<BrotliCommand>& commands, const uint8_t* src, size_t n, size_t before,
                                     bool last) noexcept {
        // the codes of the commands, their counts
        _coded.resize(commands.size());
        Coded* const coded = _coded.data();
        _cmd_counts.assign(704, 0);
        _dist_counts.assign(64, 0);
        std::vector<uint32_t>& cmd_counts = _cmd_counts;
        std::vector<uint32_t>& dist_counts = _dist_counts;
        // the literals' contexts (from quality 5, a meta-block of 8 KB and
        // up): the mode by the bytes (UTF-8 for text, signed otherwise),
        // counts for each of 64 contexts. A smaller meta-block (a flush of
        // a live response a few KB) has too few literals a context to pay
        // for the map and the trees: measured, 4 KB came out larger than
        // without (code, programs, HTML) at three times the time, 8 KB 1-6 %
        // smaller
        const bool contexts = _s.quality >= 5 && n >= 8192;
        unsigned mode = 0;
        if (contexts) {
            size_t high = 0;
            for (size_t i = 0; i < n; i += 7) {
                high += src[i] >= 0x80;
            }
            mode = high * 4 < (n + 6) / 7 ? 2 : 3;
        }
        const uint8_t* const lut = BrotliContextLut + 512 * mode;
        _lit_counts.assign(contexts ? 64 * 256 : 256, 0);
        std::vector<uint32_t>& lit_counts = _lit_counts;
        uint32_t ring[4] = {_ring[0], _ring[1], _ring[2], _ring[3]};
        unsigned ring_at = _ring_at;
        const uint8_t* p = src;
        for (size_t i = 0; i < commands.size(); ++i) {
            const BrotliCommand& c = commands[i];
            if (contexts) {
                for (uint32_t j = 0; j < c.insert; ++j) {
                    const size_t at = size_t(p + j - src) + before;
                    const uint8_t p1 = at >= 1 ? p[ptrdiff_t(j) - 1] : 0;
                    const uint8_t p2 = at >= 2 ? p[ptrdiff_t(j) - 2] : 0;
                    ++lit_counts[size_t(lut[p1] | lut[256 + p2]) * 256 + p[j]];
                }
            } else {
                uint32_t* const h = lit_counts.data();
                for (uint32_t j = 0; j < c.insert; ++j) {
                    ++h[p[j]];
                }
            }
            p += c.insert + c.copy + c.more;
            const unsigned ic = brotli_insert_code(c.insert);
            Coded& k = coded[i];
            k.ic = uint8_t(ic);
            if (c.copy == 0) {
                // the last literals: a copy code of 0 the meta-block's end leaves out
                k.cmd = uint16_t(brotli_command_code(ic, 0, true));
                k.dist = 0xFFFF;
                ++cmd_counts[k.cmd];
                continue;
            }
            const unsigned cc = brotli_copy_code(c.copy);
            k.cc = uint8_t(cc);
            const uint32_t d = c.distance;
            unsigned code;
            const uint32_t l0 = ring[ring_at];
            const uint32_t l1 = ring[(ring_at - 1) & 3];
            if (c.word) {
                code = 16;   // a word: coded as it is, never the last distances
            } else if (d == l0) {
                code = 0;
            } else if (d == l1) {
                code = 1;
            } else if (d == ring[(ring_at - 2) & 3]) {
                code = 2;
            } else if (d == ring[(ring_at - 3) & 3]) {
                code = 3;
            } else if (const int64_t e0 = int64_t(d) - l0; e0 >= -3 && e0 <= 3) {
                // the last distance -1, +1, -2, +2, -3, +3: codes 4..9
                code = 4 + 2 * unsigned((e0 < 0 ? -e0 : e0) - 1) + (e0 > 0);
            } else if (const int64_t e1 = int64_t(d) - l1; e1 >= -3 && e1 <= 3) {
                code = 10 + 2 * unsigned((e1 < 0 ? -e1 : e1) - 1) + (e1 > 0);
            } else {
                code = 16;
            }
            k.dist_bits = 0;
            k.dist_extra = 0;
            if (code < 16) {
                k.dist = uint16_t(code);
            } else {
                // NPOSTFIX 0, NDIRECT 0: d + 3 = ((2 + low bit) << nbits) + extra
                const uint32_t v = d + 3;
                const unsigned top = unsigned(31 - std::countl_zero(v));
                const unsigned nbits = top - 1;
                const unsigned x = 2 * (nbits - 1) + ((v >> nbits) & 1);
                k.dist = uint16_t(16 + x);
                k.dist_bits = uint8_t(nbits);
                k.dist_extra = v & ((uint32_t(1) << nbits) - 1);
            }
            if (code != 0 && !c.word) {
                ring_at = (ring_at + 1) & 3;
                ring[ring_at] = d;
            }
            const bool implicit = code == 0 && ic < 8 && cc < 16;
            k.cmd = uint16_t(brotli_command_code(ic, cc, implicit));
            ++cmd_counts[k.cmd];
            if (implicit) {
                k.dist = 0xFFFF;
            } else {
                ++dist_counts[k.dist];
            }
        }
        // the contexts clustered into trees: the map and a code for each
        uint8_t map[64] = {};
        unsigned trees = 1;
        if (contexts) {
            trees = brotli_cluster(lit_counts.data(), _s.quality >= 7 ? 64 : 16, map);
        }
        _lit.assign(trees, BrotliCode{});
        std::vector<BrotliCode>& lit = _lit;
        {
            std::vector<uint32_t>& merged = _merged;
            merged.resize(256);
            for (unsigned t = 0; t < trees; ++t) {
                std::fill(merged.begin(), merged.end(), 0u);
                for (unsigned x = 0; x < (contexts ? 64u : 1u); ++x) {
                    if (map[x] == t) {
                        for (unsigned b = 0; b < 256; ++b) {
                            merged[b] += lit_counts[size_t(x) * 256 + b];
                        }
                    }
                }
                lit[t].build(merged.data(), 256);
            }
        }
        BrotliCode cmd, dist;
        cmd.build(cmd_counts.data(), 704);
        dist.build(dist_counts.data(), 64);
        const BrotliBitWriter::Mark start_mark = w.mark();
        // the header: ISLAST, MNIBBLES, MLEN - 1, ISUNCOMPRESSED
        auto header = [&](bool is_last, bool stored) noexcept {
            w.add(is_last ? 1 : 0, 1);
            if (is_last) {
                w.add(0, 1);   // ISLASTEMPTY
            }
            const uint32_t m = uint32_t(n - 1);
            const unsigned nibbles = m < (1u << 16) ? 4 : m < (1u << 20) ? 5 : 6;
            w.add(nibbles - 4, 2);
            w.add(m, 4 * nibbles);
            if (!is_last) {
                w.add(stored ? 1 : 0, 1);
            }
        };
        header(last, false);
        w.add(0, 1);   // NBLTYPESL - 1 = 0
        w.add(0, 1);   // NBLTYPESI
        w.add(0, 1);   // NBLTYPESD
        w.add(0, 2);   // NPOSTFIX
        w.add(0, 4);   // NDIRECT
        w.add(mode, 2);   // the literals' context mode
        if (trees > 1) {
            brotli_write_map(w, map, 64, trees);
        } else {
            w.add(0, 1);   // NTREESL - 1 = 0
        }
        w.add(0, 1);   // NTREESD - 1 = 0
        for (auto& t : lit) {
            brotli_write_code(w, t);
        }
        brotli_write_code(w, cmd);
        brotli_write_code(w, dist);
        p = src;
        {
            // the writer's state in locals for the loop (its fields kept in
            // registers), given back after it
            BrotliBitWriter lw(std::move(w));
            for (size_t i = 0; i < commands.size(); ++i) {
                const BrotliCommand& c = commands[i];
                const Coded& k = coded[i];
                cmd.put(lw, k.cmd);
                const unsigned ic = k.ic;
                lw.add(c.insert - BrotliInsertBase[ic], BrotliInsertExtra[ic]);
                if (c.copy) {
                    const unsigned cc = k.cc;
                    lw.add(c.copy - BrotliCopyBase[cc], BrotliCopyExtra[cc]);
                }
                if (trees > 1) {
                    for (uint32_t j = 0; j < c.insert; ++j) {
                        const size_t at = size_t(p + j - src) + before;
                        const uint8_t p1 = at >= 1 ? p[ptrdiff_t(j) - 1] : 0;
                        const uint8_t p2 = at >= 2 ? p[ptrdiff_t(j) - 2] : 0;
                        lit[map[lut[p1] | lut[256 + p2]]].put(lw, p[j]);
                    }
                } else {
                    const uint16_t* const codes = lit[0].codes;
                    const uint8_t* const lens = lit[0].lengths;
                    for (uint32_t j = 0; j < c.insert; ++j) {
                        lw.add(codes[p[j]], lens[p[j]]);
                    }
                }
                p += c.insert + c.copy + c.more;
                if (k.dist != 0xFFFF) {
                    dist.put(lw, k.dist);
                    lw.add(k.dist_extra, k.dist_bits);
                }
            }
            w = std::move(lw);
        }
        if (last) {
            w.align();
        }
        // stored instead, when that is not larger
        const size_t made = w.size_bits() - (start_mark.used * 8 + start_mark.bits);
        if (made > n * 8 + 48) {
            w.restore(start_mark);
            if (last) {
                header(false, true);
                w.bytes(src, n);
                finish(w);
            } else {
                header(false, true);
                w.bytes(src, n);
            }
            return;   // the ring stays as it was: a stored meta-block moves nothing
        }
        std::copy(ring, ring + 4, _ring);
        _ring_at = ring_at;
    }

    void BrotliFrameEncoder::reset() noexcept {
        if (_s.error) {
            return;
        }
        _engine_ready = false;
        _written = 0;
        _origin = 0;
        _w.used = 0;
        _w.acc = 0;
        _w.bits = 0;
        _low = 0;
        _pending = 0;
        _end = 0;
    }

    void BrotliFrameEncoder::_grow(size_t need) noexcept {
        const size_t cap = std::min(_full, std::max({need, _capacity * 2, size_t(64) << 10}));
        std::unique_ptr<uint8_t[]> b(new uint8_t[cap]);
        if (_end) {
            sgcl::detail::copy_bytes(b.get(), _buffer.get(), _end);
        }
        _buffer = std::move(b);
        _capacity = cap;
    }

    void BrotliFrameEncoder::_ready_up(uint64_t size, bool flushing) noexcept {
        uint64_t hint = size == UINT64_MAX ? _hint : std::min<uint64_t>(size, _hint);
        unsigned stream_log = 0;
        if (flushing) {
            hint = std::min<uint64_t>(_hint, std::max<uint64_t>(2 * _written, FirstFinder));
            stream_log = _header_log;
        }
        if (_engine && _engine_hint == hint && _engine_stream_log == stream_log) {
            _engine->reset();
        } else {
            _engine.reset();   // the old tables gone before the new ones
            _engine.reset(new BrotliEngine(_s, hint, stream_log));
            _engine_hint = hint;
            _engine_stream_log = stream_log;
        }
        if (!_buffer) {
            _grow(ZstdOutSlack);   // a stream ended with no data
        }
        _block = _engine->block();
        _engine->start(_w);
        _engine_ready = true;
    }

    void BrotliFrameEncoder::_slide() noexcept {
        const size_t keep_from = _pending > _window ? _pending - _window : 0;
        const size_t from = std::max(keep_from, _low);
        if (from == 0) {
            return;
        }
        sgcl::detail::move_bytes(_buffer.get(), _buffer.get() + from, _end - from);
        _origin += uint32_t(from);
        _pending -= from;
        _end -= from;
        _low = _low > from ? _low - from : 0;
        if (uint64_t(_origin) + _capacity >= (uint64_t(1) << 31) - ZstdBlockMax) {
            _origin -= _engine->shift(_origin);
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void BrotliBitWriter::reserve(size_t n) noexcept {
        if (buf.size() < used + n + 16) {
            buf.resize(std::max(used + n + 16, buf.size() * 2));
        }
    }

    void BrotliBitWriter::align() noexcept {
        add(0, (8 - bits % 8) % 8);
        settle();
    }

    void BrotliBitWriter::restore(const Mark& m) noexcept {
        used = m.used;
        acc = m.acc;
        bits = m.bits;
    }

    void BrotliEngine::start(BrotliBitWriter& w) noexcept {
        w.reserve(16);
        brotli_write_wbits(w, _stream_log);
    }

    void BrotliEngine::finish(BrotliBitWriter& w) noexcept {
        w.reserve(16);
        w.add(3, 2);
        w.align();
    }
}

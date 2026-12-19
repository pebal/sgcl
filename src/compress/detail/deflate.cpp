//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/deflate.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace sgcl::inline v1::compress::detail {
    void huffman_table(const uint32_t* freq, unsigned count, unsigned max_bits, HuffmanTable& t) noexcept {
        std::fill(t.lengths, t.lengths + count, uint8_t(0));
        std::fill(t.codes, t.codes + count, uint16_t(0));
        // a leaf as one word, its frequency above its symbol: sorted as
        // plain integers, by frequency and then by symbol; the symbols with
        // a frequency gathered without a branch
        uint64_t leaves[288];
        unsigned n = 0;
        for (unsigned i = 0; i < count; ++i) {
            leaves[n] = (uint64_t(freq[i]) << 16) | i;
            t.used[n] = uint16_t(i);
            n += freq[i] != 0;
        }
        if (n < 2) {
            // a second code beside the only one (or two beside none): 0 and 1 by symbol order
            const unsigned only = n ? t.used[0] : 0;
            const unsigned other = only == 0 ? 1 : 0;
            const unsigned low = std::min(only, other), high = std::max(only, other);
            t.lengths[low] = t.lengths[high] = 1;
            t.codes[low] = 0;
            t.codes[high] = 1;
            t.used[0] = uint16_t(low);
            t.used[1] = uint16_t(high);
            t.used_n = 2;
            return;
        }
        t.used_n = n;
        std::sort(leaves, leaves + n);
        // The two-queue construction over the sorted leaves: the internal
        // nodes come out in order of weight, so the smallest two are
        // always at the heads of the two queues
        uint32_t weight[576];
        int16_t parent[576];
        for (unsigned i = 0; i < n; ++i) {
            weight[i] = uint32_t(leaves[i] >> 16);
        }
        unsigned leaf = 0, node = n, next = n;
        auto smallest = [&]() noexcept {
            if (leaf < n && (node >= next || weight[leaf] <= weight[node])) {
                return leaf++;
            }
            return node++;
        };
        for (unsigned k = 0; k < n - 1; ++k) {
            unsigned a = smallest();
            unsigned b = smallest();
            weight[next] = weight[a] + weight[b];
            parent[a] = int16_t(next);
            parent[b] = int16_t(next);
            ++next;
        }
        // depths from the root down: the root is the last node
        uint8_t depth[576];
        depth[next - 1] = 0;
        for (int i = int(next) - 2; i >= 0; --i) {
            depth[i] = uint8_t(std::min(depth[parent[i]] + 1, 63));
        }
        // how many leaves at each length, clamped, then the Kraft sum fixed
        unsigned bl_count[64] = {};
        for (unsigned i = 0; i < n; ++i) {
            ++bl_count[std::min<unsigned>(depth[i], max_bits)];
        }
        uint64_t total = 0;
        for (unsigned len = 1; len <= max_bits; ++len) {
            total += uint64_t(bl_count[len]) << (max_bits - len);
        }
        while (total > (uint64_t(1) << max_bits)) {
            // one code of the longest length goes, and a shorter code is
            // split in two one level down: the sum drops by one unit
            --bl_count[max_bits];
            for (unsigned len = max_bits - 1; len > 0; --len) {
                if (bl_count[len]) {
                    --bl_count[len];
                    bl_count[len + 1] += 2;
                    break;
                }
            }
            --total;
        }
        // the longest codes to the least frequent symbols
        unsigned i = 0;
        for (unsigned len = max_bits; len >= 1; --len) {
            for (unsigned c = 0; c < bl_count[len]; ++c) {
                t.lengths[leaves[i++] & 0xFFFF] = uint8_t(len);
            }
        }
        // the canonical codes (RFC 1951 §3.2.2), of the symbols that have one, in symbol order
        // (bl_count[0] is 0: every leaf is below the root)
        uint32_t next_code[16] = {};
        uint32_t code = 0;
        for (unsigned len = 1; len <= max_bits; ++len) {
            code = (code + bl_count[len - 1]) << 1;
            next_code[len] = code;
        }
        for (unsigned k = 0; k < n; ++k) {
            const unsigned s = t.used[k];
            const unsigned len = t.lengths[s];
            t.codes[s] = uint16_t(reverse_bits(next_code[len]++, len));
        }
    }

    uint32_t match_length(const uint8_t* a, const uint8_t* b, uint32_t start, uint32_t max_len) noexcept {
        return uint32_t(match_count(a, b, start, max_len));
    }

    constinit uint32_t Deflater::rebase_at = uint32_t(1) << 31;

    void Deflater::_size_tables(uint64_t input_size) noexcept {
        _config = level_config(_level);
        _tables_for = UINT64_MAX;
        if (input_size != UINT64_MAX) {
            const uint64_t n = input_size + _end;   // and the dictionary
            const unsigned bits = std::clamp<unsigned>(unsigned(std::bit_width(n)) + 1, 10, _config.hash_bits);
            if (bits < _config.hash_bits) {
                _tables_for = n;
            }
            _config.hash_bits = uint8_t(bits);
            if (_config.long_bits) {
                _config.long_bits = uint8_t(std::min<unsigned>(_config.long_bits, bits));
            }
        }
        if (_head.size() < (size_t(1) << _config.hash_bits)) {
            _head.resize(size_t(1) << _config.hash_bits);
        }
        if (_config.fast) {
            if (_config.long_bits && _long.size() < (size_t(_config.ways) << _config.long_bits)) {
                _long.resize(size_t(_config.ways) << _config.long_bits);
            }
        } else {
            // the chains' links, one a position: no more than the positions
            // a stream of input_size can have (its links never wrap), so that
            // a short stream's are its size, not 128 KB (quality-1 Q14);
            // grown with the tables, their history put in again
            // (_grow_tables), never shrunk (a kept Deflater's)
            const size_t want = input_size == UINT64_MAX ? WindowSize : size_t(std::min<uint64_t>(WindowSize, std::bit_ceil(std::max<uint64_t>(input_size + _end, 1024))));
            if (_prev.size() < want) {
                _prev.resize(want);
            }
            _prev_mask = uint32_t(_prev.size() - 1);
        }
    }

    void Deflater::_insert_history(uint32_t lo, uint32_t hi) noexcept {
        for (uint32_t p = lo; p + 8 <= hi; ++p) {
            _config.fast ? _insert_fast(p) : (void)_insert(p);
        }
        if (!_config.fast) {
            for (uint32_t p = std::max(lo, hi >= 8 ? hi - 7 : 0); p + MinMatch <= hi; ++p) {
                _insert(p);   // the last positions, which the chains take from 3 bytes
            }
        }
    }

    void Deflater::_grow_tables() noexcept {
        const unsigned before = _config.hash_bits;
        const size_t links = _prev.size();
        _size_tables(2 * _written);
        if (_config.hash_bits == before && _prev.size() == links) {
            return;
        }
        std::fill(_head.begin(), _head.begin() + (ptrdiff_t(1) << _config.hash_bits), 0u);
        if (_config.fast && _config.long_bits) {
            std::fill(_long.begin(), _long.begin() + (ptrdiff_t(_config.ways) << _config.long_bits), 0u);
        }
        _insert_history(_pos > WindowSize ? _pos - WindowSize : 0, _pos);
        _chained = _pos >= MinMatch - 1 ? _pos - (MinMatch - 1) : 0;
    }


    void Deflater::_insert_fast(uint32_t p) noexcept {
        const uint64_t v = _load64(_window.data() + p);
        const uint32_t e = _offset + p + 1;
        _head[_hash4(uint32_t(v))] = e;
        if (_config.long_bits) {
            uint32_t* bucket = &_long[size_t(_hash7(v)) * _config.ways];
            if (_config.ways == 2) {
                bucket[1] = bucket[0];
            }
            bucket[0] = e;
        }
    }

    namespace {
        // The acceptance of short matches at levels 7 to 9, by measurement
        // (DESIGN 1172). A match shorter than PricedBelow (PricedBelowFiltered
        // for filtered data) is taken only where its length and distance
        // codes, with their extra bits, are priced more than PayMargin (one
        // bit) below its bytes' literal codes. The prices are in sixteenths
        // of a bit:
        // those of the codes the previous block was written with (or of the
        // fixed codes, a new stream; a symbol the block did not use priced
        // at UnseenBits, a rare one's length, chosen, not tuned), and, once
        // the block has WarmSymbols, the block's own counts (a symbol of f
        // among n costs log2(n / f)), worked out again at each doubling of
        // its symbols, at most RepriceCap symbols apart. Prices from the
        // block's own symbols feed on themselves once matches take a block
        // over (its literals rare, so priced high, so more matches): a
        // warm-up of 32 symbols, not 128, left random text of few letters
        // 10 % smaller (filtered; 9 % under zlib's Z_FILTERED, where 128
        // was 1 % over it), the corpora within 0.2 %. Literals priced by the
        // block's bytes instead (those inside its matches too) measured
        // still smaller on photographs' rows and some 40 % slower on them,
        // and were not kept. On text, source and
        // binaries only a match of three bytes is weighed (a far one costs
        // more than its literals); on filtered rows (PNG) a match up to 9
        // bytes is, where photographs and drawn images pull a fixed length
        // threshold opposite ways and the prices serve both.
        constexpr uint32_t PricedBelow = 4;
        constexpr uint32_t PricedBelowFiltered = 10;
        constexpr uint32_t PayMargin = 16;
        constexpr uint16_t UnseenBits = 12;
        constexpr uint32_t WarmSymbols = 32;
        constexpr uint32_t RepriceCap = 256;

        // log2(x) in sixteenths of a bit, x >= 1: the integer part from
        // the top bit, the fraction from the next four bits, linear between
        // (monotone, as the prices need)
        uint32_t log16(uint32_t x) noexcept {
            const uint32_t top = uint32_t(std::bit_width(x)) - 1;
            const uint32_t frac = top >= 4 ? (x >> (top - 4)) & 15 : (x << (4 - top)) & 15;
            return top * 16 + frac;
        }

        // The chain walk inside a run of one byte (_chain_walk). A run's
        // positions share their hash, so they lie on a chain one after
        // another, and a period a little longer than a level's probes with
        // a run in each (a smooth gradient's rows, lines of spaces) spent
        // every probe on the newest run before reaching the position one
        // period back. The walk steps over a run's positions by reading its
        // bytes, eight a load, in order, where a probe is a load of the
        // ring at a place of its own and one from the window: the first
        // RunDearBytes bytes stepped over cost a probe each, as the
        // positions they stand for did, and each byte past them a 64th of a
        // probe. Measured (DESIGN 1172, round 1): every byte at a 64th made
        // levels 7 and 8 11 to 23 % slower on source and binaries than the
        // walk of every position, whose short runs (indentation, the zeros
        // of small integers) then let the walk reach far more positions,
        // each a cache miss, for at most 0.2 % of size; with 16 at a probe
        // they run 2 to 26 % faster than that walk, and level 9 still
        // reaches a period of 4096 bytes back. Bytes are read eight at a
        // load: 16 at a NEON step was up to 1.9 times as fast in a loop of
        // its own (1.2 at 8 bytes, even at 3) but 3 to 32 % slower in the
        // walk on source, binaries and PNG's rows, 5 to 14 % faster on runs
        // alone
        constexpr uint32_t RunBytesPerProbe = 64;
        constexpr uint32_t RunDearBytes = 16;

        // The bytes from q on equal to fill's byte, at most cap (q[0..cap)
        // readable)
        uint32_t run_ahead(const uint8_t* q, uint64_t fill, uint32_t cap) noexcept {
            uint32_t n = 0;
            while (n + 8 <= cap) {
                uint64_t v;
                std::memcpy(&v, q + n, 8);
                if (const uint64_t d = v ^ fill) {
                    if constexpr (std::endian::native == std::endian::little) {
                        return n + uint32_t(std::countr_zero(d) >> 3);
                    } else {
                        return n + uint32_t(std::countl_zero(d) >> 3);
                    }
                }
                n += 8;
            }
            while (n < cap && q[n] == uint8_t(fill)) {
                ++n;
            }
            return n;
        }

        // The bytes just before q equal to fill's byte, at most cap
        // (q[-cap..0) readable)
        uint32_t run_behind(const uint8_t* q, uint64_t fill, uint32_t cap) noexcept {
            uint32_t n = 0;
            while (n + 8 <= cap) {
                uint64_t v;
                std::memcpy(&v, q - n - 8, 8);
                if (const uint64_t d = v ^ fill) {
                    if constexpr (std::endian::native == std::endian::little) {
                        return n + uint32_t(std::countl_zero(d) >> 3);
                    } else {
                        return n + uint32_t(std::countr_zero(d) >> 3);
                    }
                }
                n += 8;
            }
            while (n < cap && q[-1 - int32_t(n)] == uint8_t(fill)) {
                ++n;
            }
            return n;
        }
    }

    Deflater::ChainMatch Deflater::_chain_walk(uint32_t p, uint32_t link, uint32_t floor, uint32_t probes) noexcept {
        const uint8_t* w = _window.data();
        const uint8_t* here = w + p;
        const uint32_t at = _offset + p;
        const uint32_t limit = std::min<uint32_t>(MaxMatch, _end - p);
        uint32_t best = floor;
        uint32_t distance = 0;
        // the work spent, in 64ths of a probe (RunBytesPerProbe): a
        // position tried costs a probe, so does each of the first
        // RunDearBytes bytes stepped over in a run, each byte past them a
        // 64th
        uint32_t spent = 0;
        const uint32_t budget = probes * RunBytesPerProbe;
        // a longer match agrees on the four bytes ending at its byte best;
        // while nothing is found, on the first three
        uint32_t o = best >= 3 ? best - 3 : 0;
        uint32_t mask = best >= 3 ? 0xFFFFFFFFu : 0x00FFFFFFu;
        uint32_t want = _load32(here + o) & mask;
        // p in a run of one byte (three or more): the run's length, up to
        // the match's limit, else 0. Every position of such a run before p
        // lies on p's chain, the newest first, and of a run only the
        // position whose own run is as long as p's can match past it: the
        // walk tries that one and steps over the rest
        const uint32_t first3 = _load32(here) & 0x00FFFFFFu;
        const uint64_t fill = uint64_t(here[0]) * 0x0101010101010101u;
        const uint32_t run = first3 == uint32_t(fill & 0x00FFFFFFu) ? run_ahead(here, fill, limit) : 0;
        const uint32_t lowest = std::max(_offset, at > WindowSize ? at - WindowSize : 0);
        while (link && spent < budget && best < limit) {
            const uint32_t c = link - 1;   // the absolute position
            if (c >= at || at - c > WindowSize) {
                break;
            }
            spent += RunBytesPerProbe;
            const uint8_t* there = w + (c - _offset);
            const uint32_t older = _prev[c & _prev_mask];
            if (run && older == c && (_load32(there) & 0x00FFFFFFu) == first3) {
                // c in a run of p's byte, the position before it next on
                // the chain: c's forward run (to one past p's tells longer
                // from as long) and the run's bytes before c, as far as the
                // oldest position and the work left allow
                const uint32_t ahead = run_ahead(there, fill, run + 1);
                const uint32_t left = budget - std::min(budget, spent);
                const uint32_t afford = left >= RunDearBytes * RunBytesPerProbe
                    ? RunDearBytes + (left - RunDearBytes * RunBytesPerProbe) : left / RunBytesPerProbe;
                const uint32_t room = std::min(c - lowest, afford);
                const uint32_t behind = run_behind(there, fill, room);
                const uint32_t dear = std::min(behind, RunDearBytes);
                spent += dear * RunBytesPerProbe + (behind - dear);
                // the forward run grows by one a position back: the one
                // with p's run, or the run's first when it is shorter; one
                // with a longer run matches p's run alone, as c then does
                const uint32_t back = ahead < run ? std::min(run - ahead, behind) : 0;
                const uint32_t u = c - back;
                uint32_t n = std::min(ahead + back, run);
                if (ahead + back == run) {
                    n = match_length(here, w + (u - _offset), run, limit);
                }
                if (n > best) {
                    best = n;
                    distance = at - u;
                    o = best - 3;
                    mask = 0xFFFFFFFFu;
                    want = _load32(here + o);
                }
                if (behind == room) {
                    break;   // the run reaches the oldest position, or the work is spent
                }
                // on from the run's first position, whose older link is
                // before the run
                const uint32_t start = c - behind;
                const uint32_t before = behind ? _prev[start & _prev_mask] : older;
                if (before > start) {
                    break;
                }
                link = before;
                continue;
            }
            if ((_load32(there + o) & mask) == want) {
                const uint32_t n = match_length(here, there, 0, limit);
                if (n > best) {
                    best = n;
                    distance = at - c;
                    o = best - 3;
                    mask = 0xFFFFFFFFu;
                    want = _load32(here + o);
                }
            }
            if (older >= link) {
                break;
            }
            link = older;
        }
        _chain_steps += spent / RunBytesPerProbe;
        if (best <= floor) {
            return {0, 0};
        }
        if (best < (_filtered ? PricedBelowFiltered : PricedBelow) && !_pays(p, best, distance)) {
            return {0, 0};
        }
        return {best, distance};
    }

    void Deflater::_price_by_codes(const HuffmanTable& lit, const HuffmanTable& dist) noexcept {
        for (unsigned s = 0; s < 286; ++s) {
            _price[s] = uint16_t(16 * (lit.lengths[s] ? lit.lengths[s] : UnseenBits));
        }
        for (unsigned s = 0; s < 30; ++s) {
            _price[286 + s] = uint16_t(16 * (dist.lengths[s] ? dist.lengths[s] : UnseenBits));
        }
        _repriced_at = WarmSymbols;
    }

    void Deflater::_price_fixed() noexcept {
        for (unsigned s = 0; s < 286; ++s) {
            _price[s] = uint16_t(16 * FixedLitLengths[s]);
        }
        for (unsigned s = 0; s < 30; ++s) {
            _price[286 + s] = 16 * 5;
        }
        _repriced_at = WarmSymbols;
    }

    bool Deflater::_pays(uint32_t p, uint32_t length, uint32_t distance) noexcept {
        if (_symbol_count >= _repriced_at) {
            // the block's own counts: a symbol of f among n costs log2(n / f)
            const uint32_t all = log16(uint32_t(_symbol_count) + 1);   // f + 1 <= n + 1: no price below 0
            for (unsigned s = 0; s < 286; ++s) {
                _price[s] = uint16_t(all - log16(_lit_freq[s] + 1));
            }
            const uint32_t matches = log16(_block_matches + 1);
            for (unsigned s = 0; s < 30; ++s) {
                _price[286 + s] = uint16_t(matches - log16(_dist_freq[s] + 1));
            }
            _repriced_at = uint32_t(_symbol_count) + std::min<uint32_t>(uint32_t(_symbol_count), RepriceCap);
        }
        const uint8_t* w = _window.data() + p;
        uint32_t literal = 0;
        for (uint32_t i = 0; i < length; ++i) {
            literal += _price[w[i]];
        }
        const uint32_t lc = length_code(length);
        const uint32_t dc = distance_code(distance);
        const uint32_t match = _price[257 + lc] + _price[286 + dc] + 16 * (LengthExtra[lc] + DistanceExtra[dc]);
        return match + PayMargin < literal;
    }

    uint32_t Deflater::_table_match(uint32_t p, uint32_t& distance, bool insert) noexcept {
        const uint8_t* w = _window.data();
        const uint64_t v = _load64(w + p);
        const uint32_t abs = _offset + p;
        const uint32_t max_len = std::min<uint32_t>(MaxMatch, _end - p);
        uint32_t best = 0;
        auto consider = [&](uint32_t e) noexcept {
            if (e == 0) {
                return;
            }
            const uint32_t c = e - 1;
            if (c >= abs || abs - c > WindowSize) {
                return;
            }
            const uint8_t* m = w + (c - _offset);
            if (_load32(m) != uint32_t(v)) {
                return;
            }
            uint32_t len = match_length(w + p, m, 4, max_len);
            if (len > best) {
                best = len;
                distance = abs - c;
            }
        };
        if (_config.long_bits) {
            uint32_t* bucket = &_long[size_t(_hash7(v)) * _config.ways];
            consider(bucket[0]);
            if (_config.ways == 2) {
                consider(bucket[1]);
            }
            if (insert) {
                if (_config.ways == 2) {
                    bucket[1] = bucket[0];
                }
                bucket[0] = abs + 1;
            }
        }
        uint32_t& slot = _head[_hash4(uint32_t(v))];
        if (best < 16) {
            consider(slot);
        }
        if (insert) {
            slot = abs + 1;
        }
        return best;
    }

    void Deflater::_slide() noexcept {
        const uint32_t keep = std::min(_pos, WindowSize);
        const uint32_t delta = _pos - keep;
        sgcl::detail::copy_bytes(_window.data(), _window.data() + delta, _end - delta);
        _offset += delta;
        _end -= delta;
        _pos -= delta;
        _window_at += delta;
        _chained = _chained > delta ? _chained - delta : 0;
        if (_offset >= rebase_at) {
            const uint32_t r = _offset;
            for (auto* t : {&_head, &_prev, &_long}) {
                for (auto& e : *t) {
                    e = e > r ? e - r : 0;
                }
            }
            _offset = 0;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    Deflater::Deflater(int level, bool filtered, const uint8_t* dictionary, size_t dictionary_size, uint64_t input_size) noexcept
    : _level(level)
    , _filtered(filtered)
    , _config(level_config(level)) {
        // the tables wait for the data (_make_tables); the window and the
        // symbols grow with it (_room_for, the vectors' doubling), or are
        // made at once for the size given
        const size_t whole = size_t(level == 0 ? StoredMax : BufferSize);
        const uint64_t known = input_size == UINT64_MAX ? UINT64_MAX : input_size + std::min<size_t>(dictionary_size, WindowSize);
        _window.resize(size_t(std::min<uint64_t>(whole, std::max<uint64_t>(known == UINT64_MAX ? FirstWindow : known, FirstWindow))) + Slack);
        if (level != 0) {
            const size_t symbols = size_t(std::min<uint64_t>(MaxSymbols + 1, known == UINT64_MAX ? 1024 : known + 1));
            _lit.make_for_overwrite(symbols);
            _dist.make_for_overwrite(symbols);
        }
        _price_fixed();
        _seed(dictionary, dictionary_size);
    }

    namespace {
        // A table resized as ManagedTable::resize does, the block it leaves
        // zeroed first when the Deflater wipes (set_wiping): a new block,
        // the kept elements copied, the old one zeroed whole and let go
        template<class T>
        void resize_table(ManagedTable<T>& t, size_t n, bool wiping) noexcept {
            if (!wiping || t.size() == 0 || n == t.size()) {
                t.resize(n);
                return;
            }
            ManagedTable<T> g(n);
            sgcl::detail::copy_bytes(g.data(), t.data(), std::min(n, t.size()) * sizeof(T));
            crypto::detail::secure_zero(t.data(), t.size() * sizeof(T));
            t = std::move(g);
        }

        template<class T>
        void zero_table(ManagedTable<T>& t) noexcept {
            if (t.size()) {
                crypto::detail::secure_zero(t.data(), t.size() * sizeof(T));
            }
        }
    }

    void Deflater::_more_symbols() noexcept {
        const size_t n = std::max<size_t>(2 * _lit.size(), 1024);
        resize_table(_lit, n, _wiping);
        resize_table(_dist, n, _wiping);
    }

    void Deflater::_grow_window(size_t end) noexcept {
        const size_t whole = size_t(_level == 0 ? StoredMax : BufferSize) + Slack;
        resize_table(_window, std::min(whole, std::max(end + Slack, 2 * _window.size())), _wiping);   // the new part zero, as the window was
    }

    void Deflater::wipe() noexcept {
        zero_table(_window);
        zero_table(_lit);
        zero_table(_dist);
        crypto::detail::secure_zero_object(_bits_value);
        _bits_count = 0;
        reset();
    }

    void Deflater::reset(int level, const uint8_t* dictionary, size_t dictionary_size, uint64_t input_size) noexcept {
        _reset(std::min<uint64_t>(dictionary_size, WindowSize) + input_size);
        _level = level;
        _filtered = false;
        _config = level_config(level);
        const size_t window = (level == 0 ? StoredMax : BufferSize) + Slack;
        if (_window.size() < window) {
            resize_table(_window, window, _wiping);
        }
        _seed(dictionary, dictionary_size);
        if (level >= 1) {
            _make_tables(input_size);
        }
    }

    void Deflater::_make_tables(uint64_t input_size) noexcept {
        _size_tables(input_size);
        _tables = true;
        // the dictionary: the window's bytes before _pos (nothing is
        // matched before the tables are made)
        _insert_history(0, _pos);
        _chained = _pos >= MinMatch - 1 ? _pos - (MinMatch - 1) : 0;   // the last two wait for their third byte
    }

    void Deflater::_seed(const uint8_t* dictionary, size_t dictionary_size) noexcept {
        if (dictionary_size && _level != 0) {
            if (dictionary_size > WindowSize) {
                dictionary += dictionary_size - WindowSize;
                dictionary_size = WindowSize;
            }
            _room_for(dictionary_size);
            sgcl::detail::copy_bytes(_window.data(), dictionary, dictionary_size);
            _end = uint32_t(dictionary_size);
            _pos = _end;
            _block_at = _end;
        }
    }

    void Deflater::_reset(uint64_t ahead) noexcept {
        if (_head.empty()) {
            _offset = 0;
        } else {
            uint64_t next = uint64_t(_offset) + _end + WindowSize + 1;
            if (next + ahead >= rebase_at) {
                std::fill(_head.begin(), _head.end(), 0u);
                std::fill(_prev.begin(), _prev.end(), 0u);
                std::fill(_long.begin(), _long.end(), 0u);
                next = 0;
            }
            _offset = uint32_t(next);
        }
        _end = _pos = _chained = 0;
        _price_fixed();
        _window_at = _block_at = 0;
        _tables = false;
        _written = 0;
        _symbol_count = 0;
        _block_matches = 0;
        std::fill(std::begin(_lit_freq), std::end(_lit_freq), 0u);
        std::fill(std::begin(_dist_freq), std::end(_dist_freq), 0u);
        _misses = 0;
        _bits_value = 0;
        _bits_count = 0;
    }
}

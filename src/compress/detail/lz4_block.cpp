//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/lz4_block.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/lz_hash.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/core/detail/bytes.h>
#include <src/compress/detail/lz4_block_hc.h>   // IWYU pragma: keep (the bodies of the hash-chain searches, instantiated uncounted here)

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

// The decoder's loop starts on a 64-byte boundary, whatever the code linked
// before it: its speed followed the function's place in the program (fix-ccc
// grew unrelated code by 16 bytes and lz4 decode-binary fell from ~3170 to
// ~2930 MB/s, M2, the code unchanged); aligned, ~3170 in that layout too.
#if defined(__clang__) || defined(__GNUC__)
#define SGCL_LZ4_DECODE_ALIGN __attribute__((aligned(64)))
#else
#define SGCL_LZ4_DECODE_ALIGN
#endif

namespace sgcl::inline v1::compress::detail {
    SGCL_LZ4_DECODE_ALIGN Lz4DecodeResult lz4_decode_block(const uint8_t* src, size_t n, uint8_t* dst, uint8_t* dst_end, const uint8_t* low) noexcept {
        const uint8_t* ip = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        auto fail = [&](Lz4Decoded why) noexcept {
            return Lz4DecodeResult {why, 0, size_t(ip - src)};
        };
        // the room full at a sequence whose literals start at `start` and
        // whose token is `token_bytes` before `from`; it needs `need` bytes
        auto full = [&](uint8_t* start, const uint8_t* from, size_t token_bytes, size_t need) noexcept {
            return Lz4DecodeResult {Lz4Decoded::overflow, size_t(start - dst), size_t(ip - src), size_t(from - src) - token_bytes, need};
        };
        if (n == 0) {
            return fail(Lz4Decoded::truncated);
        }
        unsigned token;
        size_t ll;
        size_t ml;
        size_t offset;
        if (n >= 18 && dst_end - dst > 64) {
            const uint8_t* const fast_iend = iend - 17;   // a run of 14, the offset, the next token
            uint8_t* const fast_oend = dst_end - 64;
            // here ip < iend and op < fast_oend
            for (;;) {
                token = *ip++;
                ll = token >> 4;
                if (ll < 15) {
                    if (ip > fast_iend) {
                        goto literals;
                    }
                    lz4_copy16(op, ip);
                    op += ll;
                    ip += ll;
                } else {
                    unsigned b;
                    do {
                        if (ip >= iend) {
                            return fail(Lz4Decoded::truncated);
                        }
                        b = *ip++;
                        ll += b;
                    } while (b == 255);
                    if (ll > size_t(iend - ip) || ll > size_t(fast_oend - op) || size_t(iend - ip) - ll < 32) {
                        if (ll < 15) {
                            return fail(Lz4Decoded::overflow);
                        }
                        goto copy_literals;   // near an end, or past it: the careful copy says which
                    }
                    uint8_t* const e = op + ll;
                    const uint8_t* s = ip;
                    do {
                        lz4_copy16(op, s);
                        lz4_copy16(op + 16, s + 16);
                        op += 32;
                        s += 32;
                    } while (op < e);
                    op = e;
                    ip += ll;
                }
                offset = size_t(ip[0]) | size_t(ip[1]) << 8;
                ip += 2;
                ml = token & 15;
                if (ml < 15) {
                    ml += Lz4MinMatch;
                    if (op + ml >= fast_oend) {
                        goto match;
                    }
                    if (offset >= 8 && offset <= size_t(op - low)) {
                        const uint8_t* m = op - offset;
                        lz4_copy8(op, m);
                        lz4_copy8(op + 8, m + 8);
                        std::memcpy(op + 16, m + 16, 2);
                        op += ml;
                        continue;
                    }
                } else {
                    unsigned b;
                    do {
                        if (ip >= iend) {
                            return fail(Lz4Decoded::truncated);
                        }
                        b = *ip++;
                        ml += b;
                    } while (b == 255);
                    if (ml < 15) {
                        return fail(Lz4Decoded::overflow);
                    }
                    ml += Lz4MinMatch;
                    // signed: short literals may have taken op up to 14
                    // bytes past fast_oend, where an unsigned room wraps to
                    // a huge one and the copy runs past the slack
                    if (ptrdiff_t(ml) >= fast_oend - op) {
                        goto match;
                    }
                }
                if (offset == 0) {
                    return fail(Lz4Decoded::zero);
                }
                if (offset > size_t(op - low)) {
                    return fail(Lz4Decoded::offset);
                }
                op = lz4_copy_match(op, offset, ml);
                if (ip >= iend) {   // a block ends with literals, never after a match
                    return fail(Lz4Decoded::truncated);
                }
            }
        }
        // the careful loop
        for (;;) {
            if (ip >= iend) {   // a block ends with literals, never after a match
                return fail(Lz4Decoded::truncated);
            }
            token = *ip++;
            ll = token >> 4;
        literals:
            if (ll == 15) {
                unsigned b;
                do {
                    if (ip >= iend) {
                        return fail(Lz4Decoded::truncated);
                    }
                    b = *ip++;
                    ll += b;
                } while (b == 255);
                if (ll < 15) {   // wrapped: no input is that long
                    return fail(Lz4Decoded::overflow);
                }
            }
        copy_literals:
            if (ll > size_t(iend - ip)) {
                return fail(Lz4Decoded::truncated);
            }
            if (ll > size_t(dst_end - op)) {
                return full(op, ip, 1 + lz4_length_bytes(ll), ll);
            }
            if (size_t(iend - ip) >= ll + 16) {
                uint8_t* d = op;
                const uint8_t* s = ip;
                uint8_t* const e = op + ll;
                do {
                    lz4_copy16(d, s);
                    d += 16;
                    s += 16;
                } while (d < e);
            } else {
                sgcl::detail::copy_bytes(op, ip, ll);
            }
            op += ll;
            ip += ll;
            if (ip == iend) {   // the last sequence: literals only
                return {Lz4Decoded::ok, size_t(op - dst), 0};
            }
            if (iend - ip < 2) {
                return fail(Lz4Decoded::truncated);
            }
            offset = size_t(ip[0]) | size_t(ip[1]) << 8;
            ip += 2;
            ml = token & 15;
            if (ml == 15) {
                unsigned b;
                do {
                    if (ip >= iend) {
                        return fail(Lz4Decoded::truncated);
                    }
                    b = *ip++;
                    ml += b;
                } while (b == 255);
                if (ml < 15) {
                    return fail(Lz4Decoded::overflow);
                }
            }
            ml += Lz4MinMatch;
        match:
            if (offset == 0) {
                return fail(Lz4Decoded::zero);
            }
            if (offset > size_t(op - low)) {
                return fail(Lz4Decoded::offset);
            }
            if (ml > size_t(dst_end - op)) {
                // the token, the literals' length, the literals, the offset, the match's length
                return full(op - ll, ip, 1 + lz4_length_bytes(ll) + ll + 2 + lz4_length_bytes(ml - Lz4MinMatch), ll + ml);
            }
            op = lz4_copy_match(op, offset, ml);
        }
    }

    void Lz4Mid::shift(uint32_t delta) noexcept {
        for (size_t i = 0, k = entries(); i < k; ++i) {
            _long[i] = _long[i] > delta ? _long[i] - delta : 0;
            _short[i] = _short[i] > delta ? _short[i] - delta : 0;
        }
    }

    void Lz4Hc::load(MatchOrigin o, const uint8_t* to) noexcept {
        _origin = o;
        _next = o.index;
        if (to - o.at >= ptrdiff_t(Lz4MinMatch)) {
            _insert(to - Lz4MinMatch + 1);
        }
    }

    void Lz4Hc::shift(uint32_t delta) noexcept {
        // a head below delta, gone from the window, becomes empty (not 0:
        // the position that would be at 0 would link to itself)
        for (size_t i = 0; i < (size_t(1) << HashBits); ++i) {
            _head[i] = _head[i] >= delta && _head[i] < Empty ? _head[i] - delta : Empty;
        }
        _next = _next > delta ? _next - delta : 0;
    }
}

namespace sgcl::inline v1::compress::detail {
    void Lz4Fast::reset() noexcept {
        std::fill(std::begin(_table), std::end(_table), 0u);
    }

    void Lz4Fast::shift(uint32_t delta) noexcept {
        for (auto& v : _table) {
            v = v > delta ? v - delta : 0;
        }
    }

    void Lz4Fast::load(MatchOrigin o, const uint8_t* to) noexcept {
        for (const uint8_t* p = o.at; p + 8 <= to; ++p) {
            _table[lz4_hash5(p)] = o.of(p);
        }
    }

    void Lz4Mid::reset() noexcept {
        std::fill(_long.get(), _long.get() + entries(), 0u);
        std::fill(_short.get(), _short.get() + entries(), 0u);
    }

    void Lz4Mid::_fit(size_t span, MatchOrigin o, const uint8_t* from, const uint8_t* to) noexcept {
        const unsigned want = std::clamp(unsigned(std::bit_width(span)) + 1, MinBits, TableBits);
        if (want <= _bits) {
            return;
        }
        _bits = want;
        _long.reset(new uint32_t[entries()]);
        _short.reset(new uint32_t[entries()]);
        reset();
        for (const uint8_t* p = from; p + 8 <= to; ++p) {
            _put(o, p);
        }
    }

    void Lz4Mid::load(MatchOrigin o, const uint8_t* to) noexcept {
        _fit(size_t(to - o.at), o, o.at, o.at);
        for (const uint8_t* p = o.at; p + 8 <= to; ++p) {
            _put(o, p);
        }
    }

    uint8_t* Lz4Mid::compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst) noexcept {
        // the history a match can reach and the bytes given
        const uint8_t* const low = o.at;
        const uint8_t* reach = size_t(src - low) > Lz4MaxDistance ? src - Lz4MaxDistance : low;
        _fit(size_t(src - reach) + n, o, reach, src);
        // the tables and the shifts in locals: a store into a table could
        // otherwise be taken for one into _bits (both unsigned)
        uint32_t* const long_table = _long.get();
        uint32_t* const short_table = _short.get();
        const unsigned shift8 = 64 - _bits, shift4 = 32 - _bits;
        auto hash8 = [shift8](const uint8_t* p) noexcept {
            return uint32_t((lz4_read64(p) * LzHash8) >> shift8);
        };
        auto hash4 = [shift4](const uint8_t* p) noexcept {
            return (lz4_read32(p) * LzHash4) >> shift4;
        };
        auto put = [&](const uint8_t* p) noexcept {
            const uint32_t i = o.of(p);
            long_table[hash8(p)] = i;
            short_table[hash4(p)] = i;
        };
        const uint8_t* ip = src;
        const uint8_t* anchor = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        if (n < Lz4MatchFindLimit + 1) {
            return lz4_put_sequence(op, anchor, iend, 0, 0);
        }
        const uint8_t* const mflimit = iend - Lz4MatchFindLimit;
        const uint8_t* const matchlimit = iend - Lz4LastLiterals;
        const uint32_t low_index = o.index;
        while (ip <= mflimit) {
            const uint32_t here = o.of(ip);
            const uint32_t hl = hash8(ip);
            const uint32_t hs = hash4(ip);
            const uint32_t cl = long_table[hl];
            const uint32_t cs = short_table[hs];
            long_table[hl] = here;
            short_table[hs] = here;
            const uint32_t word = lz4_read32(ip);
            size_t len = 0;
            uint32_t candidate = 0;
            if (cl >= low_index && here - cl - 1 < Lz4MaxDistance && lz4_read32(o.ptr(cl)) == word) {
                len = Lz4MinMatch + lz4_count(ip + Lz4MinMatch, o.ptr(cl) + Lz4MinMatch, matchlimit);
                candidate = cl;
            }
            if (cs >= low_index && here - cs - 1 < Lz4MaxDistance && cs != cl && lz4_read32(o.ptr(cs)) == word) {
                const size_t l = Lz4MinMatch + lz4_count(ip + Lz4MinMatch, o.ptr(cs) + Lz4MinMatch, matchlimit);
                if (l > len) {
                    len = l;
                    candidate = cs;
                }
            }
            if (!len) {
                ip += 1 + (size_t(ip - anchor) >> 7);   // a long run of misses steps faster
                continue;
            }
            const uint8_t* match = o.ptr(candidate);
            while (ip > anchor && match > low && ip[-1] == match[-1]) {
                --ip;
                --match;
                ++len;
            }
            op = lz4_put_sequence(op, anchor, ip, size_t(ip - match), len);
            const uint8_t* end = ip + len;
            // every fifth position of the match into the tables
            for (const uint8_t* q = ip + 1; q < end && q + 8 <= iend; q += 5) {
                put(q);
            }
            if (end - 2 <= mflimit) {
                put(end - 2);
            }
            ip = end;
            anchor = ip;
        }
        return lz4_put_sequence(op, anchor, iend, 0, 0);
    }

    Lz4Hc::Lz4Hc() noexcept
    : _head(new uint32_t[size_t(1) << HashBits])
    , _chain(new uint16_t[Lz4Window]) {
        reset();
    }

    void Lz4Hc::reset() noexcept {
        std::fill(_head.get(), _head.get() + (size_t(1) << HashBits), Empty);
        std::fill(_chain.get(), _chain.get() + Lz4Window, uint16_t(0xFFFF));
        _next = 0;
    }

    uint8_t* Lz4Hc::compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int level) noexcept {
        return _compress<false>(o, src, n, dst, level);
    }
}

namespace sgcl::inline v1::compress::detail {
    void Lz4Hc::copy_from(const Lz4Hc& o) noexcept {
        std::copy(o._head.get(), o._head.get() + (size_t(1) << HashBits), _head.get());
        std::copy(o._chain.get(), o._chain.get() + Lz4Window, _chain.get());
        _next = o._next;
        _origin = o._origin;
    }
}

namespace sgcl::inline v1::compress::detail {
    void Lz4Mid::copy_from(const Lz4Mid& o) noexcept {
        if (_bits != o._bits) {
            _bits = o._bits;
            _long.reset(o._bits ? new uint32_t[entries()] : nullptr);
            _short.reset(o._bits ? new uint32_t[entries()] : nullptr);
        }
        std::copy(o._long.get(), o._long.get() + entries(), _long.get());
        std::copy(o._short.get(), o._short.get() + entries(), _short.get());
    }
}

namespace sgcl::inline v1::compress::detail {
    uint8_t* Lz4Fast::compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int acceleration) noexcept {
        const uint8_t* const low = o.at;
        const uint8_t* ip = src;
        const uint8_t* anchor = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        if (n < Lz4MatchFindLimit + 1) {
            return lz4_put_sequence(op, anchor, iend, 0, 0);
        }
        const uint8_t* const mflimit = iend - Lz4MatchFindLimit;   // a match starts at or before
        const uint8_t* const matchlimit = iend - Lz4LastLiterals;  // a match ends at or before
        const uint32_t low_index = o.index;
        const unsigned skip_trigger = 6;
        const unsigned accel = unsigned(std::max(acceleration, 1));
        // the history's positions go in as they are reached, except
        // the first, which no match may precede
        _table[lz4_hash5(ip)] = o.of(ip);
        ++ip;
        uint32_t forward_hash = lz4_hash5(ip);
        for (;;) {
            const uint8_t* match;
            // find a match
            {
                const uint8_t* forward = ip;
                unsigned step = 1;
                unsigned searches = accel << skip_trigger;
                for (;;) {
                    const uint32_t h = forward_hash;
                    ip = forward;
                    forward += step;
                    step = searches++ >> skip_trigger;
                    if (forward > mflimit + 1) {
                        return lz4_put_sequence(op, anchor, iend, 0, 0);
                    }
                    const uint32_t candidate = _table[h];
                    forward_hash = lz4_hash5(forward);
                    const uint32_t here = o.of(ip);
                    _table[h] = here;
                    // the candidate's place past o.at: one subtraction both
                    // tests it (below low_index it wraps to 2^31 or more,
                    // every position lying below 2^31: Lz4Engine::room) and
                    // places it (o.ptr's sum)
                    const uint32_t past = candidate - low_index;
                    if (int32_t(past) >= 0 && here - candidate <= Lz4MaxDistance) {
                        match = low + past;
                        if (lz4_read32(match) == lz4_read32(ip)) {
                            break;
                        }
                    }
                }
            }
            // back over the literals while the bytes before agree
            while (ip > anchor && match > low && ip[-1] == match[-1]) {
                --ip;
                --match;
            }
            for (;;) {
                // the match's length, and the sequence
                const size_t ml = Lz4MinMatch + lz4_count(ip + Lz4MinMatch, match + Lz4MinMatch, matchlimit);
                op = lz4_put_sequence(op, anchor, ip, size_t(ip - match), ml);
                ip += ml;
                anchor = ip;
                if (ip > mflimit) {
                    return lz4_put_sequence(op, anchor, iend, 0, 0);
                }
                // the position two back, and a match right here
                _table[lz4_hash5(ip - 2)] = o.of(ip - 2);
                const uint32_t h = lz4_hash5(ip);
                const uint32_t candidate = _table[h];
                const uint32_t here = o.of(ip);
                _table[h] = here;
                const uint32_t past = candidate - low_index;   // as in the search above
                if (int32_t(past) >= 0 && here - candidate <= Lz4MaxDistance && lz4_read32(low + past) == lz4_read32(ip)) {
                    match = low + past;
                    continue;
                }
                break;
            }
            forward_hash = lz4_hash5(++ip);
        }
    }
}

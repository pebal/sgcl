//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the bodies of the hash-chain
// searches of sgcl/compress/detail/lz4_block.h, templates of the count of
// their work. The library instantiates them uncounted (Lz4Hc::compress,
// lz4_block.cpp); the tests include this header and instantiate the counted
// form through Lz4HcCounted, so the library carries no counted copy of the
// searches (later-perf L10; DESIGN 571: no public header includes src/)
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/match_count.h>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    template<bool Counted>
    auto Lz4Hc::_wider(const uint8_t* q, const uint8_t* lower, const uint8_t* limit, unsigned attempts, uint32_t longer) noexcept -> Wide {
        _insert(q);
        Wide best;
        best.length = longer;
        const uint32_t here = _origin.of(q);
        uint32_t candidate = _head[lz4_hash4(q)];
        const uint32_t low = _origin.index;
        const uint32_t floor = here > Lz4MaxDistance + low ? here - uint32_t(Lz4MaxDistance) : low;
        const uint32_t first = lz4_read32(q);
        const uint8_t* const window = _origin.at;
        const size_t back_room = size_t(q - lower);
        // a longer match begins at lower or after and so covers the byte
        // at lower + longer: a candidate that does not agree there is
        // passed over at once
        const uint8_t* const must = lower + longer;
        if (must >= limit) {
            return best;
        }
        ptrdiff_t at = must - q;
        const uint32_t span = here - floor;   // a candidate c is one when here - c is 1..span
        [[maybe_unused]] uint64_t work = 0;   // counted only for Lz4HcCounted
        while (attempts--) {
            if (uint32_t(here - 1 - candidate) >= span) {   // before the floor, or wrapped by a link past the window
                break;
            }
            const uint8_t* m = _origin.ptr(candidate);
            if constexpr (Counted) {
                ++work;
            }
            if (m[at] == q[at] && lz4_read32(m) == first) {
                const size_t forward = Lz4MinMatch + lz4_count(q + Lz4MinMatch, m + Lz4MinMatch, limit);
                const size_t back = lz4_count_back(q, m, std::min(back_room, size_t(m - window)));
                if constexpr (Counted) {
                    work += (forward + back) >> 3;
                }
                if (forward + back > best.length) {
                    best = {q - back, uint32_t(forward + back), here - candidate};
                    if (lower + best.length >= limit) {
                        break;
                    }
                    at = lower + best.length - q;   // a longer one still must reach one byte further
                }
            }
            candidate -= _chain[candidate & 0xFFFF];
        }
        if constexpr (Counted) {
            _work += work;
        }
        return best;
    }

    template<bool Counted>
    uint8_t* Lz4Hc::_ahead(const uint8_t* src, size_t n, uint8_t* dst, unsigned attempts) noexcept {
        const uint8_t* anchor = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        if (n < Lz4MatchFindLimit + 1) {
            return lz4_put_sequence(op, anchor, iend, 0, 0);
        }
        const uint8_t* const mflimit = iend - Lz4MatchFindLimit;
        const uint8_t* const matchlimit = iend - Lz4LastLiterals;
        constexpr ptrdiff_t TokenLength = 18;   // the longest match the token holds alone
        auto end_of = [](const Wide& w) noexcept {
            return w.start + w.length;
        };
        auto put = [&](const Wide& w) noexcept {
            op = lz4_put_sequence(op, anchor, w.start, w.offset, w.length);
            anchor = end_of(w);
        };
        // Cuts the front of b so that it begins where a, kept up to
        // TokenLength bytes, ends (a shortened when b would lose its
        // last four bytes)
        auto share_token = [&](Wide& a, Wide& b) noexcept {
            ptrdiff_t keep = std::min<ptrdiff_t>(a.length, TokenLength);
            if (a.start + keep > end_of(b) - Lz4MinMatch) {
                keep = (b.start - a.start) + ptrdiff_t(b.length) - ptrdiff_t(Lz4MinMatch);
            }
            const ptrdiff_t cut = keep - (b.start - a.start);
            if (cut > 0) {
                b.start += cut;
                b.length -= uint32_t(cut);
            }
            return keep;
        };
        const uint8_t* ip = src;
        while (ip <= mflimit) {
            const Match found = _longest<false, Counted>(ip, matchlimit, attempts, Match {});
            if (found.length < Lz4MinMatch) {
                ++ip;
                continue;
            }
            Wide a {ip, found.length, found.offset};
            Wide fallback = a;   // A as first found, should it be replaced and B then not reach past it
            Wide b, c;
            bool have_b = false;
            for (;;) {
                if (!have_b) {
                    b = end_of(a) <= mflimit ? _wider<Counted>(end_of(a) - 2, a.start, matchlimit, attempts, a.length) : Wide {};
                    if (!b.offset) {
                        put(a);
                        break;
                    }
                    if (fallback.start < a.start && b.start < end_of(fallback)) {
                        a = fallback;
                    }
                    if (b.start - a.start < 3) {
                        a = b;
                        continue;
                    }
                    have_b = true;
                }
                if (b.start - a.start < TokenLength) {
                    share_token(a, b);
                }
                c = end_of(b) <= mflimit ? _wider<Counted>(end_of(b) - 3, b.start, matchlimit, attempts, b.length) : Wide {};
                if (!c.offset) {
                    if (b.start < end_of(a)) {
                        a.length = uint32_t(b.start - a.start);
                    }
                    put(a);
                    put(b);
                    break;
                }
                if (c.start < end_of(a) + 3) {
                    if (c.start >= end_of(a)) {
                        if (b.start < end_of(a)) {
                            const ptrdiff_t cut = end_of(a) - b.start;
                            b.start += cut;
                            b.length -= uint32_t(cut);
                            if (b.length < Lz4MinMatch) {
                                b = c;
                            }
                        }
                        put(a);
                        a = c;
                        fallback = b;
                        have_b = false;
                        continue;
                    }
                    b = c;
                    continue;
                }
                if (b.start < end_of(a)) {
                    if (b.start - a.start < TokenLength) {
                        a.length = uint32_t(share_token(a, b));
                    } else {
                        a.length = uint32_t(b.start - a.start);
                    }
                }
                put(a);
                a = b;
                b = c;
            }
            ip = anchor;
        }
        return lz4_put_sequence(op, anchor, iend, 0, 0);
    }

    template<bool Counted>
    uint8_t* Lz4Hc::_optimal(const uint8_t* src, size_t n, uint8_t* dst, unsigned attempts, size_t sufficient, bool full) noexcept {
        const uint8_t* ip = src;
        const uint8_t* anchor = src;
        const uint8_t* const iend = src + n;
        uint8_t* op = dst;
        if (n < Lz4MatchFindLimit + 1) {
            return lz4_put_sequence(op, anchor, iend, 0, 0);
        }
        if (!_nodes) {
            _nodes.reset(new Node[OptNum + 1]);
            _steps.reset(new Step[OptNum + 1]);
        }
        Node* const opt = _nodes.get();
        Step* const steps = _steps.get();
        const uint8_t* const mflimit = iend - Lz4MatchFindLimit;
        const uint8_t* const matchlimit = iend - Lz4LastLiterals;
        while (ip <= mflimit) {
            const Match first = _longest<true, Counted>(ip, matchlimit, attempts, Match {});
            if (first.length < Lz4MinMatch) {
                ++ip;
                continue;
            }
            if (first.length >= sufficient) {
                op = lz4_put_sequence(op, anchor, ip, first.offset, first.length);
                ip += first.length;
                anchor = ip;
                continue;
            }
            // opt[i]: the cheapest way to ip + i, priced from ip (the
            // literals pending since anchor go on as a run)
            size_t last = 0;
            opt[0] = {0, 0, 0, uint32_t(ip - anchor)};
            auto price_matches = [&](size_t at, const Match& m, size_t shortest = Lz4MinMatch) noexcept {
                if (at + m.length > last) {
                    for (size_t k = last + 1; k <= at + m.length; ++k) {
                        opt[k] = {UINT32_MAX, 0, 0, 0};
                    }
                    last = at + m.length;
                }
                const uint32_t from = opt[at].price;
                if constexpr (Counted) {
                    _work += m.length - shortest + 1;
                }
                for (size_t ml = shortest; ml <= m.length; ++ml) {
                    const uint32_t p = from + _match_price(ml);
                    if (p < opt[at + ml].price) {
                        opt[at + ml] = {p, uint32_t(ml), m.offset, 0};
                    }
                }
            };
            price_matches(0, first);
            size_t end = 0;
            Match forced;
            for (size_t cur = 1;; ++cur) {
                if (cur > last) {
                    end = last;
                    break;
                }
                // a literal from cur - 1: one byte, and one more where
                // the run's length takes another byte (at 15, and every
                // 255 after)
                const Node& prev = opt[cur - 1];
                const uint32_t lits = prev.literals + 1;
                const uint32_t lp = prev.price + 1 + (lits >= 15 && (lits - 15) % 255 == 0);
                if (lp < opt[cur].price) {
                    opt[cur] = {lp, 0, 0, lits};
                }
                const uint8_t* p = ip + cur;
                if (p > mflimit) {
                    continue;
                }
                // no search where the next position costs no more
                // (inside a long match), and, but for the fullest
                // level, only for a match reaching past the farthest
                // position priced
                if (cur + 1 <= last && opt[cur + 1].price <= opt[cur].price &&
                    (!full || (cur + Lz4MinMatch <= last && opt[cur + Lz4MinMatch].price < opt[cur].price + 3))) {
                    continue;
                }
                const uint32_t at_least = full ? 0 : uint32_t(last > cur ? last - cur : 0);
                const Match m = _longest<true, Counted>(p, matchlimit, attempts, Match {at_least, 0});
                if (m.length < Lz4MinMatch || !m.offset) {
                    continue;
                }
                if (m.length >= sufficient || cur + m.length >= OptNum) {
                    end = cur;
                    forced = m;
                    break;
                }
                price_matches(cur, m);
                // the same match from as far back as it agrees: found
                // here through another chain than the one of its start
                size_t back = 0;
                const uint8_t* mp = p - m.offset;
                const size_t back_limit = std::min(cur, size_t(mp - _origin.at));
                while (back < back_limit && p[-1 - ptrdiff_t(back)] == mp[-1 - ptrdiff_t(back)]) {
                    ++back;
                }
                if constexpr (Counted) {
                    _work += back;
                }
                if (back) {
                    price_matches(cur - back, Match {uint32_t(m.length + back), m.offset}, back + 1);
                }
            }
            // the path back from end, then forwards
            size_t count = 0;
            for (size_t at = end; at > 0;) {
                if (opt[at].length) {
                    steps[count++] = {uint32_t(at), opt[at].length, opt[at].offset};
                    at -= opt[at].length;
                } else {
                    --at;
                }
            }
            while (count) {
                const Step& s = steps[--count];
                const uint8_t* match_end = ip + s.end;
                op = lz4_put_sequence(op, anchor, match_end - s.length, s.offset, s.length);
                anchor = match_end;
            }
            if (forced.length) {
                op = lz4_put_sequence(op, anchor, ip + end, forced.offset, forced.length);
                anchor = ip + end + forced.length;
                ip = anchor;
            } else {
                ip += end;
            }
        }
        return lz4_put_sequence(op, anchor, iend, 0, 0);
    }

    template<bool Counted>
    uint8_t* Lz4Hc::_compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int level) noexcept {
        // every index below Empty, so that an empty head reaches no index
        // (Lz4Engine::room shifts the tables before 2^31)
        assert(uint64_t(o.index) + size_t(src + n - o.at) < Empty && "Lz4Hc: an index at 2^31 or past");
        _origin = o;
        if (_next < o.index) {
            _next = o.index;
        }
        if (level >= 10) {
            static constexpr unsigned attempts[3] = {96, 512, 16384};
            static constexpr size_t sufficient[3] = {64, 128, OptNum};
            return _optimal<Counted>(src, n, dst, attempts[level - 10], sufficient[level - 10], level == 12);
        }
        const unsigned attempts = level <= 2 ? 2u : 1u << (level - 1);
        return _ahead<Counted>(src, n, dst, attempts);
    }

    // For the tests that bound the searches' work a byte of input: compress
    // with every candidate taken from a chain, every eight bytes compared,
    // every byte walked over a run or a match for a link and every length
    // priced by the optimal parser counted into Lz4Hc::work() (measured with
    // the count in compress itself: 2.8 to 5.3 % more instructions at
    // level 3, lz4-hc-time)
    struct Lz4HcCounted {
        static uint8_t* compress(Lz4Hc& hc, MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int level) noexcept {
            return hc._compress<true>(o, src, n, dst, level);
        }
    };
}

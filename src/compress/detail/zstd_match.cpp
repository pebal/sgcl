//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_match.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/lz_hash.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_opt.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace sgcl::inline v1::compress::detail {
    constinit uint32_t ZstdMatcher::rebase_at = uint32_t(1) << 31;

    namespace {
        // The bits of v in reverse order: one instruction where the compiler
        // has it (rbit on arm64), six swaps elsewhere (GCC)
        SGCL_INLINE_HOT constexpr uint64_t reversed_bits(uint64_t v) noexcept {
#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse64)
            return __builtin_bitreverse64(v);
#endif
#endif
            v = ((v >> 1) & 0x5555555555555555ull) | ((v & 0x5555555555555555ull) << 1);
            v = ((v >> 2) & 0x3333333333333333ull) | ((v & 0x3333333333333333ull) << 2);
            v = ((v >> 4) & 0x0F0F0F0F0F0F0F0Full) | ((v & 0x0F0F0F0F0F0F0F0Full) << 4);
            v = ((v >> 8) & 0x00FF00FF00FF00FFull) | ((v & 0x00FF00FF00FF00FFull) << 8);
            v = ((v >> 16) & 0x0000FFFF0000FFFFull) | ((v & 0x0000FFFF0000FFFFull) << 16);
            return (v >> 32) | (v << 32);
        }
    }

    void ZstdMatcher::configure(const ZstdParams& p) noexcept {
        _p = p;
        const bool rows = p.strategy >= ZstdStrategy::greedy && p.strategy <= ZstdStrategy::lazy2;
        const bool own_hash = p.strategy <= ZstdStrategy::dfast;
        const size_t hs = own_hash ? size_t(1) << p.hash_log : 0;
        const size_t cs = size_t(1) << p.chain_log;
        if (_hash_size != hs) {
            _hash.reset(hs ? new uint32_t[hs] : nullptr);
            _hash_size = hs;
        }
        if (p.strategy >= ZstdStrategy::btopt) {
            if (!_opt) {
                _opt = std::make_unique<ZstdOptimal>();
            }
            _opt->configure(p);
        }
        const size_t need_chain = p.strategy == ZstdStrategy::dfast ? cs : 0;
        if (p.strategy == ZstdStrategy::btlazy2) {
            if (!_bt) {
                _bt = std::make_unique<ZstdTree>();
            }
            _bt->configure(p.hash_log, p.chain_log, p.search_log, p.min_match, (uint32_t(1) << p.window_log) - p.window_trim - 1);
        }
        if (_chain_size != need_chain) {
            _chain.reset(need_chain ? new uint32_t[need_chain] : nullptr);
            _chain_size = need_chain;
        }
        // rows for greedy, lazy and lazy2: 2^row_log entries each (16,
        // 32 or 64, as deep as the search), 2^hash_log entries in all
        _row_log = 0;
        size_t need_rows = 0;
        if (rows) {
            _row_log = std::clamp(p.search_log, 4u, 6u);
            need_rows = size_t(1) << std::max(p.hash_log, _row_log);
            const unsigned key = std::clamp(p.min_match, 4u, 6u);
            _row_key = lz_key_mask(key);
            _row_mul = lz_multiplier(key);
            _row_shift = 64 - (std::max(p.hash_log, _row_log) - _row_log + 8);
            _row_attempts = 1u << std::min(p.search_log, _row_log);
        }
        if (_rows_size != need_rows) {
            _row_pos.reset(need_rows ? new uint32_t[need_rows] : nullptr);
            _row_tag.reset(need_rows ? new uint8_t[need_rows] : nullptr);
            _row_head.reset(need_rows ? new uint8_t[need_rows >> _row_log] : nullptr);
            _rows_size = need_rows;
        }
        reset();
    }

    void ZstdMatcher::shift(uint32_t delta) noexcept {
        auto down = [delta](uint32_t* t, size_t n) noexcept {
            for (size_t i = 0; i < n; ++i) {
                t[i] = t[i] > delta ? t[i] - delta : 0;
            }
        };
        if (_opt && _p.strategy >= ZstdStrategy::btopt) {
            _opt->shift(delta);
        }
        if (_bt && _p.strategy == ZstdStrategy::btlazy2) {
            _bt->shift(delta);
        }
        down(_hash.get(), _hash_size);
        if (_rows_size) {
            down(_row_pos.get(), _rows_size);
        }
        if (_chain) {
            down(_chain.get(), _chain_size);
        }
        _next = _next > delta ? _next - delta : 0;
        _hc_begin = _hc_end = _next;
    }

    void ZstdMatcher::copy_to(ZstdMatcher& other) const noexcept {
        other.configure(_p);
        std::copy(_hash.get(), _hash.get() + _hash_size, other._hash.get());
        if (_chain) {
            std::copy(_chain.get(), _chain.get() + _chain_size, other._chain.get());
        }
        other._origin = _origin;
        other._next = _next;
        other._ahead_end = _ahead_end;
        other._hc_begin = _hc_begin;
        other._hc_end = _hc_end;
    }

    void ZstdMatcher::load(MatchOrigin o, const uint8_t* to) noexcept {
        const uint8_t* const from = o.at;
        if (to - from < 8) {
            return;
        }
        _origin = o;
        _next = o.index;
        if (_p.strategy >= ZstdStrategy::btopt) {
            _opt->load(o, to);
        } else if (_p.strategy == ZstdStrategy::fast) {
            const unsigned mls = std::clamp(_p.min_match, 4u, 8u);
            for (const uint8_t* q = from; q + 8 <= to; ++q) {
                _hash.get()[zstd_hash(q, mls, _p.hash_log)] = o.of(q);
            }
        } else if (_p.strategy == ZstdStrategy::dfast) {
            const unsigned mls = std::clamp(_p.min_match, 4u, 8u);
            for (const uint8_t* q = from; q + 8 <= to; ++q) {
                _hash.get()[zstd_hash(q, 8, _p.hash_log)] = o.of(q);
                _chain.get()[zstd_hash(q, mls, _p.chain_log)] = o.of(q);
            }
        } else if (_rows_size) {
            _ahead_end = o.of(to - 8);
            // every position of a dictionary or a history, none skipped
            const uint32_t target = o.of(to - 8);
            if (target > _next) {
                _row_insert(_next, target);
                _next = target;
            }
        } else if (_p.strategy == ZstdStrategy::btlazy2) {
            _bt->update(o, to - 8, to);
        }
    }

    void ZstdMatcher::parse(MatchOrigin o, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept {
        const uint32_t here = o.of(src);
        // The window measured from each position: an offset smaller than
        // the window (RFC 8878, 3.1.1.4), so the block's first position
        // reaches the window before it, the blocks before included, and
        // each finder bounds a candidate by its own position (_reach,
        // _mode). The offsets the decoder keeps are within the window,
        // being the matches' that the finders bounded so, but those a
        // dictionary starts a frame with, which may lie past a window
        // smaller than it: until a match has moved them on, the window is
        // measured from the block's end as a whole, which bounds them too.
        // Measured from the block's end, a block as long as the window
        // (2^17 bytes or less, whose blocks are the window) reached
        // nothing of the blocks before (DESIGN 1345)
        const uint32_t window = (uint32_t(1) << _p.window_log) - _p.window_trim;
        const uint32_t reach = window - 1;
        const uint32_t end = here + uint32_t(n);
        const bool kept_within = rep[0] <= reach && rep[1] <= reach && rep[2] <= reach;
        const uint32_t low = kept_within ? std::max(o.index, here > reach ? here - reach : 0u) : std::max(o.index, end > window ? end - window : 0u);
        _origin = {o.ptr(low), low};
        _reach = reach;
        _mode = end - low <= window ? Reach::history : here - low >= reach ? Reach::window : Reach::mixed;
        if (_next < low) {
            _next = low;
        }
        _ahead_end = n >= 8 ? here + uint32_t(n) - 8 : here;
        switch (_p.strategy) {
            case ZstdStrategy::fast:
                _fast(src, n, rep, out);
                break;
            case ZstdStrategy::dfast:
                _dfast(src, n, rep, out);
                break;
            case ZstdStrategy::btopt:
            case ZstdStrategy::btultra:
            case ZstdStrategy::btultra2:
                _opt->parse(_origin, src, n, rep, out);
                break;
            default:
                _lazy(src, n, rep, out);
                break;
        }
    }

    void ZstdMatcher::_fast(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept {
        // one scan for each min_match and Reach
        auto scan = [&]<unsigned Mls>() noexcept {
            switch (_mode) {
                case Reach::history: _fast_scan<Mls, Reach::history>(src, n, rep, sink); break;
                case Reach::window: _fast_scan<Mls, Reach::window>(src, n, rep, sink); break;
                default: _fast_scan<Mls, Reach::mixed>(src, n, rep, sink); break;
            }
        };
        switch (std::clamp(_p.min_match, 4u, 8u)) {
            case 4: scan.template operator()<4>(); break;
            case 5: scan.template operator()<5>(); break;
            case 6: scan.template operator()<6>(); break;
            case 7: scan.template operator()<7>(); break;
            default: scan.template operator()<8>(); break;
        }
    }

    template<unsigned Mls, ZstdMatcher::Reach R>
    void ZstdMatcher::_fast_scan(const uint8_t* src, size_t n, uint32_t (&offsets)[3], ZstdSink& sink) noexcept {
        ZstdSink out = sink;
        const uint8_t* const iend = src + n;
        if (n < 16) {
            out.rest(src, iend);
            sink = out;
            return;
        }
        // the offsets in locals: a store into the table could otherwise be
        // taken for one into them
        uint32_t rep[3] = {offsets[0], offsets[1], offsets[2]};
        const MatchOrigin o = _origin;
        uint32_t* const table = _hash.get();
        const unsigned bits = _p.hash_log;
        constexpr uint64_t KeyMask = Mls == 8 ? ~uint64_t(0) : (uint64_t(1) << (8 * Mls)) - 1;
        // the last position whose eight bytes may be read
        const uint8_t* const last = iend - 8;
        const uint8_t* const low = o.at;
        const uint32_t lowest = o.index;
        // the stride after a miss: `first`, one more every 2^FastSkipLog
        // probes since the last match, so the probes of a run of misses
        // grow as the square root of its length and a later copy of what
        // was skipped meets enough of them to be found. A negative level -a
        // starts every run at 1 + (a - 1) / 2 (-64: 32, level::fastest:
        // 65536, two probes a block): as fast as the code before, its sizes
        // 0.95 to 1.05 of that code's in the mean per level over 86 inputs
        // (8 MiB of text at -64: 1.2 GB/s, 5538337 bytes against 5551747).
        // Measured instead: a stride growing with the bytes since the last
        // match probed 535 of a block's 131072 positions of noise and missed
        // its copy at levels 1 and 2, and left 64 KB of prose raw from -4
        // down; the growth's rate scaled by
        // the level from a stride of 1 halved the speed at -64 (575 MB/s);
        // a start of 1 + (a - 1) / 4 cost a third of it (832 MB/s, 4582965
        // bytes); a start ramping 1, 2, 4 ... to the level's at 0.55 of
        // the speed missed about as many copies of noise as this rule (9 of
        // 60 at -64 against 10).
        // With a start above 1, a copy whose run begins fewer bytes after
        // its source's than the start is missed while neither run finds a
        // match, as by the code before and by libzstd (noise of 1 KB to 300
        // KB stored twice, missed at -8: 6 of 60, 12 and 12; at -64: 10, 19
        // and 20)
        const size_t accel = _p.target_length > 1 ? _p.target_length : 1;
        const size_t first = 1 + ((accel - 1) >> 1);
        const uint8_t* anchor = src;
        auto put = [&](const uint8_t* p) noexcept {
            table[lz_hash(zstd_read64(p), Mls, bits)] = o.of(p);
        };
        // A probe: the position into the table and the one it held, or the
        // window's first when that one is out of reach (a candidate like any
        // other: its bytes decide)
        struct Probe {
            const uint8_t* at;
            const uint8_t* candidate;
            uint64_t word;
        };
        const uint32_t reach = _reach;
        // how far back from here the window's first position lies (Reach):
        // the history's first, the window, or the nearer of the two
        auto span_of = [&](uint32_t here) noexcept -> uint32_t {
            if constexpr (R == Reach::history) {
                return here - lowest;
            } else if constexpr (R == Reach::window) {
                static_cast<void>(here);
                return reach;
            } else {
                return std::min(here - lowest, reach);
            }
        };
        // The candidate as its distance from the window's first position,
        // selected against 0 and added to that position's pointer, made
        // from p beside the table's load: one dependent step between the
        // load and the candidate's, as the history's form has (the window
        // first and the candidate selected between them took one more: 5 to
        // 8 % more cycles; DESIGN 1345)
        auto probe = [&](const uint8_t* p) noexcept {
            const uint64_t w = zstd_read64(p);
            const uint32_t here = o.of(p);
            uint32_t* const slot = table + lz_hash(w, Mls, bits);
            const uint32_t c = *slot;
            *slot = here;
            const uint32_t span = span_of(here);
            const uint32_t k = c - (here - span);
            return Probe {p, (p - span) + (k < span ? k : 0u), w};
        };
        auto agrees = [](const Probe& q) noexcept {
            return ((zstd_read64(q.candidate) ^ q.word) & KeyMask) == 0;
        };
        // the window's first position has nothing before it: it goes into
        // the table and the scan starts a stride on, so that every block's
        // probes stand at the same distances from its start (a copy of a
        // block met at its first probe, where a start a byte in missed a
        // copy of 128 KiB of noise at -3 and -5)
        Probe cur;
        if (o.of(src) == lowest) {
            put(src);
            cur = probe(src + std::min(first, size_t(last - src)));
        } else {
            cur = probe(src);
        }
        // the next position is probed before this one's candidate is
        // compared, and the stride is taken a probe late: the next position
        // waits on one add, not on the shift
        size_t step = first;
        size_t misses = 0;
        for (;;) {
            // a stride past the end is tested as a count, never made into a
            // pointer beyond the input
            if (step > size_t(last - cur.at)) {
                break;
            }
            const uint8_t* const next_at = cur.at + step;
            step = first + (++misses >> FastSkipLog);
            const Probe next = probe(next_at);
            const uint8_t* ip = cur.at;
            // behind literals the last offset first; then the table's
            // candidate, which right after a match (no literals) is taken
            // only when longer by more than a byte than the last offset one
            // byte on
            const uint32_t r0 = rep[0];
            const uint8_t* m;
            if (ip > anchor && r0 <= uint32_t(ip - low) && uint32_t(zstd_read64(ip - r0)) == uint32_t(cur.word)) {
                m = ip - r0;
            } else if (agrees(cur)) {
                m = cur.candidate;
                if (ip == anchor && ip + 1 <= last && r0 <= uint32_t(ip + 1 - low) && lz4_read32(ip + 1 - r0) == lz4_read32(ip + 1)) {
                    const size_t here = match_count(ip, m, 4, size_t(iend - ip));
                    const size_t on = match_count(ip + 1, ip + 1 - r0, 4, size_t(iend - ip - 1));
                    if (on + 1 >= here) {
                        ++ip;
                        m = ip - r0;
                    }
                }
            } else {
                cur = next;
                continue;
            }
            size_t length = match_count(ip, m, 4, size_t(iend - ip));
            // the position past the match probed before the match is
            // written, its loads in flight meanwhile
            const uint8_t* const end = ip + length;
            Probe ahead {};
            if (end <= last) {
                ahead = probe(end);
            }
            // the bytes before both that agree join the match
            while (ip > anchor && m > low && ip[-1] == m[-1]) {
                --ip;
                --m;
                ++length;
            }
            const uint8_t* const start = ip;
            out.match(anchor, ip, zstd_offset_value(rep, uint32_t(ip - m), uint32_t(ip - anchor)), length);
            ip += length;
            anchor = ip;
            // two positions inside the match into the table, near both ends
            if (ip - 2 <= last) {
                put(start + 2);
                put(ip - 2);
            }
            // a match at the second offset right on, no literals between
            bool moved = false;
            while (ip <= last && rep[1] <= uint32_t(ip - low) && uint32_t(zstd_read64(ip)) == uint32_t(zstd_read64(ip - rep[1]))) {
                const size_t k = match_count(ip, ip - rep[1], 4, size_t(iend - ip));
                put(ip);
                out.match(anchor, ip, zstd_offset_value(rep, rep[1], 0), k);
                ip += k;
                anchor = ip;
                moved = true;
            }
            if (ip > last) {
                break;
            }
            cur = moved ? probe(ip) : ahead;
            step = first;
            misses = 0;
        }
        out.rest(anchor, iend);
        sink = out;
        offsets[0] = rep[0];
        offsets[1] = rep[1];
        offsets[2] = rep[2];
    }

    void ZstdMatcher::_dfast(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept {
        auto scan = [&]<unsigned Mls>() noexcept {
            switch (_mode) {
                case Reach::history: _dfast_scan<Mls, Reach::history>(src, n, rep, sink); break;
                case Reach::window: _dfast_scan<Mls, Reach::window>(src, n, rep, sink); break;
                default: _dfast_scan<Mls, Reach::mixed>(src, n, rep, sink); break;
            }
        };
        switch (std::clamp(_p.min_match, 4u, 8u)) {
            case 4: scan.template operator()<4>(); break;
            case 5: scan.template operator()<5>(); break;
            case 6: scan.template operator()<6>(); break;
            case 7: scan.template operator()<7>(); break;
            default: scan.template operator()<8>(); break;
        }
    }

    template<unsigned Mls, ZstdMatcher::Reach R>
    void ZstdMatcher::_dfast_scan(const uint8_t* src, size_t n, uint32_t (&offsets)[3], ZstdSink& sink) noexcept {
        ZstdSink out = sink;
        const uint8_t* const iend = src + n;
        if (n < 16) {
            out.rest(src, iend);
            sink = out;
            return;
        }
        // the offsets in locals: a store into a table could otherwise be
        // taken for one into them
        uint32_t rep[3] = {offsets[0], offsets[1], offsets[2]};
        const MatchOrigin o = _origin;
        uint32_t* const longs = _hash.get();
        uint32_t* const shorts = _chain.get();
        const unsigned long_bits = _p.hash_log, short_bits = _p.chain_log;
        constexpr uint64_t ShortMask = Mls == 8 ? ~uint64_t(0) : (uint64_t(1) << (8 * Mls)) - 1;
        const uint8_t* const last = iend - 8;
        const uint8_t* const low = o.at;
        const uint32_t lowest = o.index;
        const uint8_t* anchor = src;
        auto put = [&](const uint8_t* p) noexcept {
            const uint64_t w = zstd_read64(p);
            const uint32_t i = o.of(p);
            longs[lz_hash(w, 8, long_bits)] = i;
            shorts[lz_hash(w, Mls, short_bits)] = i;
        };
        auto put_long = [&](const uint8_t* p) noexcept {
            longs[lz_hash(zstd_read64(p), 8, long_bits)] = o.of(p);
        };
        // A probe: the position into both tables and what they held (the
        // window's first where out of reach, as the fast finder's)
        struct Probe {
            const uint8_t* at;
            const uint8_t* far;     // the long table's: eight bytes hashed
            const uint8_t* near;    // the short table's: min_match bytes
            uint64_t word;
        };
        const uint32_t reach = _reach;
        // how far back the window's first position lies (Reach, as the fast
        // finder's)
        auto span_of = [&](uint32_t here) noexcept -> uint32_t {
            if constexpr (R == Reach::history) {
                return here - lowest;
            } else if constexpr (R == Reach::window) {
                static_cast<void>(here);
                return reach;
            } else {
                return std::min(here - lowest, reach);
            }
        };
        // each candidate as its distance from the window's first position,
        // selected against 0 (the fast finder's form)
        auto probe = [&](const uint8_t* p) noexcept {
            const uint64_t w = zstd_read64(p);
            const uint32_t here = o.of(p);
            uint32_t* const sl = longs + lz_hash(w, 8, long_bits);
            uint32_t* const ss = shorts + lz_hash(w, Mls, short_bits);
            const uint32_t cl = *sl, cs = *ss;
            *sl = here;
            *ss = here;
            const uint32_t span = span_of(here);
            const uint8_t* const first = p - span;
            const uint32_t kl = cl - (here - span), ks = cs - (here - span);
            return Probe {p, first + (kl < span ? kl : 0u), first + (ks < span ? ks : 0u), w};
        };
        Probe cur = probe(o.of(src) == lowest ? src + 1 : src);
        size_t step = 1;
        size_t misses = 0;
        for (;;) {
            if (uintptr_t(cur.at) + step > uintptr_t(last)) {
                break;
            }
            const uint8_t* const next_at = cur.at + step;
            step = 1 + (++misses >> DfastSkipLog);
            const Probe next = probe(next_at);
            const uint8_t* ip = cur.at;
            const uint8_t* m = nullptr;
            size_t length = 0;
            bool shorter = false;   // the min_match table's match
            const uint32_t r = rep[0];
            const bool rep_here = ip > anchor && r <= uint32_t(ip - low) && uint32_t(zstd_read64(ip - r)) == uint32_t(cur.word);
            // right after a match (no literals) a table's match is taken
            // only when longer by more than a byte than the last offset one
            // byte on
            const bool rep_on = ip == anchor && ip + 1 <= last && r <= uint32_t(ip + 1 - low) && lz4_read32(ip + 1 - r) == lz4_read32(ip + 1);
            if (rep_here) {
                m = ip - r;
                length = match_count(ip, m, 4, size_t(iend - ip));
            } else if (zstd_read64(cur.far) == cur.word) {
                m = cur.far;
                length = match_count(ip, m, 8, size_t(iend - ip));
            } else if (((zstd_read64(cur.near) ^ cur.word) & ShortMask) == 0) {
                m = cur.near;
                length = match_count(ip, m, Mls, size_t(iend - ip));
                shorter = true;
            } else {
                cur = next;
                continue;
            }
            if (rep_on) {
                const size_t on = match_count(ip + 1, ip + 1 - r, 4, size_t(iend - ip - 1));
                if (on + 1 >= length) {
                    ++ip;
                    m = ip - r;
                    length = on;
                    shorter = false;
                }
            }
            if (shorter) {
                // the short table's: the long table at the position after,
                // a longer match there
                if (next.at == ip + 1 && zstd_read64(next.far) == next.word) {
                    const size_t l1 = match_count(next.at, next.far, 8, size_t(iend - next.at));
                    if (l1 > length) {
                        ip = next.at;
                        m = next.far;
                        length = l1;
                    }
                }
            }
            const uint8_t* const end = ip + length;
            Probe ahead {};
            if (end <= last) {
                ahead = probe(end);
            }
            while (ip > anchor && m > low && ip[-1] == m[-1]) {
                --ip;
                --m;
                ++length;
            }
            const uint8_t* const start = ip;
            out.match(anchor, ip, zstd_offset_value(rep, uint32_t(ip - m), uint32_t(ip - anchor)), length);
            ip += length;
            anchor = ip;
            if (ip - 2 <= last) {
                put(start + 2);
                put(ip - 2);
                put_long(ip - 1 <= last ? ip - 1 : ip - 2);
                put_long(start + length / 3);
                put_long(start + 2 * length / 3);
            }
            bool moved = false;
            while (ip <= last && rep[1] <= uint32_t(ip - low) && uint32_t(zstd_read64(ip)) == uint32_t(zstd_read64(ip - rep[1]))) {
                const size_t k = match_count(ip, ip - rep[1], 4, size_t(iend - ip));
                put(ip);
                out.match(anchor, ip, zstd_offset_value(rep, rep[1], 0), k);
                ip += k;
                anchor = ip;
                moved = true;
            }
            if (ip > last) {
                break;
            }
            cur = moved ? probe(ip) : ahead;
            step = 1;
            misses = 0;
        }
        out.rest(anchor, iend);
        sink = out;
        offsets[0] = rep[0];
        offsets[1] = rep[1];
        offsets[2] = rep[2];
    }

    // Positions go in up to the one searched. A position's hash is taken
    // RowAhead positions before it goes in and its row fetched into the
    // cache then; the hashes wait in _hc, a ring of 16 by position, of
    // [_hc_begin, _hc_end). Behind a match of more than RowGap positions
    // only the first RowGapHead and the last RowGapTail go in: the
    // positions inside a long match seldom begin a better one. Measured
    // (DESIGN 1232; levels 5, 6, 8, 10 and 12 over 1 MiB, 64 KiB and 4 KiB
    // of eight kinds, records and text with runs of zeros): gaps of 128 to
    // 2048 (a quarter of each at the head, an eighth to a sixteenth at the
    // tail) within 0.01 % of one another in size, 96 +0.008 %, 64 +0.03 %,
    // 32 +0.09 %, and the instructions growing with the gap (3.36 G at 128,
    // 3.47 at 384, 3.59 at 2048, 3.77 with no gap); 128, the least gap
    // before the sizes grow; head 16, 32 or 64 and tail 16 or 32 alike
    // within 0.005 %, 32 and 16 the middle ones
    constexpr uint32_t RowAhead = 12;
    constexpr uint32_t RowGap = 128;
    constexpr uint32_t RowGapHead = 32;
    constexpr uint32_t RowGapTail = 16;

    SGCL_INLINE_HOT void ZstdMatcher::_row_insert_to(uint32_t target) noexcept {
        if (target <= _next) {
            return;
        }
        if (target - _next > RowGap) [[unlikely]] {
            _row_insert(_next, _next + RowGapHead);
            _next = target - RowGapTail;
        }
        _row_insert(_next, target);
        _next = target;
    }

    SGCL_INLINE_HOT void ZstdMatcher::_row_insert(uint32_t from, uint32_t to) noexcept {
        const uint32_t rmask = (uint32_t(1) << _row_log) - 1;
        const unsigned row_log = _row_log;
        const uint32_t hashable = _ahead_end;
        uint32_t* const ring = _hc;
        uint8_t* const tags = _row_tag.get();
        uint32_t* const pos = _row_pos.get();
        uint8_t* const counts = _row_head.get();
        const MatchOrigin o = _origin;
        // the hash's parts in locals: a store into a row could otherwise be
        // taken for one into them
        const uint64_t key = _row_key, mul = _row_mul;
        const unsigned shift = _row_shift;
        uint32_t lo = _hc_begin, hi = _hc_end;
        if (from < lo || from > hi) {
            lo = hi = from;
        }
        for (uint32_t at = from; at < to; ++at) {
            const uint32_t want = std::min(at + RowAhead + 1, hashable);
            for (; hi < want; ++hi) {
                const uint32_t h = uint32_t(((zstd_read64(o.ptr(hi)) & key) * mul) >> shift);
                ring[hi & 15] = h;
                const size_t first = size_t(h >> 8) << row_log;
                __builtin_prefetch(tags + first);
                __builtin_prefetch(pos + first);
            }
            // at < hashable: every position inserted lies 8 bytes before the end
            const uint32_t h = ring[at & 15];
            const size_t row = size_t(h >> 8);
            const uint8_t n = counts[row];
            counts[row] = uint8_t(n + 1);
            const size_t slot = (row << row_log) + (n & rmask);
            tags[slot] = uint8_t(h);
            pos[slot] = at;
        }
        _hc_begin = hi - lo > 16 ? hi - 16 : lo;
        _hc_end = hi;
    }

    auto ZstdMatcher::_row_search(const uint8_t* ip, const uint8_t* iend) noexcept -> Found {
        const MatchOrigin o = _origin;
        const uint32_t here = o.of(ip);
        _row_insert_to(here);
        const uint32_t h = here >= _hc_begin && here < _hc_end ? _hc[here & 15] : _row_hash(ip);
        const unsigned row_log = _row_log;
        const size_t first = size_t(h >> 8) << row_log;
        const uint32_t* const pos = _row_pos.get() + first;
        // the slot below the next one holds the newest. The marks by age:
        // reversed within the row (slot s on bit size - 1 - s) and turned so
        // that bit a stands for the slot a entries older than the newest
        const unsigned size = 1u << row_log;
        const unsigned newest = (unsigned(_row_head[h >> 8]) - 1u) & (size - 1);
        const uint64_t marked = zstd_tag_mask(_row_tag.get() + first, uint8_t(h), row_log);
        const uint64_t reversed = reversed_bits(marked) >> (64 - size);
        const unsigned turn = (size - 1 - newest) & (size - 1);
        uint64_t aged = size == 64 ? std::rotr(reversed, int(turn)) : ((reversed >> turn) | (reversed << ((size - turn) & 63))) & ((uint64_t(1) << size) - 1);
        // the candidates gathered first and their bytes fetched, then
        // compared: the fetches overlap
        uint32_t picked[64];
        unsigned count = 0;
        for (unsigned left = _row_attempts; aged && left; --left) {
            const unsigned age = unsigned(std::countr_zero(aged));
            aged &= aged - 1;
            const uint32_t candidate = pos[(newest - age) & (size - 1)];
            if (_valid(candidate, here)) {
                __builtin_prefetch(o.ptr(candidate));
                picked[count++] = candidate;
            }
        }
        Found best;
        const size_t room = size_t(iend - ip);
        const uint32_t head4 = lz4_read32(ip);
        for (unsigned i = 0; i < count; ++i) {
            const uint8_t* const m = o.ptr(picked[i]);
            // the byte at the best length first: a candidate unequal there
            // is no longer match
            if (m[best.length] != ip[best.length] || lz4_read32(m) != head4) {
                continue;
            }
            const size_t length = 4 + lz4_count(ip + 4, m + 4, iend);
            if (length > best.length) {
                best = {length, here - picked[i]};
                if (length == room) {
                    break;
                }
            }
        }
        return best;
    }

    auto ZstdMatcher::_tree_search(const uint8_t* ip, const uint8_t* iend) noexcept -> Found {
        ZstdTreeMatch found[ZstdTreeMatchesMax];
        const size_t n = _bt->find(_origin, ip, iend, found, 4);
        if (!n) {
            return {};
        }
        return {found[n - 1].length, found[n - 1].offset};
    }

    // greedy, lazy, lazy2 and btlazy2. A match is weighed by its worth in
    // bits: LazyByte for each byte it covers, less its offset's bits
    // (zstd_offset_bits) or RepeatBits for a repeat. The best at ip is the
    // search's or a repeat's, by worth; greedy takes it, lazy also looks a
    // byte on and lazy2 two, moving there where the worth less the literals
    // left behind (LazyOne, LazyTwo) is larger. Right after a match greedy
    // first takes the last offset a byte on, before any search; behind
    // literals it does not, so that a nearer offset found by the search may
    // take the last one's place (taken everywhere: +9.0 % on 64 KB of
    // records differing in a few digits, +0.10 % on 8 MiB inputs). A miss
    // steps on by one more byte every 2^LazySkipLog literals since the last
    // match. LazyTwo and LazySkipLog measured again (DESIGN 1232; levels 5
    // to 15 over 1 MiB, 64 KiB and 4 KiB of eight kinds and 16 inputs of
    // records): two literals at 3 to 6 bits alike within 0.02 % on the
    // eight kinds (7 +0.04 %, 9 +0.06 %, 16 +0.15 %), 6 the least on the
    // records in all (0.45 to 0.9 % below 3 to 8; one of them, the 64 KiB
    // of JSON items of Zstd_Tests.GreedyKeepsTheRepeatOnRecords, 9.5 %
    // above 7 at 13 and 15, 1 MiB of log records 5.5 % below); a skip log
    // of 7 to 12 alike within 0.015 % (6 +0.02 %, 5 +0.05 %, 4 +0.13 %)
    // while the instructions grow 1 to 4 % a step, 9 the middle of that
    // range
    constexpr int LazyByte = 4;
    // btlazy2 (13 to 15) puts into the tree, behind a match of more than
    // TreeGap bytes, only its first TreeGapHead positions and its last
    // TreeGapTail, as the rows do behind RowGap: every position the tree
    // takes costs a walk (DESIGN 1488; 1 MiB of prose and of source, 5 MB
    // of a program, 1 MiB of records and 64 KiB of each: a gap of 64 took
    // 7 to 15 % fewer instructions for frames 0 to 0.20 % larger at the
    // level's window, 128 4 to 10 % for 0 to 0.09 %, 32 23 to 31 % for 0 to
    // 0.70 %, 16 39 to 55 % for 0.3 to 2.0 %; at window logs 10 to 17 the
    // gap of 64 makes frames up to 0.67 % larger: 1 MiB of prose 0.43 to
    // 0.59 % at 11 to 13, 4 KiB of source 0.67 % at 10, 19 inputs of 4 KiB
    // to 1 MiB, 513 frames)
    constexpr size_t TreeGap = 64;
    constexpr size_t TreeGapHead = 32;
    constexpr size_t TreeGapTail = 16;
    constexpr int RepeatBits = 0;
    constexpr int LazyOne = 3;
    constexpr int LazyTwo = 6;
    constexpr unsigned LazySkipLog = 9;

    SGCL_INLINE_HOT int ZstdMatcher::_worth(const Found& f) noexcept {
        return int(f.length) * LazyByte - (f.repeat ? RepeatBits : zstd_offset_bits(f.offset));
    }

    auto ZstdMatcher::_best(const uint8_t* ip, const uint8_t* iend, const uint8_t* anchor, const uint32_t (&rep)[3]) noexcept -> Found {
        Found best = _rows_size ? _row_search(ip, iend) : _tree_search(ip, iend);
        int worth = best.length >= 4 ? _worth(best) : INT_MIN;
        // the offsets a repeat names here (RFC 8878, 3.1.1.5): behind
        // literals the three kept; right after a match the second, the
        // third and the first less one
        const uint32_t reach = uint32_t(ip - _origin.at);
        const uint32_t head4 = lz4_read32(ip);
        const uint32_t named[3] = {ip > anchor ? rep[0] : rep[1], ip > anchor ? rep[1] : rep[2], ip > anchor ? rep[2] : rep[0] - 1};
        for (const uint32_t r : named) {
            if (r - 1 < reach && lz4_read32(ip - r) == head4) {
                const Found f {4 + lz4_count(ip + 4, ip + 4 - r, iend), r, true};
                const int w = _worth(f);
                if (w > worth) {
                    best = f;
                    worth = w;
                }
            }
        }
        return best;
    }

    void ZstdMatcher::_lazy(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept {
        ZstdSink out = sink;
        const uint8_t* const iend = src + n;
        const uint8_t* anchor = src;
        if (n < 16) {
            out.rest(anchor, iend);
            sink = out;
            return;
        }
        const uint8_t* const limit = iend - 8;
        const unsigned looks = _p.strategy == ZstdStrategy::greedy ? 0 : _p.strategy == ZstdStrategy::lazy ? 1 : 2;
        const uint8_t* ip = src;
        while (ip < limit) {
            if (looks == 0 && ip == anchor) {
                const uint32_t r = rep[0];
                const uint8_t* const q = ip + 1;
                if (r - 1 < uint32_t(q - _origin.at) && lz4_read32(q - r) == lz4_read32(q)) {
                    const size_t length = 4 + lz4_count(q + 4, q + 4 - r, iend);
                    out.match(anchor, q, zstd_offset_value(rep, r, uint32_t(q - anchor)), length);
                    ip = q + length;
                    anchor = ip;
                    continue;
                }
            }
            Found m = _best(ip, iend, anchor, rep);
            if (m.length < 4) {
                const size_t skip = 1 + (size_t(ip - anchor) >> LazySkipLog);
                if (skip >= size_t(limit - ip)) {
                    break;
                }
                ip += skip;
                continue;
            }
            // a byte on, and for lazy2 two when one is no better: a move
            // weighs from the new place, each position searched once
            for (int worth = _worth(m); looks && ip + 1 < limit;) {
                const Found one = _best(ip + 1, iend, anchor, rep);
                if (one.length >= 4 && _worth(one) - LazyOne > worth) {
                    ++ip;
                    m = one;
                    worth = _worth(m);
                    continue;
                }
                if (looks < 2 || ip + 2 >= limit) {
                    break;
                }
                const Found two = _best(ip + 2, iend, anchor, rep);
                if (two.length >= 4 && _worth(two) - LazyTwo > worth) {
                    ip += 2;
                    m = two;
                    worth = _worth(m);
                    continue;
                }
                break;
            }
            // the tree stops comparing where its walk ended (zstd_opt.cpp):
            // its match taken as far as it goes; a row's is whole
            if (!_rows_size) {
                m.length += lz4_count(ip + m.length, ip + m.length - m.offset, iend);
            }
            const uint8_t* start = ip;
            const uint8_t* from = ip - m.offset;
            while (start > anchor && from > _origin.at && start[-1] == from[-1]) {
                --start;
                --from;
                ++m.length;
            }
            out.match(anchor, start, zstd_offset_value(rep, m.offset, uint32_t(start - anchor)), m.length);
            if (!_rows_size && m.length > TreeGap && start + m.length < limit) {
                _bt->update(_origin, start + TreeGapHead, iend);
                _bt->leave_out(_origin, start + m.length - TreeGapTail);
            }
            ip = start + m.length;
            anchor = ip;
        }
        out.rest(anchor, iend);
        sink = out;
    }
}

namespace sgcl::inline v1::compress::detail {
    void ZstdMatcher::reset() noexcept {
        if (_opt && _p.strategy >= ZstdStrategy::btopt) {
            _opt->reset();
        }
        if (_bt && _p.strategy == ZstdStrategy::btlazy2) {
            _bt->reset();
        }
        if (_rows_size) {
            std::fill(_row_pos.get(), _row_pos.get() + _rows_size, 0u);
            std::fill(_row_tag.get(), _row_tag.get() + _rows_size, uint8_t(0));
            std::fill(_row_head.get(), _row_head.get() + (_rows_size >> _row_log), uint8_t(0));
        }
        std::fill(_hash.get(), _hash.get() + _hash_size, 0u);
        if (_chain) {
            std::fill(_chain.get(), _chain.get() + _chain_size, 0u);
        }
        _next = 0;
        _hc_begin = _hc_end = 0;
    }

    void ZstdMatcher::restore(const ZstdMatcher& saved, const uint8_t* from, const uint8_t* to) noexcept {
        const unsigned mls = std::clamp(_p.min_match, 4u, 8u);
        if (_p.strategy == ZstdStrategy::fast) {
            for (const uint8_t* q = from; q < to; ++q) {
                const uint32_t h = zstd_hash(q, mls, _p.hash_log);
                _hash.get()[h] = saved._hash.get()[h];
            }
        } else {
            for (const uint8_t* q = from; q < to; ++q) {
                const uint32_t hl = zstd_hash(q, 8, _p.hash_log);
                const uint32_t hs = zstd_hash(q, mls, _p.chain_log);
                _hash.get()[hl] = saved._hash.get()[hl];
                _chain.get()[hs] = saved._chain.get()[hs];
            }
        }
        _origin = saved._origin;
        _next = saved._next;
        _ahead_end = saved._ahead_end;
        _hc_begin = saved._hc_begin;
        _hc_end = saved._hc_end;
    }
}

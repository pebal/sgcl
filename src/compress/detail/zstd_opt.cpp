//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_opt.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_opt.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <src/compress/detail/zstd_tree_work.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>

namespace sgcl::inline v1::compress::detail {
    // The most a literal length's, a match length's or an offset's code
    // costs from the counts, in 1/256 bits, its extra bits beside it (the
    // parse note below: a code the counts have barely seen priced at 13 bits
    // and more kept the parse on its first choices); brotli's parse has no
    // cap (ZstdParams::capped_code_prices)
    constexpr uint32_t CodePriceMost = 5 * 256;

    void ZstdOptStats::prices() noexcept {
        const uint32_t ls = zstd_log2_256(lit_sum);
        for (int i = 0; i < 256; ++i) {
            lit_price[i] = ls - zstd_log2_256(lit[i]);
        }
        const uint32_t lls = zstd_log2_256(ll_sum);
        for (int i = 0; i < 36; ++i) {
            ll_price[i] = std::min(lls - zstd_log2_256(ll[i]), code_most) + ZstdLiteralBits[i] * 256;
        }
        const uint32_t mls = zstd_log2_256(ml_sum);
        for (int i = 0; i < 53; ++i) {
            ml_price[i] = std::min(mls - zstd_log2_256(ml[i]), code_most) + ZstdMatchBits[i] * 256 + sequence;
        }
        const uint32_t ofs = zstd_log2_256(of_sum);
        for (int i = 0; i < 32; ++i) {
            of_price[i] = std::min(ofs - zstd_log2_256(of[i]), code_most) + uint32_t(i) * 256;
        }
    }

    void ZstdOptStats::learn(const ZstdSequence* seqs, size_t count, const uint8_t* lits, size_t lit_count) noexcept {
        for (auto& v : lit) {
            v = 1 + (v >> 2);
        }
        for (auto& v : ll) {
            v = 1 + (v >> 2);
        }
        for (auto& v : ml) {
            v = 1 + (v >> 2);
        }
        for (auto& v : of) {
            v = 1 + (v >> 2);
        }
        for (size_t i = 0; i < lit_count; ++i) {
            ++lit[lits[i]];
        }
        for (size_t i = 0; i < count; ++i) {
            ++ll[zstd_ll_code(seqs[i].literals)];
            ++ml[zstd_ml_code(seqs[i].length - 3)];
            ++of[31 - std::countl_zero(seqs[i].value)];
        }
        _sums();
        prices();
        learned = true;
    }

    void ZstdOptStats::weigh(unsigned shift) noexcept {
        for (auto& v : lit) {
            v <<= shift;
        }
        for (auto& v : ll) {
            v <<= shift;
        }
        for (auto& v : ml) {
            v <<= shift;
        }
        for (auto& v : of) {
            v <<= shift;
        }
        _sums();
        prices();
    }

    void ZstdOptStats::_sums() noexcept {
        lit_sum = ll_sum = ml_sum = of_sum = 0;
        for (auto v : lit) {
            lit_sum += v;
        }
        for (auto v : ll) {
            ll_sum += v;
        }
        for (auto v : ml) {
            ml_sum += v;
        }
        for (auto v : of) {
            of_sum += v;
        }
    }

    void ZstdTree::configure(unsigned hash_log, unsigned chain_log, unsigned search_log, unsigned min_match, uint32_t reach) noexcept {
        _hash_log = hash_log;
        _chain_log = chain_log;
        _span = std::min((uint32_t(1) << chain_log) - 1, reach);
        _search = 1u << search_log;
        _mls = std::clamp(min_match, 3u, 6u);
        const size_t hs = size_t(1) << hash_log;
        const size_t cs = size_t(2) << chain_log;
        if (_hs != hs) {
            _head.reset(new uint32_t[hs]);
            _hs = hs;
        }
        if (_cs != cs) {
            _tree.reset(new uint32_t[cs]);
            _cs = cs;
        }
        reset();
    }

    void ZstdTree::shift(uint32_t delta) noexcept {
        for (size_t i = 0; i < _hs; ++i) {
            _head[i] = _head[i] > delta ? _head[i] - delta : 0;
        }
        for (size_t i = 0; i < _cs; ++i) {
            _tree[i] = _tree[i] > delta ? _tree[i] - delta : 0;
        }
        _next = _next > delta ? _next - delta : 0;
        _run_distance = 0;
    }

    // A walk compares at most TreeCompareMost bytes of a candidate: one that
    // agrees with the position this far stops it, as one that agrees to the
    // input's end does, and its length goes out as TreeCompareMost (the
    // parsers extend the match they take). Past every level's target_length
    // (999 at level 22), so a match the optimal parser takes at once is still
    // one. And it compares TreeWalkBytes in all, the steps of 2^search_log
    // aside. Without them a walk on repetitive input compared each candidate
    // to the end of the repetition: 36 KB a position on the 212 KB of a fuzz
    // input at level 22, 25x the work for 4x the input (DESIGN 865)
    constexpr size_t TreeCompareMost = 1024;
    constexpr size_t TreeWalkBytes = 16 * TreeCompareMost;

    // The positions after a node that need no node of their own (DESIGN
    // 1232). A position whose bytes agree with those d back is a copy of an
    // earlier position the tree already reaches: it gives a later search
    // nothing but a nearer distance. Two cases are left out, at most
    // TreeLeaveOutMost positions after a node:
    // - inside a run (the match overlaps itself, d below the agreement: the
    //   bytes repeat every d), the positions whose agreement is longer than
    //   TreeRunMargin; the last TreeRunMargin positions of what the walk
    //   proved stay in, the sources of whatever follows the run;
    // - at any distance, the positions whose agreement covers all
    //   TreeCompareMost bytes the tree orders by: the tree cannot tell them
    //   from their copies. Their sources are what the next record of a
    //   padded field needs where its copy agrees on fewer bytes: a margin
    //   of 512 there left them out, the frames of 1 MiB of such records
    //   5.0 to 17.2 % larger than with the whole key at 13 to 22.
    // The rule is applied to the longest match the walk met (every run the
    // walk met weighed instead, measured while point 1 of DESIGN 1232 was
    // made: the same frames in all, 0.04 % less work, and a walk's loop 5
    // to 25 % slower for the values it carried). What the match proved is
    // kept as the run of its distance (ZstdTree::_prove, _note), so a
    // search at a position left out gets the match at that distance, no
    // byte compared.
    // Measured on the final code of DESIGN 1232 (its fix round, the prices of
    // 16 to 22 before DESIGN 1497: that entry's scratch harness, levels 13,
    // 16, 19 and 22; runs, periods, text, source, a program, records and
    // padded fields of 64 KiB to 1 MiB): a margin of 64, 128, 192, 256, 384 and
    // 768 bytes takes 1 MiB of runs of one byte 1.8, 2.1, 2.5, 3.1, 4.3 and 9.1
    // ms at level 13 and 4.7, 5.9, 7.3, 9.2, 12.6 and 24.0 ms at 19; the frames
    // of runs and periods up to 0.65 % larger below 192, equal within 0.01 %
    // from 192 on; text, source, programs and records equal within 0.01 % at
    // every margin, the padded fields within 0.15 % at 64 and equal from 128
    // on: 192, the least that costs no size. At most 64 to 1024 positions left
    // out: the frames within 0.03 % of one another, 256 the power of two in the
    // middle of that range. On the prices of DESIGN 1497 and the statistics
    // of DESIGN 1488 a margin of 128 or 256 and at most 128 or 512 positions
    // left out write the frames of 16 to 22 byte for byte as 192 and 256 do
    // (the measuring corpus of the parse below, window logs 10 to 17 and the
    // level's)
    constexpr uint32_t TreeRunMargin = 192;
    constexpr uint32_t TreeLeaveOutMost = 256;

    namespace {
        // How many positions after a node are left out, its bytes agreeing
        // with those d back on `agree` bytes
        constexpr uint32_t tree_left_out(uint32_t agree, uint32_t d) noexcept {
            const uint32_t need = d < agree ? TreeRunMargin : uint32_t(TreeCompareMost);
            return agree > need ? std::min(agree - need, TreeLeaveOutMost) : 0;
        }

        // The agreement at d that leaves the most out: a run proved long
        // enough, or the tree's whole key and TreeLeaveOutMost bytes more
        constexpr uint32_t tree_agreement_wanted(uint32_t d) noexcept {
            return std::min(std::max(d + 1, TreeRunMargin + TreeLeaveOutMost), uint32_t(TreeCompareMost) + TreeLeaveOutMost);
        }

        static_assert(TreeCompareMost + TreeLeaveOutMost <= TreeWalkBytes);
    }

    constinit std::atomic<ZstdTreeWork*> zstd_tree_work = nullptr;

    // A tie (here's first TreeCompareMost bytes equal to those d back) joins
    // the run when it starts inside it, or starts a run of its own; the run
    // is compared on, from its end, towards `want` where it does not reach
    // that far and is not known to end before. So the bytes of a repeat at
    // one distance are compared about once, whatever number of walks meets
    // it (DESIGN 877)
    uint32_t ZstdTree::_prove(MatchOrigin o, uint32_t here, uint32_t d, uint32_t want, uint32_t end, size_t& compared) noexcept {
        const uint32_t key_end = here + uint32_t(TreeCompareMost);
        if (d == _run_distance && _run_from <= here && here <= _run_to) {
            if (key_end > _run_to) {
                _run_to = key_end;
                _run_ends = false;
            }
        } else {
            _run_distance = d;
            _run_from = here;
            _run_to = key_end;
            _run_ends = false;
        }
        const uint32_t stop = std::min(want, end);
        if (!_run_ends && _run_to < stop) {
            const size_t more = lz4_count(o.ptr(_run_to), o.ptr(_run_to - d), o.ptr(stop));
            compared += more;
            _run_to += uint32_t(more);
            _run_ends = _run_to < stop;
        }
        return _run_to - here;
    }

    // The longest match the walk at here met, a run of agree bytes at
    // distance d short of a tie, becomes the run: the byte past it differs
    void ZstdTree::_note(uint32_t here, uint32_t d, uint32_t agree) noexcept {
        if (!(d == _run_distance && _run_from <= here && here + agree <= _run_to)) {
            _run_distance = d;
            _run_from = here;
            _run_to = here + agree;
            _run_ends = true;
        }
    }

    // The walk down from the bucket's newest node: each node met is compared
    // from the shorter of the two prefixes the walk shares with its smaller
    // and its larger side (or from the run's end, for the node at the run's
    // distance), hung on the side it sorts to, and the walk goes on through
    // its child towards ip. It ends when the steps or the bytes run out, at
    // a node older than the ring keeps (its children older still: a node's
    // children went in before it), or at a node equal as far as the walk
    // compares, whose children ip takes over on a tie. The window's oldest
    // node is one like the others: its children lie below the window and
    // stop the next step
    uint32_t ZstdTree::_insert(MatchOrigin o, const uint8_t* ip, const uint8_t* iend, ZstdTreeMatch* out, uint32_t least, size_t* found) noexcept {
        const uint32_t here = o.of(ip);
        const uint32_t ring = (uint32_t(1) << _chain_log) - 1;
        // the oldest node a walk meets: within the ring and the window from
        // here (a node farther back ends the walk; its children are older)
        const uint32_t oldest = std::max(o.index, here > _span ? here - _span : 0u);
        uint32_t* const tree = _tree.get();
        uint32_t* const bucket = &_head[_hash(ip)];
        uint32_t at = *bucket;
        *bucket = here;
        // where the next node smaller than ip hangs, and the next larger
        uint32_t* below = &tree[2 * (here & ring)];
        uint32_t* above = below + 1;
        size_t same_below = 0, same_above = 0;
        const size_t room = std::min(size_t(iend - ip), TreeCompareMost);
        const uint8_t* const reach = ip + room;
        // the longest match met, and its distance
        size_t reported = least ? least - 1 : 0;
        uint32_t reported_distance = 0;
        // the run, where it covers ip: a candidate at its distance agrees
        // on known bytes (a distance is never 0)
        const bool in_run = _run_from <= here && here < _run_to;
        const uint32_t known_distance = in_run ? _run_distance : 0;
        const size_t known = in_run ? std::min(size_t(_run_to - here), room) : 0;
        uint32_t tie = 0;   // the distance of a tie
        size_t compared = 0;
        unsigned steps = _search;
        for (; steps && compared <= TreeWalkBytes && at >= oldest && at < here && at != 0; --steps) {
            uint32_t* const node = &tree[2 * (at & ring)];
            const uint32_t d = here - at;
            const uint8_t* const m = o.ptr(at);
            size_t len = std::min(same_below, same_above);
            if (d == known_distance) [[unlikely]] {
                len = std::max(len, known);
            }
            const size_t more = lz4_count(ip + len, m + len, reach);
            compared += more;
            len += more;
            if (len > reported) {
                reported = len;
                reported_distance = d;
                if (out && len >= 3 && *found < ZstdTreeMatchesMax) {
                    out[(*found)++] = {uint32_t(len), d};
                }
            }
            if (len >= room) {
                // Equal as far as the walk compares. On TreeCompareMost
                // bytes (a tie) ip takes the node's place and its children:
                // the tree is ordered by the suffixes' first 1024 bytes,
                // which every walk compares at most, so the node's smaller
                // side lies below ip and its larger above, and what agrees
                // with both bounds of a later walk still agrees with the
                // position on their shorter common prefix. Short of the
                // input's end (room below 1024) the order past it is
                // unknown: the node is left out with what lies below it, as
                // when the steps run out (DESIGN 865)
                tie = len >= TreeCompareMost ? d : 0;
                *below = tie ? node[0] : 0;
                *above = tie ? node[1] : 0;
                below = nullptr;
                --steps;
                break;
            }
            if (m[len] < ip[len]) {
                *below = at;
                same_below = len;
                below = node + 1;
                at = node[1];
            } else {
                *above = at;
                same_above = len;
                above = node;
                at = node[0];
            }
        }
        if (below) {
            *below = 0;
            *above = 0;
        }
        // the positions the longest match leaves out (a tie's compared on
        // first), what it proved kept as the run
        uint32_t left_out = 0;
        if (tie) {
            left_out = tree_left_out(_prove(o, here, tie, here + tree_agreement_wanted(tie), o.of(iend), compared), tie);
        } else if (reported_distance) {
            left_out = tree_left_out(uint32_t(reported), reported_distance);
            if (left_out) {
                _note(here, reported_distance, uint32_t(reported));
            }
        }
        if (ZstdTreeWork* const counted = zstd_tree_work.load(std::memory_order_relaxed)) {
            const uint64_t spent = (_search - steps) + (compared >> 3);
            counted->work += spent;
            counted->walks += 1;
            counted->most = std::max(counted->most, spent);
        }
        return 1 + left_out;
    }

    void ZstdOptimal::configure(const ZstdParams& p) noexcept {
        _p = p;
        _stats.code_most = p.capped_code_prices ? CodePriceMost : UINT32_MAX;
        _stats.sequence = p.sequence_price;
        _tree.configure(p.hash_log, p.chain_log, p.search_log, p.min_match, (uint32_t(1) << p.window_log) - p.window_trim - 1);
        if (!_nodes) {
            _nodes.reset(new Node[Num + 2]);
        }
        reset();
    }

    // The parse of a block of levels 16 to 22, its constants measured on the
    // prices of DESIGN 1497 (DESIGN 1488: every figure printed by this code
    // with the one constant changed; the corpus 1 MiB, 64 KiB and 4 KiB of
    // prose and of C++ source, 1 MiB, 512 KiB, 64 KiB and 4 KiB of a program,
    // 512 KiB and 1 MiB of an archive's symbol table (8-byte records, a
    // 32-bit value constant over runs of records before one rising record by
    // record), log lines, JSON items, JSON-like records, HTTP and CSV lines,
    // a 65000-byte period of noise; window logs 10 to 17 and the level's;
    // the geometric mean of the frames per level, at 16, 17, 18 and 19, 19
    // standing for 20 to 22):
    // - a frame's first block starts from counts weighed 2^StartShift times
    //   a sequence the parse adds (each literal and code of it once; the
    //   literals' counts from the block's own bytes, 1 + n / 16 each); a
    //   block after it starts from the counts learn() left, as they are
    //   (each of a quarter of the counts before, each literal and code of
    //   the block's sequences once over them). The prices are made again at
    //   the end of a stretch where RepriceEvery or more sequences were
    //   added. At the weight of one sequence the start locks the prices
    //   onto the parse's first choices: at 19 1 MiB of log records 16995
    //   bytes where it takes 15923 (libzstd 15881), 64 KB of JSON items 4045
    //   where it takes 2916 (libzstd 2898; the frames without their
    //   checksum). Shifts 2, 4 and 5 against 3: +1.0, +1.0, +0.7 and +0.7 %;
    //   +0.1, +0.2, -0.2 and 0 %; +0.5, +0.9, -0.1 and +0.2 %, prose and
    //   source +0.06 to +0.09 % and +0.16 to +0.18 % at 16 to 18 (4 and 5):
    //   3. The block's sequences counted twice in learn(): +0.2, +0.3, +0.1
    //   and +0.3 %, the archive's table at 19 with a window of 2^10 1.007
    //   times libzstd's frame against 1.010 (with no cap and two bits more a
    //   sequence as well, 1.305: the 1 KiB blocks' first choices passed on
    //   to the next); a quarter of the counts kept as a half or an eighth:
    //   +0.5, +0.5, +0.2 and +0.4 %; -0.1, -0.1, 0 and +0.1 %. The literals'
    //   start of 1 + n / 8 or 1 + n / 32: +0.1, -0.2, +0.2 and +0.3 %; +0.4,
    //   +0.6, -0.1 and -0.1 %. The prices made again after 4, 16 or 64
    //   sequences: within 0.12 % of 8 at every level: 8, the middle
    // - a code's price from the counts is at most CodePriceMost, 5 bits, its
    //   extra bits beside it. Without the cap the parse kept its first
    //   choices where the counts had seen a code only a few times, priced
    //   at 13 bits and more: the archive's table at 16 with a window of 2^16
    //   1.040 times libzstd's frame (1.001 at 6 bits, 0.869 at 5). Caps of
    //   3, 4, 6, 7 and 8 bits and none against 5: +0.1, 0, -0.5 and -0.2 %;
    //   -0.4, -0.2, -0.3 and +0.1 %; +0.9, +1.1, +1.0 and +0.9 %; +1.2,
    //   +1.4, +1.3 and +1.2 %; +2.6, +2.5, +2.1 and +1.7 %; +3.3, +2.9, +2.2
    //   and +1.8 %; prose and source at 3 and 4 +0.18 to +0.37 % and +0.06
    //   to +0.17 %, at 6 bits and more -0.06 to -0.14 %: 5, where prose and
    //   source pay less than 0.1 % for the rest's 1 % (4 adds them up to
    //   0.17 % for -0.4 to +0.1 %). A sequence priced by its codes alone
    //   (ZstdOptStats::match): one bit more +1.7, +2.4, +0.3 and +0.3 %, two
    //   bits more +2.6, +2.5, +0.7 and +0.7 %. Brotli's 10 and 11 parse with
    //   two bits more and no cap (ZstdParams; their figures at brotli_params)
    // - btopt (16, 17) does not search at a position whose successor the
    //   stretch already reaches at no more than its price: searching every
    //   position +0.6 and +0.4 % (log lines +11.5 and +9.3 %, prose and
    //   source -0.18 and -0.09 %) for 6 to 33 % more instructions (64 MiB of
    //   work over 1 MiB and 64 KiB of prose, source, a program, records, log
    //   lines and JSON items at the level's window); allowing a quarter of a
    //   bit more +0.7 and +1.0 %
    // - a stretch of Num positions, a match reaching its end taken at once:
    //   2048 against 4096 +0.3, +0.3, +0.5 and +0.6 %
    // - btultra2 (19 to 22) parses a first block of more than LearnAbove
    //   bytes once to learn from: without the pass +0.3 % (prose and source
    //   +0.3 %, programs +0.9 %); with it 1 MiB of prose, source or a
    //   program 0.06 to 0.17 % smaller for 1.08 to 1.11 times the
    //   instructions, 4 and 64 KiB 0.24 to 3.0 % for 1.92 to 1.98 times;
    //   from 0, 256 or 1024 bytes on the frames above 1 KiB the same as from
    //   512 (DESIGN 1232: learning from 300- and 700-byte inputs gave 0 to
    //   2.4 % for 1.3 to 1.6 times the instructions). The pass at 18 as well:
    //   -0.3 % for its time; 16 to 18 do without it, the levels whose time
    //   counts most
    constexpr unsigned StartShift = 3;
    constexpr uint32_t RepriceEvery = 8;
    constexpr size_t LearnAbove = 512;

    // The most a path's price reaches: a position of the stretch adds at
    // most a literal's price (a count's log2 below a 32-bit sum's, 32 bits)
    // and a sequence's codes (a literal length's and a match length's up to
    // 32 + 16 bits, an offset's up to 32 + 31: a code's price from the
    // counts, CodePriceMost or uncapped, and its extra bits; brotli's 2 bits
    // a sequence past them), in 1/256 bits; far below the UINT32_MAX a
    // position starts at
    constexpr uint64_t PriceMost = (ZstdOptimal::Num + 2) * uint64_t((32 + 3 * 32 + 16 + 16 + 31 + 2) * 256);
    static_assert(PriceMost < UINT32_MAX);

#if !defined(NDEBUG)
    // Whether the bytes of a match agree with its source, byte by byte (a
    // source overlapping the match read as the decoder copies it): the check
    // of every match the parser emits, in builds with assertions (DESIGN
    // 1497, where a node of an earlier stretch wrote a match one byte longer
    // than its bytes)
    namespace {
        bool zstd_match_holds(const uint8_t* start, uint32_t offset, uint32_t length) noexcept {
            const uint8_t* const from = start - offset;
            for (uint32_t i = 0; i < length; ++i) {
                if (start[i] != from[i]) {
                    return false;
                }
            }
            return true;
        }
    }
#endif

    void ZstdOptimal::parse(MatchOrigin o, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept {
        if (!_stats.started) {
            _stats.start(src, n);
            if (_p.strategy == ZstdStrategy::btultra2 && n > LearnAbove) {
                // a pass to learn from, its output dropped (the tree it
                // fills is made again)
                std::unique_ptr<ZstdSequence[]> seqs(new ZstdSequence[n / 3 + 1]);
                std::unique_ptr<uint8_t[]> lits(new uint8_t[n + ZstdOutSlack]);
                ZstdSink trial {seqs.get(), lits.get()};
                uint32_t trial_rep[3] = {rep[0], rep[1], rep[2]};
                _parse(o, src, n, trial_rep, trial);
                _stats.learn(seqs.get(), size_t(trial.seq - seqs.get()), lits.get(), size_t(trial.lit - lits.get()));
                _tree.reset();
            }
        }
        const ZstdSink before = out;
        _parse(o, src, n, rep, out);
        _stats.learn(before.seq, size_t(out.seq - before.seq), before.lit, size_t(out.lit - before.lit));
    }

    void ZstdOptimal::_parse(MatchOrigin origin, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept {
        const uint32_t low = origin.index;
        const uint8_t* ip = src;
        const uint8_t* anchor = src;
        const uint8_t* const iend = src + n;
        ZstdOptStats& st = _live;
        st = _stats;
        if (!st.learned) {
            st.weigh(StartShift);
        }
        uint32_t added = 0;
        auto emit = [&](const uint8_t* start, uint32_t offset, uint32_t length) noexcept {
            assert(offset && zstd_match_holds(start, offset, length) && "ZstdOptimal: a match its bytes do not hold");
            const uint32_t ll = uint32_t(start - anchor);
            const uint32_t value = zstd_offset_value(rep, offset, ll);
            out.match(anchor, start, value, length);
            st.add(anchor, ll, value, length);
            ++added;
            anchor = start + length;
        };
        if (n < 16) {
            out.rest(src, iend);
            return;
        }
        const uint8_t* const ilimit = iend - 8;
        const uint32_t sufficient = std::max<uint32_t>(_p.target_length, 16);
        const uint32_t least = std::max<uint32_t>(_p.min_match, 3);
        Node* const opt = _nodes.get();
        ZstdTreeMatch matches[ZstdTreeMatchesMax];
        while (ip < ilimit) {
            // the stretch from ip
            const uint32_t lead = uint32_t(ip - anchor);
            opt[0] = {st.literal_length(lead), 0, 0, lead, {rep[0], rep[1], rep[2]}};
            size_t last = 0;
            size_t forced_at = SIZE_MAX;
            ZstdTreeMatch forced {0, 0};
            auto price_from = [&](size_t at, uint32_t offset, uint32_t value, uint32_t from_len, uint32_t to_len) noexcept {
                // f's price holds its literals' length code already; the
                // match's position starts with none pending, whose code it
                // holds in turn
                const Node& f = opt[at];
                const uint32_t base_price = f.price + st.literal_length(0);
                if (at + to_len > last) {
                    for (size_t k = last + 1; k <= at + to_len; ++k) {
                        opt[k].price = UINT32_MAX;
                    }
                    last = at + to_len;
                }
                for (uint32_t len = from_len; len <= to_len; ++len) {
                    const uint32_t price = base_price + st.match(value, len);
                    Node& t = opt[at + len];
                    if (price < t.price) {
                        t.price = price;
                        t.length = len;
                        t.offset = offset;
                        t.literals = 0;
                        t.rep[0] = f.rep[0];
                        t.rep[1] = f.rep[1];
                        t.rep[2] = f.rep[2];
                        zstd_update_rep(t.rep, offset, f.literals);
                    }
                }
            };
            // the matches at a position of the stretch, priced
            auto search = [&](size_t at) noexcept -> bool {
                const uint8_t* p = ip + at;
                const Node& f = opt[at];
                const uint32_t here = origin.of(p);
                uint32_t longest = least - 1;
                // the repeated offsets
                for (int r = 0; r < 3; ++r) {
                    uint32_t o, value;
                    if (f.literals) {
                        o = f.rep[r];
                        value = uint32_t(r) + 1;
                    } else {
                        o = r == 2 ? f.rep[0] - 1 : f.rep[r + 1];
                        value = uint32_t(r) + 1;
                    }
                    if (!o || o > here - low || lz4_read32(p) != lz4_read32(p - o)) {
                        continue;
                    }
                    const uint32_t len = uint32_t(4 + lz4_count(p + 4, p + 4 - o, iend));
                    if (len > longest) {
                        if (len >= sufficient || at + len >= Num) {
                            forced = {len, o};   // long enough to take at once: the longest such, below
                        } else {
                            price_from(at, o, value, least, len);
                        }
                        longest = len;
                    }
                }
                // the tree's matches, longer than the repeats' (each one
                // longer than the one before)
                const size_t count = _tree.find(origin, p, iend, matches, longest + 1);
                for (size_t i = 0; i < count; ++i) {
                    const uint32_t len = std::min<uint32_t>(matches[i].length, uint32_t(iend - p));
                    if (len <= longest) {
                        continue;
                    }
                    if (len >= sufficient || at + len >= Num) {
                        forced = {len, matches[i].offset};
                    } else {
                        price_from(at, matches[i].offset, matches[i].offset + 3, std::max(longest + 1, least), len);
                    }
                    longest = len;
                }
                if (forced.length && forced_at == SIZE_MAX) {
                    forced_at = at;
                    return true;
                }
                return false;
            };
            bool stop = search(0);
            size_t end = 0;
            if (!stop) {
                if (last == 0) {
                    // nothing here: a literal, and on
                    ++ip;
                    continue;
                }
                for (size_t cur = 1;; ++cur) {
                    if (cur > last) {
                        end = last;
                        break;
                    }
                    // a literal from cur - 1: its byte, and the length code
                    // of one literal more for that of the ones before (a
                    // position's price holds the code of the literals
                    // pending there, so the difference never takes it below
                    // 0). Every price stays below PriceMost, so this one
                    // takes every position the matches did not reach more
                    // cheaply, the stretch's own nodes alone on the path
                    // (DESIGN 1497: a price taken below 0 there wrapped, and
                    // where it wrapped to UINT32_MAX a node of an earlier
                    // stretch stayed in, its match one byte longer than the
                    // bytes agreed). Builds with assertions check both: the
                    // code the step takes out is in the price, and the price
                    // is below PriceMost
                    const Node& prev = opt[cur - 1];
                    assert(prev.price >= st.literal_length(prev.literals) && "ZstdOptimal: a price without its literals' length code");
                    const uint32_t lits_here = prev.literals + 1;
                    const uint32_t lp = prev.price + st.literal(ip[cur - 1]) + st.literal_length(lits_here) - st.literal_length(prev.literals);
                    assert(lp < PriceMost && "ZstdOptimal: a price past the bound");
                    if (lp < opt[cur].price) {
                        opt[cur] = {lp, 0, 0, lits_here, {prev.rep[0], prev.rep[1], prev.rep[2]}};
                    }
                    if (ip + cur >= ilimit) {
                        continue;
                    }
                    // btopt: no search where the successor is reached already
                    // at no more than this position's price
                    if (_p.strategy == ZstdStrategy::btopt && cur + 1 <= last && opt[cur + 1].price <= opt[cur].price) {
                        continue;
                    }
                    if (search(cur)) {
                        end = forced_at;
                        stop = true;
                        break;
                    }
                }
            } else {
                end = 0;
            }
            // the path back from end, then out in order
            size_t steps[Num + 1];
            size_t count = 0;
            for (size_t at = end; at > 0;) {
                if (opt[at].length) {
                    steps[count++] = at;
                    at -= opt[at].length;
                } else {
                    --at;
                }
            }
            while (count) {
                const size_t at = steps[--count];
                emit(ip + at - opt[at].length, opt[at].offset, opt[at].length);
            }
            if (stop && forced.length) {
                // the tree's length ends where its walk stopped comparing:
                // the match as far as it goes
                const uint8_t* const p = ip + forced_at;
                forced.length += uint32_t(lz4_count(p + forced.length, p + forced.length - forced.offset, iend));
                emit(p, forced.offset, forced.length);
                ip = anchor;
            } else {
                ip += std::max<size_t>(end, 1);
            }
            if (added >= RepriceEvery) {
                added = 0;
                st.prices();   // what the block chose counts for what follows
            }
        }
        out.rest(anchor, iend);
    }
}

namespace sgcl::inline v1::compress::detail {
    void ZstdOptStats::start(const uint8_t* p, size_t n) noexcept {
        std::fill(std::begin(lit), std::end(lit), 1u);
        for (size_t i = 0; i < n; ++i) {
            ++lit[p[i]];
        }
        for (auto& v : lit) {
            v = 1 + (v >> 4);
        }
        for (int i = 0; i < 36; ++i) {
            ll[i] = i < 16 ? 4 : 1;
        }
        for (int i = 0; i < 53; ++i) {
            ml[i] = i < 32 ? 3 : 1;
        }
        for (int i = 0; i < 32; ++i) {
            of[i] = i < 24 ? 2 : 1;
        }
        _sums();
        prices();
        started = true;
        learned = false;
    }

    void ZstdTree::reset() noexcept {
        std::fill(_head.get(), _head.get() + _hs, 0u);
        std::fill(_tree.get(), _tree.get() + _cs, 0u);
        _next = 0;
        _run_distance = 0;
    }

    void ZstdOptimal::reset() noexcept {
        _tree.reset();
        _stats.started = false;
    }

    void ZstdOptimal::load(MatchOrigin o, const uint8_t* to) noexcept {
        if (to - o.at >= 8) {
            _tree.update(o, to - 8, to);
        }
    }
}

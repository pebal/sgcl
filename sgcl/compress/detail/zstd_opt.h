//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/lz_hash.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>

// Zstandard's strongest levels: a binary tree of the window's suffixes and an
// optimal parser over it.
//
// The tree: every position goes in at its hash's bucket and is sorted
// against the positions there by the first 1024 bytes of their suffixes,
// each node's two children the earlier positions whose suffixes sort below
// and above it; the walk down keeps the longest prefix shared on each side,
// so the matches it meets come with ever longer lengths and none is
// compared from its first byte. A walk compares a candidate on at most 1024
// bytes and 16 KB in all: a candidate equal on 1024 bytes ends it, the
// position taking its place and its children, and the length it gives
// stops at 1024 bytes (the parsers lengthen the match they take). The ties
// of one distance, or the run a walk met short of a tie, make the run (the
// bytes proven equal to those that far back), kept from walk to walk: a
// candidate at the run's distance is compared from the run's end, and past
// a tie the walk compares the run on, at most 256 bytes past the tie's
// 1024, where that leaves more positions out. Positions that are copies of
// ones the tree reaches get no node, up to 256 after a node, by the longest
// match its walk met: inside a run whose period is shorter than what the
// walk proved, those more than 192 bytes before its proven end; at any
// distance, those whose copy agrees on all 1024 bytes the tree orders by
// (DESIGN 1232; the binary tree of suffixes is the textbook one, the rule
// of the copies its own). A search at a position left out gets the match
// at the run's distance where the run covers it, no byte compared, and
// none otherwise. A position is a node until the ring of 2^chain_log nodes
// comes round.
//
// The parser: over a stretch of up to 4096 positions, the cheapest way to
// reach each one, by a literal from the one before or by a match from an
// earlier one — every length up to each match the tree gives there, and the
// three repeated offsets (each path keeps its own, as the decoder will move
// them); the price of a literal, a literal length, a match length and an
// offset in 1/256 bits from the frequencies of the blocks before (each of
// their sequences counted once over a quarter of the counts before them),
// or for a frame's first block from a start weighed eight times a sequence
// (its literals from its own bytes, the codes from fixed counts); the
// block's own sequences are added once each as they are taken, and at the
// end of a stretch where eight or more were added the prices are made again
// (adaptive statistics over a prior: the block refines the prices and
// cannot lock them onto its first choices); a code's price from the counts
// is at most 5 bits, its extra bits beside it, so a code the parse has not
// taken yet stays within reach (brotli's qualities 10 and 11 parse without
// the cap, and with two bits more a sequence). btopt does not search at a
// position whose successor is already reached as cheaply; btultra2 parses
// a first block of more than 512 bytes once to learn from before it parses
// it for good. A match of target_length bytes or more, or one reaching the
// stretch's end, is taken at once. The path is read back from the
// stretch's end into sequences (DESIGN 1232: the shortest path over prices
// is the textbook optimal parse; the four rules named here and their
// numbers are measured).
namespace sgcl::inline v1::compress::detail {
    // log2 in 1/256 bits, near enough (the fraction linear)
    SGCL_INLINE_HOT uint32_t zstd_log2_256(uint32_t v) noexcept {
        const unsigned hb = 31 - unsigned(std::countl_zero(v | 1));
        const uint32_t frac = hb >= 8 ? (v >> (hb - 8)) & 0xFF : (v << (8 - hb)) & 0xFF;
        return hb * 256 + frac;
    }

    // The frequencies the prices come from
    struct ZstdOptStats {
        uint32_t lit[256];
        uint32_t ll[36];
        uint32_t ml[53];
        uint32_t of[32];
        uint32_t lit_sum = 0, ll_sum = 0, ml_sum = 0, of_sum = 0;
        uint32_t lit_price[256];
        uint32_t ll_price[36];
        uint32_t ml_price[53];
        uint32_t of_price[32];
        uint32_t code_most = UINT32_MAX;   // a code's price from the counts at most (ZstdOptimal::configure)
        uint32_t sequence = 0;             // a sequence's price past its codes (ZstdOptimal::configure)
        bool started = false;
        bool learned = false;

        SGCL_API void prices() noexcept;

        // The start of a frame's first block: literals from its own bytes,
        // the codes from a flat start leaning to short lengths and offsets
        SGCL_API void start(const uint8_t* p, size_t n) noexcept;

        // After a block: each old count v made 1 + v / 4, each literal and
        // code of the block's sequences added once
        SGCL_API void learn(const ZstdSequence* seqs, size_t count, const uint8_t* lits, size_t lit_count) noexcept;

        // The counts weighed 2^shift times (the history a parse starts
        // from, against the sequences it adds), the prices made again
        SGCL_API void weigh(unsigned shift) noexcept;

        // A sequence the parse took: each of its literals and each of its
        // three codes once
        SGCL_INLINE_HOT void add(const uint8_t* lits, uint32_t literals, uint32_t value, uint32_t length) noexcept {
            for (uint32_t i = 0; i < literals; ++i) {
                ++lit[lits[i]];
            }
            lit_sum += literals;
            ++ll[zstd_ll_code(literals)];
            ++ml[zstd_ml_code(length - 3)];
            ++of[31 - std::countl_zero(value)];
            ++ll_sum;
            ++ml_sum;
            ++of_sum;
        }

        // The price of a literal run's bytes and of its length's code
        SGCL_INLINE_HOT uint32_t literal(uint8_t b) const noexcept {
            return lit_price[b];
        }

        SGCL_INLINE_HOT uint32_t literal_length(uint32_t ll) const noexcept {
            return ll_price[zstd_ll_code(ll)];
        }

        // The price of a match: its offset value's code and bits, its length's,
        // and what a sequence costs past its codes, which prices() adds to the
        // lengths' (zstd's 0: two bits more made the frames larger on every
        // kind of input the prices of DESIGN 1497 were measured on, text and
        // source too; brotli's two bits, its commands costing more than
        // zstd's codes)
        SGCL_INLINE_HOT uint32_t match(uint32_t value, uint32_t length) const noexcept {
            return of_price[31 - std::countl_zero(value)] + ml_price[zstd_ml_code(length - 3)];
        }

    private:
        SGCL_API void _sums() noexcept;
    };

    struct ZstdTreeMatch {
        uint32_t length;
        uint32_t offset;
    };

    // The most matches a search gives: one a node met, 2^9 nodes at most
    // (level 22's search_log), the rest not kept
    inline constexpr size_t ZstdTreeMatchesMax = 512;

    // The binary tree over the window
    class ZstdTree {
    public:
        // reach: the farthest a match goes back, the window less one (a
        // node farther back ends a walk, as one the ring no longer holds)
        SGCL_API void configure(unsigned hash_log, unsigned chain_log, unsigned search_log, unsigned min_match, uint32_t reach) noexcept;

        // The plain memory the tree's tables hold
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_hs + _cs) * sizeof(uint32_t);
        }

        SGCL_API void reset() noexcept;

        SGCL_API void shift(uint32_t delta) noexcept;

        // The positions before ip into the tree (no matches kept), the
        // copies left out
        void update(MatchOrigin o, const uint8_t* ip, const uint8_t* iend) noexcept {
            const uint32_t target = o.of(ip);
            if (_next < o.index) {
                _next = o.index;
            }
            while (_next < target) {
                _next += _insert(o, o.ptr(_next), iend, nullptr, 0);
            }
        }

        // The positions from the next to go in up to to left out of the
        // tree: no node, no walk (the inside of a long match the lazy
        // parse took, zstd_match.cpp)
        void leave_out(MatchOrigin o, const uint8_t* to) noexcept {
            _next = std::max(_next, o.of(to));
        }

        // The matches at ip of `least` bytes and more (every one longer than
        // the one before), ip put into the tree; their count. A length stops
        // at 1024 bytes, as far as a walk compares: the caller lengthens the
        // match it takes. Where ip is no longer the next to go in (left out
        // as a copy, or in already), the one match the run proves, when ip
        // lies in it (DESIGN 877, 1232)
        size_t find(MatchOrigin o, const uint8_t* ip, const uint8_t* iend, ZstdTreeMatch* out, uint32_t least) noexcept {
            update(o, ip, iend);
            const uint32_t at = o.of(ip);
            if (_next == at) {
                size_t n = 0;
                _next += _insert(o, ip, iend, out, least, &n);
                return n;
            }
            return _from_run(at, o.index, o.of(iend), out, least);
        }

    private:
        // the first min_match bytes (3 to 6) into _hash_log bits (lz_hash.h)
        SGCL_INLINE_HOT uint32_t _hash(const uint8_t* p) const noexcept {
            return lz_hash(zstd_read64(p), _mls, _hash_log);
        }

        // ip into the tree, the matches met kept in out when given; the
        // positions it covers: 1, and those after it that need no node of
        // their own (copies of positions the tree reaches)
        SGCL_API uint32_t _insert(MatchOrigin o, const uint8_t* ip, const uint8_t* iend, ZstdTreeMatch* out, uint32_t least, size_t* found = nullptr) noexcept;

        // A tie at distance d into the run, compared on towards want (an
        // index; end the input's); the agreement proven from here, the
        // bytes it compares added to compared
        SGCL_API uint32_t _prove(MatchOrigin o, uint32_t here, uint32_t d, uint32_t want, uint32_t end, size_t& compared) noexcept;

        // A run of agree bytes at distance d the walk at here met short of
        // a tie, into the run
        SGCL_API void _note(uint32_t here, uint32_t d, uint32_t agree) noexcept;

        // The match at index at that the run proves, no byte compared: its
        // bytes from _run_from to _run_to equal those _run_distance back; at
        // most 1024 bytes, as a walk's; 0 or 1
        SGCL_INLINE_HOT size_t _from_run(uint32_t at, uint32_t low, uint32_t end, ZstdTreeMatch* out, uint32_t least) const noexcept {
            if (!_run_distance || at < _run_from || at >= _run_to || at - _run_distance < low) {
                return 0;
            }
            const uint32_t length = std::min(std::min(_run_to, end), at + 1024) - at;
            if (length < std::max<uint32_t>(least, 3)) {
                return 0;
            }
            out[0] = {length, _run_distance};
            return 1;
        }

        unsigned _hash_log = 0, _chain_log = 0, _search = 0, _mls = 4;
        uint32_t _span = 0;   // the farthest back a node is met: the ring's and the window's least
        std::unique_ptr<uint32_t[]> _head, _tree;
        size_t _hs = 0, _cs = 0;
        uint32_t _next = 0;
        // The run: what the walks proved at one distance (_prove, _note),
        // the bytes from _run_from to _run_to equal to those _run_distance
        // back and, when _run_ends, the byte at _run_to not (indexes)
        uint32_t _run_distance = 0, _run_from = 0, _run_to = 0;
        bool _run_ends = false;
    };

    // The optimal parse of a block
    class ZstdOptimal {
    public:
        static constexpr size_t Num = 4096;

        SGCL_API void configure(const ZstdParams& p) noexcept;

        SGCL_API void reset() noexcept;

        // The plain memory the parse holds besides its object: the tree's
        // tables and the positions of a stretch
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _tree.held_bytes() + (_nodes ? (Num + 2) * sizeof(Node) : 0);
        }

        void shift(uint32_t delta) noexcept {
            _tree.shift(delta);
        }

        // The positions of [o.at, to) into the tree, as a dictionary
        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        // The sequences of [src, src + n) and its literals into out, the
        // history from o.at on; rep moved on
        SGCL_API void parse(MatchOrigin o, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept;

    private:
        struct Node {
            uint32_t price;
            uint32_t length;    // of the match ending here; 0 a literal
            uint32_t offset;
            uint32_t literals;  // the literals since the last match
            uint32_t rep[3];
        };

        SGCL_API void _parse(MatchOrigin o, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept;

        ZstdParams _p {};
        ZstdTree _tree;
        ZstdOptStats _stats;   // carried from block to block
        ZstdOptStats _live;    // a parse's: _stats (weighed when only started), with its own sequences added
        std::unique_ptr<Node[]> _nodes;
    };
}

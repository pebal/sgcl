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
#include <sgcl/compress/detail/zstd_opt.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

// Zstandard's match finders, by strategy (the levels' parameters below):
//   - fast: one table of the last position under a hash of min_match
//     bytes, a position probed before the one before it is compared, the
//     step growing over a run of misses (and by the acceleration of a
//     negative level);
//   - dfast: two tables, a long hash of eight bytes and a short one of
//     min_match, a short match weighed against a long one a byte on;
//   - greedy, lazy, lazy2: rows of the last positions under a hash, each
//     with a tag of 8 more hash bits; the positions whose tag agrees are
//     tried, newest first, 2^search_log at most, and the match here weighed
//     against one, or two, bytes on (worth: four bits a byte, less the
//     offset's bits, less the literals a move leaves behind);
//   - btlazy2: the same lazy parse over a binary tree of the window's
//     suffixes, which finds the longest matches without walking past the
//     shorter ones; the optimal levels price the ways through a stretch
//     with every match the tree gives (zstd_opt.h).
// Positions are 32-bit indexes the caller moves with its window, as the
// LZ4 engine's are, placed in memory by an origin inside the history
// (MatchOrigin, match_count.h); no match reaches before the origin, and none
// farther back from its own position than the window less one (RFC 8878,
// 3.1.1.4: an offset smaller than Window_Size), so a block keeps the window
// before each of its positions, the blocks before it included.
namespace sgcl::inline v1::compress::detail {
    // The bytes of tags[0, 2^row_log) (16, 32 or 64) equal to tag, bit i
    // for byte i. NEON: the compare ANDed with a bit of its place in the
    // byte (1..128), then pairwise adds fold each 8 bytes into one; SSE2:
    // the compare's sign bits by pmovmskb. Elsewhere eight bytes a word,
    // the zero bytes of the XOR found exactly and gathered by a multiply.
    // Measured 2026-10-14 (M2, L1-resident rows, under load): 16 tags
    // 8.6 -> 8.3 ns, 32 tags 9.9 -> 8.6, 64 tags 12.5 -> 8.7 a search
    SGCL_INLINE_HOT uint64_t zstd_tag_mask(const uint8_t* tags, uint8_t tag, unsigned row_log) noexcept {
#if defined(__ARM_NEON)
        const uint8x16_t t = vdupq_n_u8(tag);
        const uint8x16_t place = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        auto bits = [&](const uint8_t* q) { return vandq_u8(vceqq_u8(vld1q_u8(q), t), place); };
        if (row_log == 4) {
            uint8x16_t a = bits(tags);
            a = vpaddq_u8(a, a);
            a = vpaddq_u8(a, a);
            a = vpaddq_u8(a, a);
            return vgetq_lane_u16(vreinterpretq_u16_u8(a), 0);
        }
        if (row_log == 5) {
            uint8x16_t a = vpaddq_u8(bits(tags), bits(tags + 16));
            a = vpaddq_u8(a, a);
            a = vpaddq_u8(a, a);
            return vgetq_lane_u32(vreinterpretq_u32_u8(a), 0);
        }
        uint8x16_t a = vpaddq_u8(vpaddq_u8(bits(tags), bits(tags + 16)), vpaddq_u8(bits(tags + 32), bits(tags + 48)));
        a = vpaddq_u8(a, a);
        return vgetq_lane_u64(vreinterpretq_u64_u8(a), 0);
#elif defined(__SSE2__)
        const __m128i t = _mm_set1_epi8(char(tag));
        auto bits = [&](const uint8_t* q) {
            return uint64_t(uint32_t(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q)), t))));
        };
        uint64_t mask = bits(tags);
        if (row_log >= 5) {
            mask |= bits(tags + 16) << 16;
        }
        if (row_log >= 6) {
            mask |= bits(tags + 32) << 32 | bits(tags + 48) << 48;
        }
        return mask;
#else
        const uint64_t pattern = 0x0101010101010101ull * tag;
        const unsigned words = 1u << (row_log - 3);
        uint64_t mask = 0;
        for (unsigned w = 0; w < words; ++w) {
            const uint64_t x = zstd_read64(tags + 8 * w) ^ pattern;
            const uint64_t zero = ~(((x & 0x7F7F7F7F7F7F7F7Full) + 0x7F7F7F7F7F7F7F7Full) | x) & 0x8080808080808080ull;
            mask |= (((zero >> 7) * 0x0102040810204080ull) >> 56) << (8 * w);
        }
        return mask;
#endif
    }

    // A hash of the first `mls` bytes (4 to 8) at p into `bits` bits (lz_hash.h)
    SGCL_INLINE_HOT uint32_t zstd_hash(const uint8_t* p, unsigned mls, unsigned bits) noexcept {
        return lz_hash(zstd_read64(p), mls, bits);
    }

    // The bits of an offset's value (RFC 8878, 3.1.1.3.2.1: the distance
    // plus 3), the width of what the decoder reads for it
    SGCL_INLINE_HOT int zstd_offset_bits(uint32_t distance) noexcept {
        return 31 - std::countl_zero(distance + 3);
    }

    // The match finder of a frame: its tables live as long as it does
    class ZstdMatcher {
    public:
        // The engines' indexes are shifted down before they reach this
        // (ZstdEngine::room, BrotliEngine::room); lowered by a test
        SGCL_API static constinit uint32_t rebase_at;

        SGCL_API void configure(const ZstdParams& p) noexcept;

        SGCL_API void reset() noexcept;

        // The plain memory the match finder holds besides its object: its
        // hash, chain and row tables, the tree and the optimal parse of the
        // strategies that have them
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (_hash_size + _chain_size) * sizeof(uint32_t) + _rows_size * (sizeof(uint32_t) + 1) + (_rows_size >> _row_log)
                   + (_opt ? sizeof(ZstdOptimal) + _opt->held_bytes() : 0) + (_bt ? sizeof(ZstdTree) + _bt->held_bytes() : 0);
        }

        SGCL_INLINE_HOT const ZstdParams& params() const noexcept {
            return _p;
        }

        // Every index lowered by delta (0 below it): the window's base moved
        SGCL_API void shift(uint32_t delta) noexcept;

        // Whether a parse can be undone by restore(): fast and dfast write
        // one slot a table for a position, a hash of its bytes, and nothing else
        SGCL_INLINE_HOT bool restorable() const noexcept {
            return _p.strategy == ZstdStrategy::fast || _p.strategy == ZstdStrategy::dfast;
        }

        // The tables as they are, copied into another matcher of the same
        // parameters (a dictionary loaded once, restored after each input)
        SGCL_API void copy_to(ZstdMatcher& other) const noexcept;

        // The tables put back as `saved` has them where a parse of the
        // bytes [from, to) may have written (restorable() only): the slots
        // of those positions' hashes, read from the same bytes, which must
        // not have changed since the parse
        SGCL_API void restore(const ZstdMatcher& saved, const uint8_t* from, const uint8_t* to) noexcept;

        // The positions of [o.at, to) into the tables, as a dictionary
        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        // The sequences of the block [src, src + n) and its literals into
        // out; matches reach back to o.at, and to the window; rep the
        // offsets as they stand before the block, moved on as the decoder will
        SGCL_API void parse(MatchOrigin o, const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& out) noexcept;

    private:
        // How the positions of a block reach back (parse): each one to the
        // history's first position, all of the history within the window
        // (history); each one the window back from itself, the history before
        // the block at least as long (window); or some of each (mixed). The
        // fast finders take it as a template's argument, so that a probe
        // tests a candidate with one comparison in the first two
        enum class Reach : uint8_t {
            history,
            window,
            mixed
        };

        // A candidate is one when it lies in [low, here) and within the
        // window from here
        SGCL_INLINE_HOT bool _valid(uint32_t candidate, uint32_t here) const noexcept {
            return uint32_t(here - 1 - candidate) < std::min(uint32_t(here - _origin.index), _reach);
        }

        // fast (zstd_match.cpp): one table of the last position under each
        // hash of min_match bytes. A position is probed before the one
        // before it is compared. Behind literals the last offset is tried
        // first, then the table's candidate, a match when its min_match
        // bytes agree; right after a match (no literals) the candidate is
        // taken only when longer by more than a byte than the last offset
        // one byte on. A match takes the bytes before it that agree, puts
        // two of its positions into the table (two bytes from each end) and
        // is followed by the second offset while that one matches. A miss
        // steps on by a stride that starts at 1, at the negative level -a at
        // 1 + (a - 1) / 2, and grows by one every 2^FastSkipLog probes since
        // the last match
        static constexpr unsigned FastSkipLog = 6;

        SGCL_API void _fast(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept;

        template<unsigned Mls, Reach R>
        void _fast_scan(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept;

        // dfast (zstd_match.cpp): a table of eight-byte hashes (hash_log)
        // and one of min_match bytes (chain_log), both probed at a position
        // before the one before it is compared. Behind literals the last
        // offset first; then the eight bytes found through the first table;
        // then the second table's min_match bytes, unless the first finds a
        // longer match a byte on; right after a match (no literals) a
        // table's match is taken only when longer by more than a byte than
        // the last offset one byte on. A match takes the bytes before it
        // that agree, puts five of its positions into the tables (two bytes
        // from each end into both, the last but one and those at a third
        // and two thirds of it into the first) and is followed by the
        // second offset while that one matches. A miss steps on by a stride
        // that grows by one every 2^DfastSkipLog probes since the last match
        static constexpr unsigned DfastSkipLog = 7;

        SGCL_API void _dfast(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept;

        template<unsigned Mls, Reach R>
        void _dfast_scan(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept;

        // ---- chains and trees ----

        // A match a search found: a repeat is one of the three offsets the
        // decoder keeps, which a sequence names with no offset's bits
        struct Found {
            size_t length = 0;
            uint32_t offset = 0;
            bool repeat = false;
        };

        // ---- rows ----
        // greedy, lazy, lazy2 (zstd_match.cpp): the table is cut into rows of
        // 2^row_log entries, each a position and its tag. A position goes
        // into the row its hash of min_match bytes names, its tag the hash's
        // next eight bits. A row is a ring: the count of the entries it took,
        // modulo its size, names the slot of the next one, so the newest
        // lies just below it. A search marks the slots whose tag is the
        // position's (zstd_tag_mask) and tries them newest first.
        SGCL_INLINE_HOT uint32_t _row_hash(const uint8_t* p) const noexcept {
            return uint32_t(((zstd_read64(p) & _row_key) * _row_mul) >> _row_shift);
        }

        // Positions go in up to the one searched (zstd_match.cpp, with the
        // hash's look-ahead and what goes in behind a long match)
        void _row_insert_to(uint32_t target) noexcept;

        void _row_insert(uint32_t from, uint32_t to) noexcept;

        // The longest match at ip from its row, 2^search_log tries at most
        SGCL_API Found _row_search(const uint8_t* ip, const uint8_t* iend) noexcept;

        // The longest match at ip through the binary tree, 2^search_log
        // nodes deep (ip goes into the tree)
        SGCL_API Found _tree_search(const uint8_t* ip, const uint8_t* iend) noexcept;

        // greedy, lazy, lazy2 and btlazy2 (zstd_match.cpp, with the weights)
        static int _worth(const Found& f) noexcept;

        SGCL_API Found _best(const uint8_t* ip, const uint8_t* iend, const uint8_t* anchor, const uint32_t (&rep)[3]) noexcept;

        SGCL_API void _lazy(const uint8_t* src, size_t n, uint32_t (&rep)[3], ZstdSink& sink) noexcept;

        ZstdParams _p {};
        std::unique_ptr<ZstdOptimal> _opt;
        std::unique_ptr<ZstdTree> _bt;
        std::unique_ptr<uint32_t[]> _hash;
        size_t _hash_size = 0;
        std::unique_ptr<uint32_t[]> _chain;
        size_t _chain_size = 0;
        std::unique_ptr<uint32_t[]> _row_pos;
        std::unique_ptr<uint8_t[]> _row_tag;
        std::unique_ptr<uint8_t[]> _row_head;
        size_t _rows_size = 0;
        unsigned _row_log = 0;
        uint64_t _row_key = 0;     // the min_match bytes of a word
        uint64_t _row_mul = 0;
        unsigned _row_shift = 56;  // 64 less the bits of a row's index and tag
        unsigned _row_attempts = 0;
        uint32_t _ahead_end = 0;   // positions before it may be hashed (8 bytes read)
        uint32_t _hc[16];
        uint32_t _hc_begin = 0;
        uint32_t _hc_end = 0;
        MatchOrigin _origin;   // the history's first byte and position
        uint32_t _reach = 0;   // the farthest a match goes back from its position: the window less one
        Reach _mode = Reach::history;   // the block's (parse)
        uint32_t _next = 0;
    };
}

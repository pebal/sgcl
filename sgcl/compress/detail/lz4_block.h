//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/compress/detail/lz_hash.h>
#include <sgcl/compress/detail/match_count.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

// The LZ4 block format (LZ4 Block Format Description 1.6): a block is a run
// of sequences, each a token byte (the high four bits a count of literals,
// the low four a match length less four, 15 in either meaning more bytes
// follow, each added until one is not 255), the literals, a two-byte
// little-endian offset back into what was decoded (1..65535) and the match
// length's further bytes. The last sequence has literals only. A
// compressor keeps the last five bytes literals and starts no match in the
// last twelve, so that a decoder may copy in wide steps.
//
// The decoder copies literals and matches 16 or 32 bytes at a time, and
// an overlapping match (an offset under 16) by a pattern: it writes up to
// Lz4OutSlack bytes past the end of the room it was given, which the
// caller provides, and it reads no byte of the input past its end.
//
// Four compressors, by level:
//   - fast (1, and a negative level -N: acceleration N): one hash table of
//     4096 positions, keyed by five bytes, probed once a position; after
//     misses it steps over more and more bytes (acceleration raises the
//     step), and a match is extended backwards over the literals before it;
//   - two tables (2): the last position under a hash of eight bytes and
//     of four, both probed at every position;
//   - hash chains (3..9): a table of 32768 heads and a chain of 65536
//     links (one a position of the window), walked up to 2^(level-1)
//     candidates; near the end of each match a match that reaches farther
//     is looked for, allowed to begin inside it, and two ahead decide
//     which to keep and where to cut (_ahead);
//   - the optimal parser (10..12): the price in bytes of every way to reach
//     each position of a stretch of up to 4096, from the literals and every
//     match the chains give, and the cheapest path taken back.
//
// Positions are kept as 32-bit indexes from a base the caller chooses, so a
// window that moves only moves its base; before the indexes reach 2^31 the
// tables are shifted down.
namespace sgcl::inline v1::compress::detail {
    inline constexpr size_t Lz4MinMatch = 4;
    inline constexpr size_t Lz4LastLiterals = 5;
    inline constexpr size_t Lz4MatchFindLimit = 12;   // no match starts in the last 12 bytes
    inline constexpr size_t Lz4MaxDistance = 65535;
    inline constexpr size_t Lz4OutSlack = 32;          // what the decoder may write past the room it was given
    inline constexpr size_t Lz4Window = 65536;

    // The largest a block of n bytes compresses to: every byte a literal,
    // a length byte every 255, the token
    SGCL_INLINE_HOT constexpr size_t lz4_bound(size_t n) noexcept {
        return n + n / 255 + 16;
    }

    SGCL_INLINE_HOT uint32_t lz4_read32(const uint8_t* p) noexcept {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }

    SGCL_INLINE_HOT uint64_t lz4_read64(const uint8_t* p) noexcept {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }

    SGCL_INLINE_HOT void lz4_copy8(uint8_t* d, const uint8_t* s) noexcept {
        std::memcpy(d, s, 8);
    }

    SGCL_INLINE_HOT void lz4_copy16(uint8_t* d, const uint8_t* s) noexcept {
        std::memcpy(d, s, 16);
    }

    // How many bytes from p equal those from m, up to limit (p's end): the
    // module's match counter (match_count.h, eight bytes a word)
    SGCL_INLINE_HOT size_t lz4_count(const uint8_t* p, const uint8_t* m, const uint8_t* limit) noexcept {
        return p < limit ? match_count(p, m, 0, size_t(limit - p)) : 0;
    }

    // How many bytes before p equal those before m, up to `most`: eight at
    // a time from the end, the first difference found by counting the
    // leading zero bits of the XOR (the last byte the most significant)
    SGCL_INLINE_HOT size_t lz4_count_back(const uint8_t* p, const uint8_t* m, size_t most) noexcept {
        size_t n = 0;
        while (n + 8 <= most) {
            const uint64_t x = lz4_read64(p - n - 8) ^ lz4_read64(m - n - 8);
            if (x) {
                if constexpr (std::endian::native == std::endian::little) {
                    return n + size_t(std::countl_zero(x) >> 3);
                } else {
                    return n + size_t(std::countr_zero(x) >> 3);
                }
            }
            n += 8;
        }
        while (n < most && p[-1 - ptrdiff_t(n)] == m[-1 - ptrdiff_t(n)]) {
            ++n;
        }
        return n;
    }

    // What a block's decoding ended in
    enum class Lz4Decoded : uint8_t {
        ok,
        truncated,   // the input ends inside a sequence
        overflow,    // more output than the room
        offset,      // an offset before the history
        zero         // an offset of 0, which the format forbids
    };

    SGCL_INLINE_HOT const char* lz4_why(Lz4Decoded d) noexcept {
        switch (d) {
            case Lz4Decoded::offset: return "lz4: a match before the start of the data";
            case Lz4Decoded::zero: return "lz4: a match of offset 0";
            case Lz4Decoded::overflow: return "lz4: a block decodes past the frame's block size";
            case Lz4Decoded::truncated: return "lz4: a block ends inside a sequence";
            case Lz4Decoded::ok: break;
        }
        return "lz4: corrupt data";
    }

    struct Lz4DecodeResult {
        Lz4Decoded status;
        size_t written;   // the bytes made (on success; at a full room, before the sequence that did not fit)
        size_t at;        // the byte of the input where it failed
        // At a full room: the input byte where the sequence that did not
        // fit starts (its token), from where a larger room resumes, and
        // the room it needs past `written` at least; SIZE_MAX for an
        // overflow no room cures (a length that wrapped)
        size_t resume = SIZE_MAX;
        size_t need = 0;
    };

    // The bytes that extend a length past its token's nibble of 15: 255
    // each, the last below 255 (the LZ4 block format)
    SGCL_INLINE_HOT size_t lz4_length_bytes(size_t length) noexcept {
        return length >= 15 ? (length - 15) / 255 + 1 : 0;
    }

    // A match of ml bytes `offset` back (offset 1 or more, the source all
    // made) copied to op, which has room for ml and 32 bytes past them: 32
    // bytes a step from far back, 16 from 16 back, 8 from 8 back; nearer,
    // the pattern of 1, 2 or 4 bytes is stored a word at a time, and of 3,
    // 5, 6 or 7 its first eight bytes are made one by one and the rest
    // copied 8 at a time from the nearest multiple of the offset eight or
    // more back, which holds the same bytes. Returns op + ml
    SGCL_INLINE_HOT uint8_t* lz4_copy_match(uint8_t* op, size_t offset, size_t ml) noexcept {
        const uint8_t* m = op - offset;
        uint8_t* const e = op + ml;
        if (offset >= 32) {
            do {
                lz4_copy16(op, m);
                lz4_copy16(op + 16, m + 16);
                op += 32;
                m += 32;
            } while (op < e);
            return e;
        }
        if (offset >= 16) {
            do {
                lz4_copy16(op, m);
                op += 16;
                m += 16;
            } while (op < e);
            return e;
        }
        if (offset < 8) {
            if ((offset & (offset - 1)) == 0) {
                uint64_t v;
                if (offset == 1) {
                    v = 0x0101010101010101ull * m[0];
                } else if (offset == 2) {
                    uint16_t h;
                    std::memcpy(&h, m, 2);
                    v = 0x0001000100010001ull * h;
                } else {
                    uint32_t w;
                    std::memcpy(&w, m, 4);
                    v = 0x0000000100000001ull * w;
                }
                do {
                    std::memcpy(op, &v, 8);
                    op += 8;
                } while (op < e);
                return e;
            }
            for (int i = 0; i < 8; ++i) {
                op[i] = m[i];
            }
            static constexpr uint8_t step[8] = {0, 8, 8, 9, 8, 10, 12, 14};
            op += 8;
            m = op - step[offset];
        }
        while (op < e) {
            lz4_copy8(op, m);
            op += 8;
            m += 8;
        }
        return e;
    }

    // Decodes the block [src, src + n) into [dst, dst_end); matches may
    // reach back to `low` (the history before dst: the dictionary, the
    // blocks before a linked one; dst itself for none). Up to Lz4OutSlack
    // bytes past dst_end are written over. A sequence past dst_end is an
    // overflow that says where the sequence starts (resume, need): the
    // caller may grow the room, keep the `written` bytes and decode again
    // from there with dst at them, `low` where it was (DESIGN 560); its
    // place is found from the lengths only when it happens.
    //
    // Two loops. The fast one runs while the input has 17 bytes past a
    // token and the room 64 bytes past the output: there a run of up to 14
    // literals goes as 16 bytes and a match of up to 18 bytes from 8 or
    // more back as 18 (8, 8 and 2), each with one test, and nothing else
    // about the ends is asked; a long run or match is checked as it comes.
    // Near either end the careful loop takes over, in the middle of a
    // sequence where need be, with every length and end checked.
    SGCL_API Lz4DecodeResult lz4_decode_block(const uint8_t* src, size_t n, uint8_t* dst, uint8_t* dst_end, const uint8_t* low) noexcept;

    // The writing side: a sequence's token, lengths, literals and offset
    SGCL_INLINE_HOT uint8_t* lz4_put_length(uint8_t* op, size_t n) noexcept {
        while (n >= 255) {
            *op++ = 255;
            n -= 255;
        }
        *op++ = uint8_t(n);
        return op;
    }

    // One sequence: the literals [anchor, ip) and a match of ml bytes
    // `offset` back (ml 0: the last sequence, literals only)
    SGCL_INLINE_HOT uint8_t* lz4_put_sequence(uint8_t* op, const uint8_t* anchor, const uint8_t* ip, size_t offset, size_t ml) noexcept {
        const size_t ll = size_t(ip - anchor);
        uint8_t* token = op++;
        unsigned t = ll >= 15 ? 15u << 4 : unsigned(ll) << 4;
        if (ll >= 15) {
            op = lz4_put_length(op, ll - 15);
        }
        if (ml) {
            // a sequence with a match leaves at least 12 bytes of the input
            // after its literals and writes more than 8 bytes after them:
            // the literals go 8 at a time, the last step over the end
            uint8_t* d = op;
            const uint8_t* s = anchor;
            uint8_t* const e = op + ll;
            while (d < e) {
                lz4_copy8(d, s);
                d += 8;
                s += 8;
            }
            op = e;
        } else {
            sgcl::detail::copy_bytes(op, anchor, ll);
            op += ll;
        }
        if (ml) {
            op[0] = uint8_t(offset);
            op[1] = uint8_t(offset >> 8);
            op += 2;
            const size_t extra = ml - Lz4MinMatch;
            if (extra >= 15) {
                t |= 15;
                op = lz4_put_length(op, extra - 15);
            } else {
                t |= unsigned(extra);
            }
        }
        *token = uint8_t(t);
        return op;
    }

    // The fast compressor's table: 2^Lz4FastBits entries
    inline constexpr unsigned Lz4FastBits = 12;

    // The fast compressor's hash of the five bytes at p: lz_hash.h's of five
    // bytes, the bytes read as a little-endian word (DESIGN 1232)
    SGCL_INLINE_HOT uint32_t lz4_hash5(const uint8_t* p) noexcept {
        uint64_t v = lz4_read64(p);
        if constexpr (std::endian::native == std::endian::big) {
            v = __builtin_bswap64(v);
        }
        return lz_hash(v, 5, Lz4FastBits);
    }

    // The fast compressor. Its table holds indexes from `base`; one index
    // below `low` (the start of the history) is never followed
    class Lz4Fast {
    public:
        static constexpr unsigned TableBits = Lz4FastBits;

        Lz4Fast() noexcept {
            reset();
        }

        SGCL_API void reset() noexcept;

        // Every index lowered by `delta` (0 when below): the window's base
        // moved forward by delta
        SGCL_API void shift(uint32_t delta) noexcept;

        // The positions of [o.at, to) (a dictionary) into the table
        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        // Compresses [src, src + n): the history from o.at on, its first
        // position o.index; returns the end of what was written at dst,
        // which has lz4_bound(n) bytes
        SGCL_API uint8_t* compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int acceleration) noexcept;

    private:
        uint32_t _table[size_t(1) << TableBits];
    };

    // The middle level (2): no chains, two tables of up to 2^17 entries,
    // the last position under a hash of eight bytes and of four, both asked
    // at every position, the longer match taken and extended backwards; of
    // a match every fifth position and the one two before its end go into
    // the tables. Between 1 and the chains: more found than by one probe,
    // much less walked than a chain. The tables are sized to the positions
    // a call can reach (its bytes and the history within a match's
    // distance): twice as many entries, 2^12 at least, so that a writer of
    // a few KB holds 64 KB of them, not the 1 MiB of 64 KB of data
    // (quality-1 Q4b); grown, the history's positions are put in again
    class Lz4Mid {
    public:
        static constexpr unsigned TableBits = 17;   // the most
        static constexpr unsigned MinBits = 12;

        Lz4Mid() noexcept = default;

        SGCL_API void reset() noexcept;

        SGCL_API void shift(uint32_t delta) noexcept;

        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        SGCL_API void copy_from(const Lz4Mid& o) noexcept;

        SGCL_API uint8_t* compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst) noexcept;

        // The entries of each table (0 before the first call)
        SGCL_INLINE_HOT size_t entries() const noexcept {
            return _bits ? size_t(1) << _bits : 0;
        }

        // The plain memory the tables hold
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return 2 * entries() * sizeof(uint32_t);
        }

    private:
        SGCL_INLINE_HOT uint32_t _hash8(const uint8_t* p) const noexcept {
            return lz_hash(lz4_read64(p), 8, _bits);
        }

        SGCL_INLINE_HOT uint32_t _hash4(const uint8_t* p) const noexcept {
            return lz_hash(lz4_read32(p), 4, _bits);
        }

        SGCL_INLINE_HOT void _put(MatchOrigin o, const uint8_t* p) noexcept {
            const uint32_t i = o.of(p);
            _long[_hash8(p)] = i;
            _short[_hash4(p)] = i;
        }

        // Tables for `span` positions: made, or grown with the positions of
        // [from, to) put in again
        SGCL_API void _fit(size_t span, MatchOrigin o, const uint8_t* from, const uint8_t* to) noexcept;

        std::unique_ptr<uint32_t[]> _long;
        std::unique_ptr<uint32_t[]> _short;
        unsigned _bits = 0;
    };

    // The hash of four bytes for the chains
    SGCL_INLINE_HOT uint32_t lz4_hash4(const uint8_t* p) noexcept {
        return (lz4_read32(p) * 2654435761u) >> (32 - 15);
    }

    // The hash-chain compressors (3..9) and the optimal parser (10..12)
    class Lz4Hc {
    public:
        static constexpr unsigned HashBits = 15;
        static constexpr size_t OptNum = 4096;   // the optimal parser's stretch
        // A head with no position: indexes stay below 2^31 (Lz4Engine::room),
        // so an index less Empty wraps to 2^31 or more, past any link and any
        // window
        static constexpr uint32_t Empty = uint32_t(1) << 31;

        SGCL_API Lz4Hc() noexcept;

        // The plain memory the chains and the optimal parser's stretch hold
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return (size_t(1) << HashBits) * sizeof(uint32_t) + Lz4Window * sizeof(uint16_t)
                   + (_nodes ? (OptNum + 1) * (sizeof(Node) + sizeof(Step)) : 0);
        }

        SGCL_API void reset() noexcept;

        // The positions of [o.at, to) (a dictionary) into the chains
        SGCL_API void load(MatchOrigin o, const uint8_t* to) noexcept;

        SGCL_API void copy_from(const Lz4Hc& o) noexcept;

        SGCL_API void shift(uint32_t delta) noexcept;

        // Compresses [src, src + n) at the level (2..12), the history from
        // o.at on; dst has lz4_bound(n) bytes
        SGCL_API uint8_t* compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int level) noexcept;

        // The work the counted compress (Lz4HcCounted, the tests' own, in
        // the library's private src/compress/detail/lz4_block_hc.h) has
        // counted since construction: every candidate taken from a chain,
        // a step for every eight bytes compared, every byte walked over a
        // run or a match for a link, every length priced by the optimal
        // parser. compress itself counts nothing
        SGCL_INLINE_HOT uint64_t work() const noexcept {
            return _work;
        }

    private:
        // the searches' bodies and the counted compress of the tests
        // (src/compress/detail/lz4_block_hc.h: the library holds no counted copy)
        friend struct Lz4HcCounted;

        struct Match {
            uint32_t length = 0;
            uint32_t offset = 0;
        };

        // Every position before p into the chains: each links to the last
        // position of its hash, as far back as 65534 (a farther one, or one
        // before the window, the end of the chain: the walk's floor stops it).
        // An empty head is Empty, past every index: the first position of a
        // hash links by 0xFFFF, the end, and a walk from an empty head stops
        // at once. (An empty head of 0 made the position at index 0 link to
        // itself by 0, and every search reaching it stayed there for its
        // whole budget: 16384 steps a search at level 12, 70 s on 61 KB
        // under ASan; fuzz 2026-10-16.)
        SGCL_INLINE_HOT void _insert(const uint8_t* p) noexcept {
            const uint32_t target = _origin.of(p);
            uint32_t* const head = _head.get();
            uint16_t* const chain = _chain.get();
            for (uint32_t idx = _next; idx < target; ++idx) {
                const uint32_t h = lz4_hash4(_origin.ptr(idx));
                chain[idx & 0xFFFF] = uint16_t(std::min<uint32_t>(idx - head[h], 0xFFFF));
                head[h] = idx;
            }
            if (target > _next) {
                _next = target;
            }
        }

        // The longest match for ip within [ip, limit), better than `best`.
        // Deep (the optimal parser's levels): once a match of eight bytes is
        // found, the walk goes on along the chain of the four bytes of that
        // match whose link reaches farthest back: a longer match holds
        // those four bytes too, at the same distance from its start, so
        // only the positions of that chain can be one, and the walk skips
        // the rest; where those four bytes occur nowhere before, nothing
        // longer can be found and the walk stops
        template<bool Deep, bool Counted>
        Match _longest(const uint8_t* ip, const uint8_t* limit, unsigned attempts, Match best) noexcept {
            _insert(ip);
            const uint32_t here = _origin.of(ip);
            const uint32_t low = _origin.index;
            const uint32_t floor = here > Lz4MaxDistance + low ? here - uint32_t(Lz4MaxDistance) : low;
            const size_t room = size_t(limit - ip);
            if (best.length >= room) {   // nothing longer fits
                return best;
            }
            [[maybe_unused]] uint64_t work = 0;   // counted only for Lz4HcCounted
            const uint32_t first = lz4_read32(ip);
            const uint32_t span = here - floor;        // a candidate c is one when here - c is 1..span
            uint32_t pivot = 0;                        // the bytes of the match the walk follows, from its start
            uint32_t cursor = _head[lz4_hash4(ip)];    // a candidate's start plus pivot
            // a run of one byte at ip (spaces, zeros): its length, 0 for none
            const bool run = (first & 0xFFFF) == (first >> 16) && (first & 0xFF) == ((first >> 8) & 0xFF);
            size_t run_length = 0;
            if (run) {
                run_length = Lz4MinMatch;
                while (run_length < room && ip[run_length] == ip[0]) {
                    ++run_length;
                }
                if constexpr (Counted) {
                    work += run_length;
                }
            }
            while (attempts--) {
                // one test for a candidate before the floor, at or past here,
                // or wrapped below 0 by a link that reaches past the window
                const uint32_t candidate = cursor - pivot;
                if (uint32_t(here - 1 - candidate) >= span) {
                    break;
                }
                const uint8_t* m = _origin.ptr(candidate);
                if constexpr (Counted) {
                    ++work;
                }
                if (m[best.length] == ip[best.length] && lz4_read32(m) == first) {
                    const size_t len = Lz4MinMatch + lz4_count(ip + Lz4MinMatch, m + Lz4MinMatch, limit);
                    if constexpr (Counted) {
                        work += len >> 3;
                    }
                    if (len > best.length) {
                        best = {uint32_t(len), here - candidate};
                        if (len == room) {
                            break;
                        }
                        if constexpr (Deep) {
                            if (len >= 8) {
                                uint32_t farthest = 0;
                                uint32_t at = 0;
                                for (uint32_t k = 0; k + Lz4MinMatch <= len; ++k) {
                                    const uint16_t d = _chain[(candidate + k) & 0xFFFF];
                                    if (d == 0xFFFF) {
                                        if constexpr (Counted) {
                                            _work += work + k;
                                        }
                                        return best;
                                    }
                                    if (d > farthest) {
                                        farthest = d;
                                        at = k;
                                    }
                                }
                                if constexpr (Counted) {
                                    work += len;
                                }
                                pivot = at;
                                cursor = candidate + at;
                            }
                        }
                    }
                }
                uint16_t delta = _chain[cursor & 0xFFFF];
                if (delta == 1 && run && pivot == 0) {
                    // the chain walks back through a run of the same byte a
                    // position at a time: the run's positions differ only in
                    // how much of it is left, and the one that leaves exactly
                    // ip's run may go on past it; that one is tried, and the
                    // walk goes on from the run's start
                    const uint8_t b = ip[0];
                    uint32_t start = candidate;
                    while (start > floor && *_origin.ptr(start - 1) == b) {
                        --start;
                    }
                    uint32_t end = candidate;
                    while (end < here && *_origin.ptr(end) == b) {
                        ++end;
                    }
                    if constexpr (Counted) {
                        work += end - start;
                    }
                    if (end - start >= run_length && end - uint32_t(run_length) < candidate) {
                        const uint32_t t = end - uint32_t(run_length);
                        const uint8_t* tm = _origin.ptr(t);
                        const size_t len = Lz4MinMatch + lz4_count(ip + Lz4MinMatch, tm + Lz4MinMatch, limit);
                        if (len > best.length) {
                            best = {uint32_t(len), here - t};
                            if (len == room) {
                                break;
                            }
                        }
                    }
                    cursor = start;
                    delta = _chain[cursor & 0xFFFF];
                }
                cursor -= delta;   // a link of 0xFFFF reaches past the floor: the test above ends the walk
            }
            if constexpr (Counted) {
                _work += work;
            }
            return best;
        }

        struct Wide {
            const uint8_t* start = nullptr;
            uint32_t length = 0;
            uint32_t offset = 0;
        };

        // The match through q that is longest counted from as far back as
        // it agrees, but not before `lower`: a match found near the end of
        // the one before may start inside it and reach farther. Only one
        // longer than `longer` is returned (offset 0: none)
        template<bool Counted>
        Wide _wider(const uint8_t* q, const uint8_t* lower, const uint8_t* limit, unsigned attempts, uint32_t longer) noexcept;

        // The parse of the hash-chain levels, two matches ahead. The match
        // found here (A) is not written at once: near its end a match that
        // reaches farther is looked for (B, which may begin inside A, as far
        // back as its bytes agree), and near B's end another (C). Then:
        //   - B begins less than three bytes after A: A is not worth a
        //     sequence of its own and B takes its place;
        //   - B begins within 18 bytes of A: A keeps up to 18 bytes (a
        //     length the token holds by itself) and B begins where A ends,
        //     as long as B keeps four bytes and its end;
        //   - C begins less than three bytes after A's end: B is left out
        //     when C begins at or past A's end (A is written, C goes on as
        //     the new A, B kept as a fallback should C's own search undo
        //     it); otherwise C replaces B;
        //   - else A is written, cut where B begins, and B and C move up.
        // With no B, A is written whole; with no C, A (cut) and B are.
        template<bool Counted>
        uint8_t* _ahead(const uint8_t* src, size_t n, uint8_t* dst, unsigned attempts) noexcept;

        // The price in bytes of a run of n literals (their length bytes
        // and themselves) and of a match of ml bytes (the token, the
        // offset, the length bytes)
        SGCL_INLINE_HOT static uint32_t _literals_price(size_t n) noexcept {
            return uint32_t(n + (n >= 15 ? 1 + (n - 15) / 255 : 0));
        }

        SGCL_INLINE_HOT static uint32_t _match_price(size_t ml) noexcept {
            const size_t extra = ml - Lz4MinMatch;
            return uint32_t(1 + 2 + (extra >= 15 ? 1 + (extra - 15) / 255 : 0));
        }

        struct Node {
            uint32_t price;
            uint32_t length;     // of the match that ends here (0: a literal)
            uint32_t offset;
            uint32_t literals;   // the literals before this position since the last match
        };

        struct Step {
            uint32_t end;        // where the match ends, from the stretch's start
            uint32_t length;
            uint32_t offset;
        };

        // The optimal parser: stretches of up to OptNum positions, each the
        // cheapest path through its literals and matches. A match of
        // `sufficient` bytes or more, or one that reaches past the
        // stretch, ends it and is taken as it is.
        template<bool Counted>
        uint8_t* _optimal(const uint8_t* src, size_t n, uint8_t* dst, unsigned attempts, size_t sufficient, bool full) noexcept;

        // compress and Lz4HcCounted::compress (bodies in src/compress/detail/lz4_block_hc.h)
        template<bool Counted>
        uint8_t* _compress(MatchOrigin o, const uint8_t* src, size_t n, uint8_t* dst, int level) noexcept;

        MatchOrigin _origin;  // the history's first byte and position
        uint32_t _next = 0;   // the first index not yet in the chains
        std::unique_ptr<uint32_t[]> _head;
        std::unique_ptr<uint16_t[]> _chain;
        std::unique_ptr<Node[]> _nodes;
        std::unique_ptr<Step[]> _steps;
        uint64_t _work = 0;
    };
}

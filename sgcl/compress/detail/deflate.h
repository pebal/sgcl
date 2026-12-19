//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The encoder of DEFLATE (RFC 1951): LZ77 over a window of 32 KB. Levels
    // 1 to 6 (6 the default) look a position up in tables of the latest
    // position under a hash of four bytes (and of seven from level 3), no
    // chains, with one step of lazy matching from level 4: the kind of
    // encoder Go's levels 1 to 6 are. Levels 7 to 9 search chains of
    // positions under a hash of three bytes, written from RFC 1951 §4 and
    // tuned by measurement (ChainSearch): the newest position first, a chain
    // cut short at a count of positions, a match weighed against the next
    // position's before it is taken.
    // The positions in the tables are absolute, so a move of the window
    // copies its last 32 KB and touches no table. The symbols of a block are
    // gathered with their frequencies, and the block written with the
    // shortest of its three forms — its own Huffman codes, the fixed codes,
    // or stored. Level 0 frames the input as stored blocks, a whole block
    // straight from the input. Plain memory: the window, the tables and the
    // symbols are std::vectors of the encoder.

    // The two ways the encoder puts bytes into its output: a std::vector
    // here, the stream's managed output beside its own type (stream.h)
    SGCL_INLINE_HOT void append_bytes(std::vector<uint8_t>& out, const uint8_t* p, size_t n) noexcept {
        out.insert(out.end(), p, p + n);
    }

    SGCL_INLINE_HOT void append_byte(std::vector<uint8_t>& out, uint8_t b) noexcept {
        out.push_back(b);
    }

    // Room for n more bytes written in place, where they begin; then the
    // output ended where the writing stopped
    SGCL_INLINE_HOT uint8_t* append_room(std::vector<uint8_t>& out, size_t n) noexcept {
        const size_t at = out.size();
        out.resize(at + n);
        return out.data() + at;
    }

    SGCL_INLINE_HOT void append_end(std::vector<uint8_t>& out, const uint8_t* end) noexcept {
        out.resize(size_t(end - out.data()));
    }

    // Appends bits least significant first, as the format packs them
    template<class Out>
    class BitWriter {
    public:
        SGCL_INLINE_HOT explicit BitWriter(Out& out) noexcept
        : _out(out) {
        }

        void put(uint32_t value, uint32_t count) noexcept {
            _bits |= uint64_t(value) << _count;
            _count += count;
            if (_count >= 32) {
                uint8_t b[4] = {uint8_t(_bits), uint8_t(_bits >> 8), uint8_t(_bits >> 16), uint8_t(_bits >> 24)};
                append_bytes(_out, b, 4);
                _bits >>= 32;
                _count -= 32;
            }
        }

        // To the byte boundary with zero bits
        void align() noexcept {
            while (_count > 0) {
                append_byte(_out, uint8_t(_bits));
                _bits >>= 8;
                _count = _count > 8 ? _count - 8 : 0;
            }
            _bits = 0;
        }

        SGCL_INLINE_HOT Out& out() noexcept {
            return _out;
        }

        SGCL_INLINE_HOT uint32_t pending_bits() const noexcept {
            return _count;
        }

        SGCL_INLINE_HOT uint64_t pending_value() const noexcept {
            return _bits;
        }

        SGCL_INLINE_HOT void restore(uint64_t bits, uint32_t count) noexcept {
            _bits = bits;
            _count = count;
        }

    private:
        Out& _out;
        uint64_t _bits = 0;
        uint32_t _count = 0;
    };

    // A block's code of one alphabet: the length of each symbol's code (0:
    // none), its canonical code bit-reversed for writing, and the symbols
    // that have one in symbol order (used, used_n of them), so that what
    // follows walks those alone and not the whole alphabet: a block a sync
    // flush has some ten literals of the 286
    struct HuffmanTable {
        uint8_t lengths[288];
        uint16_t codes[288];
        uint16_t used[288];
        unsigned used_n;
    };

    // The table of these frequencies, codes of at most max_bits: a Huffman
    // code (the two least frequent merged, again and again), its lengths
    // clamped to max_bits and the Kraft sum brought back to one by
    // lengthening the shortest codes that can take it; symbols of
    // frequency 0 get no code. At least two codes are made, so that every
    // code the encoder writes is complete (a table of no symbol, the
    // distances of a block without a match, gets symbols 0 and 1).
    SGCL_API void huffman_table(const uint32_t* freq, unsigned count, unsigned max_bits, HuffmanTable& t) noexcept;

    // The fixed codes (RFC 1951 §3.2.6): the lengths and the codes of the
    // literal/length symbols and of the distances, and the extra bits of
    // each literal/length symbol (0 below 257)
    inline constexpr auto FixedLitLengths = [] {
        std::array<uint8_t, 288> t{};
        for (unsigned s = 0; s < 288; ++s) {
            t[s] = s < 144 ? 8 : s < 256 ? 9 : s < 280 ? 7 : 8;
        }
        return t;
    }();

    inline constexpr auto FixedLitCodes = [] {
        std::array<uint16_t, 288> t{};
        for (unsigned s = 0; s < 288; ++s) {
            // 0..143: 00110000 up, 144..255: 110010000 up, 256..279: 0000000 up, 280..287: 11000000 up
            const uint32_t c = s < 144 ? 0x30 + s : s < 256 ? 0x190 + (s - 144) : s < 280 ? s - 256 : 0xC0 + (s - 280);
            t[s] = uint16_t(reverse_bits(c, FixedLitLengths[s]));
        }
        return t;
    }();

    inline constexpr uint8_t FixedDistLengths[30] = {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5};

    inline constexpr auto FixedDistCodes = [] {
        std::array<uint16_t, 30> t{};
        for (unsigned s = 0; s < 30; ++s) {
            t[s] = uint16_t(reverse_bits(s, 5));
        }
        return t;
    }();

    inline constexpr auto LitLenExtra = [] {
        std::array<uint8_t, 286> t{};
        for (unsigned s = 257; s < 286; ++s) {
            t[s] = LengthExtra[s - 257];
        }
        return t;
    }();

    // The length code (0..28, symbol 257 + it) of each match length 3..258,
    // and the distance code of each distance 1..256, of the larger by their
    // top bits ((distance - 1) >> 7)
    inline constexpr auto LengthCodes = [] {
        std::array<uint8_t, 259> t{};
        for (unsigned c = 0; c < 29; ++c) {
            const unsigned hi = c == 28 ? 258 : LengthBase[c] + (1u << LengthExtra[c]) - 1;
            for (unsigned l = LengthBase[c]; l <= hi && l <= 258; ++l) {
                t[l] = uint8_t(c);
            }
        }
        t[258] = 28;
        return t;
    }();

    inline constexpr auto DistanceCodes = [] {
        struct T {
            uint8_t small[257];
            uint8_t large[256];
        } t{};
        for (unsigned c = 0; c < 30; ++c) {
            const unsigned lo = DistanceBase[c];
            const unsigned hi = lo + (1u << DistanceExtra[c]) - 1;
            for (unsigned d = lo; d <= hi; ++d) {
                if (d <= 256) {
                    t.small[d] = uint8_t(c);
                } else {
                    t.large[(d - 1) >> 7] = uint8_t(c);
                }
            }
        }
        return t;
    }();

    SGCL_INLINE_HOT uint32_t length_code(uint32_t length) noexcept {
        return LengthCodes[length];
    }

    SGCL_INLINE_HOT uint32_t distance_code(uint32_t distance) noexcept {
        return distance <= 256 ? DistanceCodes.small[distance] : DistanceCodes.large[(distance - 1) >> 7];
    }

    // How the chain levels (7 to 9) search, RFC 1951 §4: the chain of the
    // three bytes at a position walked from its newest position, cut short
    // after probes positions (or at the longest match the input allows); a
    // match shorter than defer_below is weighed against the next
    // position's (the deferred choice), whose search tries fewer positions
    // the longer the match in hand is (_defer_probes). The values of the
    // three levels are measured (DESIGN 1172).
    struct ChainSearch {
        uint16_t probes = 0;        // the positions a search tries at most
        uint16_t defer_below = 0;   // a match shorter is weighed against the next position's
    };

    // The tuning of a level. Levels 1 to 6 are the table encoder: one
    // table of the latest position under a hash of four bytes (hash_bits)
    // and from level 3 one under seven (long_bits), one or two candidates a
    // position and no chains, the positions inside a match inserted every
    // insert_step-th (0: none), a run of misses skipped faster at levels 1
    // and 2, one step of lazy matching from 4, two positions a bucket of the
    // long table at 6. Go 1.27's levels 1 to 6 are table encoders too: Go's
    // 6 is this 6, in speed and in size. Levels 7 to 9 are the chains
    // (chain), under a hash of three bytes, the shortest match (hash_bits
    // of heads, the previous position of each in a ring of 32 KB; 17 bits
    // of heads at levels 8 and 9 changed no size on the measured corpora,
    // and made compressed input 25 % faster than 16, its chains holding
    // half the collisions).
    struct LevelConfig {
        bool lazy;
        bool fast;
        uint8_t hash_bits;
        uint8_t long_bits;
        uint8_t insert_step;
        bool skip;
        uint8_t ways = 1;   // the positions a bucket of the long table keeps, newest first
        ChainSearch chain = {};
    };

    inline constexpr LevelConfig level_config(int level) noexcept {
        switch (level) {
            case 1: return {false, true, 14, 0, 4, true};
            case 2: return {false, true, 15, 0, 2, true};
            case 3: return {false, true, 15, 15, 2, false};
            case 4: return {true, true, 16, 15, 1, false};
            case 5: return {true, true, 16, 16, 1, false};
            case 7: return {true, false, 16, 0, 0, false, 1, {.probes = 192, .defer_below = 64}};
            case 8: return {true, false, 17, 0, 0, false, 1, {.probes = 1000, .defer_below = 258}};
            case 9: return {true, false, 17, 0, 0, false, 1, {.probes = 4000, .defer_below = 258}};
            default: return {true, true, 16, 16, 1, false, 2};   // 6, the default
        }
    }

    // How many bytes of b match a from byte start on, at most max_len:
    // sixteen at a step where NEON is, eight (XOR, trailing zeros) else
    SGCL_API uint32_t match_length(const uint8_t* a, const uint8_t* b, uint32_t start, uint32_t max_len) noexcept;

    class Deflater {
    public:
        static constexpr uint32_t WindowMask = WindowSize - 1;
        static constexpr uint32_t MinMatch = 3;
        // The bytes a step needs past the position it codes while more
        // input may come: a match of up to MaxMatch bytes from it, which
        // the window's end must not cut short (the hashes of the positions
        // inside it wait until their three bytes are in: _chain_search). A
        // position below _end - StepReach is coded only once those bytes are
        // there
        static constexpr uint32_t StepReach = MaxMatch - 1;
        // The same for the table encoder (levels 1 to 6) and Huffman only:
        // the reach they had before the chain levels were rewritten (DESIGN
        // 1172), kept so that their output does not move. A table level
        // drops a position inside a match whose 8 bytes are not yet in, so
        // a stop 5 bytes nearer the end changed its matches at each fill of
        // the window (lines of 255 spaces 3.5 % larger at 4 to 6)
        static constexpr uint32_t TableReach = MaxMatch + MinMatch + 1;
        static constexpr uint32_t InputSize = uint32_t(64) << 10;       // the input matched between two moves of the window
        static constexpr uint32_t BufferSize = WindowSize + InputSize;   // the history and the input
        static constexpr uint32_t Slack = 16;                            // read past the end by the loads of 8 and 16 bytes
        static constexpr uint32_t StoredMax = 65535;
        static constexpr uint32_t FirstWindow = 4096;                    // the window's first size (it grows with the data)
        static constexpr uint32_t MaxSymbols = 16384;
        SGCL_API static constinit uint32_t rebase_at;          // absolute positions brought back to 0 past this (lowered by a test)
        static constexpr int HuffmanOnly = -2;

        // level: 0 stores, 1..9, HuffmanOnly; the dictionary's last 32 KB
        // are the history the first matches may reach
        SGCL_INLINE_HOT explicit Deflater(int level, const uint8_t* dictionary = nullptr, size_t dictionary_size = 0) noexcept
        : Deflater(level, false, dictionary, dictionary_size) {
        }

        // filtered: data of small differences, as PNG's filtered rows (zlib's
        // Z_FILTERED): the chain levels (7 to 9) take a match of 9 bytes or
        // fewer only where its codes are priced shorter than its bytes' as
        // literals, whose codes such data makes short (_pays); the table
        // levels (1 to 6) as without it. input_size: the
        // data's size when the caller knows it (PNG's rows), so that the
        // window and the symbols' buffers are made once at what it needs;
        // UINT64_MAX: they grow with the data
        SGCL_API Deflater(int level, bool filtered, const uint8_t* dictionary = nullptr, size_t dictionary_size = 0, uint64_t input_size = UINT64_MAX) noexcept;

        // Back to the start with the same memory, and a dictionary again
        SGCL_INLINE_HOT void reset(const uint8_t* dictionary, size_t dictionary_size) noexcept {
            reset();
            _seed(dictionary, dictionary_size);
        }

        // Back to the start at another level, for a stream of input_size
        // bytes, compressed as by one made for it (the one-shot compress's
        // Deflater, kept by the thread: stream.h). The tables are not
        // cleared, as reset() does not clear them: every entry, in a table
        // this level uses or not, is at most the old _offset + _end, and the
        // positions now begin more than a window past it, out of reach of
        // every match. They are cleared, and the positions begin at 0, when
        // the stream could reach the rebase: the rebase moves the chains'
        // ring by an amount not a multiple of its size, which one made for
        // the stream would not have met there. The tables are sized for
        // input_size as a stream's are (_make_tables), only ever grown, their
        // new part zero; the window only grows (level 0 uses its first
        // StoredMax).
        SGCL_API void reset(int level, const uint8_t* dictionary, size_t dictionary_size, uint64_t input_size) noexcept;

        // The tables of a level from 1, made when the data's size is known
        // (the end came first, or a whole compress) or the window filled
        // (or a flush, for twice the data so far, grown with it:
        // _grow_tables): their hashes no wider than the data needs, so that
        // a short stream gets tables of its own size; then the dictionary's
        // positions in them.
        SGCL_API void _make_tables(uint64_t input_size) noexcept;

        // The level's tables, their hashes narrowed to input_size bytes
        // (UINT64_MAX: the level's), grown, never shrunk: a kept Deflater
        // uses the first entries of its larger tables, whatever they hold
        // being out of reach (reset()), and no table is cleared again for a
        // short stream
        SGCL_API void _size_tables(uint64_t input_size) noexcept;

        // The window's positions [lo, hi) put in the tables
        SGCL_API void _insert_history(uint32_t lo, uint32_t hi) noexcept;

        // A stream made its tables at a flush for less data than it now
        // has: made again for twice it, the window's history put in them
        // (at most 32 KB of positions; their old hashes no longer place
        // them)
        SGCL_API void _grow_tables() noexcept;

        // The dictionary's last 32 KB as the history, put in the tables
        // when they are made (_make_tables); the history is never looked at
        // by Huffman only
        SGCL_API void _seed(const uint8_t* dictionary, size_t dictionary_size) noexcept;

        // Back to the start: the same level, no history, nothing pending.
        // The tables are not cleared: the positions of the new stream begin
        // more than a window past the last of the old one, so every entry
        // the old stream left is out of reach of every new match (cleared
        // only when the positions come near the rebase)
        SGCL_INLINE_HOT void reset() noexcept {
            _reset(0);
        }

        // The stream's plaintext zeroed in place (RULES 3.17), for a holder
        // whose data is a secret (ssh's zlib@openssh.com): the window (the
        // history and the input), the symbols of the block in progress (the
        // literals among them), the bits not yet written; then reset(). The
        // tables hold positions only. Called before the Deflater is let go
        // of or reused for another stream: wipe() and set_wiping(true)
        // together leave no block of the stream's data unzeroed
        SGCL_API void wipe() noexcept;

        // The work of the chain levels' searches since the Deflater was
        // made, in probes: the positions tried and a run's bytes stepped
        // over (_chain_walk; the bound on a step's work: tests)
        SGCL_INLINE_HOT uint64_t chain_steps() const noexcept {
            return _chain_steps;
        }

        // From now on a growth of the window or the symbols zeroes the
        // block it leaves before letting it go (the growth's one zeroing,
        // nothing per byte); off by default, where the data is no secret
        SGCL_INLINE_HOT void set_wiping(bool on) noexcept {
            _wiping = on;
        }

        // reset(), the tables cleared also when the next stream's first
        // ahead bytes would bring its positions to the rebase; without
        // tables (level 0, Huffman only) the positions begin at 0, where
        // tables made for the next level start
        SGCL_API void _reset(uint64_t ahead) noexcept;

        // Compresses what the window holds of data and appends to out the
        // blocks it completes; the rest waits for more input, flush or finish
        template<class Out>
        void write(const uint8_t* data, size_t n, Out& out) noexcept {
            if (_level == 0) {
                _write_stored(data, n, out);
                return;
            }
            while (n) {
                if (_end == BufferSize) {
                    _slide();
                }
                size_t room = BufferSize - _end;
                size_t take = std::min(room, n);
                _room_for(_end + take);
                sgcl::detail::copy_bytes(_window.data() + _end, data, take);
                _end += uint32_t(take);
                _written += take;
                data += take;
                n -= take;
                if (_level >= 1) {
                    // gathered: coded when the window fills, at a flush or at
                    // the end, so that a stream codes as one compress of the
                    // same bytes does however it is written (the parse's
                    // skipping of a run of misses stops at a call's end);
                    // the tables wait for the same point
                    if (_end < BufferSize) {
                        continue;
                    }
                    if (!_tables) {
                        _make_tables(UINT64_MAX);
                    } else if (_written > _tables_for) {
                        _grow_tables();
                    }
                }
                _compress(false, out);
            }
        }

        // Everything written so far out, and the output on a byte
        // boundary: a sync flush (an empty stored block after the data)
        template<class Out>
        void flush(Out& out) noexcept {
            if (_level != 0) {
                if (_level >= 1) {
                    if (!_tables) {
                        _make_tables(std::max<uint64_t>(2 * _written, FirstTables));   // the stream goes on: grown with it
                    } else if (_written > _tables_for) {
                        _grow_tables();
                    }
                }
                _compress(true, out);
            }
            auto w = _writer(out);
            if (_level == 0) {
                if (_end) {
                    _stored(false, w, _window.data(), _end);
                    _end = 0;
                }
            } else {
                _flush_block(false, w);
            }
            // the empty stored block
            w.put(0, 3);
            w.align();
            const uint8_t marker[4] = {0, 0, 0xFF, 0xFF};
            append_bytes(w.out(), marker, 4);
            _save(w);
        }

        // The last block: everything out, the stream ended and aligned
        template<class Out>
        void finish(Out& out) noexcept {
            if (_level == 0) {
                auto w = _writer(out);
                _stored(true, w, _window.data(), _end);
                _end = 0;
                w.align();
                _save(w);
                return;
            }
            if (_level >= 1) {
                if (!_tables) {
                    _make_tables(0);   // the data is all in the window: its size is _end
                } else if (_written > _tables_for) {
                    _grow_tables();
                }
            }
            _compress(true, out);
            auto w = _writer(out);
            _flush_block(true, w);
            w.align();
            _save(w);
        }

    private:
        SGCL_INLINE_HOT static uint32_t _load32(const uint8_t* q) noexcept {
            uint32_t v;
            std::memcpy(&v, q, 4);
            return v;
        }

        SGCL_INLINE_HOT static uint64_t _load64(const uint8_t* q) noexcept {
            uint64_t v;
            std::memcpy(&v, q, 8);
            return v;
        }

        static constexpr uint32_t ShortHashFactor = 0x9E3779B1u;

        SGCL_INLINE_HOT uint32_t _hash4(uint32_t v) const noexcept {
            return (v * ShortHashFactor) >> (32 - _config.hash_bits);
        }

        // The multiplier of the hash of seven bytes: the fractional part of
        // the square root of 3 in 64 bits, odd (an odd factor maps the
        // seven bytes onto the product one to one; the hash is its top
        // bits). On the benchmark's inputs (text, source code, binary,
        // compressed, runs; 2 MB each) the sum of squared bucket loads at
        // 14 and 16 bits is within 0.4 % of a random function's
        static constexpr uint64_t LongHashFactor = 0xBB67AE8584CAA73Bull;

        SGCL_INLINE_HOT uint32_t _hash7(uint64_t v) const noexcept {
            return uint32_t(((v << 8) * LongHashFactor) >> (64 - _config.long_bits));
        }

        // position p under its hash (chains); the head and the ring keep
        // the absolute position + 1, 0 is none
        SGCL_INLINE_HOT uint32_t _insert(uint32_t p) noexcept {
            return _links().insert(p);
        }

        // The chains' tables taken into locals for a run of insertions: a
        // store into the heads or the ring, words like the Deflater's own,
        // would otherwise have every member read again after it
        struct ChainLinks {
            const uint8_t* window;
            uint32_t* head;
            uint32_t* ring;
            uint32_t offset;
            uint32_t mask;
            uint32_t shift;

            SGCL_INLINE_HOT uint32_t insert(uint32_t p) const noexcept {
                const uint32_t abs = offset + p;
                const uint32_t h = ((_load32(window + p) & 0xFFFFFF) * ShortHashFactor) >> shift;   // three bytes: the word's fourth is masked off
                const uint32_t prev = head[h];
                ring[abs & mask] = prev;
                head[h] = abs + 1;
                return prev;
            }
        };

        SGCL_INLINE_HOT ChainLinks _links() noexcept {
            return {_window.data(), _head.data(), _prev.data(), _offset, _prev_mask, uint32_t(32 - _config.hash_bits)};
        }

        // position p in the tables of the table encoder (8 bytes readable)
        SGCL_API void _insert_fast(uint32_t p) noexcept;

        // A match the chain search found: length 0 is none
        struct ChainMatch {
            uint32_t length;
            uint32_t distance;
        };

        // The chain levels' search at p (none when fewer than MinMatch
        // bytes are left): the positions before p not yet in the chains put
        // in, then p, whose chain (the newest position first) is walked when
        // its newest position is within the window (_chain_walk)
        SGCL_INLINE_HOT ChainMatch _chain_search(uint32_t p, uint32_t floor, uint32_t probes) noexcept {
            if (p + MinMatch > _end) {
                return {0, 0};   // the stream's last bytes: no three to hash
            }
            // the positions skipped inside matches (and those a flush left
            // without their third byte) join their chains first, in order
            const ChainLinks links = _links();
            for (uint32_t q = _chained; q < p; ++q) {
                (void)links.insert(q);
            }
            const uint32_t link = links.insert(p);
            // the next position's head, which the next step reads: a miss
            // there is most of a short step's time on data of few matches
            // (measured: some 7 % of the time on literal-heavy data)
            __builtin_prefetch(links.head + (((_load32(links.window + p + 1) & 0xFFFFFF) * ShortHashFactor) >> links.shift));
            _chained = p + 1;
            const uint32_t at = links.offset + p;
            if (link == 0 || link > at || at - (link - 1) > WindowSize) {
                return {0, 0};
            }
            return _chain_walk(p, link, floor, probes);
        }

        // The walk of p's chain from link (an absolute position + 1) for at
        // most probes positions, for the longest match longer than floor;
        // the first of the longest wins, so a tie goes to the nearest. A
        // position is turned away by one load of four bytes from each side
        // when it cannot win: the four ending where a longer match must
        // still agree (the first three while nothing is found: the hash's
        // collisions). The walk ends at a position past the window, one not
        // older than the last (a link a reset, a rebase or a short ring left
        // behind), or a match as long as the input allows. Where p starts
        // a run of one byte, a run of that byte on the chain is tried at
        // its one position that can match past p's run, the rest stepped
        // over by reading the run's bytes (a probe for each of the first
        // 16, a 64th past them). A short match that would cost more bits
        // than its bytes as literals is none (_pays). The work, in probes,
        // is counted in _chain_steps
        SGCL_API ChainMatch _chain_walk(uint32_t p, uint32_t link, uint32_t floor, uint32_t probes) noexcept;

        // The match at p of the table encoder: the long table's candidate
        // (level 3 on), then the short one's; at least 4 bytes, within the
        // window. The tables get p meanwhile when insert is asked
        SGCL_API uint32_t _table_match(uint32_t p, uint32_t& distance, bool insert) noexcept;

        // A symbol into the block's lists, their room doubled when it is
        // full (as the vectors they were grew)
        SGCL_INLINE_HOT void _symbol(uint16_t lit, uint16_t dist) noexcept {
            if (_symbol_count == _lit.size()) [[unlikely]] {
                _more_symbols();
            }
            _lit[_symbol_count] = lit;
            _dist[_symbol_count] = dist;
            ++_symbol_count;
        }

        SGCL_API void _more_symbols() noexcept;

        SGCL_INLINE_HOT void _literal(uint8_t b) noexcept {
            _symbol(b, 0);
            ++_lit_freq[b];
        }

        SGCL_INLINE_HOT void _match(uint32_t length, uint32_t distance) noexcept {
            uint32_t lc = length_code(length);
            _symbol(uint16_t(253 + length), uint16_t(distance));   // 256.. for 3..258: a value of 256 or more is a match
            ++_lit_freq[257 + lc];
            ++_dist_freq[distance_code(distance)];
            ++_block_matches;
        }

        // The window holds `end` bytes and the slack past them: it grows with
        // the data (doubling, from FirstWindow, up to its whole size), so
        // that a short stream holds what it was given, not 96 KB zeroed
        // (quality-1 Q6: a zip writer's entry of a few bytes made 0.3-0.5
        // MB; Q14: PNG's encoder of a small image)
        SGCL_INLINE_HOT void _room_for(size_t end) noexcept {
            if (end + Slack > _window.size()) {
                _grow_window(end);
            }
        }

        SGCL_API void _grow_window(size_t end) noexcept;

        // The window's last 32 KB before the next byte to match moved to
        // the front, with what follows it; the tables keep absolute
        // positions and are not touched (brought back to 0 only past the
        // rebase). The two runs never overlap: the window slides only when
        // it is full, and _compress has then coded every position below
        // _end - TableReach (StepReach at the chain levels), so what is
        // moved (32 KB and at most TableReach) starts past 64 KB less
        // TableReach, and lands below 32 KB and TableReach
        SGCL_API void _slide() noexcept;

        // Matches over the window up to StepReach from its end at the chain
        // levels, TableReach at the others (or to its end when there is no
        // more input), writing out the blocks that fill up
        template<class Out>
        void _compress(bool final, Out& out) noexcept {
            const uint32_t reach = _config.fast || _level == HuffmanOnly ? TableReach : StepReach;
            uint32_t stop = final ? _end : (_end > reach ? _end - reach : 0);
            if (_level == HuffmanOnly) {
                while (_pos < stop) {
                    _literal(_window[_pos++]);
                    _full(out);
                }
                return;
            }
            if (_config.fast) {
                _compress_fast(stop, out);
                return;
            }
            _compress_chains(stop, out);
        }

        // The positions the deferred choice's search tries, after a match
        // of length in hand: the level's probes, halved for each doubling of
        // the length past MinMatch, as a longer match is less likely to be
        // beaten and its beating is worth less
        SGCL_INLINE_HOT uint32_t _defer_probes(uint32_t length) const noexcept {
            const uint32_t halvings = uint32_t(std::bit_width(length)) - 2;   // 0 for 3, 1 for 4..7, 2 for 8..15
            return std::max<uint32_t>(_config.chain.probes >> halvings, 1);
        }

        // The chain levels (7 to 9) from _pos to stop. At each position the
        // longest match its chain gives (RFC 1951 §4); while that match is
        // shorter than defer_below and another position follows, the next
        // position is searched for a longer one: found, the byte goes out
        // as a literal and the longer match is weighed in turn; not found,
        // the match is taken and the positions inside it skipped. Each
        // position is searched once, so a step costs at most probes
        // positions of a chain, whatever the data. No match is held over
        // the call's end: the symbols always end at _pos
        template<class Out>
        void _compress_chains(uint32_t stop, Out& out) noexcept {
            const uint8_t* w = _window.data();
            const uint32_t defer_below = _config.chain.defer_below;
            while (_pos < stop) {
                ChainMatch m = _chain_search(_pos, MinMatch - 1, _config.chain.probes);
                if (m.length == 0) {
                    _literal(w[_pos++]);
                    _full(out);
                    continue;
                }
                while (m.length < defer_below && _pos + 1 < stop) {
                    const ChainMatch next = _chain_search(_pos + 1, m.length, _defer_probes(m.length));
                    if (next.length == 0) {
                        break;
                    }
                    _literal(w[_pos++]);
                    _full(out);
                    m = next;
                }
                _match(m.length, m.distance);
                _pos += m.length;
                _full(out);
            }
        }

        // The prices of the symbols (_price): from the code lengths of
        // the block just written, from the fixed codes' (a new stream), or
        // from the counts of the block so far (_pays: once the block has
        // WarmSymbols, again at each doubling of its symbols, at most
        // RepriceCap apart; deflate.cpp)
        SGCL_API void _price_by_codes(const HuffmanTable& lit, const HuffmanTable& dist) noexcept;
        SGCL_API void _price_fixed() noexcept;

        // Whether a short match of length at p, distance back, costs fewer
        // bits than its bytes as literals, at the current prices
        SGCL_API bool _pays(uint32_t p, uint32_t length, uint32_t distance) noexcept;

        // The table encoder (levels 1 to 5) from _pos to stop
        template<class Out>
        void _compress_fast(uint32_t stop, Out& out) noexcept {
            const uint8_t* w = _window.data();
            while (_pos < stop) {
                if (_pos + 8 > _end) {
                    _literal(w[_pos++]);   // the last bytes of the stream
                    _full(out);
                    continue;
                }
                uint32_t distance = 0;
                uint32_t len = _table_match(_pos, distance, true);
                if (len == 0) {
                    _literal(w[_pos++]);
                    if (_config.skip && ++_misses > 32) {
                        // a run that does not compress: further on in growing steps
                        for (uint32_t k = std::min<uint32_t>((_misses - 32) >> 5, 32); k && _pos < stop; --k) {
                            _literal(w[_pos++]);
                        }
                    }
                    _full(out);
                    continue;
                }
                _misses = 0;
                if (_config.lazy && len < 32 && _pos + 1 + 8 <= _end && _pos + 1 < stop) {
                    uint32_t next_distance = 0;
                    uint32_t next = _table_match(_pos + 1, next_distance, true);
                    if (next > len) {
                        _literal(w[_pos++]);
                        len = next;
                        distance = next_distance;
                    }
                }
                _match(len, distance);
                const uint32_t last = _pos + len;
                if (_config.insert_step) {
                    for (uint32_t q = _pos + 1; q < last && q + 8 <= _end; q += _config.insert_step) {
                        _insert_fast(q);
                    }
                }
                _pos = last;
                _full(out);
            }
        }

        // A block written out when the symbols fill it
        template<class Out>
        SGCL_INLINE_HOT void _full(Out& out) noexcept {
            if (_symbol_count >= MaxSymbols) {
                auto w = _writer(out);
                _flush_block(false, w);
                _save(w);
            }
        }

        // Level 0: the input framed as stored blocks of 65535 bytes, a
        // whole block straight from the input, only a block's remainder
        // kept in the window until the next write, flush or finish
        template<class Out>
        void _write_stored(const uint8_t* data, size_t n, Out& out) noexcept {
            auto w = _writer(out);
            while (n) {
                if (_end == 0 && n >= StoredMax) {
                    _stored(false, w, data, StoredMax);
                    data += StoredMax;
                    n -= StoredMax;
                    continue;
                }
                size_t take = std::min<size_t>(StoredMax - _end, n);
                _room_for(_end + take);
                sgcl::detail::copy_bytes(_window.data() + _end, data, take);
                _end += uint32_t(take);
                data += take;
                n -= take;
                if (_end == StoredMax) {
                    _stored(false, w, _window.data(), _end);
                    _end = 0;
                }
            }
            _save(w);
        }

        template<class Out>
        SGCL_INLINE_HOT BitWriter<Out> _writer(Out& out) noexcept {
            BitWriter<Out> w(out);
            w.restore(_bits_value, _bits_count);
            return w;
        }

        template<class Out>
        SGCL_INLINE_HOT void _save(const BitWriter<Out>& w) noexcept {
            _bits_value = w.pending_value();
            _bits_count = w.pending_bits();
        }

        // The block of the symbols gathered (or, at level 0, of the bytes
        // since the block's start), in its shortest form
        template<class Out>
        void _flush_block(bool last, BitWriter<Out>& w) noexcept {
            // the bytes the block covers: its symbols end where _pos is
            const uint64_t end = _window_at + _pos;
            const uint64_t raw = end - _block_at;
            if (_symbol_count == 0 && !last) {
                return;
            }
            _lit_freq[256] = 1;
            HuffmanTable lit, dist;
            huffman_table(_lit_freq, 286, 15, lit);
            huffman_table(_dist_freq, 30, 15, dist);   // a block without a match: two codes of one bit
            _price_by_codes(lit, dist);
            const uint8_t* lit_len = lit.lengths;
            const uint8_t* dist_len = dist.lengths;
            unsigned hlit = 286;
            while (hlit > 257 && lit_len[hlit - 1] == 0) {
                --hlit;
            }
            unsigned hdist = 30;
            while (hdist > 1 && dist_len[hdist - 1] == 0) {
                --hdist;
            }
            // the code lengths of both tables, run-length coded
            uint8_t all[316];
            sgcl::detail::copy_bytes(all, lit_len, hlit);
            sgcl::detail::copy_bytes(all + hlit, dist_len, hdist);
            uint16_t rle[316];
            uint8_t rle_extra[316];
            unsigned rle_n = 0;
            uint32_t cl_freq[19] = {};
            for (unsigned i = 0; i < hlit + hdist;) {
                uint8_t v = all[i];
                unsigned run = 1;
                while (i + run < hlit + hdist && all[i + run] == v) {
                    ++run;
                }
                unsigned left = run;
                if (v == 0) {
                    while (left >= 11) {
                        unsigned r = std::min(left, 138u);
                        rle[rle_n] = 18;
                        rle_extra[rle_n++] = uint8_t(r - 11);
                        ++cl_freq[18];
                        left -= r;
                    }
                    if (left >= 3) {
                        rle[rle_n] = 17;
                        rle_extra[rle_n++] = uint8_t(left - 3);
                        ++cl_freq[17];
                        left = 0;
                    }
                } else {
                    rle[rle_n] = v;
                    rle_extra[rle_n++] = 0;
                    ++cl_freq[v];
                    --left;
                    while (left >= 3) {
                        unsigned r = std::min(left, 6u);
                        rle[rle_n] = 16;
                        rle_extra[rle_n++] = uint8_t(r - 3);
                        ++cl_freq[16];
                        left -= r;
                    }
                }
                while (left) {
                    rle[rle_n] = v;
                    rle_extra[rle_n++] = 0;
                    ++cl_freq[v];
                    --left;
                }
                i += run;
            }
            HuffmanTable cl;
            huffman_table(cl_freq, 19, 7, cl);
            const uint8_t* cl_len = cl.lengths;
            unsigned hclen = 19;
            while (hclen > 4 && cl_len[CodeLengthOrder[hclen - 1]] == 0) {
                --hclen;
            }
            // the sizes of the three forms, in bits
            uint64_t dynamic_bits = 3 + 14 + uint64_t(hclen) * 3;
            for (unsigned i = 0; i < rle_n; ++i) {
                dynamic_bits += cl_len[rle[i]] + (rle[i] == 16 ? 2 : rle[i] == 17 ? 3 : rle[i] == 18 ? 7 : 0);
            }
            uint64_t fixed_bits = 3;
            uint64_t extra_bits = 0;
            // over the symbols the block has (a code without one adds 0)
            for (unsigned k = 0; k < lit.used_n; ++k) {
                const unsigned s = lit.used[k];
                const uint64_t f = _lit_freq[s];
                dynamic_bits += f * lit_len[s];
                fixed_bits += f * FixedLitLengths[s];
                extra_bits += f * LitLenExtra[s];
            }
            for (unsigned k = 0; k < dist.used_n; ++k) {
                const unsigned s = dist.used[k];
                const uint64_t f = _dist_freq[s];
                dynamic_bits += f * dist_len[s];
                fixed_bits += f * 5;
                extra_bits += f * DistanceExtra[s];
            }
            dynamic_bits += extra_bits;
            fixed_bits += extra_bits;
            // stored: only while the bytes the block covers are all in the window
            uint64_t stored_bits = raw && _block_at >= _window_at ? raw * 8 + ((raw + 65534) / 65535) * 40 + 8 : UINT64_MAX;
            if (stored_bits < dynamic_bits && stored_bits < fixed_bits) {
                _stored(last, w, _window.data() + (_block_at - _window_at), uint32_t(raw));
            } else if (fixed_bits <= dynamic_bits) {
                w.put(last ? 1 : 0, 1);
                w.put(1, 2);
                _symbols(w, FixedLitLengths.data(), FixedLitCodes.data(), FixedDistLengths, FixedDistCodes.data(), fixed_bits);
            } else {
                w.put(last ? 1 : 0, 1);
                w.put(2, 2);
                w.put(hlit - 257, 5);
                w.put(hdist - 1, 5);
                w.put(hclen - 4, 4);
                for (unsigned i = 0; i < hclen; ++i) {
                    w.put(cl_len[CodeLengthOrder[i]], 3);
                }
                for (unsigned i = 0; i < rle_n; ++i) {
                    w.put(cl.codes[rle[i]], cl_len[rle[i]]);
                    if (rle[i] >= 16) {
                        w.put(rle_extra[i], rle[i] == 16 ? 2 : rle[i] == 17 ? 3 : 7);
                    }
                }
                _symbols(w, lit_len, lit.codes, dist_len, dist.codes, dynamic_bits);
            }
            _symbol_count = 0;
            _block_matches = 0;
            std::fill(std::begin(_lit_freq), std::end(_lit_freq), 0u);
            std::fill(std::begin(_dist_freq), std::end(_dist_freq), 0u);
            _block_at = end;
        }

        // The symbols of the block and its end, block_bits at most: written
        // straight into room made for them in out, the bits in a register,
        // each symbol's (at most 48 bits: a length's code and extra bits, a
        // distance's) added and the whole bytes stored as one word of eight
        template<class Out>
        void _symbols(BitWriter<Out>& w, const uint8_t* lit_len, const uint16_t* lit_code, const uint8_t* dist_len, const uint16_t* dist_code,
                      uint64_t block_bits) noexcept {
            uint64_t bits = w.pending_value();
            uint32_t count = w.pending_bits();
            uint8_t* o = append_room(w.out(), size_t(block_bits >> 3) + 24);
            // the whole bytes out, fewer than 8 bits left (count below 64)
            auto spill = [&]() noexcept {
                const uint64_t le = std::endian::native == std::endian::little ? bits : __builtin_bswap64(bits);
                std::memcpy(o, &le, 8);
                o += count >> 3;
                bits >>= count & ~7u;
                count &= 7;
            };
            spill();   // a BitWriter leaves fewer than 32
            const uint16_t* lits = _lit.data();
            const uint16_t* dists = _dist.data();
            const size_t symbols = _symbol_count;
            for (size_t i = 0; i < symbols; ++i) {
                const uint32_t v = lits[i];
                if (v < 256) {
                    bits |= uint64_t(lit_code[v]) << count;
                    count += lit_len[v];
                } else {
                    const uint32_t length = v - 253;
                    const uint32_t lc = length_code(length);
                    bits |= uint64_t(lit_code[257 + lc]) << count;
                    count += lit_len[257 + lc];
                    bits |= uint64_t(length - LengthBase[lc]) << count;
                    count += LengthExtra[lc];
                    const uint32_t distance = dists[i];
                    const uint32_t dc = distance_code(distance);
                    bits |= uint64_t(dist_code[dc]) << count;
                    count += dist_len[dc];
                    bits |= uint64_t(distance - DistanceBase[dc]) << count;
                    count += DistanceExtra[dc];
                }
                spill();
            }
            bits |= uint64_t(lit_code[256]) << count;
            count += lit_len[256];
            spill();
            append_end(w.out(), o);
            w.restore(bits, count);
        }

        // Stored blocks of at most 65535 bytes over the n bytes at p (of the
        // window, or of the input at level 0); the last one marked last
        // when asked (one empty block when n is 0)
        template<class Out>
        void _stored(bool last, BitWriter<Out>& w, const uint8_t* p, uint32_t n) noexcept {
            do {
                uint32_t len = std::min<uint32_t>(n, 65535);
                n -= len;
                w.put(last && n == 0 ? 1 : 0, 1);
                w.put(0, 2);
                w.align();
                uint8_t header[4] = {uint8_t(len), uint8_t(len >> 8), uint8_t(~len), uint8_t(~len >> 8)};
                append_bytes(w.out(), header, 4);
                append_bytes(w.out(), p, len);
                p += len;
            } while (n);
        }

        int _level;
        bool _filtered = false;
        LevelConfig _config;              // the level's (its hashes narrowed to a short stream's size: _make_tables)
        bool _tables = false;             // the tables made for this stream
        uint64_t _tables_for = UINT64_MAX;  // the bytes they were made for (UINT64_MAX: the level's whole tables)
        uint64_t _written = 0;            // the stream's bytes so far
        static constexpr uint64_t FirstTables = uint64_t(4) << 10;   // a flushed stream's first tables: for at least this much
        // The window, the tables and the symbols: managed (block.h,
        // DESIGN 885), so that a stream's Deflater let go of with its
        // writer, or kept by a thread, counts towards the collector's
        // trigger; a table grows by resize, its contents kept and the new
        // part zero, as the vectors they were did
        ManagedTable<uint8_t> _window;     // the history (32 KB) and the input being matched (64 KB); level 0: a stored block's remainder
        ManagedTable<uint32_t> _head;      // the latest absolute position (+1) under each hash (chains: 3 bytes; the table encoder: 4) (0: none)
        ManagedTable<uint32_t> _prev;      // chains: the position before it (+1) under the same hash, by position mod its size (32 KB at most)
        uint32_t _prev_mask = WindowMask;
        ManagedTable<uint32_t> _long;      // the table encoder from level 3: the latest position (+1) under each hash of 7 bytes
        uint32_t _offset = 0;             // the absolute position of the window's first byte
        uint32_t _misses = 0;             // the table encoder's positions without a match in a row
        uint32_t _end = 0;                // the bytes in the window
        uint32_t _pos = 0;                // the next byte to match
        // The stream's positions (never brought back, unlike the tables'):
        // the window's first byte, and the current block's first; the block
        // can be stored while its first byte is still in the window
        uint64_t _window_at = 0;
        uint64_t _block_at = 0;
        uint32_t _chained = 0;            // the chain levels: the window's positions below it are in the chains
        uint64_t _chain_steps = 0;        // the chain levels: the searches' work in probes, for the tests of the bound
        ManagedTable<uint16_t> _lit;       // a literal byte, or 253 + length for a match (256..511); _symbol_count of them
        ManagedTable<uint16_t> _dist;      // a match's distance
        size_t _symbol_count = 0;
        uint32_t _lit_freq[286] = {};
        uint32_t _dist_freq[30] = {};
        uint32_t _block_matches = 0;      // the matches among the block's symbols
        // The chain levels' price of each symbol in sixteenths of a bit,
        // the literals and lengths and then the distances: a short match
        // is taken only where it costs fewer bits than its bytes as
        // literals (_pays)
        uint16_t _price[286 + 30];
        uint32_t _repriced_at = 0;        // _price is next made from the block's counts at this many symbols
        uint64_t _bits_value = 0;         // the bits of the last block not yet a whole byte
        uint32_t _bits_count = 0;
        bool _wiping = false;             // a growth zeroes the block it leaves (set_wiping)
    };
}

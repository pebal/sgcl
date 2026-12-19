//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/brotli_dictionary.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// Brotli's decoder (RFC 7932), written from the RFC.
//
// A stream is a header (the window: 2^WBITS - 16 bytes) and meta-blocks:
// metadata to skip, stored bytes, or compressed: per category (literals,
// insert-and-copy commands, distances) a number of block types with the
// prefix codes that switch them, the context modes of the literals' types
// and two context maps, then the prefix codes themselves and the commands.
// A command inserts literals (each coded by the tree its block type and the
// context of the two bytes before choose) and copies from a distance: one
// of the four last, near them, or coded; past what the window holds, a word
// of the static dictionary, transformed.
//
// The decoder can stop between any two commands, between two literals and
// inside a copy, where the input runs out or the room is full: a
// meta-block's header is read whole (or again from its start when more
// input comes), and every step of a command from a saved point it goes back
// to when the input ends inside it. In memory the room is the output, which
// grows; a stream's is a window of its own, from 16 KiB doubling with the
// output up to the header's window and a portion, that then slides.
namespace sgcl::inline v1::compress::detail {
    // ---- the bit reader ------------------------------------------------------

    // Bits least significant first over bytes in memory; a read past the end
    // gives zeros and counts what was missing (the caller goes back to a
    // saved point, or fails at the end of the data)
    struct BrotliBits {
        const uint8_t* p = nullptr;     // the next byte to load
        const uint8_t* end = nullptr;
        uint64_t word = 0;              // the bits loaded, the next at bit 0
        unsigned count = 0;             // how many
        unsigned missing = 0;           // bits read past the end

        SGCL_INLINE_HOT void refill() noexcept {
            if (end - p >= 8) {
                uint64_t v;
                std::memcpy(&v, p, 8);
                if constexpr (std::endian::native == std::endian::big) {
                    v = __builtin_bswap64(v);
                }
                word |= v << count;
                p += (63 - count) >> 3;
                count |= 56;
            } else {
                while (count <= 56 && p < end) {
                    word |= uint64_t(*p++) << count;
                    count += 8;
                }
            }
        }

        // n <= 32 bits, after a refill
        SGCL_INLINE_HOT uint32_t peek(unsigned n) const noexcept {
            return uint32_t(word & ((uint64_t(1) << n) - 1));
        }

        SGCL_INLINE_HOT void skip(unsigned n) noexcept {
            if (n > count) {
                missing += n - count;
                word = 0;
                count = 0;
                return;
            }
            word >>= n;
            count -= n;
        }

        SGCL_INLINE_HOT uint32_t read(unsigned n) noexcept {
            if (count < n) {
                refill();
            }
            const uint32_t v = peek(n);
            skip(n);
            return v;
        }

        // The bits read from data
        SGCL_INLINE_HOT uint64_t position(const uint8_t* data) const noexcept {
            return uint64_t(p - data) * 8 - count + missing;
        }

        SGCL_API void start(const uint8_t* data, size_t n, uint64_t bit) noexcept;
    };

    // ---- prefix codes ----------------------------------------------------------

    // A decoding table: 2^8 entries for the first 8 bits, and for a longer
    // code a second table its root entry names (bits > 8: value is the
    // second table's start from the root, bits - 8 its index bits)
    struct BrotliEntry {
        uint16_t value;
        uint8_t bits;
    };

    inline constexpr unsigned BrotliRootBits = 8;

#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse32)
#define SGCL_COMPRESS_BITREVERSE 1
#endif
#endif
    // The 32 bits of a word in reverse order without the builtin: the
    // halves swapped, then the quarters, the bytes, the nibbles and the
    // bits (five operations); tests/compress/brotli.cpp holds it against
    // the builtin
    SGCL_INLINE_HOT constexpr unsigned brotli_reverse32(unsigned code) noexcept {
        code = (code >> 16) | (code << 16);
        code = ((code >> 8) & 0x00FF00FFu) | ((code & 0x00FF00FFu) << 8);
        code = ((code >> 4) & 0x0F0F0F0Fu) | ((code & 0x0F0F0F0Fu) << 4);
        code = ((code >> 2) & 0x33333333u) | ((code & 0x33333333u) << 2);
        code = ((code >> 1) & 0x55555555u) | ((code & 0x55555555u) << 1);
        return code;
    }

    // The low bits of code in reverse order (bits >= 1): one instruction
    // (rbit) where the compiler has the builtin, as inflate.h does
    SGCL_INLINE_HOT unsigned brotli_reverse(unsigned code, unsigned bits) noexcept {
#if defined(SGCL_COMPRESS_BITREVERSE)
        return unsigned(__builtin_bitreverse32(code) >> (32 - bits));
#else
        return brotli_reverse32(code) >> (32 - bits);
#endif
    }

    // The table of a complete code of the given lengths appended to pool,
    // or of the one symbol `single` of no bits when used is 1; its start
    SGCL_API uint32_t brotli_build_table(std::vector<BrotliEntry>& pool, const uint8_t* lengths, unsigned alphabet, unsigned single = 0,
                                       bool one = false) noexcept;

    // One symbol by a table
    SGCL_INLINE_HOT unsigned brotli_symbol(const BrotliEntry* t, BrotliBits& b) noexcept {
        if (b.count < 15) {
            b.refill();
        }
        BrotliEntry e = t[b.peek(BrotliRootBits)];
        if (e.bits > BrotliRootBits) {
            const unsigned idx = unsigned(b.word >> BrotliRootBits) & ((1u << (e.bits - BrotliRootBits)) - 1);
            b.skip(BrotliRootBits);
            e = t[e.value + idx];
        }
        b.skip(e.bits);
        return e.value;
    }

    // The order the code lengths of the code-length code come in
    inline constexpr uint8_t BrotliCodeLengthOrder[18] = {1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15};

    // Reads a prefix code for an alphabet (RFC 7932, 3.4 and 3.5; symbols
    // from max_symbol on are not valid) and appends its table to pool;
    // false when it is not a valid code (or the input ran short)
    SGCL_API bool brotli_read_code(BrotliBits& b, unsigned alphabet, unsigned max_symbol, std::vector<BrotliEntry>& pool, uint32_t& table) noexcept;

    // ---- the tables of the RFC ---------------------------------------------------

    // The block counts' codes: base and extra bits (RFC 7932, 6)
    inline constexpr uint16_t BrotliCountBase[26] = {1,   5,   9,   13,  17,  25,  33,  41,  49,   65,   81,   97,   113,
                                                     145, 177, 209, 241, 305, 369, 497, 753, 1265, 2289, 4337, 8433, 16625};
    inline constexpr uint8_t BrotliCountExtra[26] = {2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24};

    // The insert and copy lengths' codes (RFC 7932, 5)
    inline constexpr uint32_t BrotliInsertBase[24] = {0,  1,  2,   3,   4,   5,   6,   8,    10,   14,   18,   26,
                                                      34, 50, 66, 98, 130, 194, 322, 578, 1090, 2114, 6210, 22594};
    inline constexpr uint8_t BrotliInsertExtra[24] = {0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24};
    inline constexpr uint32_t BrotliCopyBase[24] = {2,  3,  4,  5,  6,  7,   8,   9,   10,  12,  14,   18,
                                                    22, 30, 38, 54, 70, 102, 134, 198, 326, 582, 1094, 2118};
    inline constexpr uint8_t BrotliCopyExtra[24] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24};

    // A command's cell (its code >> 6): the first insert code and copy code
    // (cells 0 and 1 copy from the last distance, read no distance code)
    inline constexpr uint8_t BrotliCellInsert[11] = {0, 0, 0, 0, 8, 8, 0, 16, 8, 16, 16};
    inline constexpr uint8_t BrotliCellCopy[11] = {0, 8, 0, 8, 0, 8, 16, 0, 16, 8, 16};

    // The distance codes 0..15: which of the last four, and the change
    inline constexpr uint8_t BrotliDistanceIndex[16] = {0, 1, 2, 3, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1};
    inline constexpr int8_t BrotliDistanceDelta[16] = {0, 0, 0, 0, -1, 1, -2, 2, -3, 3, -1, 1, -2, 2, -3, 3};

    // A byte of the static dictionary
    SGCL_INLINE_HOT uint8_t brotli_dictionary_byte(uint32_t i) noexcept {
        return uint8_t(BrotliDictionaryWords[i >> 3] >> (8 * (i & 7)));
    }

    // A dictionary word of len bytes at offset, transformed into dst (64
    // bytes of room); its length (RFC 7932, 8)
    SGCL_API unsigned brotli_transform(uint8_t* dst, uint32_t word, unsigned len, unsigned transform) noexcept;

    // ---- the decoder -----------------------------------------------------------

    // A category's block types: the codes that switch them, the type and
    // the one before, the blocks left of the current type
    struct BrotliBlocks {
        unsigned types = 1;
        uint32_t type_code = 0;
        uint32_t count_code = 0;
        unsigned type = 0;
        unsigned last = 1;
        uint32_t left = 0;
    };

    class BrotliDecoder {
    public:
        static constexpr const char* name = "brotli";

        errc error = errc::corrupt;
        const char* error_text = nullptr;

        template<class O>
        BrotliDecoder(const O&, const limits& l) noexcept
        : _max_memory(l.max_memory) {
        }

        explicit BrotliDecoder(const limits& l) noexcept
        : _max_memory(l.max_memory) {
        }

        SGCL_API void reset() noexcept;

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return (_dropped * 8 + _bit) / 8;
        }

        // The plain memory the decoder holds besides its object: the input
        // gathered, the window and the meta-block's tables
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _in.capacity() + (_own_cap ? _own_cap + Slack : 0) + _m.lit_map.capacity() + _m.single.capacity() + _m.dist_map.capacity()
                   + (_m.lit_trees.capacity() + _m.cmd_trees.capacity() + _m.dist_trees.capacity()) * sizeof(uint32_t)
                   + _m.pool.capacity() * sizeof(BrotliEntry);
        }

        // The pushed form (codec_stream.h)
        SGCL_API CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

        // In memory: the whole stream into a vector that grows (from a
        // guess, doubling) up to one byte past max_size
        SGCL_API expected<vector<byte>, compress::error> decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept;

    private:
        enum class State : uint8_t {
            header,
            meta_header,
            tables,       // a compressed meta-block's header after its length, a part at a time (_tables)
            metadata,
            stored,
            commands,
            done,
            failed
        };

        // The parts of a compressed meta-block's header, in their order
        enum class Part : uint8_t {
            blocks,       // a category's block types: _index 0..2
            params,       // NPOSTFIX, NDIRECT, the context modes
            map_head,     // a context map's tree count and code: _index 0 literals, 1 distances
            map_entries,  // its entries, one a part
            map_tail,     // its inverse move-to-front bit
            trees         // the trees: _index over the literal, command and distance trees
        };

        enum class Got : uint8_t {
            part,         // a part read (or input short: the caller looks at b.missing)
            all,          // the header whole
            invalid
        };

        enum class Step : uint8_t {
            progress,     // something done: output made, or a state passed
            need_input,
            failed
        };

        enum class Phase : uint8_t {
            command,
            literals,
            distance,
            copy
        };

        static constexpr size_t Slack = 64;                   // room past the end for wide stores
        static constexpr size_t Portion = size_t(1) << 18;    // the stream's window: room past the history
        static constexpr size_t First = size_t(16) << 10;     // the stream's window at its start (DESIGN 560)

        SGCL_API Step _fail(const char* text, errc code = errc::corrupt) noexcept;

        // the meta-block's tables
        struct Meta {
            uint32_t left = 0;            // of MLEN
            BrotliBlocks blocks[3];       // literals, commands, distances
            unsigned npostfix = 0;
            unsigned ndirect = 0;
            uint8_t modes[256];
            std::vector<uint8_t> lit_map;    // 64 per literal type
            std::vector<uint8_t> single;     // a literal type's 64 contexts all of one tree
            std::vector<uint8_t> dist_map;   // 4 per distance type
            std::vector<uint32_t> lit_trees, cmd_trees, dist_trees;
            std::vector<BrotliEntry> pool;
        };

        // What a step of a command changes, saved before it
        struct Mark {
            uint64_t bit;
            unsigned type[3], last[3];
            uint32_t left[3];
            uint32_t dist[4];
            unsigned dist_at;
            uint32_t meta_left;
            size_t pos;
            uint64_t total;
        };

        SGCL_INLINE_HOT void _save(Mark& m, const BrotliBits& b, const uint8_t* data) const noexcept {
            m.bit = b.position(data);
            for (int i = 0; i < 3; ++i) {
                m.type[i] = _m.blocks[i].type;
                m.last[i] = _m.blocks[i].last;
                m.left[i] = _m.blocks[i].left;
            }
            std::copy(_dist, _dist + 4, m.dist);
            m.dist_at = _dist_at;
            m.meta_left = _m.left;
            m.pos = _pos;
            m.total = _total;
        }

        SGCL_INLINE_HOT void _restore(const Mark& m, BrotliBits& b, const uint8_t* data, size_t n) noexcept {
            for (int i = 0; i < 3; ++i) {
                _m.blocks[i].type = m.type[i];
                _m.blocks[i].last = m.last[i];
                _m.blocks[i].left = m.left[i];
            }
            std::copy(m.dist, m.dist + 4, _dist);
            _dist_at = m.dist_at;
            _m.left = m.meta_left;
            _pos = m.pos;
            _total = m.total;
            b.start(data, n, m.bit);
        }

        SGCL_API bool _make_window(unsigned wbits) noexcept;

        SGCL_API static uint32_t _var8(BrotliBits& b) noexcept;

        SGCL_API bool _read_blocks(BrotliBits& b, unsigned c) noexcept;

        SGCL_API void _switch(BrotliBits& b, unsigned c) noexcept;

        // One part of a compressed meta-block's header (Part). A part that
        // finds the input short commits nothing the next try depends on
        // (what it wrote it writes again; the trees it put in the pool are
        // taken off by the caller); one that is read moves _part on
        SGCL_API Got _table_part(BrotliBits& b) noexcept;

        // After a context map: the next one, or the trees (their counts
        // known now) and the literal types whose contexts all take one tree
        SGCL_API void _next_map() noexcept;

        // A compressed meta-block's header after its length, a part at a
        // time (Part): the codes of each category's block types, the
        // parameters, each context map (its code, then its entries one by
        // one, then its transform bit), each tree. Input that ends inside
        // it goes back to the start of the part it was in, not to the
        // header's start: a stream that brings a header of 350 KB a byte a
        // read reads each byte once and a part again at most (a tree,
        // about 450 bytes at most), not the whole header for each byte
        // (audit compress-b 3)
        SGCL_API Step _tables(BrotliBits& b, const uint8_t* data, size_t n) noexcept;

        // A meta-block's header, whole
        SGCL_API Step _meta_header(BrotliBits& b, const uint8_t* data, size_t n) noexcept;

        // The room left, for the in-memory form (the stream's window slides
        // before it fills)
        SGCL_INLINE_HOT size_t _room() const noexcept {
            return _cap - _pos;
        }

        SGCL_API Step _commands(BrotliBits& b, const uint8_t* data, size_t n) noexcept;

        SGCL_API Step _run(const uint8_t* data, size_t n) noexcept;

        std::vector<uint8_t> _in;
        uint64_t _bit = 0;          // the bits of _in (or of the data in memory) read
        uint64_t _dropped = 0;      // the bytes of input dropped from _in's front
        uint64_t _max_memory = uint64_t(1) << 30;
        State _state = State::header;
        bool _memory = false;
        std::unique_ptr<uint8_t[]> _own;
        size_t _own_cap = 0;
        uint8_t* _out = nullptr;    // the room: the window of a stream, the output in memory
        size_t _cap = 0;
        size_t _full = 0;           // the stream's window at its full size: the window and a portion
        size_t _window = 0;
        size_t _pos = 0;
        size_t _handed = 0;
        uint64_t _total = 0;
        bool _last = false;
        Meta _m;
        // where the reading of a compressed meta-block's header is (_tables)
        Part _part = Part::blocks;
        size_t _index = 0;            // the category, the map or the tree of the part
        unsigned _map_trees[2] = {1, 1};   // the trees of the literal and the distance context maps
        unsigned _map_rle = 0;        // the map being read: its run-length prefix, its code, the entries read
        uint32_t _map_table = 0;
        size_t _map_at = 0;
        uint32_t _dist[4] = {4, 16, 15, 11};   // the last at _dist_at, the ones before at _dist_at - 1, - 2, - 3
        unsigned _dist_at = 0;   // the last distance: _dist[_dist_at & 3]
        // a command part way
        Phase _phase = Phase::command;
        uint32_t _insert_left = 0;
        uint32_t _copy_len = 0;
        uint32_t _copy_left = 0;
        uint32_t _distance = 0;
        bool _implicit = false;
        bool _from_word = false;
        uint8_t _word[64];
        unsigned _word_at = 0;
    };

    // The commands of a compressed meta-block, as far as the input and the
    // room go: progress when the meta-block ended or the room filled

}

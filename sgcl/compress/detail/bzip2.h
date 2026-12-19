//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace sgcl::inline v1::compress::detail {
    // The CRC-32 of bzip2: the polynomial 0x04C11DB7 of zlib's, but taken
    // most significant bit first (zlib's is reflected), started at all
    // ones and inverted at the end. The tables are those of the method
    // that takes eight bytes a step: table k is what a byte does to the
    // register when k zero bytes follow it.
    struct Bzip2CrcTables {
        uint32_t t[8][256];
    };

    constexpr Bzip2CrcTables make_bzip2_crc_tables() noexcept {
        Bzip2CrcTables r{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) {
                c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            }
            r.t[0][i] = c;
        }
        for (int k = 1; k < 8; ++k) {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t c = r.t[k - 1][i];
                r.t[k][i] = (c << 8) ^ r.t[0][c >> 24];
            }
        }
        return r;
    }

    inline constexpr Bzip2CrcTables Bzip2Crc = make_bzip2_crc_tables();

    // The register after the bytes: crc is the register as it stands (all
    // ones at the start of a block), not the inverted value the format
    // stores
    SGCL_API uint32_t bzip2_crc_update(uint32_t crc, const uint8_t* p, size_t n) noexcept;

    enum class Bzip2Status : uint8_t {
        need_input,   // every byte given was taken; more is needed
        need_room,    // the output is full and the block has more
        done,         // the last stream ended with the input
        failed
    };

    // The decoder of bzip2 1.0 streams, resumable at any byte of its input
    // and at any byte of its output. A stream is "BZh" and a digit n, the
    // blocks, and an end; the bits are read most significant first and the
    // blocks are not aligned to bytes. A block holds up to n * 100000
    // symbols of the Burrows-Wheeler transform of the data, which is
    // itself the data with runs of four to 259 equal bytes shortened to
    // four and a count (RLE1). The transform's output is coded as the
    // positions of its bytes in a move-to-front list, the runs of the
    // front byte as numbers in bijective base 2 of two symbols, RUNA and
    // RUNB (RLE2), and the whole with up to six Huffman codes, a code
    // chosen for each group of 50 symbols by a selector (itself coded
    // move-to-front and in unary). Each block carries the CRC of its
    // data, the stream the CRCs of its blocks combined, and streams may
    // follow one another (pbzip2 writes one per block): the decoder goes
    // on into the next when the input has one.
    //
    // Nothing of the input may make it take memory or time without
    // bounds: the block holds no more than its header allows, a run of
    // RUNA and RUNB that would pass that fails at once, the code lengths
    // are 1..20, and the transform's chain is a permutation, so the
    // inverse walks it exactly once.
    class Bzip2Decoder {
    public:
        static constexpr unsigned MaxGroups = 6;
        static constexpr unsigned MaxAlphabet = 258;   // RUNA, RUNB, 255 positions past the front, the end of the block
        static constexpr unsigned MaxCodeBits = 20;
        static constexpr unsigned GroupSize = 50;
        static constexpr unsigned MaxSelectors = 32767;   // what 15 bits hold
        static constexpr unsigned RootBits = 10;
        static constexpr uint32_t MinRoom = 1024;   // the block's first room, in symbols

        errc error = errc::corrupt;
        const char* error_text = nullptr;
        // The data is a secret (an OpenPGP message's plaintext): every block
        // the decoder lets go of when it grows one is zeroed first, and
        // wipe() zeroes what it holds
        bool secret = false;

        SGCL_API void reset() noexcept;

        // The block, the runs set aside, the selectors, the move-to-front
        // list and the bits held zeroed (their memory kept)
        SGCL_API void wipe() noexcept;

        // The byte of the input where the decoder stands (for an error,
        // where it was found)
        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _pulled - _count / 8;
        }

        // Decodes from [in, end) into out[pos, cap). final says that no
        // input follows end: running out of it is then unexpected_end, and
        // the end of a stream with nothing after it is done.
        SGCL_API Bzip2Status decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

        // The plain memory held besides the object: the selectors, the
        // block and the runs set aside, by their rooms (a holder counts it,
        // compress/detail/counted_engine.h)
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return size_t(_selectors_size) + size_t(_tt_size) * sizeof(uint32_t) + size_t(_runs_size) * sizeof(uint64_t);
        }

    private:
        enum class Stage : uint8_t {
            stream,
            block_magic,
            block_crc,
            used_map,
            used_bits,
            groups,
            selectors,
            table_start,
            table_lengths,
            symbols,
            output,
            stream_crc,
            done,
            failed
        };

        // A Huffman code, canonical: the codes of a length are consecutive
        // and in the order of their symbols, the shorter codes first. A code
        // of RootBits bits or fewer is one lookup of the next RootBits bits
        // (an entry is the symbol << 5 | the length; 0 is a longer code);
        // a longer one is found by its length, trying each from RootBits + 1.
        struct Table {
            uint16_t root[1u << RootBits];
            uint32_t first[MaxCodeBits + 1];   // the first code of each length
            uint16_t count[MaxCodeBits + 1];
            uint16_t index[MaxCodeBits + 1];   // where the length's symbols start in symbols
            uint16_t symbols[MaxAlphabet];
            uint32_t max_length;
        };

        // The table of _lengths[0, _alphabet). Lengths of no prefix code
        // are taken as libbz2 takes them: an incomplete code fails when a
        // code it lacks is met, and in one oversubscribed the codes that
        // pass their length's bits (a canonical value of 2^l or more) are
        // never met, the others decoded as numbered.
        SGCL_API void _build(Table& t) noexcept;

        // The symbols of the block, to its end symbol; nullopt when the
        // block is whole, the status to return when not
        SGCL_API optional<Bzip2Status> _symbols(const uint8_t*& in, const uint8_t* end, bool final) noexcept;

        // The block's room for `need` symbols, the `have` so far kept:
        // twice what it held, at least MinRoom, at most the block's size.
        // Uninitialized: a block writes each word it reads.
        SGCL_API void _grow_tt(uint32_t have, uint32_t need) noexcept;

        // A run of RUNA and RUNB that passes the block's room: a few bits
        // may name up to the whole block, so the run is set aside as where
        // it goes, its length and its byte, and the room is not grown for
        // it; at the end of the block (its data all arrived) _expand puts
        // the runs in place. The block's room grows only with the symbols
        // written, each of at least one bit of input (DESIGN 548 a).
        SGCL_API void _defer(uint32_t at, uint32_t length, uint8_t b) noexcept;

        // The set-aside runs into the block of `size` symbols written: in
        // place from the back when the room holds them, else into a block
        // of the whole size
        SGCL_API void _expand(uint32_t size) noexcept;

        // Room for twice the selectors (at least 256, at most MaxSelectors),
        // those read kept
        SGCL_API void _grow_selectors() noexcept;

        // The inverse transform: tt[j] gets, above its byte, the row whose
        // rotation starts one byte later than row j's. Row j's first byte
        // is the j-th of the sorted bytes; counting the rows before each
        // byte and taking the last column in order, the i-th occurrence of
        // a byte in the last column is the i-th in the first, and the row
        // it ends precedes (by one byte of the text) the row it starts.
        SGCL_API void _inverse() noexcept;

        // The block's bytes into out, the runs of RLE1 expanded (four equal
        // bytes, then how many more); true when the block is out whole
        SGCL_API bool _output(uint8_t* out, size_t& pos, size_t cap) noexcept;

        // Whether k bits are there, the input taken into the bits while
        // they fit
        SGCL_API bool _have(uint32_t k, const uint8_t*& in, const uint8_t* end) noexcept;

        SGCL_INLINE_HOT uint32_t _get(uint32_t k) noexcept {
            _count -= k;
            return uint32_t(_bits >> _count) & uint32_t((uint64_t(1) << k) - 1);
        }

        SGCL_INLINE_HOT Bzip2Status _starve(bool final) noexcept {
            if (final) {
                return _fail(errc::unexpected_end, "bzip2: unexpected end of the compressed data");
            }
            return Bzip2Status::need_input;
        }

        SGCL_API Bzip2Status _fail(errc code, const char* text) noexcept;

        Stage _stage = Stage::stream;
        uint64_t _bits = 0;          // the input bits not yet used, the next the highest of the lowest _count
        uint32_t _count = 0;
        uint64_t _pulled = 0;        // the input bytes taken into the bits
        uint32_t _streams = 0;       // the streams begun
        uint32_t _block_max = 0;     // the symbols a block of this stream may hold
        uint32_t _stream_crc = 0;
        uint32_t _want_crc = 0;
        uint32_t _orig_ptr = 0;      // the row of the text among the sorted rotations
        uint32_t _used_map = 0;
        uint32_t _used_index = 0;
        uint32_t _in_use = 0;
        uint32_t _alphabet = 0;
        uint32_t _groups = 0;
        uint32_t _selector_count = 0;
        uint32_t _index = 0;
        uint32_t _unary = 0;
        uint32_t _table = 0;
        int32_t _length = 0;
        bool _step = false;
        // the symbols
        uint32_t _size = 0;          // the transform's bytes so far
        uint32_t _group = 0;         // the next selector
        uint32_t _group_left = 0;    // the symbols left of the current group
        uint32_t _run = 0;           // RLE2's run being read, and its next digit's weight
        uint32_t _weight = 1;
        // the output
        uint32_t _position = 0;
        uint32_t _left = 0;
        int _last = -1;
        uint32_t _same = 0;
        uint32_t _repeat = 0;
        uint32_t _crc = 0;
        uint8_t _mtf[256];
        uint32_t _counts[256];
        uint8_t _lengths[MaxAlphabet];
        std::unique_ptr<uint8_t[]> _selectors;   // grown as they are read (the header's count is 15 bits)
        uint32_t _selectors_size = 0;
        Table _tables[MaxGroups];
        std::unique_ptr<uint32_t[]> _tt;   // the block: its bytes, then the inverse's links above them
        uint32_t _tt_size = 0;
        uint32_t _deferred = 0;            // the symbols of the runs set aside
        uint32_t _run_count = 0;           // the runs set aside, and their room
        uint32_t _runs_size = 0;
        std::unique_ptr<uint64_t[]> _runs;   // each where it goes << 32 | its length << 8 | its byte
    };
}

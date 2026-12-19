//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// TIFF's own compressions of a strip or a tile (TIFF 6.0, section 9 and
// 13): PackBits and LZW as TIFF has it. TIFF's LZW is compress's LZW with
// the codes most significant bit first, a clear code (256) at the start of
// each strip, and the "early change": the width grows one code before the
// table needs it (after entry 510 is made, codes are 10 bits; after 1022,
// 11; after 2046, 12), which compress's decoder does not take (lzw.h).
// LibTIFF and every writer since 1990 write it so.
namespace sgcl::inline v1::codec::detail::tiff_codec {
    // PackBits: a byte n then 0..127: n + 1 literal bytes; -127..-1: the
    // next byte 1 - n times; -128: nothing. Decoded into out[0..cap);
    // the bytes written
    SGCL_API size_t unpackbits(const uint8_t* in, size_t n, uint8_t* out, size_t cap) noexcept;

    // PackBits of a row (encoded rows end where they end, as TIFF wants)
    SGCL_API void packbits(const uint8_t* in, size_t n, std::vector<uint8_t>& out);

    // The width of the code after the table's next free entry `next`
    // (early change: one entry before the power of two)
    SGCL_INLINE_HOT unsigned lzw_width(unsigned next) noexcept {
        return next < 511 ? 9 : next < 1023 ? 10 : next < 2047 ? 11 : 12;
    }

    // TIFF's LZW decoded into out[0..cap): the bytes written; ok false for
    // a code past the table (the bytes before it written). A strip that
    // ends without its end code is taken (libtiff and Go take it); old
    // files of the bit order reversed (LSB first, no early change) are
    // not read.
    //
    // The output of a strip is one run, so a code's string is never built
    // from the table: each entry is where its string already lies in the
    // output and how long it is (a new entry is the string before and the
    // first byte of this one, which is the string before followed by its
    // next byte where it was written), copied from there.
    SGCL_API size_t unlzw(const uint8_t* in, size_t n, uint8_t* out, size_t cap, bool& ok) noexcept;

    // TIFF's LZW of a strip: a clear code first, the end code last; a clear
    // code where the next entry would be 4094, so that no code passes 12
    // bits
    class LzwWriter {
    public:
        LzwWriter() : _slots(new uint32_t[Slots]) {
            _clear_table();
        }

        SGCL_API void write(const uint8_t* p, size_t n, std::vector<uint8_t>& out);

        SGCL_API void finish(std::vector<uint8_t>& out);

    private:
        static constexpr uint32_t Slots = 16384;

        void _clear_table() noexcept {
            std::memset(_slots.get(), 0, Slots * sizeof(uint32_t));
            _next = 258;
        }

        // A code at the width the decoder reads it with: the decoder has
        // made one entry fewer than the encoder when it reads a code (it
        // makes each one a code later)
        SGCL_API void _put(uint32_t code, std::vector<uint8_t>& out);

        std::unique_ptr<uint32_t[]> _slots;
        uint32_t _next = 258;
        int _current = -1;
        bool _started = false;
        uint64_t _bits = 0;
        unsigned _count = 0;
    };
}

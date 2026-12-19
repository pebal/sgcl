//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/txt/detail/encoding_tables.h>

#include <cstdint>

// The multi byte encodings of the WHATWG Encoding Standard (DESIGN 538,
// [25]): Shift_JIS, EUC-JP, ISO-2022-JP, GBK, gb18030, Big5 and EUC-KR. What
// a program sees of them: the shape of their tables, which the optional
// headers of sgcl/txt/encodings/ hold and register when they are included,
// and the registry, which is the library's (one per process, read once a
// call, never once a byte). The decoders and encoders, written from the
// standard (sections 11 to 14), are the library's: src/txt/detail/multibyte.h.
// A program that includes none of the headers links none of their four
// hundred kilobytes: each header's arrays are an object of their own in the
// library (src/txt/encodings/), which a static link takes only when the
// header's registration names them.
namespace sgcl::inline v1::txt::detail {
    // code point -> pointer + 1 (0 for none), two stages of 64
    struct EncodeTable {
        const uint16_t* index;
        const uint16_t* values;
        char32_t limit;
    };

    // What one group of encodings needs (the WHATWG's indexes): an index
    // from pointer to code point (0 for none), a second one (JIS X 0212 for
    // EUC-JP), the bits of Big5's pointers whose code point is 0x20000
    // higher, ISO-2022-JP's half-width katakana, gb18030's ranges, the way
    // back, and the code points written by another pointer than their
    // first (Shift_JIS: code point << 16 | pointer, 0xFFFF for none)
    struct MultiByteTables {
        const uint16_t* decode;
        uint32_t decode_size;
        const uint16_t* decode2;
        uint32_t decode2_size;
        const uint64_t* decode_high;
        const uint16_t* katakana;
        const uint32_t* range_pointers;
        const uint32_t* range_points;
        uint32_t ranges_size;
        EncodeTable encode;
        const uint32_t* exceptions;
        uint32_t exceptions_size;
    };

    SGCL_INLINE_HOT constexpr bool multi_byte(encoding e) noexcept {
        return uint8_t(e) >= FirstMultiByte;
    }

    // What the headers of sgcl/txt/encodings/ call when they are included
    // (an inline variable's initializer), and what decode, encode, decoder
    // and encoding_from_name ask: the tables of an encoding, or nullptr
    // where the program included no header of it
    SGCL_API bool register_tables(encoding e, const MultiByteTables* tables) noexcept;

    SGCL_API const MultiByteTables* tables_of(encoding e) noexcept;
}

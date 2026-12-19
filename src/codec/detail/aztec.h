//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Aztec Code (ISO/IEC 24778): the data as the codes of five modes (Upper,
// Lower, Mixed, Punct of 5 bits, Digit of 4) with their latches and shifts,
// and binary shifts for what no mode holds; the bits cut into codewords of
// the layers' size (6, 8, 10 or 12) with the stuffing of a bit after a word
// of all ones or all zeros but its last; Reed–Solomon over GF(2^size); the
// codewords laid in the layers from the outermost inward, each layer a ring
// of two modules round the bullseye, its four sides counterclockwise from
// the top left; the mode message (layers and data words, with its own check
// words over GF(16)) round the bullseye; the full form's reference grid.
namespace sgcl::inline v1::codec::detail {
    namespace aztec {
        enum Mode : int { Upper, Lower, Mixed, Punct, Digit };

        // The code of byte c in a mode, -1 when the mode has none
        SGCL_API int code(int mode, unsigned c) noexcept;

        SGCL_INLINE_HOT int bits_of(int mode) noexcept {
            return mode == Digit ? 4 : 5;
        }

        class Bits {
        public:
            void put(unsigned v, int n) {
                for (int i = n - 1; i >= 0; --i) {
                    bits.push_back(uint8_t((v >> i) & 1));
                }
            }

            std::vector<uint8_t> bits;
        };

        // The latch from one mode to another: the codes in the modes they are
        // in (the shortest of the standard's latches, through Upper or Mixed)
        SGCL_API void latch(Bits& b, int& mode, int to);

        // The mode a byte belongs in, for a byte some mode holds
        SGCL_API int home(unsigned c) noexcept;

        inline bool held(unsigned c) noexcept {
            return code(Upper, c) >= 0 || code(Lower, c) >= 0 || code(Mixed, c) >= 0 || code(Punct, c) >= 0 || code(Digit, c) >= 0;
        }

        // The bits of the data, from Upper
        SGCL_API std::vector<uint8_t> high_level(const std::vector<uint8_t>& data);

        // The bits cut into words of `size`, a word whose first size - 1 bits
        // are all ones or all zeros given the other last bit (the bit taken
        // back for the next word); the last word padded with ones
        SGCL_API std::vector<unsigned> stuff(const std::vector<uint8_t>& bits, int size);

        SGCL_INLINE_HOT int word_size(int layers) noexcept {
            return layers <= 2 ? 6 : layers <= 8 ? 8 : layers <= 22 ? 10 : 12;
        }

        SGCL_INLINE_HOT unsigned field_polynomial(int size) noexcept {
            return size == 4 ? 0x13 : size == 6 ? 0x43 : size == 8 ? 0x12D : size == 10 ? 0x409 : 0x1069;
        }

        SGCL_INLINE_HOT size_t capacity_bits(int layers, bool compact) noexcept {
            return size_t(compact ? 88 + 16 * layers : 112 + 16 * layers) * size_t(layers);
        }
    }

    // Where each bit of a symbol's message lies, (x << 16 | y) in the
    // matrix, the message's order: the layers from the outermost, each its
    // four sides counterclockwise from the top left, two modules across
    SGCL_API std::vector<uint32_t> aztec_bit_positions(int layers, bool compact);

    // The side of a symbol, in modules
    SGCL_INLINE_HOT int aztec_side(int layers, bool compact) noexcept {
        const int base = compact ? 11 + 4 * layers : 14 + 4 * layers;
        return compact ? base : base + 1 + 2 * ((base / 2 - 1) / 15);
    }

    // The bullseye, the orientation marks, the mode message's bits round
    // them and, for the full form, the reference grid: what every symbol
    // has besides its layers (a rune is this alone, its message its value)
    SGCL_API void aztec_frame(BarcodeSymbol& s, bool compact, int layers, const std::vector<uint8_t>& mode_bits);

    // The mode message's bits: the layers less one and the data words less
    // one, in nibbles, with their checks over GF(16)
    SGCL_API std::vector<uint8_t> aztec_mode_bits(int layers, size_t words, bool compact);

    // The symbol of its data words at a size: the check words, the layers,
    // the frame. What the writer draws and what a reader rebuilds
    SGCL_API BarcodeSymbol aztec_symbol(const std::vector<unsigned>& words, int layers, bool compact);

    // An Aztec Rune (ISO/IEC 24778's runes): a compact symbol of no layers,
    // its mode message the value and its checks, XORed with alternate bits
    SGCL_API BarcodeSymbol aztec_rune(unsigned value);

    SGCL_API expected<BarcodeSymbol, error> aztec_encode(const std::vector<uint8_t>& data, const AztecOptions& o, std::string text);
}

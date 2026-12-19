//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/range_coder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/range_coder.h>

#include <cmath>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    namespace rc {
        PriceTable::PriceTable() noexcept {
            for (uint32_t i = 0; i < (ProbOne >> PriceShift); ++i) {
                // the middle of the 16 probabilities the entry stands for
                double p = (double(i << PriceShift) + double(1 << (PriceShift - 1))) / double(ProbOne);
                v[i] = uint32_t(std::lround(-std::log2(p) * double(1 << PriceShift)));
            }
        }
    }

    void RangeEncoder::direct(uint32_t value, uint32_t bits) noexcept {
        while (bits--) {
            _range >>= 1;
            _low += _range & (0 - ((value >> bits) & 1));
            while (_range < rc::Top) {
                _range <<= 8;
                _shift();
            }
        }
    }

    void RangeEncoder::tree(uint16_t* probs, uint32_t bits, uint32_t symbol) noexcept {
        uint32_t m = 1;
        while (bits--) {
            uint32_t b = (symbol >> bits) & 1;
            bit(probs[m], b);
            m = (m << 1) | b;
        }
    }

    void RangeEncoder::reverse_tree(uint16_t* probs, uint32_t bits, uint32_t symbol) noexcept {
        uint32_t m = 1;
        while (bits--) {
            uint32_t b = symbol & 1;
            symbol >>= 1;
            bit(probs[m], b);
            m = (m << 1) | b;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    void RangeEncoder::finish() noexcept {
        for (int i = 0; i < 5; ++i) {
            _shift();
        }
    }
}

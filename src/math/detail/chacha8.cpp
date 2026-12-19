//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/detail/chacha8.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/math/detail/chacha8.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::math::detail {
    void chacha8_blocks(const uint64_t (&key)[4], uint32_t counter, uint64_t (&out)[32]) noexcept {
        const uint32_t k[8] = {
            uint32_t(key[0]), uint32_t(key[0] >> 32), uint32_t(key[1]), uint32_t(key[1] >> 32),
            uint32_t(key[2]), uint32_t(key[2] >> 32), uint32_t(key[3]), uint32_t(key[3] >> 32)};
        Lanes x[16];
        x[0] = Lanes{0x61707865, 0x61707865, 0x61707865, 0x61707865};
        x[1] = Lanes{0x3320646e, 0x3320646e, 0x3320646e, 0x3320646e};
        x[2] = Lanes{0x79622d32, 0x79622d32, 0x79622d32, 0x79622d32};
        x[3] = Lanes{0x6b206574, 0x6b206574, 0x6b206574, 0x6b206574};
        for (int w = 0; w < 8; ++w) {
            x[4 + w] = Lanes{k[w], k[w], k[w], k[w]};
        }
        x[12] = Lanes{counter, counter + 1, counter + 2, counter + 3};
        x[13] = Lanes{0, 0, 0, 0};
        x[14] = Lanes{0, 0, 0, 0};
        x[15] = Lanes{0, 0, 0, 0};
        for (int round = 0; round < 4; ++round) {   // eight rounds: four of columns and diagonals
            chacha8_quarter(x[0], x[4], x[8], x[12]);
            chacha8_quarter(x[1], x[5], x[9], x[13]);
            chacha8_quarter(x[2], x[6], x[10], x[14]);
            chacha8_quarter(x[3], x[7], x[11], x[15]);
            chacha8_quarter(x[0], x[5], x[10], x[15]);
            chacha8_quarter(x[1], x[6], x[11], x[12]);
            chacha8_quarter(x[2], x[7], x[8], x[13]);
            chacha8_quarter(x[3], x[4], x[9], x[14]);
        }
        // The key added back, and only the key
        for (int w = 0; w < 8; ++w) {
            x[4 + w] += Lanes{k[w], k[w], k[w], k[w]};
        }
        // Word w of lanes 0 and 1, then of lanes 2 and 3, little-endian:
        // the bytes as they lie in x
        for (int w = 0; w < 16; ++w) {
            out[2 * w] = uint64_t(x[w][0]) | uint64_t(x[w][1]) << 32;
            out[2 * w + 1] = uint64_t(x[w][2]) | uint64_t(x[w][3]) << 32;
        }
    }

    void ChaCha8::init(const unsigned char (&bytes)[32]) noexcept {
        uint64_t k[4];
        for (int i = 0; i < 4; ++i) {
            uint64_t w = 0;
            for (int b = 7; b >= 0; --b) {
                w = w << 8 | bytes[i * 8 + b];
            }
            k[i] = w;
        }
        init(k);
    }

    void ChaCha8::refill() noexcept {
        counter += 4;
        if (counter == 16) {
            std::memcpy(key, buffer + 28, sizeof key);
            counter = 0;
        }
        chacha8_blocks(key, counter, buffer);
        next = 0;
        end = counter == 12 ? 28 : 32;
    }
}

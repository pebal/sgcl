//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/md5.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/md5.h>
#include <sgcl/crypto/detail/paths.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::crypto::detail {
    void md5_compress(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        for (; blocks != 0; --blocks, p += 64) {
            uint32_t m[16];
            for (int i = 0; i < 16; ++i) {
                m[i] = load_le32(p + 4 * i);
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
            [&]<int... I>(std::integer_sequence<int, I...>) SGCL_CRYPTO_LAMBDA_INLINE {
                auto step = [&]<int S>(std::integral_constant<int, S>) SGCL_CRYPTO_LAMBDA_INLINE {
                    // a takes the step's sum; the four words turn one place
                    const uint32_t x = a + md5_t[S] + m[md5_word(S)];
                    uint32_t f;
                    if constexpr (S < 16) {
                        f = ((c ^ d) & b) ^ d;
                    } else if constexpr (S < 32) {
                        f = (b & d) + (c & ~d);
                    } else if constexpr (S < 48) {
                        f = b ^ c ^ d;
                    } else {
                        f = c ^ (b | ~d);
                    }
                    const uint32_t next = b + std::rotl(x + f, md5_s[(S / 16) * 4 + S % 4]);
                    a = d;
                    d = c;
                    c = b;
                    b = next;
                };
                (step(std::integral_constant<int, I>()), ...);
            }(std::make_integer_sequence<int, 64>());
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
        }
    }
}

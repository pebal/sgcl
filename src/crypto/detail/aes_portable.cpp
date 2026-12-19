//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/aes_portable.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    namespace {
        // The round keys bitsliced, in a frame of its own: what bitslice and
        // transpose_bytes8 hold of a round key (its bytes, their bits
        // transposed, its planes), in their arrays or spilled, lies in this
        // frame, which the caller clears once
        SGCL_NOINLINE void bitslice_round_keys(AesPortableKey& k, const unsigned char* round_keys, unsigned rounds) noexcept {
            unsigned char four[64];
            for (unsigned r = 0; r <= rounds; ++r) {
                for (int b = 0; b < 4; ++b) {
                    std::memcpy(four + 16 * b, round_keys + 16 * r, 16);
                }
                bitslice(four, k.rk[r]);
            }
            secure_zero(four, sizeof four);
        }

        // More than the stack bitslice_round_keys uses (Apple clang 21,
        // arm64: its frame 144 bytes, bitslice's 112 and transpose_bytes8's
        // 48 below it when they are not inlined; x86-64's hold the same arrays)
        constexpr size_t round_keys_frame = 512;
    }

    void aes_portable_load_round_keys(AesPortableKey& k, const unsigned char* round_keys, unsigned rounds) noexcept {
        k.rounds = rounds;
        bitslice_round_keys(k, round_keys, rounds);
        secure_zero_stack<round_keys_frame>();
    }
}

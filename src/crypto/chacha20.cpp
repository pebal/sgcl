//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/chacha20.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/chacha20.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::crypto {
    void chacha20::xor_key_stream(span<byte> out, span<const byte> in) {
        _check();
        const size_t n = in.size();
        if (out.size() < n) {
            throw length_error("sgcl::crypto::chacha20::xor_key_stream: the output is shorter than the input");
        }
        if (detail::inexact_overlap(out.data(), n, in.data(), n)) {
            throw invalid_argument("sgcl::crypto::chacha20::xor_key_stream: the output overlaps the input other than exactly");
        }
        const unsigned char* src = detail::bytes(in.data());
        unsigned char* dst = detail::bytes(out.data());
        size_t left = n;
        const size_t have = 64 - _used;
        if (left > have) {
            const uint64_t blocks = (left - have + 63) / 64;
            if (_counter + blocks > (uint64_t(1) << 32)) {
                throw length_error("sgcl::crypto::chacha20::xor_key_stream: past the end of the keystream (2^32 blocks)");
            }
        }
        while (left > 0 && _used < 64) {
            *dst++ = (unsigned char)(*src++ ^ _stream[_used++]);
            --left;
        }
        const size_t blocks = left / 64;
        detail::chacha_xor_blocks(_state, uint32_t(_counter), src, dst, blocks);
        _counter += blocks;
        src += blocks * 64;
        dst += blocks * 64;
        left -= blocks * 64;
        if (left > 0) {
            detail::chacha_block(_state, uint32_t(_counter), _stream);
            ++_counter;
            _used = 0;
            while (left > 0) {
                *dst++ = (unsigned char)(*src++ ^ _stream[_used++]);
                --left;
            }
        }
    }

    void chacha20::_setup(span<const byte> key, span<const byte> nonce) {
        if (nonce.size() == nonce_size) {
            detail::chacha_load(_state, detail::bytes(key.data()), detail::bytes(nonce.data()));
        } else if (nonce.size() == x_nonce_size) {
            uint32_t sub[8];
            detail::hchacha20(detail::bytes(key.data()), detail::bytes(nonce.data()), sub);
            for (int i = 0; i < 8; ++i) {
                _state.key[i] = sub[i];
            }
            detail::secure_zero(sub, sizeof sub);
            _state.nonce[0] = 0;
            _state.nonce[1] = detail::load_le32(detail::bytes(nonce.data()) + 16);
            _state.nonce[2] = detail::load_le32(detail::bytes(nonce.data()) + 20);
        } else {
            throw invalid_argument("sgcl::crypto::chacha20: a nonce of " + std::to_string(nonce.size()) + " bytes, not 12 or 24");
        }
        _keyed = true;
    }
}

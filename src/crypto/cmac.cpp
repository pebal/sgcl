//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/cmac.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/cmac.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstring>

namespace sgcl::inline v1::crypto {
    void aes_cmac::update(span<const byte> data) noexcept {
        const unsigned char* p = detail::bytes(data.data());
        size_t n = data.size();
        if (n == 0) {
            return;
        }
        if (_used + n <= 16) {
            sgcl::detail::copy_bytes(_buffer + _used, p, n);
            _used += unsigned(n);
            return;
        }
        // more than fills the buffer: the buffered block is not the last
        if (_used != 0) {
            const size_t take = 16 - _used;
            sgcl::detail::copy_bytes(_buffer + _used, p, take);
            p += take;
            n -= take;
            detail::aes_cbc_mac(_key, _chain, _buffer, 1);
        }
        // whole blocks but the last 1..16 bytes, which wait
        const size_t blocks = (n - 1) / 16;
        if (blocks != 0) {
            detail::aes_cbc_mac(_key, _chain, p, blocks);
            p += 16 * blocks;
            n -= 16 * blocks;
        }
        sgcl::detail::copy_bytes(_buffer, p, n);
        _used = unsigned(n);
    }

    auto aes_cmac::value() const noexcept -> array<byte, 16> {
        unsigned char chain[16], last[16];
        std::memcpy(chain, _chain, 16);
        // a full last block XORed with K1, a short one padded 10* and
        // XORed with K2 (the choice is the message's length, public)
        const bool full = _used == 16;
        for (unsigned i = 0; i < 16; ++i) {
            const unsigned char pad = i < _used ? _buffer[i] : i == _used ? 0x80 : 0;
            last[i] = (unsigned char)(pad ^ (full ? _k1[i] : _k2[i]));
        }
        detail::aes_cbc_mac(_key, chain, last, 1);
        array<byte, 16> out;
        std::memcpy(out.data(), chain, 16);
        detail::secure_zero(chain, sizeof chain);
        detail::secure_zero(last, sizeof last);
        return out;
    }
}

namespace sgcl::inline v1::crypto {
    void aes_cmac::_double(const unsigned char* in, unsigned char* out) noexcept {
        const unsigned char mask = (unsigned char)(0 - (in[0] >> 7));
        for (int i = 0; i < 15; ++i) {
            out[i] = (unsigned char)(in[i] << 1 | in[i + 1] >> 7);
        }
        out[15] = (unsigned char)((in[15] << 1) ^ (0x87 & mask));
    }
}

namespace sgcl::inline v1::crypto {
    void aes_cmac::_init(span<const byte> key) noexcept {
        detail::aes_setup(_key, detail::bytes(key.data()), key.size());
        unsigned char l[16] = {};
        detail::aes_encrypt_block(_key, l, l);
        _double(l, _k1);
        _double(_k1, _k2);
        detail::secure_zero(l, sizeof l);
        _key_size = key.size();
    }
}

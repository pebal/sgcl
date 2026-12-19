//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/gcm_siv.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/gcm_siv.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/polyval.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto {
    struct aes_gcm_siv::MessageKeys {
        detail::AesEncryptKey encryption{detail::AesEncryptKey::Uninitialized()};
        detail::PolyvalKey polyval;

        ~MessageKeys() {
            detail::aes_key_wipe(encryption);
            detail::secure_zero_object(polyval);
        }
    };
}

namespace sgcl::inline v1::crypto {
    void aes_gcm_siv::_derive(MessageKeys& m, const unsigned char* nonce, uint64_t blocks) const noexcept {
        // eight blocks on the instructions, their group, though four or six are used
        const size_t count = _key_size == 32 ? 6 : 4;
        unsigned char counter[16] = {};
        std::memcpy(counter + 4, nonce, 12);
        unsigned char zero[128] = {}, derived[128];
        detail::aes_ctr32le_blocks(_key, counter, zero, derived, _key.path == detail::AesPath::portable ? count : 8);
        unsigned char keys[48];
        for (size_t i = 0; i < count; ++i) {
            std::memcpy(keys + 8 * i, derived + 16 * i, 8);
        }
        const unsigned powers = blocks >= 8 ? 8 : blocks == 0 ? 1 : unsigned(blocks);
        detail::polyval_init(m.polyval, keys, _key.path, powers);
        detail::aes_setup(m.encryption, keys + 16, _key_size);
        detail::secure_zero(derived, sizeof derived);
        detail::secure_zero(keys, sizeof keys);
    }

    void aes_gcm_siv::_tag_rest(const MessageKeys& m, detail::Field& s, const unsigned char* nonce, size_t aad_size, const unsigned char* plain, size_t n, unsigned char* tag) noexcept {
        detail::polyval_padded(m.polyval, s, plain, n);
        unsigned char lengths[16];
        detail::store_le64(lengths, uint64_t(aad_size) * 8);
        detail::store_le64(lengths + 8, uint64_t(n) * 8);
        detail::polyval_blocks(m.polyval, s, lengths, 1);
        unsigned char block[16];
        detail::polyval_store(block, s);
        for (int i = 0; i < 12; ++i) {
            block[i] ^= nonce[i];
        }
        block[15] &= 0x7f;
        detail::aes_encrypt_block(m.encryption, block, tag);
        detail::secure_zero(block, sizeof block);
    }

    void aes_gcm_siv::_ctr(const MessageKeys& m, const unsigned char* tag, const unsigned char* in, size_t n, unsigned char* out) noexcept {
        unsigned char counter[16];
        std::memcpy(counter, tag, 16);
        counter[15] |= 0x80;
        const size_t whole = n / 16;
        if (whole != 0) {
            detail::aes_ctr32le_blocks(m.encryption, counter, in, out, whole);
        }
        if (n % 16 != 0) {
            unsigned char last[16] = {};
            sgcl::detail::copy_bytes(last, in + 16 * whole, n % 16);
            detail::aes_ctr32le_blocks(m.encryption, counter, last, last, 1);
            sgcl::detail::copy_bytes(out + 16 * whole, last, n % 16);
            detail::secure_zero(last, sizeof last);
        }
    }

    void aes_gcm_siv::_seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        MessageKeys m;
        _derive(m, nonce, _blocks(aad_size, n));
        unsigned char tag[16];
        detail::Field s;
        _tag_aad(m, s, aad, aad_size);
        _tag_rest(m, s, nonce, aad_size, in, n, tag);
        _ctr(m, tag, in, n, out);
        std::memcpy(out + n, tag, 16);
        detail::secure_zero_object(s);   // POLYVAL's keyed accumulator, as _open wipes it
    }

    bool aes_gcm_siv::_open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        unsigned char given[16], iv[12];
        std::memcpy(given, tag, 16);
        std::memcpy(iv, nonce, 12);
        MessageKeys m;
        _derive(m, iv, _blocks(aad_size, n));
        detail::Field s;
        _tag_aad(m, s, aad, aad_size);
        _ctr(m, given, in, n, out);
        unsigned char mine[16];
        _tag_rest(m, s, iv, aad_size, out, n, mine);
        detail::secure_zero_object(s);
        const bool ok = constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mine), 16),
                                             span<const byte>(reinterpret_cast<const byte*>(given), 16));
        detail::secure_zero(mine, sizeof mine);
        if (!ok && n != 0) {
            detail::secure_zero(out, n);
        }
        return ok;
    }
}

namespace sgcl::inline v1::crypto {
    void aes_gcm_siv::_tag_aad(const MessageKeys& m, detail::Field& s, const unsigned char* aad, size_t aad_size) noexcept {
        s = {0, 0};
        detail::polyval_padded(m.polyval, s, aad, aad_size);
    }
}

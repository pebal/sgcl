//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zip_crypt.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/zip_crypt.h>
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    constinit std::atomic<long> zip_passwords_live{0};
    constinit std::atomic<long> zip_keys_live{0};

    void zip_ctr_portable(const crypto::detail::AesPortableKey& k, uint64_t& c, uint8_t* p, size_t n) noexcept {
        for (; n; --n) {
            uint8_t block[16] = {};
            const uint64_t v = ++c;
            for (int i = 0; i < 8; ++i) {
                block[i] = uint8_t(v >> (8 * i));
            }
            uint8_t s[16];
            crypto::detail::aes_encrypt_block_portable(k, block, s);
            for (int i = 0; i < 16; ++i) {
                p[i] ^= s[i];
            }
            crypto::detail::secure_zero(s, sizeof s);
            p += 16;
        }
    }

    void zip_ctr(const crypto::detail::AesEncryptKey& k, uint64_t& c, uint8_t* p, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.path == crypto::detail::AesPath::arm64) {
            switch (k.rounds) {
                case 10: return zip_ctr_arm64<10>(k.arm64, c, p, n);
                case 12: return zip_ctr_arm64<12>(k.arm64, c, p, n);
                default: return zip_ctr_arm64<14>(k.arm64, c, p, n);
            }
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.path == crypto::detail::AesPath::x86) {
            switch (k.rounds) {
                case 10: return zip_ctr_x86<10>(k.x86, c, p, n);
                case 12: return zip_ctr_x86<12>(k.x86, c, p, n);
                default: return zip_ctr_x86<14>(k.x86, c, p, n);
            }
        }
#endif
        zip_ctr_portable(k.portable, c, p, n);
    }

    auto ZipAes::_derive(const ZipPassword& password, const uint8_t* salt, uint8_t strength, uint8_t* check) noexcept -> const Derived& {
        // the derivation's room, the thread's own: read by the constructor
        // it is called for and wiped by it
        thread_local Derived d;
        const size_t k = aes_key_size(strength);
        crypto::pbkdf2<crypto::sha1>::derive_to(span<byte>(reinterpret_cast<byte*>(d.bytes), 2 * k + 2), password.bytes(),
                                                span<const byte>(reinterpret_cast<const byte*>(salt), aes_salt_size(strength)), AesIterations);
        check[0] = d.bytes[2 * k];
        check[1] = d.bytes[2 * k + 1];
        return d;
    }

    ZipAes::ZipAes(const Derived& d, size_t k, bool portable) noexcept
    : _mac(span<const byte>(reinterpret_cast<const byte*>(d.bytes + k), k)) {
        zip_keys_live.fetch_add(1, std::memory_order_relaxed);
        if (portable) {
            _key.path = crypto::detail::AesPath::portable;
            crypto::detail::aes_setup_portable(_key.portable, d.bytes, k);
            _key.rounds = _key.portable.rounds;
        } else {
            crypto::detail::aes_setup(_key, d.bytes, k);
        }
        crypto::detail::secure_zero(const_cast<uint8_t*>(d.bytes), sizeof d.bytes);
    }

    bool zip_aes_info(const uint8_t* x, size_t n, ZipAesInfo& out) noexcept {
        size_t i = 0;
        while (i + 4 <= n) {
            uint16_t id = uint16_t(x[i] | x[i + 1] << 8), len = uint16_t(x[i + 2] | x[i + 3] << 8);
            if (i + 4 + len > n) {
                return false;
            }
            const uint8_t* d = x + i + 4;
            if (id == AesExtraId) {
                if (len < 7 || d[2] != 'A' || d[3] != 'E') {
                    return false;
                }
                out.version = uint16_t(d[0] | d[1] << 8);
                out.strength = d[4];
                out.method = uint16_t(d[5] | d[6] << 8);
                return true;
            }
            i += 4 + len;
        }
        return false;
    }
}

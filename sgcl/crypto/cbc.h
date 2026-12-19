//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// AES in cipher block chaining mode (SP 800-38A §6.2), Go's
// cipher.NewCBCEncrypter and NewCBCDecrypter: each block encrypted after
// the ciphertext before it is XORed in, the first after the IV. With
// PKCS #7's padding (RFC 5652 §6.3: 1 to 16 bytes, each the count) for a
// whole message, or over whole blocks for a format that pads itself (7z,
// PDF, TLS 1.0 and 1.1's records).
//
// Unauthenticated: whoever can change the ciphertext changes the next
// block's plaintext bit for bit, undetected, and an answer that tells a
// bad padding from a good one decrypts the whole message (the padding
// oracle). A program encrypting data takes aes_gcm; this type is for the
// formats that name CBC, with a MAC over the ciphertext checked first
// (encrypt-then-MAC). The IV must be unpredictable for each message
// (random::bytes(16)).
namespace sgcl::inline v1::crypto {
    class aes_cbc {
    public:
        static constexpr size_t block_size = 16;
        static constexpr size_t iv_size = 16;

        // The key, 16, 24 or 32 bytes, and the IV, 16 bytes; another length
        // of either is std::invalid_argument
        SGCL_API aes_cbc(span<const byte> key, span<const byte> iv);

        // The key from data: a wrong length is errc::invalid_key (the IV is
        // the program's, and a wrong one still throws)
        SGCL_INLINE_HOT static expected<aes_cbc, error> from_key(span<const byte> key, span<const byte> iv) {
            if (!detail::is_aes_key_size(key.size())) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_cbc", key.size()))));
            }
            return aes_cbc(key, iv);
        }

        aes_cbc(const aes_cbc&) = delete;
        aes_cbc& operator=(const aes_cbc&) = delete;

        SGCL_INLINE_HOT aes_cbc(aes_cbc&& other) noexcept {
            _copy(other);
            other._wipe();
        }

        SGCL_INLINE_HOT aes_cbc& operator=(aes_cbc&& other) noexcept {
            if (this != &other) {
                _copy(other);
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_cbc() {
            _wipe();
        }

        // A second cipher under the same key, at the same point of its chain
        SGCL_INLINE_HOT aes_cbc clone() const {
            _check();
            aes_cbc c;
            c._copy(*this);
            return c;
        }

        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // A new message under the same key: the chain back to iv, 16 bytes
        SGCL_INLINE_HOT void reset(span<const byte> iv) {
            _check();
            _check_iv(iv);
            std::memcpy(_chain, iv.data(), 16);
        }

        // The whole of plaintext, padded by PKCS #7 to the next whole block
        // (16 bytes of padding when it is one already), encrypted after
        // what the cipher encrypted before
        SGCL_API vector<byte> encrypt(span<const byte> plaintext);

        // ciphertext decrypted and its PKCS #7 padding taken off: the
        // plaintext, or errc::malformed for a length that is not whole
        // blocks, errc::authentication for a padding that is not PKCS #7's
        // (the last block checked whole, in a time that does not depend on
        // where it is wrong). A ciphertext of a block or more; what was
        // decrypted is zeroed when the padding is refused
        [[nodiscard]] SGCL_API expected<vector<byte>, error> decrypt(span<const byte> ciphertext);

        // in.size() bytes, whole blocks, encrypted into out, which holds at
        // least as many and may be in itself (any other overlap is
        // std::invalid_argument), the chain carried on from call to call:
        // Go's CryptBlocks. A length that is not whole blocks is
        // std::invalid_argument; a shorter out std::length_error
        SGCL_API void encrypt_blocks(span<byte> out, span<const byte> in);

        // The decryption of encrypt_blocks: eight blocks at a time on the
        // processor's AES instructions
        SGCL_API void decrypt_blocks(span<byte> out, span<const byte> in);

    private:
        detail::AesEncryptKey _key;
        detail::AesDecryptKey _dec;
        unsigned char _chain[16] = {};
        size_t _key_size = 0;

        aes_cbc() = default;

        // 1 when x is zero, 0 otherwise, with no branch
        SGCL_INLINE_HOT static uint32_t constant_time_is_zero(uint32_t x) noexcept {
            return ((x | (0u - x)) >> 31) ^ 1u;
        }

        SGCL_API static void _check_iv(span<const byte> iv);

        SGCL_API void _check_blocks(span<byte> out, span<const byte> in, const char* what) const;

        SGCL_API void _copy(const aes_cbc& o) noexcept;

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from("sgcl::crypto::aes_cbc");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_key);
            detail::secure_zero_object(_dec);
            detail::secure_zero(_chain, sizeof _chain);
            _key_size = 0;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_cbc) == 1264);
    static_assert(alignof(sgcl::crypto::aes_cbc) == 16);
}
#endif
// ABI layout end

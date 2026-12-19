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
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// AES in counter mode (SP 800-38A §6.5), the stream cipher alone: the
// encryptions of a counter block, incremented as one 128-bit big-endian
// number and wrapping at 2^128 (as Go's cipher.NewCTR and OpenSSL's
// EVP_aes_*_ctr count), XORed into the data; the same call encrypts and
// decrypts.
//
// Unauthenticated: whoever can change the ciphertext changes the plaintext
// bit for bit, undetected. A program encrypting data takes aes_gcm; this
// type is for a protocol that authenticates by other means (a MAC over the
// ciphertext, encrypt-then-MAC) and for random access into a large
// encrypted file. The key and initial counter pair must never be used for
// two messages.
namespace sgcl::inline v1::crypto {
    class aes_ctr {
    public:
        using families = sgcl::families<family::stream_cipher>;

        static constexpr size_t block_size = 16;
        static constexpr size_t iv_size = 16;

        // The key, 16, 24 or 32 bytes, and the first counter block, 16
        // bytes; another length of either is std::invalid_argument
        SGCL_API aes_ctr(span<const byte> key, span<const byte> iv);

        // The key from data: a wrong length is errc::invalid_key (the
        // initial counter is the program's, and a wrong one still throws)
        SGCL_INLINE_HOT static expected<aes_ctr, error> from_key(span<const byte> key, span<const byte> iv) {
            if (!detail::is_aes_key_size(key.size())) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_ctr", key.size()))));
            }
            return aes_ctr(key, iv);
        }

        aes_ctr(const aes_ctr&) = delete;
        aes_ctr& operator=(const aes_ctr&) = delete;

        SGCL_INLINE_HOT aes_ctr(aes_ctr&& other) noexcept {
            _copy(other);
            other._wipe();
        }

        SGCL_INLINE_HOT aes_ctr& operator=(aes_ctr&& other) noexcept {
            if (this != &other) {
                _copy(other);
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_ctr() {
            _wipe();
        }

        SGCL_INLINE_HOT aes_ctr clone() const {
            _check();
            aes_ctr c;
            c._copy(*this);
            return c;
        }

        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // in XORed with the keystream into out, which holds at least
        // in.size() bytes and may be in itself (any other overlap is
        // std::invalid_argument). Calls continue one another: two calls of
        // 10 and 20 bytes are one of 30.
        SGCL_API void xor_key_stream(span<byte> out, span<const byte> in);

        // The keystream from the start of block `block` on: the initial
        // counter plus block, as a 128-bit number
        SGCL_INLINE_HOT void seek(uint64_t block) {
            _check();
            _counter = detail::counter_add<false>(_iv, block);
            _used = 16;
            detail::secure_zero(_stream, sizeof _stream);
        }

    private:
        detail::AesEncryptKey _key;
        detail::Counter _iv = {0, 0};
        detail::Counter _counter = {0, 0};  // the next block to make
        unsigned char _stream[16] = {};     // the keystream of the last block made
        size_t _used = 16;                  // its bytes used
        size_t _key_size = 0;

        aes_ctr() = default;

        SGCL_API void _copy(const aes_ctr& o) noexcept;

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from("sgcl::crypto::aes_ctr");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_key);
            detail::secure_zero(_stream, sizeof _stream);
            _counter = _iv = {0, 0};
            _used = 16;
            _key_size = 0;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_ctr) == 1056);
    static_assert(alignof(sgcl::crypto::aes_ctr) == 16);
}
#endif
// ABI layout end

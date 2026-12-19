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
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// ChaCha20 (RFC 8439 §2.4), the stream cipher alone: a keystream XORed into
// the data, the same call encrypting and decrypting. Go's
// chacha20.NewUnauthenticatedCipher. A 12-byte nonce is RFC 8439's cipher,
// a 24-byte one XChaCha20 (the key and the first 16 bytes of the nonce
// through HChaCha20 to a new key, the last 8 bytes the nonce).
//
// Unauthenticated: whoever can change the ciphertext changes the plaintext
// bit for bit, undetected. A program encrypting data takes
// chacha20_poly1305; this type is for a protocol that authenticates by
// other means and for tests. The key and nonce pair must never be used for
// two messages.
namespace sgcl::inline v1::crypto {
    class chacha20 {
    public:
        using families = sgcl::families<family::stream_cipher>;

        static constexpr size_t key_size = 32;
        static constexpr size_t nonce_size = 12;
        static constexpr size_t x_nonce_size = 24;
        static constexpr size_t block_size = 64;

        // The key, 32 bytes, and the nonce, 12 bytes or 24 (XChaCha20);
        // another length of either is std::invalid_argument. The keystream
        // starts at block 0.
        SGCL_INLINE_HOT chacha20(span<const byte> key, span<const byte> nonce) {
            if (key.size() != key_size) {
                throw invalid_argument(detail::key_size_message("sgcl::crypto::chacha20", key.size()));
            }
            _setup(key, nonce);
        }

        // The key from data: a wrong length is errc::invalid_key (the nonce
        // is the program's, and a wrong one still throws)
        SGCL_INLINE_HOT static expected<chacha20, error> from_key(span<const byte> key, span<const byte> nonce) {
            if (key.size() != key_size) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("chacha20", key.size()))));
            }
            return chacha20(key, nonce);
        }

        chacha20(const chacha20&) = delete;
        chacha20& operator=(const chacha20&) = delete;

        SGCL_INLINE_HOT chacha20(chacha20&& other) noexcept {
            _take(other);
        }

        SGCL_INLINE_HOT chacha20& operator=(chacha20&& other) noexcept {
            if (this != &other) {
                _take(other);
            }
            return *this;
        }

        SGCL_INLINE_HOT ~chacha20() {
            _wipe();
        }

        SGCL_INLINE_HOT chacha20 clone() const {
            _check();
            chacha20 c;
            c._copy(*this);
            return c;
        }

        // in XORed with the keystream into out, which holds at least
        // in.size() bytes and may be in itself (any other overlap is
        // std::invalid_argument). Calls continue one another: two calls of
        // 10 and 20 bytes are one of 30. The keystream is 2^32 blocks
        // (256 GiB) long; a call past its end is std::length_error.
        SGCL_API void xor_key_stream(span<byte> out, span<const byte> in);

        // The keystream from the start of block `counter` on (Go's
        // SetCounter, without its refusal to go back: decrypting from the
        // middle is what a seek is for)
        SGCL_INLINE_HOT void seek(uint32_t counter) {
            _check();
            _counter = counter;
            _used = 64;
            detail::secure_zero(_stream, sizeof _stream);
        }

    private:
        detail::ChachaState _state = {};
        uint64_t _counter = 0;           // the next block to make
        unsigned char _stream[64] = {};  // the keystream of the last block made
        size_t _used = 64;               // its bytes used
        bool _keyed = false;

        chacha20() = default;

        SGCL_API void _setup(span<const byte> key, span<const byte> nonce);

        SGCL_INLINE_HOT void _copy(const chacha20& o) noexcept {
            _state = o._state;
            _counter = o._counter;
            std::memcpy(_stream, o._stream, sizeof _stream);
            _used = o._used;
            _keyed = o._keyed;
        }

        SGCL_INLINE_HOT void _take(chacha20& o) noexcept {
            _copy(o);
            o._wipe();
        }

        SGCL_INLINE_HOT void _check() const {
            if (!_keyed) {
                detail::moved_from("sgcl::crypto::chacha20");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_state);
            detail::secure_zero(_stream, sizeof _stream);
            _counter = 0;
            _used = 64;
            _keyed = false;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::chacha20) == 136);
    static_assert(alignof(sgcl::crypto::chacha20) == 8);
}
#endif
// ABI layout end

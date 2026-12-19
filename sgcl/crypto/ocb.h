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
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/aead.h>

#include <cstddef>
#include <cstdint>

// AES-OCB (RFC 7253): one AES call per block gives both secrecy and
// integrity, the blocks independent of each other, so OCB runs about as
// fast as AES in counter mode alone — the AEAD that OpenPGP (RFC 9580)
// requires of every implementation. Keys of 16, 24 or 32 bytes; nonces of
// 1 to 15 bytes, chosen per message (12 is the usual length, OpenPGP's is
// 15); tags of 16 bytes (the default), 12 or 8 (the RFC's TAGLEN of 128,
// 96, 64), the object's choice. The OCB patents were released and have
// lapsed.
//
// The nonce must never repeat under one key: a repeated nonce gives away
// the XOR of the two plaintexts' blocks and lets a forger make tags. The
// tag is over the plaintext's checksum, so open decrypts first, then
// compares the tag in constant time and zeroes what it wrote when the tag
// does not match.
//
// How it works. At the key: L_* = E(0), L_$ = 2·L_*, L_i = 2^(i+1)·L_$ in
// GF(2^128), 32 of them (512 bytes in the object), which cover the 2^32 - 1
// blocks a message may hold (max_plaintext_size). Per message: one AES
// call for the nonce (Ktop) and a shift of the "stretch" for the first
// offset; block i's offset is the previous one XORed with L_ntz(i), its
// ciphertext E(P_i ⊕ offset) ⊕ offset, and the checksum the XOR of the
// plaintext blocks; the additional data is hashed the same way (one AES
// call a block, the XOR of the results). The tag is one AES call more. On
// arm64 eight blocks go through the rounds together (AESE/AESMC, the
// offsets XORed on the vector unit beside them), on x86-64 the same with
// AES-NI, elsewhere four at a time through the bitsliced cipher. Nothing
// branches on a key or on data; the offsets' L_ntz(i) depend on the block
// index alone, which is public.
namespace sgcl::inline v1::crypto {
    class aes_ocb
    : public mixin::aead<aes_ocb> {
        friend class mixin::aead<aes_ocb>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t min_nonce_size = 1;
        static constexpr size_t max_nonce_size = 15;
        // The usual nonce's length (any of 1 to 15 is taken)
        static constexpr size_t nonce_size = 12;
        // The most a plaintext, and the additional data, hold: 2^32 - 1
        // whole blocks and a partial one, 2^36 - 1 bytes (the key's 32 L
        // values serve block indexes below 2^32)
        static constexpr uint64_t max_plaintext_size = (uint64_t(1) << 36) - 1;
        static constexpr uint64_t max_aad_size = max_plaintext_size;

        // The key, 16, 24 or 32 bytes, and the tag's length, 16, 12 or 8
        // bytes; another length of either is a broken contract,
        // std::invalid_argument. A key from data: from_key
        SGCL_API explicit aes_ocb(span<const byte> key, size_t tag_size = 16);

        // The key from data: a wrong length is errc::invalid_key (the tag's
        // length is the program's, and a wrong one still throws)
        SGCL_API static expected<aes_ocb, error> from_key(span<const byte> key, size_t tag_size = 16);

        aes_ocb(const aes_ocb&) = delete;
        aes_ocb& operator=(const aes_ocb&) = delete;

        // The object moved from is zeroed and holds no key (a call on it
        // throws std::logic_error)
        SGCL_API aes_ocb(aes_ocb&& other) noexcept;
        SGCL_API aes_ocb& operator=(aes_ocb&& other) noexcept;

        SGCL_INLINE_HOT ~aes_ocb() {
            _wipe();
        }

        SGCL_API aes_ocb clone() const;

        // 16, 24 or 32; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // The tag's length, what seal adds to a plaintext
        SGCL_INLINE_HOT size_t tag_size() const noexcept {
            return _tag;
        }

        // seal, open, seal_to, open_to: mixin/aead.h

    private:
        static constexpr const char* _name = "sgcl::crypto::aes_ocb";
        static constexpr const char* _nonce_sizes = "1 to 15";

        detail::AesEncryptKey _key;
        detail::AesDecryptKey _decrypt;
        // L_*, L_$, L_0 .. L_31, each 16 bytes in the RFC's (big-endian) order
        alignas(16) unsigned char _l[34][16] = {};
        size_t _key_size = 0;
        size_t _tag = 16;

        aes_ocb() noexcept = default;

        SGCL_API void _setup(span<const byte> key, size_t tag_size) noexcept;

        SGCL_INLINE_HOT static constexpr bool _tag_fits(size_t t) noexcept {
            return t == 16 || t == 12 || t == 8;
        }

        SGCL_INLINE_HOT static constexpr bool _nonce_fits(size_t n) noexcept {
            return n >= min_nonce_size && n <= max_nonce_size;
        }

        SGCL_INLINE_HOT size_t _tag_bytes() const noexcept {
            return _tag;
        }

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from(_name);
            }
        }

        SGCL_API void _wipe() noexcept;

        SGCL_API void _seal(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;
        SGCL_API bool _open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_ocb) == 1792);
    static_assert(alignof(sgcl::crypto::aes_ocb) == 16);
}
#endif
// ABI layout end

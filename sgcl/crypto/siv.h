//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/aead.h>

#include <cstddef>
#include <cstdint>

// AES-SIV (RFC 5297): an AEAD that survives a repeated nonce, and the
// deterministic encryption of RFC 5297 §1.3.2 when the nonce is empty.
// S2V, AES-CMAC under the first half of the key over the associated data,
// the nonce and the plaintext (each step a doubling in GF(2^128)), gives
// a synthetic IV of 16 bytes, which is both the tag and the counter of
// AES-CTR under the second half. The output is the SIV first and then the
// ciphertext (RFC 5297 §6, AEAD_AES_SIV_CMAC_256/384/512 of RFC 5116),
// unlike the other AEADs of mixin/aead.h, whose tag follows: the mixin's
// forms take the tag from the front for it (_tag_first). The nonce may be
// any length; an empty one leaves the nonce out of S2V (the deterministic
// form); the associated data is one component of S2V, also when empty.
// The output of seal_to and open_to lies apart from the nonce and the
// associated data (_inputs_apart: open runs the cipher into the output
// before S2V reads them). Two messages with
// the same plaintext, nonce and associated data seal alike; nothing else
// leaks. Its first user is NTS (RFC 8915): AEAD_AES_SIV_CMAC_256.
//
// A message costs two passes over the plaintext (the MAC, then the
// cipher), on AESE/AESMC where the processor has them, plus a CMAC of each
// other input and of a zero block; open runs the cipher first, then S2V
// over the plaintext it made, and zeroes it when the tag does not match.
// The tag is compared in constant time.
namespace sgcl::inline v1::crypto {
    class aes_siv
    : public mixin::aead<aes_siv> {
        friend class mixin::aead<aes_siv>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t tag_size = 16;
        static constexpr size_t overhead = 16;

        // 32, 48 or 64 bytes: two AES keys of 128, 192 or 256 bits, the
        // MAC's first, then the cipher's. Another length is a broken
        // contract, std::invalid_argument. A key from data: from_key
        SGCL_API explicit aes_siv(span<const byte> key);

        // The key from data: a wrong length is errc::invalid_key
        SGCL_API static expected<aes_siv, error> from_key(span<const byte> key) noexcept;

        aes_siv(const aes_siv&) = delete;
        aes_siv& operator=(const aes_siv&) = delete;

        // The object moved from is zeroed and holds no key (a call on it
        // throws std::logic_error)
        SGCL_API aes_siv(aes_siv&& other) noexcept;
        SGCL_API aes_siv& operator=(aes_siv&& other) noexcept;
        SGCL_API ~aes_siv();

        SGCL_API aes_siv clone() const;

        // 32, 48 or 64; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

    private:
        detail::AesEncryptKey _mac;   // K1, S2V's CMAC key
        detail::AesEncryptKey _ctr;   // K2, the cipher's
        unsigned char _k1[16] = {};   // CMAC's subkeys of _mac (RFC 4493 §2.3)
        unsigned char _k2[16] = {};
        size_t _key_size = 0;

        aes_siv() noexcept = default;

        SGCL_API void _check() const;
        SGCL_API void _wipe() noexcept;

        // S2V (RFC 5297 §2.4) of the associated data, the nonce (left out
        // when empty) and the plaintext: the SIV into v
        SGCL_API void _s2v(const unsigned char* aad, size_t aad_size, const unsigned char* nonce, size_t nonce_size, const unsigned char* plain, size_t n, unsigned char* v) const noexcept;

        // AES-CTR from the SIV with bits 31 and 63 (of its last 64) cleared,
        // the counter all 128 bits (RFC 5297 §2.6)
        SGCL_API void _cipher(const unsigned char* v, const unsigned char* in, size_t n, unsigned char* out) const noexcept;

        // What mixin::aead asks of the class: its name, the SIV in front,
        // a nonce of any length and no longest plaintext, the output apart
        // from the nonce and the associated data, and the two operations:
        // the SIV and the ciphertext of in into out (out == in sealed in
        // place, the plaintext moved 16 bytes on), and the plaintext of the
        // ciphertext in under the SIV tag (out == the sealed data opened in
        // place), zeroed when the SIV does not match
        static constexpr const char* _name = "sgcl::crypto::aes_siv";
        static constexpr const char* _nonce_sizes = "any";
        static constexpr bool _tag_first = true;
        static constexpr bool _inputs_apart = true;

        SGCL_INLINE_HOT static constexpr bool _nonce_fits(size_t) noexcept {
            return true;
        }

        SGCL_INLINE_HOT static constexpr uint64_t _max_plaintext_for(size_t) noexcept {
            return UINT64_MAX;
        }

        SGCL_API void _seal(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;

        SGCL_API bool _open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size,
                            unsigned char* out) const noexcept;
    };
}

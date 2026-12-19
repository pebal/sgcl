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
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/aead.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// AES-GCM-SIV (RFC 8452): an AEAD that survives a repeated nonce. The tag
// is a PRF of the nonce, the AAD and the plaintext (POLYVAL under a key of
// the message, then AES), and the plaintext is encrypted in counter mode
// from the tag: two messages under one key and one nonce give away only
// whether they were the same, where AES-GCM gives away the authentication
// key. The keys of each message — POLYVAL's and the encryption's — are
// derived from the key and the nonce (§4), so a nonce still should not
// repeat, but random nonces of 12 bytes are safe for far more messages
// under one key than under GCM (the bounds of RFC 8452 §9). Keys of
// 128 or 256 bits; Google Tink's, and the AEAD of what may encrypt one
// value twice: sessions, keys wrapped, deterministic records.
//
// Each message costs, beside the work of GCM, the derivation of its two
// keys (four or six AES blocks) and the key schedule of its encryption key;
// short messages pay for that. The tag is over the plaintext, so open
// decrypts first and zeroes what it wrote when the tag does not match.
//
// On arm64 POLYVAL runs on PMULL, eight blocks per reduction, and AES on
// AESE/AESMC, eight blocks at a time (src/crypto/detail/polyval.h, aes_modes.h).
namespace sgcl::inline v1::crypto::detail {
    struct Field;   // sgcl/crypto/detail/ghash.h
}

namespace sgcl::inline v1::crypto {
    class aes_gcm_siv
    : public mixin::aead<aes_gcm_siv> {
        friend class mixin::aead<aes_gcm_siv>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t nonce_size = 12;
        static constexpr size_t tag_size = 16;
        static constexpr size_t overhead = 16;

        // RFC 8452 §6: at most 2^36 bytes of plaintext and of AAD (a
        // longer AAD is std::length_error at seal, errc::authentication at
        // open, mixin/aead.h)
        static constexpr uint64_t max_plaintext_size = uint64_t(1) << 36;
        static constexpr uint64_t max_aad_size = uint64_t(1) << 36;

        // The key, 16 or 32 bytes (RFC 8452 has no AES-192); another length
        // is a broken contract, std::invalid_argument. A key from data:
        // from_key
        SGCL_INLINE_HOT explicit aes_gcm_siv(span<const byte> key) {
            if (!_key_fits(key.size())) {
                throw invalid_argument(_size_message(key.size()));
            }
            detail::aes_setup(_key, detail::bytes(key.data()), key.size());
            _key_size = key.size();
        }

        // The key from data: a wrong length is errc::invalid_key
        SGCL_INLINE_HOT static expected<aes_gcm_siv, error> from_key(span<const byte> key) noexcept {
            if (!_key_fits(key.size())) {
                return unexpected(error(errc::invalid_key, 0, string(_size_message(key.size()))));
            }
            return aes_gcm_siv(key);
        }

        aes_gcm_siv(const aes_gcm_siv&) = delete;
        aes_gcm_siv& operator=(const aes_gcm_siv&) = delete;

        // The object moved from is zeroed and holds no key (a call on it
        // throws std::logic_error)
        SGCL_INLINE_HOT aes_gcm_siv(aes_gcm_siv&& other) noexcept
        : _key(other._key), _key_size(other._key_size) {
            other._wipe();
        }

        SGCL_INLINE_HOT aes_gcm_siv& operator=(aes_gcm_siv&& other) noexcept {
            if (this != &other) {
                _key = other._key;
                _key_size = other._key_size;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_gcm_siv() {
            _wipe();
        }

        SGCL_INLINE_HOT aes_gcm_siv clone() const {
            _check();
            return aes_gcm_siv(*this, 0);
        }

        // 16 or 32; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // seal, open, seal_to, open_to: mixin/aead.h

    private:
        static constexpr const char* _name = "sgcl::crypto::aes_gcm_siv";

        detail::AesEncryptKey _key;   // the key-generating key
        size_t _key_size = 0;

        SGCL_INLINE_HOT aes_gcm_siv(const aes_gcm_siv& other, int) noexcept
        : _key(other._key), _key_size(other._key_size) {
        }

        SGCL_INLINE_HOT static bool _key_fits(size_t n) noexcept {
            return n == 16 || n == 32;
        }

        static std::string _size_message(size_t n) {
            return "sgcl::crypto::aes_gcm_siv: a key of " + std::to_string(n) + " bytes, not 16 or 32";
        }

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from(_name);
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_key);
            _key_size = 0;
        }

        // The keys of a message (§4): AES of the blocks LE32(i) || nonce,
        // i = 0..3 (5 for a key of 32 bytes), the first eight bytes of
        // each; POLYVAL's key of the first two, the encryption key of the
        // rest
        struct MessageKeys;   // src/crypto/gcm_siv.cpp (the library's alone)

        SGCL_API void _derive(MessageKeys& m, const unsigned char* nonce, uint64_t blocks) const noexcept;

        // POLYVAL of the padded AAD, the padded plaintext and the lengths
        // in bits; XORed with the nonce, its top bit cleared, through AES:
        // the tag. In two halves, the AAD's into s (from {0, 0}) and then
        // the rest, so that open reads the AAD before it writes the
        // plaintext, which may lie over it
        SGCL_API static void _tag_aad(const MessageKeys& m, detail::Field& s, const unsigned char* aad, size_t aad_size) noexcept;

        SGCL_API static void _tag_rest(const MessageKeys& m, detail::Field& s, const unsigned char* nonce, size_t aad_size, const unsigned char* plain, size_t n, unsigned char* tag) noexcept;

        // Counter mode from the tag with its top bit set, the counter its
        // first 32 bits little-endian (§4)
        SGCL_API static void _ctr(const MessageKeys& m, const unsigned char* tag, const unsigned char* in, size_t n, unsigned char* out) noexcept;

        static uint64_t _blocks(size_t aad_size, size_t n) noexcept {
            return (uint64_t(aad_size) + 15) / 16 + (uint64_t(n) + 15) / 16 + 1;
        }

        SGCL_API void _seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;

        // The tag, the nonce and the AAD are read before the first byte of
        // out is written: out may lie over the AAD or the nonce (a record
        // [aad | nonce | ciphertext | tag] opened into a buffer that begins
        // at the AAD), as the mixin checks out against the sealed data only
        SGCL_API bool _open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;
    };
}

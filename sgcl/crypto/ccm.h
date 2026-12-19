//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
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

// AES-CCM (RFC 3610, SP 800-38C): counter mode for secrecy and CBC-MAC for
// integrity, under one AES key of 128, 192 or 256 bits — the AEAD of
// Bluetooth LE (a nonce of 13 bytes, a tag of 4), Matter and Thread (13 and
// 16), Zigbee and 802.15.4, and TLS's CCM suites (12 and 16, CCM_8: 12 and
// 8). The tag's length is the object's (4, 6, ..., 16 bytes, 16 by
// default); the nonce is any of 7 to 13 bytes, chosen per message, and its
// length sets the most a message holds: 2^(8(15 - n)) - 1 bytes, 65535
// under a nonce of 13.
//
// The nonce must never repeat under one key: a repeated nonce gives the
// XOR of the two plaintexts. The tag is over the plaintext, so open
// decrypts first, then compares the tag in constant time and zeroes what
// it wrote when the tag does not match.
//
// The chain of CBC-MAC waits for each block before the next, so CCM costs
// about what CBC's encryption costs; on arm64 the counter blocks run eight
// at a time on AESE/AESMC in the same loop as the chain, which hides them
// behind it (detail/aes_modes.h).
namespace sgcl::inline v1::crypto {
    class aes_ccm
    : public mixin::aead<aes_ccm> {
        friend class mixin::aead<aes_ccm>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t min_nonce_size = 7;
        static constexpr size_t max_nonce_size = 13;

        // The key, 16, 24 or 32 bytes, and the tag's length, an even
        // number of 4 to 16 bytes; another length of either is a broken
        // contract, std::invalid_argument. A key from data: from_key
        SGCL_INLINE_HOT explicit aes_ccm(span<const byte> key, size_t tag_size = 16) {
            if (!detail::is_aes_key_size(key.size())) {
                throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_ccm", key.size()));
            }
            if (!_tag_fits(tag_size)) {
                throw invalid_argument("sgcl::crypto::aes_ccm: a tag of " + std::to_string(tag_size) + " bytes, not 4, 6, 8, 10, 12, 14 or 16");
            }
            detail::aes_setup(_key, detail::bytes(key.data()), key.size());
            _key_size = key.size();
            _tag = tag_size;
        }

        // The key from data: a wrong length is errc::invalid_key (the tag's
        // length is the program's, and a wrong one still throws)
        SGCL_INLINE_HOT static expected<aes_ccm, error> from_key(span<const byte> key, size_t tag_size = 16) {
            if (!detail::is_aes_key_size(key.size())) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_ccm", key.size()))));
            }
            return aes_ccm(key, tag_size);
        }

        aes_ccm(const aes_ccm&) = delete;
        aes_ccm& operator=(const aes_ccm&) = delete;

        // The object moved from is zeroed and holds no key (a call on it
        // throws std::logic_error)
        SGCL_INLINE_HOT aes_ccm(aes_ccm&& other) noexcept
        : _key(other._key), _key_size(other._key_size), _tag(other._tag) {
            other._wipe();
        }

        SGCL_INLINE_HOT aes_ccm& operator=(aes_ccm&& other) noexcept {
            if (this != &other) {
                _key = other._key;
                _key_size = other._key_size;
                _tag = other._tag;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_ccm() {
            _wipe();
        }

        SGCL_INLINE_HOT aes_ccm clone() const {
            _check();
            return aes_ccm(*this, 0);
        }

        // 16, 24 or 32; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // The tag's length, what seal adds to a plaintext
        SGCL_INLINE_HOT size_t tag_size() const noexcept {
            return _tag;
        }

        // The most plaintext under a nonce of nonce_size bytes (7..13):
        // 2^(8(15 - nonce_size)) - 1, the length field's room
        SGCL_INLINE_HOT static constexpr uint64_t max_plaintext_size(size_t nonce_size) noexcept {
            const size_t q = 15 - nonce_size;
            return q >= 8 ? ~uint64_t(0) : (uint64_t(1) << (8 * q)) - 1;
        }

        // seal, open, seal_to, open_to: mixin/aead.h

    private:
        static constexpr const char* _name = "sgcl::crypto::aes_ccm";
        static constexpr const char* _nonce_sizes = "7 to 13";

        detail::AesEncryptKey _key;
        size_t _key_size = 0;
        size_t _tag = 16;

        SGCL_INLINE_HOT aes_ccm(const aes_ccm& other, int) noexcept
        : _key(other._key), _key_size(other._key_size), _tag(other._tag) {
        }

        SGCL_INLINE_HOT static constexpr bool _tag_fits(size_t t) noexcept {
            return t >= 4 && t <= 16 && t % 2 == 0;
        }

        SGCL_INLINE_HOT static constexpr bool _nonce_fits(size_t n) noexcept {
            return n >= min_nonce_size && n <= max_nonce_size;
        }

        SGCL_INLINE_HOT static constexpr uint64_t _max_plaintext_for(size_t nonce_size) noexcept {
            return max_plaintext_size(nonce_size);
        }

        SGCL_INLINE_HOT size_t _tag_bytes() const noexcept {
            return _tag;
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

        // CBC-MAC over bytes that need not come in whole blocks: what
        // fills a block goes through the chain, the rest waits
        struct Mac {
            const detail::AesEncryptKey& key;
            unsigned char chain[16] = {};
            unsigned char block[16] = {};
            size_t used = 0;

            SGCL_API void feed(const unsigned char* p, size_t n) noexcept;

            // The waiting bytes padded with zeros to a block
            SGCL_API void pad() noexcept;

            SGCL_API ~Mac();
        };

        // B0, the encoded length of the AAD and the AAD (SP 800-38C A.2.1,
        // A.2.2) through the chain; the counter block of i = 0, A0
        SGCL_API void _start(Mac& mac, const unsigned char* nonce, size_t nonce_size, uint64_t n, const unsigned char* aad, size_t aad_size, unsigned char* a0) const noexcept;

        // The plaintext's or the ciphertext's n bytes from in to out, the
        // plaintext through the chain; the tag (the chain's last value under
        // the encryption of A0) to tag
        template<bool Encrypt>
        void _crypt(Mac& mac, const unsigned char* a0, const unsigned char* in, size_t n, unsigned char* out, unsigned char* tag) const noexcept {
            detail::Counter ctr = {detail::load_be64(a0), detail::load_be64(a0 + 8)};
            const detail::Counter first = ctr;
            ctr = detail::counter_add<false>(ctr, 1);
            const size_t whole = n / 16;
            if (whole != 0) {
                detail::aes_ccm_blocks<Encrypt>(_key, ctr, mac.chain, in, out, whole);
            }
            const size_t rest = n % 16;
            unsigned char s[16];
            if (rest != 0) {
                unsigned char x[16] = {};
                detail::store_counter(s, ctr);
                detail::aes_encrypt_block(_key, s, s);
                sgcl::detail::copy_bytes(x, in + 16 * whole, rest);
                for (size_t i = 0; i < rest; ++i) {
                    out[16 * whole + i] = (unsigned char)(x[i] ^ s[i]);
                }
                if constexpr (!Encrypt) {
                    for (size_t i = 0; i < rest; ++i) {
                        x[i] = (unsigned char)(x[i] ^ s[i]);
                    }
                }
                detail::aes_cbc_mac(_key, mac.chain, x, 1);
                detail::secure_zero(x, sizeof x);
            }
            detail::store_counter(s, first);
            detail::aes_encrypt_block(_key, s, s);
            for (size_t i = 0; i < _tag; ++i) {
                tag[i] = (unsigned char)(mac.chain[i] ^ s[i]);
            }
            detail::secure_zero(s, sizeof s);
        }

        SGCL_INLINE_HOT void _seal(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            Mac mac{_key};
            unsigned char a0[16];
            _start(mac, nonce, nonce_size, n, aad, aad_size, a0);
            _crypt<true>(mac, a0, in, n, out, out + n);
        }

        SGCL_API bool _open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept;
    };
}

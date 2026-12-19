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
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// AES key wrap (RFC 3394, SP 800-38F's KW) and key wrap with padding
// (RFC 5649, KWP): a key encrypted under a key-encryption key with an
// integrity check, deterministic, for keys and nothing else — JOSE's
// A128KW and A256KW, CMS's KEK recipients, PKCS #11, the key stores of
// cloud KMSs. Six passes over the key's 64-bit halves, each step one AES
// encryption of a check register and one half, the step's number XORed
// into the register; unwrapping runs them back and checks that the
// register came out as it started: RFC 3394's A6A6A6A6A6A6A6A6, or RFC
// 5649's A65959A6 and the key's length, its padding zeros.
//
// The key-encryption key is held as an aes key is: in the object,
// move-only, zeroed when it goes. What is unwrapped is a key, and comes as
// a secret_bytes.
namespace sgcl::inline v1::crypto {
    namespace detail {
        inline constexpr uint64_t kw_iv = 0xA6A6A6A6A6A6A6A6ull;
        inline constexpr uint32_t kwp_iv = 0xA65959A6u;

        // W of RFC 3394 §2.2.1 over n >= 2 halves in r (64-bit, big-endian
        // bytes), the register a; in place
        SGCL_API void kw_wrap(const AesEncryptKey& k, uint64_t& a, unsigned char* r, size_t n) noexcept;

        // W^-1 of RFC 3394 §2.2.2
        SGCL_API void kw_unwrap(const AesEncryptKey& k, const AesDecryptKey& d, uint64_t& a, unsigned char* r, size_t n) noexcept;

        // 1 when x is zero, 0 otherwise, with no branch
        SGCL_INLINE_HOT uint64_t kw_is_zero(uint64_t x) noexcept {
            return ((x | (0 - x)) >> 63) ^ 1;
        }
    }

    class aes_kw {
    public:
        // The key-encryption key, 16, 24 or 32 bytes; another length is
        // std::invalid_argument
        SGCL_INLINE_HOT explicit aes_kw(span<const byte> kek) {
            if (!detail::is_aes_key_size(kek.size())) {
                throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_kw", kek.size()));
            }
            _setup(kek);
        }

        // The key from data: a wrong length is errc::invalid_key
        SGCL_INLINE_HOT static expected<aes_kw, error> from_key(span<const byte> kek) noexcept {
            if (!detail::is_aes_key_size(kek.size())) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_kw", kek.size()))));
            }
            return aes_kw(kek);
        }

        aes_kw(const aes_kw&) = delete;
        aes_kw& operator=(const aes_kw&) = delete;

        SGCL_INLINE_HOT aes_kw(aes_kw&& other) noexcept
        : _enc(other._enc), _dec(other._dec), _key_size(other._key_size) {
            other._wipe();
        }

        SGCL_INLINE_HOT aes_kw& operator=(aes_kw&& other) noexcept {
            if (this != &other) {
                _enc = other._enc;
                _dec = other._dec;
                _key_size = other._key_size;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_kw() {
            _wipe();
        }

        SGCL_INLINE_HOT aes_kw clone() const {
            _check();
            aes_kw c;
            c._enc = _enc;
            c._dec = _dec;
            c._key_size = _key_size;
            return c;
        }

        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // RFC 3394: key, 16 bytes or more and a multiple of 8 (another
        // length is std::invalid_argument), wrapped into key.size() + 8 bytes
        SGCL_API vector<byte> wrap(span<const byte> key) const;

        // The key wrap() wrapped: errc::malformed for a length that is not
        // 24 bytes or more and a multiple of 8, errc::authentication when
        // the check register does not come out as it started (another
        // key-encryption key, a changed byte)
        [[nodiscard]] SGCL_API expected<secret_bytes, error> unwrap(span<const byte> wrapped) const;

        // RFC 5649: a key of any length from 1 byte to 2^32 - 1 (nothing,
        // or more, is std::invalid_argument), padded with zeros to whole
        // halves and wrapped with its length in the check register
        SGCL_API vector<byte> wrap_padded(span<const byte> key) const;

        // The key wrap_padded() wrapped: errc::malformed for a length that
        // is not 16 bytes or more and a multiple of 8, errc::authentication
        // when the register's constant, the length it holds or the padding
        // zeros are wrong (all checked, one error whichever failed)
        [[nodiscard]] SGCL_API expected<secret_bytes, error> unwrap_padded(span<const byte> wrapped) const;

    private:
        detail::AesEncryptKey _enc;
        detail::AesDecryptKey _dec;
        size_t _key_size = 0;

        aes_kw() = default;

        static expected<secret_bytes, error> _refused() noexcept {
            return unexpected(error(errc::authentication, "sgcl::crypto::aes_kw: the wrapped key does not check: another key-encryption key, or changed"));
        }

        SGCL_INLINE_HOT void _setup(span<const byte> kek) noexcept {
            detail::aes_setup(_enc, detail::bytes(kek.data()), kek.size());
            detail::aes_setup_decrypt(_dec, _enc);
            _key_size = kek.size();
        }

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from("sgcl::crypto::aes_kw");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_enc);
            detail::secure_zero_object(_dec);
            _key_size = 0;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_kw) == 1248);
    static_assert(alignof(sgcl::crypto::aes_kw) == 16);
}
#endif
// ABI layout end

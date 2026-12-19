//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>

#include <cstddef>
#include <cstring>

// AES-CMAC (RFC 4493, SP 800-38B): a tag of 16 bytes over a message under
// an AES key of 128, 192 or 256 bits — the MAC of EAX and SIV, of the KDFs
// of SP 800-108 in counter mode, of LoRaWAN's and Bluetooth's messages, of
// IKEv2 and of Matter. CBC-MAC with a zero IV whose last block is XORed with
// one of two subkeys derived from the key (K1 when the message fills its
// last block, K2 after the padding 10* otherwise), so that no message is a
// prefix of another's MAC.
//
// The shape of hmac<H>, a hasher of the hash module with a key
// (hash::mixin::hasher): update() takes bytes and text, value() is the tag
// and the MAC goes on, verify() compares a tag in constant time, of(data,
// key) is the one-shot. The key schedule and the subkeys are secret: the
// object is move-only (clone() for a copy) and zeroes them when it goes.
//
// The last block of what came in waits in the object, full or not, until
// more comes (it is then not the last) or value() is asked: so value() is
// one block's encryption on a copy of the chain. On arm64 the chain runs
// on AESE/AESMC with the round keys in registers (detail/aes_modes.h).
namespace sgcl::inline v1::crypto {
    class aes_cmac : public hash::mixin::hasher<aes_cmac> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 16;
        static constexpr size_t block_size = 16;

        // The key, 16, 24 or 32 bytes; any other length is a broken
        // contract, std::invalid_argument. A key from data: from_key
        SGCL_INLINE_HOT explicit aes_cmac(span<const byte> key) {
            if (!detail::is_aes_key_size(key.size())) {
                throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_cmac", key.size()));
            }
            _init(key);
        }

        // The key from data: a wrong length is errc::invalid_key
        SGCL_INLINE_HOT static expected<aes_cmac, error> from_key(span<const byte> key) noexcept {
            if (!detail::is_aes_key_size(key.size())) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_cmac", key.size()))));
            }
            return aes_cmac(key);
        }

        aes_cmac(const aes_cmac&) = delete;
        aes_cmac& operator=(const aes_cmac&) = delete;

        // The object moved from is zeroed and holds no key: clone() on it
        // throws std::logic_error, verify() on it is false
        SGCL_INLINE_HOT aes_cmac(aes_cmac&& other) noexcept {
            _take(other);
        }

        SGCL_INLINE_HOT aes_cmac& operator=(aes_cmac&& other) noexcept {
            if (this != &other) {
                _take(other);
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_cmac() {
            _wipe();
        }

        // A second MAC under the same key, at the same point of its message
        SGCL_INLINE_HOT aes_cmac clone() const {
            _check();
            aes_cmac c;
            c._copy(*this);
            return c;
        }

        // 16, 24 or 32; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        SGCL_API void update(span<const byte> data) noexcept;

        // The tag of the message so far; the MAC goes on. On an object
        // moved from, the tag of nothing under no key: zeros, of no use
        SGCL_API array<byte, 16> value() const noexcept;

        SGCL_INLINE_HOT array<byte, 16> digest() const noexcept {
            return value();
        }

        // As just made with the key: the message dropped
        SGCL_INLINE_HOT void reset() noexcept {
            std::memset(_chain, 0, 16);
            detail::secure_zero(_buffer, sizeof _buffer);
            _used = 0;
        }

        // Whether tag is the tag of the message so far, compared in
        // constant time: what a received tag is checked with, never ==. A
        // tag of another length than 16 is false (a protocol with a
        // truncated tag compares value()'s first bytes by
        // constant_time::equal itself). On an object moved from every tag
        // is false: its zeroed key schedule gives a tag anyone can compute
        [[nodiscard]] SGCL_INLINE_HOT bool verify(span<const byte> tag) const noexcept {
            if (_key_size == 0) {
                return false;
            }
            array<byte, 16> mine = value();
            const bool ok = constant_time::equal(mine, tag);
            detail::secure_zero(mine.data(), mine.size());
            return ok;
        }

        // The tag of data under key in one call, the data first, as hmac's
        SGCL_INLINE_HOT static array<byte, 16> of(span<const byte> data, span<const byte> key) {
            aes_cmac mac(key);
            mac.update(data);
            return mac.value();
        }

    private:
        detail::AesEncryptKey _key;
        unsigned char _k1[16] = {};
        unsigned char _k2[16] = {};
        unsigned char _chain[16] = {};
        unsigned char _buffer[16] = {};
        unsigned _used = 0;
        size_t _key_size = 0;

        aes_cmac() noexcept = default;

        // The subkeys (RFC 4493 §2.3): L = AES(K, 0), K1 = L·x, K2 = K1·x
        // in GF(2^128) as a big-endian number, 0x87 into the last byte when
        // the top bit leaves, through a mask
        SGCL_API static void _double(const unsigned char* in, unsigned char* out) noexcept;

        SGCL_API void _init(span<const byte> key) noexcept;

        SGCL_INLINE_HOT void _copy(const aes_cmac& other) noexcept {
            _key = other._key;
            std::memcpy(_k1, other._k1, 16);
            std::memcpy(_k2, other._k2, 16);
            std::memcpy(_chain, other._chain, 16);
            std::memcpy(_buffer, other._buffer, 16);
            _used = other._used;
            _key_size = other._key_size;
        }

        SGCL_INLINE_HOT void _take(aes_cmac& other) noexcept {
            _copy(other);
            other._wipe();
        }

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from("sgcl::crypto::aes_cmac");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_key);
            detail::secure_zero(_k1, sizeof _k1);
            detail::secure_zero(_k2, sizeof _k2);
            detail::secure_zero(_chain, sizeof _chain);
            detail::secure_zero(_buffer, sizeof _buffer);
            _used = 0;
            _key_size = 0;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_cmac) == 1072);
    static_assert(alignof(sgcl::crypto::aes_cmac) == 16);
}
#endif
// ABI layout end

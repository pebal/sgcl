//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// AES-XTS (IEEE 1619-2018, SP 800-38E): the encryption of disks and of
// files read at random, Go's golang.org/x/crypto/xts. A data unit — a
// sector, a block of a file — is encrypted under its number (the tweak)
// to as many bytes as it had: nothing is added, so the ciphertext takes the
// plaintext's place, and any unit is read or written without the others.
// Each block is XORed with the encryption of the tweak, times x once more
// for each block of the unit, before and after AES; a last block that is
// not whole steals the end of the block before it (ciphertext stealing,
// §5.3.2), so a unit is any length from 16 bytes.
//
// Not authenticated: whoever writes the disk can put back an older
// ciphertext of a unit, or change a block to noise that decrypts to other
// noise. What XTS gives is that the same plaintext at two places, or at
// one place twice, encrypts to unrelated bytes block by block — within a
// unit, a block changed changes only that block of the ciphertext. Where
// integrity matters, a MAC or an AEAD per unit is the answer.
//
// The key is two AES keys in one buffer, the data's first and the tweak's
// second (32 bytes for AES-128, 48 for AES-192, 64 for AES-256), as
// OpenSSL, dm-crypt and Go take it; two equal halves are refused, as
// SP 800-38E asks. On arm64 eight blocks go through AESE/AESMC (AESD/AESIMC
// to decrypt) together (detail/aes_modes.h).
namespace sgcl::inline v1::crypto {
    class aes_xts {
    public:
        static constexpr size_t block_size = 16;

        // The longest data unit, 2^20 blocks (IEEE 1619-2018 §5.1)
        static constexpr size_t max_unit_size = size_t(1) << 24;

        // The key, 32, 48 or 64 bytes, two AES keys; another length, or
        // two equal halves, is a broken contract, std::invalid_argument. A
        // key from data: from_key
        SGCL_INLINE_HOT explicit aes_xts(span<const byte> key) {
            if (!_key_fits(key.size())) {
                throw invalid_argument(_size_message(key.size()));
            }
            if (_halves_equal(key)) {
                throw invalid_argument("sgcl::crypto::aes_xts: the data key and the tweak key are the same");
            }
            _setup(key);
        }

        // The key from data: a wrong length or equal halves is
        // errc::invalid_key
        SGCL_API static expected<aes_xts, error> from_key(span<const byte> key) noexcept;

        aes_xts(const aes_xts&) = delete;
        aes_xts& operator=(const aes_xts&) = delete;

        // The object moved from is zeroed and holds no key (a call on it
        // throws std::logic_error)
        SGCL_INLINE_HOT aes_xts(aes_xts&& other) noexcept
        : _key(other._key), _key_size(other._key_size) {
            other._wipe();
        }

        SGCL_INLINE_HOT aes_xts& operator=(aes_xts&& other) noexcept {
            if (this != &other) {
                _key = other._key;
                _key_size = other._key_size;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~aes_xts() {
            _wipe();
        }

        SGCL_INLINE_HOT aes_xts clone() const {
            _check();
            aes_xts c;
            c._key = _key;
            c._key_size = _key_size;
            return c;
        }

        // The whole key's length, 32, 48 or 64; 0 after a move
        SGCL_INLINE_HOT size_t key_size() const noexcept {
            return _key_size;
        }

        // The data unit numbered sector, encrypted to as many bytes: the
        // tweak is the number little-endian in 16 bytes (dm-crypt's plain64,
        // Go's xts). A unit of fewer than 16 bytes is std::invalid_argument,
        // of more than max_unit_size std::length_error
        SGCL_INLINE_HOT vector<byte> encrypt(span<const byte> unit, uint64_t sector) const {
            vector<byte> out(unit.size());
            encrypt_to(out, unit, sector);
            return out;
        }

        SGCL_INLINE_HOT vector<byte> decrypt(span<const byte> unit, uint64_t sector) const {
            vector<byte> out(unit.size());
            decrypt_to(out, unit, sector);
            return out;
        }

        // Into the caller's buffer, which holds at least unit.size() bytes
        // and may be unit itself (any other overlap is
        // std::invalid_argument)
        SGCL_INLINE_HOT void encrypt_to(span<byte> out, span<const byte> unit, uint64_t sector) const {
            unsigned char tweak[16] = {};
            detail::store_le64(tweak, sector);
            _crypt<true>(out, unit, tweak, "encrypt_to");
        }

        SGCL_INLINE_HOT void decrypt_to(span<byte> out, span<const byte> unit, uint64_t sector) const {
            unsigned char tweak[16] = {};
            detail::store_le64(tweak, sector);
            _crypt<false>(out, unit, tweak, "decrypt_to");
        }

        // The same under a tweak of 16 bytes given as they are: a format
        // whose tweak is not a sector's number
        SGCL_INLINE_HOT void encrypt_to(span<byte> out, span<const byte> unit, const array<byte, 16>& tweak) const {
            _crypt<true>(out, unit, detail::bytes(tweak.data()), "encrypt_to");
        }

        SGCL_INLINE_HOT void decrypt_to(span<byte> out, span<const byte> unit, const array<byte, 16>& tweak) const {
            _crypt<false>(out, unit, detail::bytes(tweak.data()), "decrypt_to");
        }

    private:
        detail::XtsKey _key;
        size_t _key_size = 0;

        aes_xts() noexcept = default;

        SGCL_INLINE_HOT static bool _key_fits(size_t n) noexcept {
            return n == 32 || n == 48 || n == 64;
        }

        static std::string _size_message(size_t n) {
            return "sgcl::crypto::aes_xts: a key of " + std::to_string(n) + " bytes, not 32, 48 or 64";
        }

        SGCL_INLINE_HOT static bool _halves_equal(span<const byte> key) noexcept {
            const size_t h = key.size() / 2;
            return constant_time::equal(span<const byte>(key.data(), h), span<const byte>(key.data() + h, h));
        }

        SGCL_API void _setup(span<const byte> key) noexcept;

        SGCL_INLINE_HOT void _check() const {
            if (_key_size == 0) {
                detail::moved_from("sgcl::crypto::aes_xts");
            }
        }

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_key);
            _key_size = 0;
        }

        template<bool Encrypt>
        void _crypt(span<byte> out, span<const byte> unit, const unsigned char* tweak_in, const char* what) const {
            _check();
            const size_t n = unit.size();
            if (n < 16) {
                throw invalid_argument(std::string("sgcl::crypto::aes_xts::") + what + ": a data unit of " + std::to_string(n) + " bytes, fewer than a block");
            }
            if (n > max_unit_size) {
                throw length_error(std::string("sgcl::crypto::aes_xts::") + what + ": a data unit longer than 2^20 blocks");
            }
            if (out.size() < n) {
                throw length_error(std::string("sgcl::crypto::aes_xts::") + what + ": the output is shorter than the data unit");
            }
            if (detail::inexact_overlap(out.data(), n, unit.data(), n)) {
                throw invalid_argument(std::string("sgcl::crypto::aes_xts::") + what + ": the output overlaps the data unit other than exactly");
            }
            const unsigned char* in = detail::bytes(unit.data());
            unsigned char* dst = detail::bytes(out.data());
            unsigned char t[16];
            detail::aes_encrypt_block(_key.tweak, tweak_in, t);
            const size_t m = n / 16, r = n % 16;
            if (r == 0) {
                detail::aes_xts_blocks<Encrypt>(_key, t, in, dst, m);
                detail::secure_zero(t, sizeof t);
                return;
            }
            // the whole blocks before the last whole one, and then the
            // stealing (§5.3.2, §5.4.2)
            if (m > 1) {
                detail::aes_xts_blocks<Encrypt>(_key, t, in, dst, m - 1);
            }
            const unsigned char* last_in = in + 16 * (m - 1);
            unsigned char* last_out = dst + 16 * (m - 1);
            unsigned char cc[16], pp[16];
            if constexpr (Encrypt) {
                // CC: the last whole block under its tweak; its first r bytes
                // are the partial block's ciphertext, its rest is stolen
                detail::aes_xts_blocks<true>(_key, t, last_in, cc, 1);
                sgcl::detail::copy_bytes(pp, last_in + 16, r);
                sgcl::detail::copy_bytes(pp + r, cc + r, 16 - r);
                sgcl::detail::copy_bytes(last_out + 16, cc, r);
                detail::aes_xts_blocks<true>(_key, t, pp, last_out, 1);
            } else {
                // the last whole block decrypts under the tweak after its own
                unsigned char t_next[16];
                std::memcpy(t_next, t, 16);
                uint64_t lo = detail::load_le64(t_next), hi = detail::load_le64(t_next + 8);
                detail::xts_double(lo, hi);
                detail::store_le64(t_next, lo);
                detail::store_le64(t_next + 8, hi);
                detail::aes_xts_blocks<false>(_key, t_next, last_in, pp, 1);
                sgcl::detail::copy_bytes(cc, last_in + 16, r);
                sgcl::detail::copy_bytes(cc + r, pp + r, 16 - r);
                sgcl::detail::copy_bytes(last_out + 16, pp, r);
                detail::aes_xts_blocks<false>(_key, t, cc, last_out, 1);
                detail::secure_zero(t_next, sizeof t_next);
            }
            detail::secure_zero(cc, sizeof cc);
            detail::secure_zero(pp, sizeof pp);
            detail::secure_zero(t, sizeof t);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::aes_xts) == 2240);
    static_assert(alignof(sgcl::crypto::aes_xts) == 16);
}
#endif
// ABI layout end

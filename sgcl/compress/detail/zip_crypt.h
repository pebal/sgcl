//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/hash/detail/crc.h>
#include <sgcl/core/detail/bytes.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

// The two encryptions of zip the module reads, one of which it writes.
//
// WinZip AES (AE-1 and AE-2, "AES Encryption Information: Encryption
// Specification AE-1 and AE-2", WinZip 9+): the entry's method is 99 and
// the extra field 0x9901 (7 bytes: the vendor version, 1 or 2, "AE", the
// strength, 1..3 for AES-128, 192 and 256, and the real method) says the
// rest. The entry's data is a salt (8, 12 or 16 bytes, half the key), two
// bytes that check the password, the encrypted data and ten bytes of
// authentication code. PBKDF2-HMAC-SHA1 of the password and the salt, 1000
// iterations, gives the AES key, the HMAC key (both of the strength's size)
// and the two check bytes, in that order; the data is AES in counter mode
// with the counter a 128-bit little-endian number from 1 (Gladman's
// fileenc, which WinZip uses), and the code is HMAC-SHA1 over the encrypted
// data, its first ten bytes. AE-2 sets the CRC-32 to 0 and the code alone
// checks the data; AE-1 has the CRC as well.
//
// PKWARE's traditional encryption (APPNOTE 6.1, "ZipCrypto"): three 32-bit
// keys stirred by every byte of the password and of the plaintext through
// CRC-32's table, a keystream byte from the third; twelve bytes of
// encrypted header before the data, the last of which is the CRC's high
// byte (or the DOS time's high byte when bit 3 puts the CRC after the data):
// one byte that checks the password. Read only: a known-plaintext attack
// breaks it with a few bytes, and no new archive should use it.
namespace sgcl::inline v1::compress::detail {
    // The ZipPassword objects that hold their password (made, neither
    // cleared nor dropped): the tests' look at when a holder lets its copy
    // go (zip_crypt.cpp; one relaxed step when a ZipPassword is made and
    // one when it lets go: the archive's, the writer's and an async call's
    // copy, and the local copy of each encrypted entry when its reader
    // starts; never per byte)
    SGCL_API extern constinit std::atomic<long> zip_passwords_live;

    // The ZipAes and ZipCrypto objects alive (their keys not zeroed yet):
    // the tests' look at when an entry lets its keys go, written or read
    // (one relaxed step when an entry's keys are derived and one when they
    // go; never per byte)
    SGCL_API extern constinit std::atomic<long> zip_keys_live;

    // A password as the key derivations take it: the options' secret,
    // copied once into the archive's or the writer's own (plain memory of
    // one owner, zeroed when dropped), read by each entry's derivation
    class ZipPassword {
    public:
        SGCL_INLINE_HOT explicit ZipPassword(const crypto::secret_text& p) noexcept
        : _text(p) {
            zip_passwords_live.fetch_add(1, std::memory_order_relaxed);
        }

        // Taken over, no copy (the options' own, which the caller drops)
        SGCL_INLINE_HOT explicit ZipPassword(crypto::secret_text&& p) noexcept
        : _text(std::move(p)) {
            zip_passwords_live.fetch_add(1, std::memory_order_relaxed);
        }

        ~ZipPassword() {
            _let_go();
        }

        ZipPassword(const ZipPassword&) = delete;
        ZipPassword& operator=(const ZipPassword&) = delete;

        // The bytes as PBKDF2 takes them
        SGCL_INLINE_HOT const crypto::secret_bytes& bytes() const noexcept {
            return _text.bytes();
        }

        SGCL_INLINE_HOT const crypto::secret_text& text() const noexcept {
            return _text;
        }

        SGCL_INLINE_HOT const uint8_t* data() const noexcept {
            return reinterpret_cast<const uint8_t*>(_text.as_span().data());
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _text.size();
        }

        // Zeroed and empty: the holder's work ended (RULES 3.17)
        SGCL_INLINE_HOT void clear() noexcept {
            _text.clear();
            _let_go();
        }

    private:
        void _let_go() noexcept {
            zip_passwords_live.fetch_sub(std::exchange(_held, false) ? 1 : 0, std::memory_order_relaxed);
        }

        crypto::secret_text _text;
        bool _held = true;   // not cleared yet: counted in zip_passwords_live
    };

    inline constexpr uint16_t AesExtraId = 0x9901;
    inline constexpr uint16_t AesMethod = 99;
    inline constexpr size_t AesCodeSize = 10;
    inline constexpr uint32_t AesIterations = 1000;

    // The strength's key bytes (1, 2, 3: 16, 24, 32); its salt is half that
    SGCL_INLINE_HOT size_t aes_key_size(uint8_t strength) noexcept {
        return size_t(8) * (size_t(strength) + 1);
    }

    SGCL_INLINE_HOT size_t aes_salt_size(uint8_t strength) noexcept {
        return aes_key_size(strength) / 2;
    }

    // WinZip's keystream XORed into n whole blocks at p: AES of the counter
    // as a little-endian number of 128 bits, from c + 1 on (the high half
    // stays 0: 2^64 blocks are past any entry), c moved on by n. Eight
    // blocks go through the rounds together on the AES instructions (the
    // keys in registers, as crypto's CTR has them); one at a time on the
    // portable cipher. The same work whatever the bytes.
#if defined(SGCL_CRYPTO_ARM64)
    template<unsigned Rounds>
    SGCL_TARGET_ARM64_CRYPTO
    inline void zip_ctr_arm64(const crypto::detail::AesArm64Key& k, uint64_t& c, uint8_t* p, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        while (n >= 8) {
            uint8x16_t b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(c + 1 + uint64_t(i)), vcreate_u64(0)));
            }
            crypto::detail::aes_encrypt8<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                vst1q_u8(p + 16 * i, veorq_u8(vld1q_u8(p + 16 * i), b[i]));
            }
            c += 8;
            p += 128;
            n -= 8;
        }
        for (; n; --n) {
            const uint8x16_t s = crypto::detail::aes_encrypt_v(k, vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(++c), vcreate_u64(0))));
            vst1q_u8(p, veorq_u8(vld1q_u8(p), s));
            p += 16;
        }
        for (auto& r : rk) {
            r = vdupq_n_u8(0);
        }
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    template<unsigned Rounds>
    SGCL_TARGET_X86_AES
    inline void zip_ctr_x86(const crypto::detail::AesX86Key& k, uint64_t& c, uint8_t* p, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        while (n >= 8) {
            __m128i b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = _mm_set_epi64x(0, int64_t(c + 1 + uint64_t(i)));
            }
            crypto::detail::aes_encrypt8_x86<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                crypto::detail::store128(p + 16 * i, _mm_xor_si128(crypto::detail::load128(p + 16 * i), b[i]));
            }
            c += 8;
            p += 128;
            n -= 8;
        }
        for (; n; --n) {
            const __m128i s = crypto::detail::aes_encrypt_x(rk, Rounds, _mm_set_epi64x(0, int64_t(++c)));
            crypto::detail::store128(p, _mm_xor_si128(crypto::detail::load128(p), s));
            p += 16;
        }
        for (auto& r : rk) {
            r = _mm_setzero_si128();
        }
    }
#endif

    SGCL_API void zip_ctr_portable(const crypto::detail::AesPortableKey& k, uint64_t& c, uint8_t* p, size_t n) noexcept;

    SGCL_API void zip_ctr(const crypto::detail::AesEncryptKey& k, uint64_t& c, uint8_t* p, size_t n) noexcept;

    // AES in WinZip's counter mode and the HMAC over the encrypted bytes;
    // the same object encrypts (seal) and decrypts (open). Constant time:
    // the keystream and the HMAC do the same work whatever the bytes are,
    // and the check of the two password bytes and of the code compares in
    // constant time.
    class ZipAes {
    public:
        // The keys of the password and the salt; check gets the two
        // password check bytes the derivation gives
        // (portable: the cipher without the AES instructions whatever the
        // processor has, for the tests that hold the two against each other)
        ZipAes(const ZipPassword& password, const uint8_t* salt, uint8_t strength, uint8_t* check, bool portable = false) noexcept
        : ZipAes(_derive(password, salt, strength, check), aes_key_size(strength), portable) {
        }

        ZipAes(const ZipAes&) = delete;
        ZipAes& operator=(const ZipAes&) = delete;

        SGCL_INLINE_HOT ~ZipAes() {
            crypto::detail::secure_zero(_stream, sizeof _stream);
            crypto::detail::secure_zero_object(_key);
            zip_keys_live.fetch_sub(1, std::memory_order_relaxed);
        }

        // Encrypted data read: authenticated, then decrypted in place
        SGCL_INLINE_HOT void open(uint8_t* p, size_t n) noexcept {
            _mac.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
            _xor(p, n);
        }

        // Plain data to write: encrypted in place, then authenticated
        SGCL_INLINE_HOT void seal(uint8_t* p, size_t n) noexcept {
            _xor(p, n);
            _mac.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
        }

        // The authentication code of what went through: HMAC-SHA1, ten bytes
        SGCL_INLINE_HOT void code(uint8_t* out) const noexcept {
            auto d = _mac.value();
            sgcl::detail::copy_bytes(out, reinterpret_cast<const uint8_t*>(d.data()), AesCodeSize);
            crypto::detail::secure_zero(d.data(), d.size());
        }

        // Whether the code read is the code of the data, in constant time
        SGCL_INLINE_HOT bool code_matches(const uint8_t* read) const noexcept {
            uint8_t mine[AesCodeSize];
            code(mine);
            bool ok = crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mine), AesCodeSize),
                                                   span<const byte>(reinterpret_cast<const byte*>(read), AesCodeSize));
            crypto::detail::secure_zero(mine, sizeof mine);
            return ok;
        }

    private:
        // PBKDF2's output: the AES key, the HMAC key, the check bytes
        struct Derived {
            uint8_t bytes[2 * 32 + 2];

            Derived() = default;
            Derived(const Derived&) = delete;

            ~Derived() {
                crypto::detail::secure_zero(bytes, sizeof bytes);
            }
        };

        SGCL_API static const Derived& _derive(const ZipPassword& password, const uint8_t* salt, uint8_t strength, uint8_t* check) noexcept;

        SGCL_API ZipAes(const Derived& d, size_t k, bool portable) noexcept;

        // The keystream XORed in: what is left of the last block's first,
        // the whole blocks in one call, a last part block's keystream kept
        SGCL_INLINE_HOT void _xor(uint8_t* p, size_t n) noexcept {
            while (n && _used < 16) {
                *p++ ^= _stream[_used++];
                --n;
            }
            const size_t blocks = n / 16;
            if (blocks) {
                zip_ctr(_key, _counter, p, blocks);
                p += 16 * blocks;
                n -= 16 * blocks;
            }
            if (n) {
                std::memset(_stream, 0, 16);
                zip_ctr(_key, _counter, _stream, 1);
                for (_used = 0; _used < n; ++_used) {
                    p[_used] ^= _stream[_used];
                }
            }
        }

        crypto::detail::AesEncryptKey _key;
        crypto::hmac<crypto::sha1> _mac;
        uint64_t _counter = 0;          // the blocks made
        uint8_t _stream[16] = {};       // the keystream of the last block made
        size_t _used = 16;              // its bytes used
    };

    // PKWARE's traditional encryption, the decrypting side
    class ZipCrypto {
    public:
        static constexpr size_t HeaderSize = 12;

        SGCL_INLINE_HOT explicit ZipCrypto(const ZipPassword& password) noexcept {
            for (size_t i = 0; i < password.size(); ++i) {
                _update(password.data()[i]);
            }
            zip_keys_live.fetch_add(1, std::memory_order_relaxed);
        }

        ZipCrypto(const ZipCrypto&) = delete;
        ZipCrypto& operator=(const ZipCrypto&) = delete;

        SGCL_INLINE_HOT ~ZipCrypto() {
            crypto::detail::secure_zero(_keys, sizeof _keys);
            zip_keys_live.fetch_sub(1, std::memory_order_relaxed);
        }

        // The encrypted header decrypted: whether its last byte is the check byte
        SGCL_INLINE_HOT bool header(uint8_t* p, uint8_t check) noexcept {
            open(p, HeaderSize);
            return p[HeaderSize - 1] == check;
        }

        SGCL_INLINE_HOT void open(uint8_t* p, size_t n) noexcept {
            uint32_t k0 = _keys[0], k1 = _keys[1], k2 = _keys[2];
            const auto& t = hash::detail::crc_tables<uint32_t, 0xEDB88320u>.table[0];
            for (size_t i = 0; i < n; ++i) {
                uint32_t tmp = (k2 & 0xFFFF) | 2;
                uint8_t c = uint8_t(p[i] ^ uint8_t((tmp * (tmp ^ 1)) >> 8));
                p[i] = c;
                k0 = t[(k0 ^ c) & 0xFF] ^ (k0 >> 8);
                k1 = (k1 + (k0 & 0xFF)) * 134775813u + 1;
                k2 = t[(k2 ^ (k1 >> 24)) & 0xFF] ^ (k2 >> 8);
            }
            _keys[0] = k0;
            _keys[1] = k1;
            _keys[2] = k2;
        }

    private:
        SGCL_INLINE_HOT void _update(uint8_t c) noexcept {
            const auto& t = hash::detail::crc_tables<uint32_t, 0xEDB88320u>.table[0];
            _keys[0] = t[(_keys[0] ^ c) & 0xFF] ^ (_keys[0] >> 8);
            _keys[1] = (_keys[1] + (_keys[0] & 0xFF)) * 134775813u + 1;
            _keys[2] = t[(_keys[2] ^ (_keys[1] >> 24)) & 0xFF] ^ (_keys[2] >> 8);
        }

        uint32_t _keys[3] = {0x12345678u, 0x23456789u, 0x34567890u};
    };

    // What an entry's 0x9901 field says
    struct ZipAesInfo {
        uint16_t version = 0;    // 1: AE-1, 2: AE-2
        uint8_t strength = 0;    // 1..3
        uint16_t method = 0;     // the compression method under the encryption
    };

    // The field in an extra block, when it is there and well formed
    SGCL_API bool zip_aes_info(const uint8_t* x, size_t n, ZipAesInfo& out) noexcept;
}

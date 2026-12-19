//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // 7zAES (method 06 F1 07 01), 7-Zip's encryption: AES-256 in CBC mode,
    // the key made from the password (UTF-16LE) by SHA-256 over 2^k rounds
    // of the salt, the password and a round counter of 8 bytes little-endian
    // (k = 63: no hashing, the salt and the password themselves, zero-padded
    // to 32 bytes). The properties: a byte of k with two flags (a salt, an
    // IV), then a byte of their sizes less one and the salt and the IV
    // themselves; an IV shorter than 16 bytes is padded with zeros. The data
    // is padded with zeros to whole blocks; the coder's output size in the
    // header says where it ends. Built from crypto::aes (one block at a
    // time) and crypto::sha256; the key held in a crypto::secret<32>, the
    // password's bytes zeroed when they are dropped.
    namespace sevenzip_aes {
        // The limits of the derivation, values of the library
        // (src/compress/detail/sevenzip_aes.cpp; DESIGN 573): k read at
        // most, 24 (2^24 rounds take ~0.4 s; each k more doubles it: a
        // denial of service); what 7-Zip writes, 19; and the rounds of
        // every key an archive derives together, 2^26: each salt costs a
        // derivation of its own, so an archive of many folders with salts
        // of their own would cost 0.4 s a folder; 2^26 is four keys of
        // k = 24, 128 of 7-Zip's k = 19 (whose archives share one key).
        // The library built for its fuzzer (SGCL_COMPRESS_7ZAES_FUZZ, a
        // setting of the library's build) takes 10, 6 and 2^12, so that
        // an input costs microseconds.
        extern SGCL_API const uint32_t MaxRounds;
        extern SGCL_API const uint32_t WriteRounds;
        extern SGCL_API const uint64_t MaxTotalRounds;
        constexpr uint32_t NoHash = 0x3F;

        struct Props {
            uint32_t k = WriteRounds;
            uint8_t salt[16] = {};
            size_t salt_size = 0;
            uint8_t iv[16] = {};                // zero-padded
        };

        // The coder's properties; false when they are not 7zAES's
        SGCL_API bool parse(span<const uint8_t> p, Props& out) noexcept;

        // The properties of a random salt and IV of 16 bytes each at k
        SGCL_API std::vector<uint8_t> props(uint32_t k, const uint8_t* salt, const uint8_t* iv) noexcept;

        SGCL_INLINE_HOT void random_bytes(uint8_t* p, size_t n) noexcept {
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(p), n));
        }

        // A password as the key derivation takes it: UTF-16LE bytes,
        // zeroed when dropped
        class Password {
        public:
            Password() = default;

            SGCL_API explicit Password(std::string_view utf8) noexcept;

            Password(const Password&) = delete;
            Password& operator=(const Password&) = delete;

            // A copy of o, zeroed when dropped as o is
            SGCL_INLINE_HOT void assign(const Password& o) noexcept {
                _wipe();
                _bytes = o._bytes;
                _set = o._set;
            }

            SGCL_INLINE_HOT Password& operator=(Password&& o) noexcept {
                _wipe();
                _bytes.swap(o._bytes);
                _set = o._set;
                o._set = false;
                return *this;
            }

            SGCL_INLINE_HOT ~Password() {
                _wipe();
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return !_set;
            }

            SGCL_INLINE_HOT const std::vector<uint8_t>& bytes() const noexcept {
                return _bytes;
            }

        private:
            SGCL_API void _unit(uint32_t u) noexcept;

            SGCL_INLINE_HOT void _wipe() noexcept {
                if (!_bytes.empty()) {
                    crypto::detail::secure_zero(_bytes.data(), _bytes.size());
                }
                _bytes.clear();
            }

            std::vector<uint8_t> _bytes;   // plain: a secret, zeroed by its holder (RULES 3.17); the password's bytes
            bool _set = false;
        };

        // The key of the password, the salt and k
        SGCL_API crypto::secret<32> derive(const Password& password, const Props& p) noexcept;

        // The keys an archive's folders ask for, made once for each salt and
        // k (a derivation takes ~12 ms at k = 19) when a folder's data is
        // first read; shared by the readers of the archive, from any
        // threads. The rounds of all its derivations are held to a budget
        // (MaxTotalRounds) (audit compress-b 5)
        class Keys {
        public:
            SGCL_INLINE_HOT explicit Keys(std::string_view password, uint64_t budget = MaxTotalRounds) noexcept
            : _password(password), _budget(budget), _given(!_password.empty()) {
            }

            Keys() = default;

            // Whether a password was given (also after clear())
            SGCL_INLINE_HOT bool has_password() const noexcept {
                return _given;
            }

            enum class Got : uint8_t {
                key,
                over_budget,   // deriving it would pass the budget of rounds
                cleared,       // clear() was called: the archive is closed
            };

            // The key of p into out. The derivation runs without the lock
            // (the archive's other readers go on meanwhile) from a copy of
            // the password taken under it, its rounds counted before it;
            // two threads that make one key at once both count it, and the
            // first one's is kept
            SGCL_API Got get(const Props& p, crypto::secret<32>& out) noexcept;

            // The password and every key made from it zeroed (the archive's
            // close(), RULES 3.17), from any thread; every later get()
            // answers Got::cleared
            SGCL_API void clear() noexcept;

            // Whether the password or a key made from it is still held (the tests)
            SGCL_API bool holds_secret() const noexcept;

        private:
            struct Made {
                uint32_t k;
                uint8_t salt[16];
                size_t salt_size;
                crypto::secret<32> key;
            };

            SGCL_API const Made* _find(const Props& p) const noexcept;

            Password _password;
            uint64_t _budget = MaxTotalRounds;
            uint64_t _spent = 0;   // the rounds of the derivations made or under way
            bool _given = false;
            bool _cleared = false;   // under _mutex
            mutable std::mutex _mutex;
            std::vector<Made> _made;   // plain: keys, zeroed by their holder (RULES 3.17); as many as the derivations' budget (MaxTotalRounds) allows
        };

        // The CBC states alive (a folder decoder's or encoder's key
        // schedule): the tests' count of the keys a 7z reader, a walk or a
        // writer still holds, as zip_keys_live counts zip's. One relaxed
        // add when a folder's coder is made, one when it goes
        SGCL_API extern constinit std::atomic<long> cbc_live;

        // AES-256-CBC over whole blocks, in place, through crypto::aes_cbc:
        // decryption eight blocks at a time (the blocks are independent),
        // encryption one after another (each block waits for the one
        // before), the chain carried from call to call
        class Cbc {
        public:
            SGCL_INLINE_HOT Cbc(const crypto::secret<32>& key, const uint8_t* iv)
            : _cbc(key.bytes(), span<const byte>(reinterpret_cast<const byte*>(iv), 16)) {
                cbc_live.fetch_add(1, std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT ~Cbc() {
                cbc_live.fetch_sub(1, std::memory_order_relaxed);
            }

            Cbc(const Cbc&) = delete;
            Cbc& operator=(const Cbc&) = delete;

            // n rounded down to whole blocks, as before: the callers pass whole blocks
            SGCL_INLINE_HOT void decrypt(uint8_t* p, size_t n) {
                span<byte> b(reinterpret_cast<byte*>(p), n / 16 * 16);
                _cbc.decrypt_blocks(b, span<const byte>(b));
            }

            SGCL_INLINE_HOT void encrypt(uint8_t* p, size_t n) {
                span<byte> b(reinterpret_cast<byte*>(p), n / 16 * 16);
                _cbc.encrypt_blocks(b, span<const byte>(b));
            }

        private:
            crypto::aes_cbc _cbc;
        };
    }
}

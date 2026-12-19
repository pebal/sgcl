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
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/aead.h>
#include <sgcl/crypto/secure_zero.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

// ChaCha20-Poly1305 (RFC 8439 §2.8), the other AEAD of TLS 1.3 and the one
// of WireGuard: ChaCha20 for secrecy and Poly1305 for integrity, a key of
// 256 bits, a nonce of 96 and a tag of 128. Go's
// golang.org/x/crypto/chacha20poly1305.New. Constant-time on every machine
// without special instructions, and on machines without AES instructions
// the faster of the two AEADs by far.
//
// XChaCha20-Poly1305 (draft-irtf-cfrg-xchacha-03) is the same with a nonce
// of 192 bits: the key and the nonce's first 16 bytes go through HChaCha20
// to a key for this message, the last 8 bytes are the nonce. 24 random
// bytes do not collide in any number of messages a program will seal, so
// that one may draw the nonce at random for each message: seal_random does.
//
// The nonce of chacha20_poly1305 must never repeat under one key (a repeat
// gives away the XOR of the plaintexts and the one-time Poly1305 key of that
// nonce, and with it forgeries): a counter (crypto::nonce_counter), or
// xchacha20_poly1305 with random nonces.
namespace sgcl::inline v1::crypto {
    namespace detail {
        // Poly1305 over data padded with zeros to a whole block (§2.8: the
        // AAD and the ciphertext each)
        SGCL_API void poly_padded(Poly1305& p, const unsigned char* d, size_t n) noexcept;

        SGCL_INLINE_HOT void poly_lengths(Poly1305& p, uint64_t aad_size, uint64_t text_size, unsigned char* tag) noexcept {
            unsigned char lengths[16];
            store_le64(lengths, aad_size);
            store_le64(lengths + 8, text_size);
            p.blocks(lengths, 1, Poly1305::whole);
            p.finish(tag);
        }

        // Block 0 (the one-time key, its first 32 bytes, §2.6) and the first
        // blocks of the text's keystream in one batch; the text's keystream
        // bytes made (at most 512), in ks + 64
        SGCL_INLINE_HOT size_t chacha_poly_start(Poly1305& p, const ChachaState& s, size_t n, unsigned char* ks) noexcept {
            size_t made = chacha_first_blocks(s, n, ks);
            p.init(ks);
            return made - 64;
        }

        // Encryption and the MAC over the ciphertext: the first blocks from
        // the batch that made the key; on arm64's NEON path, from 512 bytes
        // past them, one pass, each step encrypting 512 bytes in vector
        // registers while Poly1305 reads the 512 written by the step before
        // in general ones; elsewhere in pieces of seven steps of nine blocks
        // (4032 bytes), so that what was written is still in the first level
        // of the cache when Poly1305 reads it
        SGCL_API void chacha_poly_seal(const ChachaState& s, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept;

        // The tag checked over the ciphertext first; then, and only when it
        // matches, the decryption (the first blocks' keystream kept from the
        // batch that made the key)
        SGCL_API bool chacha_poly_open(const ChachaState& s, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept;

        // The key of an XChaCha20 message: HChaCha20 of the key and the
        // nonce's first 16 bytes, and the nonce 0^32 || the last 8 bytes
        SGCL_API void xchacha_state(ChachaState& s, const std::array<unsigned char, 32>& key, const unsigned char* nonce) noexcept;

        // What the two classes share: the key, 32 bytes in the object's
        // own memory, move-only, zeroed when destroyed and when moved from
        template<class Derived>
        class ChachaKey {
        public:
            static constexpr size_t key_size = 32;
            static constexpr size_t tag_size = 16;
            static constexpr size_t overhead = 16;

            // RFC 8439 §2.8: the counter is 32 bits and block 0 is the
            // Poly1305 key, so (2^32 - 1) blocks of 64 bytes
            static constexpr uint64_t max_plaintext_size = ((uint64_t(1) << 32) - 1) * 64;

            ChachaKey(const ChachaKey&) = delete;
            ChachaKey& operator=(const ChachaKey&) = delete;

        protected:
            std::array<unsigned char, 32> _key = {};
            bool _keyed = false;

            ChachaKey() = default;

            SGCL_INLINE_HOT explicit ChachaKey(span<const byte> key) {
                if (key.size() != key_size) {
                    throw invalid_argument(key_size_message(Derived::_name, key.size()));
                }
                std::memcpy(_key.data(), key.data(), key_size);
                _keyed = true;
            }

            SGCL_INLINE_HOT ChachaKey(ChachaKey&& other) noexcept
            : _key(other._key), _keyed(other._keyed) {
                other._wipe();
            }

            SGCL_INLINE_HOT ChachaKey& operator=(ChachaKey&& other) noexcept {
                if (this != &other) {
                    _key = other._key;
                    _keyed = other._keyed;
                    other._wipe();
                }
                return *this;
            }

            SGCL_INLINE_HOT ~ChachaKey() {
                _wipe();
            }

            SGCL_INLINE_HOT void _copy(const ChachaKey& other) noexcept {
                _key = other._key;
                _keyed = other._keyed;
            }

            SGCL_INLINE_HOT void _check() const {
                if (!_keyed) {
                    moved_from(Derived::_name);
                }
            }

            SGCL_INLINE_HOT void _wipe() noexcept {
                secure_zero(_key.data(), _key.size());
                _keyed = false;
            }
        };
    }

    class chacha20_poly1305
    : public detail::ChachaKey<chacha20_poly1305>
    , public mixin::aead<chacha20_poly1305> {
        friend class detail::ChachaKey<chacha20_poly1305>;
        friend class mixin::aead<chacha20_poly1305>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t nonce_size = 12;

        // The key, 32 bytes; another length is std::invalid_argument. A
        // key read from data goes through from_key instead.
        SGCL_INLINE_HOT explicit chacha20_poly1305(span<const byte> key)
        : ChachaKey(key) {
        }

        // The key from data: a wrong length is errc::invalid_key
        SGCL_INLINE_HOT static expected<chacha20_poly1305, error> from_key(span<const byte> key) noexcept {
            if (key.size() != key_size) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("chacha20_poly1305", key.size()))));
            }
            return chacha20_poly1305(key);
        }

        chacha20_poly1305(chacha20_poly1305&&) noexcept = default;
        chacha20_poly1305& operator=(chacha20_poly1305&&) noexcept = default;

        SGCL_INLINE_HOT chacha20_poly1305 clone() const {
            _check();
            chacha20_poly1305 c;
            c._copy(*this);
            return c;
        }

        // seal, open, seal_to, open_to: mixin/aead.h

    private:
        static constexpr const char* _name = "sgcl::crypto::chacha20_poly1305";

        chacha20_poly1305() = default;

        SGCL_INLINE_HOT void _seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            detail::ChachaState s;
            detail::chacha_load(s, _key.data(), nonce);
            detail::chacha_poly_seal(s, in, n, aad, aad_size, out);
            detail::secure_zero_object(s);
        }

        SGCL_INLINE_HOT bool _open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            detail::ChachaState s;
            detail::chacha_load(s, _key.data(), nonce);
            bool ok = detail::chacha_poly_open(s, in, n, tag, aad, aad_size, out);
            detail::secure_zero_object(s);
            return ok;
        }
    };

    class xchacha20_poly1305
    : public detail::ChachaKey<xchacha20_poly1305>
    , public mixin::aead<xchacha20_poly1305> {
        friend class detail::ChachaKey<xchacha20_poly1305>;
        friend class mixin::aead<xchacha20_poly1305>;

    public:
        using families = sgcl::families<family::aead>;

        static constexpr size_t nonce_size = 24;

        SGCL_INLINE_HOT explicit xchacha20_poly1305(span<const byte> key)
        : ChachaKey(key) {
        }

        SGCL_INLINE_HOT static expected<xchacha20_poly1305, error> from_key(span<const byte> key) noexcept {
            if (key.size() != key_size) {
                return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("xchacha20_poly1305", key.size()))));
            }
            return xchacha20_poly1305(key);
        }

        xchacha20_poly1305(xchacha20_poly1305&&) noexcept = default;
        xchacha20_poly1305& operator=(xchacha20_poly1305&&) noexcept = default;

        SGCL_INLINE_HOT xchacha20_poly1305 clone() const {
            _check();
            xchacha20_poly1305 c;
            c._copy(*this);
            return c;
        }

        // seal, open, seal_to, open_to: mixin/aead.h

        // A nonce of 24 bytes drawn from the system's generator, written
        // before the ciphertext: nonce || ciphertext || tag, plaintext.size()
        // + nonce_size + tag_size bytes. The one AEAD of the module where a
        // random nonce is safe for any number of messages.
        SGCL_INLINE_HOT vector<byte> seal_random(span<const byte> plaintext) const {
            return seal_random(plaintext, span<const byte>());
        }

        SGCL_API vector<byte> seal_random(span<const byte> plaintext, span<const byte> aad) const;

        // What seal_random made, the nonce read from its first 24 bytes:
        // the plaintext, or errc::authentication (data shorter than a
        // nonce and a tag is one too)
        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> open_random(span<const byte> sealed) const {
            return open_random(sealed, span<const byte>());
        }

        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> open_random(span<const byte> sealed, span<const byte> aad) const {
            _check();
            if (sealed.size() < nonce_size + tag_size) {
                return unexpected(error(errc::authentication));
            }
            return open(sealed.first(nonce_size), sealed.subspan(nonce_size), aad);
        }

    private:
        static constexpr const char* _name = "sgcl::crypto::xchacha20_poly1305";

        xchacha20_poly1305() = default;

        SGCL_INLINE_HOT void _seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            detail::ChachaState s;
            detail::xchacha_state(s, _key, nonce);
            detail::chacha_poly_seal(s, in, n, aad, aad_size, out);
            detail::secure_zero_object(s);
        }

        SGCL_INLINE_HOT bool _open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            detail::ChachaState s;
            detail::xchacha_state(s, _key, nonce);
            bool ok = detail::chacha_poly_open(s, in, n, tag, aad, aad_size, out);
            detail::secure_zero_object(s);
            return ok;
        }
    };
}

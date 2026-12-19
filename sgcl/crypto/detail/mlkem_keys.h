//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/mlkem_core.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The ML-KEM keys' bases (DESIGN 663, 788): what the three sets' keys
// share, written once over the set (SetOf<K>), with the keys' state —
// mlkem512, mlkem768 and mlkem1024's encapsulation_key derive
// EncapsulationKey<K>, their decapsulation_key DecapsulationKey<K> (mlkem.h),
// each with a `using` of its constructors. The bases are the keys'
// implementation, not providers of shared code over a contract (MIXINS.md
// §1): the families' lines stand here and every key class inherits its own
// (family::encapsulator, family::decapsulator; crypto/family.h).
//
// EncapsulationKey<K>, the family of KEM encapsulation keys, Go's
// crypto.Encapsulator:
//
//   from_bytes(bytes): the key of its bytes, checked (FIPS 203 §7.2: the
//     length, every coefficient below q); errc::invalid_key otherwise;
//   bytes(): the key's bytes;
//   encapsulate(): a shared key and its ciphertext, from 32 bytes of
//     crypto::random, as the set's own encapsulation (a type of its own
//     per set, so that one set's result is not taken for another's);
//   ==: the same bytes.
//
// A key is a public value: the bytes, H(ek), which every encapsulation
// hashes, and the matrix Â of the key's ρ, made once when the key is read
// (2, 4.5 or 8 KB, as OpenSSL and Go keep it), so a key is passed by
// const& or kept once (a copy copies the matrix). A function that
// encapsulates to a key of any set takes
// `const req::declares<family::encapsulator> auto&`.
//
// DecapsulationKey<K>, the family of KEM decapsulation keys, Go's
// crypto.Decapsulator:
//
//   generate(): a seed of crypto::random;
//   from_seed(seed): the key of its seed d‖z, 64 bytes (FIPS 203 §7.1, the
//     form Go keeps); another length is errc::invalid_key;
//   clone(), seed(): a second key of the same seed, the seed as a secret<64>;
//   encapsulation_key(): the public half, an EncapsulationKey's key;
//   decapsulate(ciphertext): the shared key, a secret<32> — for a
//     ciphertext of the right length that is no genuine one a pseudorandom
//     key (the implicit rejection of §6.3), in the same time; one of another
//     length is errc::malformed;
//   ==: the same seed, compared in constant time.
//
// The key is a secret held in the object's own memory — never in managed
// memory, which the collector frees without zeroing: the seed, the expanded
// key made from it once, and the matrix Â for the encryption again in
// decapsulation. Move-only; the object moved from and the destroyed one are
// zeroed whole, and every call on a key moved from is std::logic_error. A
// function that decapsulates with a key of any set takes
// `const req::declares<family::decapsulator> auto&`.
namespace sgcl::inline v1::crypto {
    namespace detail::mlkem {
        // The parameter set of a member and the types it gives: one
        // specialization per public type (mlkem.h), before its class, so that
        // the bases read it while the class is still incomplete
        template<class Key>
        struct SetOf;

        // The tag of the constructors only the library calls
        struct Made {};

        struct Access;

        SGCL_INLINE_HOT const uint8_t* bytes_of(span<const byte> s) noexcept {
            return reinterpret_cast<const uint8_t*>(s.data());
        }

        // An encapsulation of the set P, as the member's own type E
        template<class P, class E>
        SGCL_INLINE_HOT E encapsulation_of(const uint8_t* ek, const Matrix<P>& a, const uint8_t h[32], const uint8_t m[32]) noexcept {
            E e{SecretAccess::make<32>(), vector<byte>(Sizes<P>::ciphertext)};
            encaps_with_hash<P>(SecretAccess::data(e.shared_key), reinterpret_cast<uint8_t*>(e.ciphertext.data()), ek, a, h, m);
            return e;
        }

        template<class K>
        class EncapsulationKey {
            using P = typename detail::mlkem::SetOf<K>::params;
            using Encapsulation = typename detail::mlkem::SetOf<K>::encapsulation;

        public:
            using families = sgcl::families<family::encapsulator>;

            // The key of Sizes<P>::ek bytes; another length, or a
            // coefficient of q or more (§7.2), is errc::invalid_key
            SGCL_INLINE_HOT static expected<K, error> from_bytes(span<const byte> bytes) noexcept {
                if (!detail::mlkem::encapsulation_key_valid<P>(detail::mlkem::bytes_of(bytes), bytes.size())) {
                    return unexpected<error>(error(errc::invalid_key, string(P::name) + string(": an encapsulation key of the wrong length or with a coefficient not below q")));
                }
                return K(detail::mlkem::Made{}, detail::mlkem::bytes_of(bytes));
            }

            SGCL_INLINE_HOT vector<byte> bytes() const noexcept {
                vector<byte> v(detail::mlkem::Sizes<P>::ek);
                std::memcpy(v.data(), _ek, detail::mlkem::Sizes<P>::ek);
                return v;
            }

            // A shared key and its ciphertext, from 32 bytes of crypto::random
            SGCL_INLINE_HOT Encapsulation encapsulate() const noexcept {
                uint8_t m[32];
                random::fill(span<byte>(reinterpret_cast<byte*>(m), sizeof m));
                auto e = detail::mlkem::encapsulation_of<P, Encapsulation>(_ek, _a, _h, m);
                detail::secure_zero(m, sizeof m);
                return e;
            }

            // The same bytes; only two keys of one set (MIXINS.md §7: the
            // operand is the key's class itself, so a class derived from one
            // gains no comparison through the base)
            template<class B>
            requires std::same_as<B, K>
            SGCL_INLINE_HOT friend bool operator==(const B& a, const B& b) noexcept {
                return std::memcmp(a._ek, b._ek, detail::mlkem::Sizes<P>::ek) == 0;
            }

        private:
            friend struct detail::mlkem::Access;

            // Only the library makes a key of bytes it has checked
            // (from_bytes, a decapsulation key's own, Access::make): the
            // constructors are private, and the key class's `using` inherits
            // them private
            SGCL_INLINE_HOT EncapsulationKey(detail::mlkem::Made, const uint8_t* ek) noexcept {
                std::memcpy(_ek, ek, detail::mlkem::Sizes<P>::ek);
                detail::mlkem::sha3_256(_h, _ek, detail::mlkem::Sizes<P>::ek);
                detail::mlkem::expand_matrix<P>(_a, _ek + 384 * P::k);
            }

            // A decapsulation key's own, whose matrix is made already
            SGCL_INLINE_HOT EncapsulationKey(detail::mlkem::Made, const uint8_t* ek, const detail::mlkem::Matrix<P>& a) noexcept
            : _a(a) {
                std::memcpy(_ek, ek, detail::mlkem::Sizes<P>::ek);
                detail::mlkem::sha3_256(_h, _ek, detail::mlkem::Sizes<P>::ek);
            }

            uint8_t _ek[detail::mlkem::Sizes<P>::ek];
            uint8_t _h[32];                  // H(ek), which every encapsulation hashes
            detail::mlkem::Matrix<P> _a;     // Â of ek's ρ, made once, in the constructor: 2, 4.5 or 8 KB
        };

    }

    namespace detail::mlkem {
        // The library's way in (a key of bytes it has checked) and the
        // tests' (encapsulation with a message given: FIPS 203 §6.2 with m
        // from outside, the Known Answer Tests' form)
        struct Access {
            // An encapsulation key of bytes the library has checked
            template<class Ek, class P>
            SGCL_INLINE_HOT static Ek make(const uint8_t* ek, const Matrix<P>& a) noexcept {
                return Ek(Made{}, ek, a);
            }

            template<class Ek>
            SGCL_INLINE_HOT static auto encapsulate_with(const Ek& ek, const uint8_t m[32]) noexcept
            requires std::derived_from<Ek, EncapsulationKey<Ek>>
            {
                using S = SetOf<Ek>;
                const EncapsulationKey<Ek>& k = ek;
                return encapsulation_of<typename S::params, typename S::encapsulation>(k._ek, k._a, k._h, m);
            }
        };
    }

    namespace detail::mlkem {
        template<class K>
        class DecapsulationKey {
            using P = typename detail::mlkem::SetOf<K>::params;
            using Ek = typename detail::mlkem::SetOf<K>::encapsulation_key;

        public:
            using families = sgcl::families<family::decapsulator>;

            // A seed from crypto::random
            SGCL_INLINE_HOT static K generate() noexcept {
                K k(detail::mlkem::Made{});
                random::fill(span<byte>(reinterpret_cast<byte*>(k._seed), sizeof k._seed));
                k._expand();
                return k;
            }

            // The key of its seed d‖z, 64 bytes; another length is invalid_key
            SGCL_INLINE_HOT static expected<K, error> from_seed(span<const byte> seed) noexcept {
                if (seed.size() != 64) {
                    return unexpected<error>(error(errc::invalid_key, string(P::name) + string(": a seed is 64 bytes")));
                }
                K k(detail::mlkem::Made{});
                std::memcpy(k._seed, seed.data(), 64);
                k._expand();
                return k;
            }

            DecapsulationKey(const DecapsulationKey&) = delete;
            DecapsulationKey& operator=(const DecapsulationKey&) = delete;

            // The object moved from is zeroed and is no key of any use
            // until assigned again
            SGCL_INLINE_HOT DecapsulationKey(DecapsulationKey&& other) noexcept {
                _take(other);
            }

            SGCL_INLINE_HOT DecapsulationKey& operator=(DecapsulationKey&& other) noexcept {
                if (this != &other) {
                    _take(other);
                }
                return *this;
            }

            // A second key of the same seed
            K clone() const {
                _check();
                K k(detail::mlkem::Made{});
                std::memcpy(k._seed, _seed, sizeof _seed);
                std::memcpy(k._dk, _dk, sizeof _dk);
                k._a = _a;
                k._live = 1;
                return k;
            }

            // The seed d‖z, the form the key is kept in, as a secret
            SGCL_INLINE_HOT secret<64> seed() const {
                _check();
                auto s = detail::SecretAccess::make<64>();
                std::memcpy(detail::SecretAccess::data(s), _seed, 64);
                return s;
            }

            SGCL_INLINE_HOT Ek encapsulation_key() const {
                _check();
                return detail::mlkem::Access::make<Ek>(_dk + detail::mlkem::Sizes<P>::dk_pke, _a);
            }

            // The shared key of a ciphertext: the encapsulated one, or for a
            // ciphertext that is no genuine one a pseudorandom key (§6.3);
            // a ciphertext of another length is errc::malformed
            SGCL_INLINE_HOT expected<secret<32>, error> decapsulate(span<const byte> ciphertext) const {
                _check();
                if (ciphertext.size() != detail::mlkem::Sizes<P>::ciphertext) {
                    return unexpected<error>(error(errc::malformed, string(P::name) + string(": a ciphertext of the wrong length")));
                }
                auto key = detail::SecretAccess::make<32>();
                detail::mlkem::decaps_internal<P>(detail::SecretAccess::data(key), _dk, _a, detail::mlkem::bytes_of(ciphertext));
                return key;
            }

            // The same key, compared in constant time; a key moved from is
            // std::logic_error, as everywhere. Only two keys of one set
            // (MIXINS.md §7: the operand is the key's class itself)
            template<class B>
            requires std::same_as<B, K>
            SGCL_INLINE_HOT friend bool operator==(const B& a, const B& b) {
                a._check();
                b._check();
                return detail::equal_bytes(a._seed, b._seed, 64);
            }

        protected:
            SGCL_INLINE_HOT ~DecapsulationKey() {
                _wipe();
            }

        private:
            friend struct detail::mlkem::Access;

            // Only the library makes a key: the key class's `using`
            // inherits this constructor private
            SGCL_INLINE_HOT explicit DecapsulationKey(detail::mlkem::Made) noexcept {
            }

            unsigned char _seed[64] = {};
            uint8_t _dk[detail::mlkem::Sizes<P>::dk] = {};   // the expanded key, dk_PKE‖ek‖H(ek)‖z (§7.1)
            detail::mlkem::Matrix<P> _a = {};                 // Â of the key's ρ, for the encryption again in decapsulation
            uint8_t _live = 0;                                 // 0: moved from (zeroed), no key

            SGCL_INLINE_HOT void _expand() noexcept {
                uint8_t ek[detail::mlkem::Sizes<P>::ek];
                detail::mlkem::keygen_internal<P>(ek, _dk, _seed, _seed + 32, _a);
                _live = 1;
            }

            SGCL_INLINE_HOT void _check() const {
                if (!_live) {
                    detail::moved_from(P::name);
                }
            }

            SGCL_INLINE_HOT void _take(DecapsulationKey& other) noexcept {
                std::memcpy(_seed, other._seed, sizeof _seed);
                std::memcpy(_dk, other._dk, sizeof _dk);
                _a = other._a;
                _live = other._live;
                other._wipe();
            }

            // The whole of the key's bytes, the padding after _live included
            // (the matrix's alignment leaves some): nothing of the key left
            SGCL_INLINE_HOT void _wipe() noexcept {
                detail::secure_zero(static_cast<void*>(this), sizeof *this);
            }
        };
    }
}

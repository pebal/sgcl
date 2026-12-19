//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/crypto/detail/mlkem_core.h>
#include <sgcl/crypto/detail/mlkem_keys.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>

#include <cstddef>

// ML-KEM (FIPS 203), Go's crypto/mlkem: a key encapsulation mechanism on
// module lattices, believed secure against a quantum computer. The owner
// of a decapsulation key publishes its encapsulation key; anyone
// encapsulates to it, which gives a 32-byte shared key and a ciphertext;
// the ciphertext sent to the owner decapsulates to the same shared key.
// TLS 1.3 pairs ML-KEM-768 with X25519 (X25519MLKEM768, in net). Three
// parameter sets, each a namespace of the same three types: mlkem512
// (category 1), mlkem768 (3, the one to use), mlkem1024 (5). The keys of
// the three form two families (DESIGN 663, 788): the encapsulation keys
// family::encapsulator, the decapsulation keys family::decapsulator, every
// form written once in their bases (detail/mlkem_keys.h), which carry the
// families' lines.
//
// A decapsulation key is held as its seed d‖z, 64 bytes (FIPS 203 §7.1,
// the form Go keeps), and the expanded key made from it once. It is a
// secret held in the object's own memory — never in managed memory, which
// the collector frees without zeroing — move-only, clone() for a second
// one, zeroed on destruction and in an object moved from. The shared key
// is a secret<32>. An encapsulation key is public: a value, checked when
// read (§7.2: every coefficient below q), which keeps the matrix Â its
// encapsulations need, made once when it is read, as OpenSSL and Go keep
// it: 2, 4.5 or 8 KB, so a key is passed by const& or kept once (a copy
// copies the matrix). The decapsulation key keeps its own. A ciphertext of the right length
// that is not a genuine one is no error: decapsulation gives a
// pseudorandom key for it (the implicit rejection of §6.3), in the same
// time, as Go and OpenSSL do; one of another length is errc::malformed.
//
// What is secret: the seed, the vector s and the errors made from it,
// the message m, everything derived from them, the shared key. The ring's
// arithmetic neither branches nor divides on a value (detail/mlkem_poly.h),
// decapsulation computes both keys and chooses one by a mask on a
// comparison of every byte (detail/mlkem_core.h); what held a secret on
// the way is zeroed before a function returns.
namespace sgcl::inline v1::crypto {
    namespace mlkem512 {
        inline constexpr size_t encapsulation_key_size = 800;
        inline constexpr size_t ciphertext_size = 768;
        inline constexpr size_t seed_size = 64;
        inline constexpr size_t shared_key_size = 32;

        class encapsulation_key;
        class decapsulation_key;

        // What encapsulation gives: the shared key, and the ciphertext to
        // send to the owner of the decapsulation key
        struct encapsulation {
            secret<32> shared_key;
            vector<byte> ciphertext;
        };
    }

    template<>
    struct detail::mlkem::SetOf<mlkem512::encapsulation_key> {
        using params = detail::mlkem::Params512;
        using encapsulation = mlkem512::encapsulation;
        using encapsulation_key = mlkem512::encapsulation_key;
    };

    template<>
    struct detail::mlkem::SetOf<mlkem512::decapsulation_key> : detail::mlkem::SetOf<mlkem512::encapsulation_key> {
    };

    namespace mlkem512 {
        class encapsulation_key final
        : public detail::mlkem::EncapsulationKey<encapsulation_key> {
        public:
            using EncapsulationKey::EncapsulationKey;
        };

        class decapsulation_key final
        : public detail::mlkem::DecapsulationKey<decapsulation_key> {
        public:
            using DecapsulationKey::DecapsulationKey;
        };
    }

    namespace mlkem768 {
        inline constexpr size_t encapsulation_key_size = 1184;
        inline constexpr size_t ciphertext_size = 1088;
        inline constexpr size_t seed_size = 64;
        inline constexpr size_t shared_key_size = 32;

        class encapsulation_key;
        class decapsulation_key;

        // What encapsulation gives: the shared key, and the ciphertext to
        // send to the owner of the decapsulation key
        struct encapsulation {
            secret<32> shared_key;
            vector<byte> ciphertext;
        };
    }

    template<>
    struct detail::mlkem::SetOf<mlkem768::encapsulation_key> {
        using params = detail::mlkem::Params768;
        using encapsulation = mlkem768::encapsulation;
        using encapsulation_key = mlkem768::encapsulation_key;
    };

    template<>
    struct detail::mlkem::SetOf<mlkem768::decapsulation_key> : detail::mlkem::SetOf<mlkem768::encapsulation_key> {
    };

    namespace mlkem768 {
        class encapsulation_key final
        : public detail::mlkem::EncapsulationKey<encapsulation_key> {
        public:
            using EncapsulationKey::EncapsulationKey;
        };

        class decapsulation_key final
        : public detail::mlkem::DecapsulationKey<decapsulation_key> {
        public:
            using DecapsulationKey::DecapsulationKey;
        };
    }

    namespace mlkem1024 {
        inline constexpr size_t encapsulation_key_size = 1568;
        inline constexpr size_t ciphertext_size = 1568;
        inline constexpr size_t seed_size = 64;
        inline constexpr size_t shared_key_size = 32;

        class encapsulation_key;
        class decapsulation_key;

        // What encapsulation gives: the shared key, and the ciphertext to
        // send to the owner of the decapsulation key
        struct encapsulation {
            secret<32> shared_key;
            vector<byte> ciphertext;
        };
    }

    template<>
    struct detail::mlkem::SetOf<mlkem1024::encapsulation_key> {
        using params = detail::mlkem::Params1024;
        using encapsulation = mlkem1024::encapsulation;
        using encapsulation_key = mlkem1024::encapsulation_key;
    };

    template<>
    struct detail::mlkem::SetOf<mlkem1024::decapsulation_key> : detail::mlkem::SetOf<mlkem1024::encapsulation_key> {
    };

    namespace mlkem1024 {
        class encapsulation_key final
        : public detail::mlkem::EncapsulationKey<encapsulation_key> {
        public:
            using EncapsulationKey::EncapsulationKey;
        };

        class decapsulation_key final
        : public detail::mlkem::DecapsulationKey<decapsulation_key> {
        public:
            using DecapsulationKey::DecapsulationKey;
        };
    }
}

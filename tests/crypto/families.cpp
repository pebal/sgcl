//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of the module (DESIGN 647, 663, 788; MIXINS.md §9): every
// member declares its tag of crypto::family in its line and meets the tag's
// contract (req::declares, the 117 memberships of the module's 70 classes,
// net::ssh's two keys in tests/net/ssh/units.cpp); a type with the methods
// and no line, and one with the line and not the contract, are refused;
// every operation of every family is called through the form the library
// takes, `const req::declares<F> auto&` (`req::declares<F> auto&` for a
// stream cipher), on every member — at run time where the member is cheap,
// asked at compile time where it is costly — and on a minimal class of the
// test's own that declares the family and gives only its contract (a
// program's class: the guard that no library code over a family calls
// outside it); the closed lists of the protocols (DESIGN 647) refuse a
// program's member and take every listed kind; the members' layout and the
// traits of their copies and moves are those of 2acb20eee, before the
// package. Each member's own results are checked by its own tests and
// against OpenSSL there (ecc.cpp, rsa.cpp, curve448.cpp, pkcs8.cpp,
// key_pem.cpp, the AEADs' files, mlkem.cpp); the values here of the
// minimal classes are worked out by hand in their comments.
#include <tests/crypto/digest_common.h>
#include <sgcl/hash/crc32.h>

#include <array>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace crypto_test;

// The ML-KEM keys' bases (detail/mlkem_keys.h) under two key classes of the
// test's own, each over a set of the library's, and a class derived from
// each: the bases' == compares only two objects of exactly the key class
// (MIXINS.md §7), so a derived class gains none through them. The library's
// key classes are final; this shows the property of the bases they hold
namespace probe_kem {
    struct Ek;
    struct Dk;
}

template<>
struct sgcl::crypto::detail::mlkem::SetOf<probe_kem::Ek> : sgcl::crypto::detail::mlkem::SetOf<sgcl::crypto::mlkem512::encapsulation_key> {};

template<>
struct sgcl::crypto::detail::mlkem::SetOf<probe_kem::Dk> : sgcl::crypto::detail::mlkem::SetOf<sgcl::crypto::mlkem512::decapsulation_key> {};

namespace probe_kem {
    struct Ek : sgcl::crypto::detail::mlkem::EncapsulationKey<Ek> {};
    struct Dk : sgcl::crypto::detail::mlkem::DecapsulationKey<Dk> {};
    struct DerivedEk : Ek {};
    struct DerivedDk : Dk {};

    static_assert(std::equality_comparable<Ek> && !std::equality_comparable<DerivedEk>);
    static_assert(std::equality_comparable<Dk> && !std::equality_comparable<DerivedDk>);
}

namespace {
    namespace req = sgcl::req;
    namespace family = sgcl::crypto::family;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::span;

    // The members of each family, as the families' lines name them
    template<class... T>
    struct List {};

    using PrivateKeys = List<crypto::ed25519::private_key, crypto::ed448::private_key, crypto::p256::private_key, crypto::p384::private_key,
                             crypto::p521::private_key, crypto::p256::ecdh_key, crypto::p384::ecdh_key, crypto::p521::ecdh_key,
                             crypto::rsa::private_key, crypto::x25519::private_key, crypto::x448::private_key, crypto::mldsa44::private_key,
                             crypto::mldsa65::private_key, crypto::mldsa87::private_key, crypto::slhdsa_sha2_128s::private_key,
                             crypto::slhdsa_sha2_128f::private_key, crypto::slhdsa_sha2_192s::private_key, crypto::slhdsa_sha2_192f::private_key,
                             crypto::slhdsa_sha2_256s::private_key, crypto::slhdsa_sha2_256f::private_key, crypto::slhdsa_shake_128s::private_key,
                             crypto::slhdsa_shake_128f::private_key, crypto::slhdsa_shake_192s::private_key, crypto::slhdsa_shake_192f::private_key,
                             crypto::slhdsa_shake_256s::private_key, crypto::slhdsa_shake_256f::private_key, crypto::hpke::private_key>;

    using PublicKeys = List<crypto::ed25519::public_key, crypto::ed448::public_key, crypto::p256::public_key, crypto::p384::public_key,
                            crypto::p521::public_key, crypto::rsa::public_key, crypto::x25519::public_key, crypto::x448::public_key,
                            crypto::mldsa44::public_key, crypto::mldsa65::public_key, crypto::mldsa87::public_key,
                            crypto::slhdsa_sha2_128s::public_key, crypto::slhdsa_sha2_128f::public_key, crypto::slhdsa_sha2_192s::public_key,
                            crypto::slhdsa_sha2_192f::public_key, crypto::slhdsa_sha2_256s::public_key, crypto::slhdsa_sha2_256f::public_key,
                            crypto::slhdsa_shake_128s::public_key, crypto::slhdsa_shake_128f::public_key, crypto::slhdsa_shake_192s::public_key,
                            crypto::slhdsa_shake_192f::public_key, crypto::slhdsa_shake_256s::public_key, crypto::slhdsa_shake_256f::public_key,
                            crypto::hpke::public_key>;

    // the signing private keys of the module, and a key on a token
    using SigningKeys = List<crypto::ed25519::private_key, crypto::ed448::private_key, crypto::p256::private_key, crypto::p384::private_key,
                             crypto::p521::private_key, crypto::rsa::private_key, crypto::mldsa44::private_key, crypto::mldsa65::private_key,
                             crypto::mldsa87::private_key, crypto::slhdsa_sha2_128s::private_key, crypto::slhdsa_sha2_128f::private_key,
                             crypto::slhdsa_sha2_192s::private_key, crypto::slhdsa_sha2_192f::private_key, crypto::slhdsa_sha2_256s::private_key,
                             crypto::slhdsa_sha2_256f::private_key, crypto::slhdsa_shake_128s::private_key, crypto::slhdsa_shake_128f::private_key,
                             crypto::slhdsa_shake_192s::private_key, crypto::slhdsa_shake_192f::private_key, crypto::slhdsa_shake_256s::private_key,
                             crypto::slhdsa_shake_256f::private_key>;
    using Signers = List<crypto::ed25519::private_key, crypto::ed448::private_key, crypto::p256::private_key, crypto::p384::private_key,
                         crypto::p521::private_key, crypto::rsa::private_key, crypto::mldsa44::private_key, crypto::mldsa65::private_key,
                         crypto::mldsa87::private_key, crypto::slhdsa_sha2_128s::private_key, crypto::slhdsa_sha2_128f::private_key,
                         crypto::slhdsa_sha2_192s::private_key, crypto::slhdsa_sha2_192f::private_key, crypto::slhdsa_sha2_256s::private_key,
                         crypto::slhdsa_sha2_256f::private_key, crypto::slhdsa_shake_128s::private_key, crypto::slhdsa_shake_128f::private_key,
                         crypto::slhdsa_shake_192s::private_key, crypto::slhdsa_shake_192f::private_key, crypto::slhdsa_shake_256s::private_key,
                         crypto::slhdsa_shake_256f::private_key, crypto::pkcs11::private_key>;

    using Verifiers = List<crypto::ed25519::public_key, crypto::ed448::public_key, crypto::p256::public_key, crypto::p384::public_key,
                           crypto::p521::public_key, crypto::rsa::public_key, crypto::mldsa44::public_key, crypto::mldsa65::public_key,
                           crypto::mldsa87::public_key, crypto::slhdsa_sha2_128s::public_key, crypto::slhdsa_sha2_128f::public_key,
                           crypto::slhdsa_sha2_192s::public_key, crypto::slhdsa_sha2_192f::public_key, crypto::slhdsa_sha2_256s::public_key,
                           crypto::slhdsa_sha2_256f::public_key, crypto::slhdsa_shake_128s::public_key, crypto::slhdsa_shake_128f::public_key,
                           crypto::slhdsa_shake_192s::public_key, crypto::slhdsa_shake_192f::public_key, crypto::slhdsa_shake_256s::public_key,
                           crypto::slhdsa_shake_256f::public_key, crypto::cose::key>;

    using KeyAgreements = List<crypto::x25519::private_key, crypto::x448::private_key, crypto::p256::ecdh_key, crypto::p384::ecdh_key,
                               crypto::p521::ecdh_key>;

    using Aeads = List<crypto::aes_gcm, crypto::aes_gcm_siv, crypto::aes_ccm, crypto::aes_ocb, crypto::aes_siv, crypto::chacha20_poly1305,
                       crypto::xchacha20_poly1305>;

    using StreamCiphers = List<crypto::aes_ctr, crypto::chacha20>;

    using Encapsulators = List<crypto::mlkem512::encapsulation_key, crypto::mlkem768::encapsulation_key, crypto::mlkem1024::encapsulation_key>;

    using Decapsulators = List<crypto::mlkem512::decapsulation_key, crypto::mlkem768::decapsulation_key, crypto::mlkem1024::decapsulation_key>;

    // Types outside every family: a hasher, a MAC, a block cipher mode, an
    // error, a secret, plain values
    using Outsiders = List<crypto::sha256, crypto::hmac<crypto::sha256>, crypto::aes_cbc, crypto::aes_cmac, crypto::error, crypto::secret<32>,
                           crypto::secret_bytes, sgcl::hash::crc32, int, std::string, sgcl::string>;

    template<template<class> class Req, class... T>
    constexpr bool all(List<T...>) {
        return (Req<T>::value && ...);
    }

    template<template<class> class Req, class... T>
    constexpr bool none(List<T...>) {
        return (!Req<T>::value && ...);
    }

    // req::declares<T, F> as a trait of T, for the lists
    template<class F>
    struct Declares {
        template<class T>
        struct of : std::bool_constant<req::declares<T, F>> {};
    };

    template<class T> using IsPrivateKey = Declares<family::private_key>::of<T>;
    template<class T> using IsPublicKey = Declares<family::public_key>::of<T>;
    template<class T> using IsSigner = Declares<family::signer>::of<T>;
    template<class T> using IsVerifier = Declares<family::verifier>::of<T>;
    template<class T> using IsKeyAgreement = Declares<family::key_agreement>::of<T>;
    template<class T> using IsAead = Declares<family::aead>::of<T>;
    template<class T> using IsStreamCipher = Declares<family::stream_cipher>::of<T>;
    template<class T> using IsEncapsulator = Declares<family::encapsulator>::of<T>;
    template<class T> using IsDecapsulator = Declares<family::decapsulator>::of<T>;

    // Every member, 115 of the module's (and net::ssh's 2 in units.cpp): 27
    // private keys, 24 public keys, 22 signers, 22 verifiers, 5 key
    // agreements, 7 AEADs, 2 stream ciphers, 3 and 3 halves of a KEM
    static_assert(all<IsPrivateKey>(PrivateKeys()));
    static_assert(all<IsPublicKey>(PublicKeys()));
    static_assert(all<IsSigner>(Signers()));
    static_assert(all<IsVerifier>(Verifiers()));
    static_assert(all<IsKeyAgreement>(KeyAgreements()));
    static_assert(all<IsAead>(Aeads()));
    static_assert(all<IsStreamCipher>(StreamCiphers()));
    static_assert(all<IsEncapsulator>(Encapsulators()) && all<IsDecapsulator>(Decapsulators()));
    // through a reference, as `const req::declares<F> auto&` sees it
    static_assert(req::declares<const crypto::ed25519::private_key&, family::private_key> && req::declares<crypto::aes_gcm&&, family::aead>
                  && req::declares<const crypto::mlkem768::encapsulation_key&, family::encapsulator>
                  && req::declares<crypto::mlkem1024::decapsulation_key&&, family::decapsulator>);

    // and nothing outside: the outsiders in no family
    static_assert(none<IsPrivateKey>(Outsiders()) && none<IsPublicKey>(Outsiders()) && none<IsSigner>(Outsiders()) && none<IsVerifier>(Outsiders())
                  && none<IsKeyAgreement>(Outsiders()) && none<IsAead>(Outsiders()) && none<IsStreamCipher>(Outsiders())
                  && none<IsEncapsulator>(Outsiders()) && none<IsDecapsulator>(Outsiders()));
    static_assert(!req::declares<crypto::aes_gcm, sgcl::hash::family::hasher> && !req::declares<const crypto::sha256&, family::private_key>);
    // across the families: a public key signs nothing, a private key is no
    // public key, an ECDH key and an X25519 key sign nothing, a signing key
    // agrees on nothing, an AEAD is no stream cipher and the reverse
    static_assert(none<IsPrivateKey>(PublicKeys()) && none<IsSigner>(PublicKeys()) && none<IsKeyAgreement>(PublicKeys()));
    static_assert(none<IsPublicKey>(PrivateKeys()) && none<IsVerifier>(PrivateKeys()));
    static_assert(none<IsSigner>(KeyAgreements()) && none<IsKeyAgreement>(SigningKeys()));
    static_assert(!req::declares<crypto::hpke::private_key, family::signer> && !req::declares<crypto::hpke::private_key, family::key_agreement>);
    static_assert(!req::declares<crypto::x25519::public_key, family::verifier> && !req::declares<crypto::x448::public_key, family::verifier>
                  && !req::declares<crypto::hpke::public_key, family::verifier>);
    static_assert(none<IsStreamCipher>(Aeads()) && none<IsAead>(StreamCiphers()));
    // No tag implies another: a key on a token signs and is no private key
    // of the family (no PKCS #8, no generate: its key stays on the token),
    // no verifier, no key agreement; COSE's key verifies and is no public key
    // of a kind
    static_assert(!req::declares<crypto::pkcs11::private_key, family::private_key> && !req::declares<crypto::pkcs11::private_key, family::verifier>
                  && !req::declares<crypto::pkcs11::private_key, family::key_agreement> && !req::declares<crypto::pkcs11::private_key, family::decapsulator>);
    static_assert(std::is_same_v<decltype(std::declval<const crypto::pkcs11::private_key&>().sign(span<const byte>())),
                                 sgcl::expected<sgcl::vector<byte>, crypto::error>>);
    static_assert(!req::declares<crypto::cose::key, family::public_key> && !req::declares<crypto::cose::key, family::signer>);
    // the KEM's halves apart, and outside the other families
    static_assert(none<IsDecapsulator>(Encapsulators()) && none<IsEncapsulator>(Decapsulators()));
    static_assert(none<IsEncapsulator>(PublicKeys()) && none<IsDecapsulator>(PrivateKeys()) && none<IsEncapsulator>(PrivateKeys())
                  && none<IsDecapsulator>(PublicKeys()) && none<IsEncapsulator>(KeyAgreements()) && none<IsDecapsulator>(KeyAgreements()));
    static_assert(none<IsSigner>(Decapsulators()) && none<IsPrivateKey>(Decapsulators()) && none<IsVerifier>(Encapsulators())
                  && none<IsPublicKey>(Encapsulators()));

    // A secret's text form declares no family (DESIGN 761): neither text
    // nor bytes, so no keep-form of the library takes it, a string is not
    // made of it without a line that says so, a slice (which needs an owner
    // of a family) cannot be made of it, and nothing hashes it
    size_t keeps_text(const req::declares<sgcl::family::text> auto& t) {
        return sgcl::string(t).size();
    }

    template<class T>
    concept KeptAsText = requires(const T& t) { keeps_text(t); };

    static_assert(!req::declares<crypto::secret_text, sgcl::family::text> && !req::declares<crypto::secret_text, sgcl::family::bytes>);
    static_assert(!req::declares<const crypto::secret_text&, sgcl::family::text>);
    static_assert(!req::declares<crypto::secret_bytes, sgcl::family::bytes> && !req::declares<crypto::secret<32>, sgcl::family::bytes>);
    static_assert(!std::is_constructible_v<sgcl::string, const crypto::secret_text&> && !std::is_convertible_v<const crypto::secret_text&, sgcl::string>);
    static_assert(!std::is_constructible_v<string_slice, const crypto::secret_text&> && !std::is_constructible_v<slice<const byte>, const crypto::secret_text&>);
    static_assert(!std::is_default_constructible_v<std::hash<crypto::secret_text>>);
    static_assert(!KeptAsText<crypto::secret_text>);   // the library's keep-form of text refuses it
    static_assert(KeptAsText<sgcl::string> && KeptAsText<string_slice>);

    // The ML-KEM keys: each set's encapsulation a type of its own, so that
    // one set's result is not taken for another's; one decapsulation key's
    // half of its set only; a decapsulation key move-only, an encapsulation
    // key a value; only the library makes a key
    static_assert(!std::is_same_v<crypto::mlkem512::encapsulation, crypto::mlkem768::encapsulation>
                  && !std::is_same_v<crypto::mlkem768::encapsulation, crypto::mlkem1024::encapsulation>);
    static_assert(std::is_same_v<decltype(std::declval<const crypto::mlkem512::decapsulation_key&>().encapsulation_key()), crypto::mlkem512::encapsulation_key>);
    static_assert(std::is_same_v<decltype(std::declval<const crypto::mlkem1024::encapsulation_key&>().encapsulate()), crypto::mlkem1024::encapsulation>);
    static_assert(!std::is_copy_constructible_v<crypto::mlkem768::decapsulation_key> && std::is_nothrow_move_constructible_v<crypto::mlkem768::decapsulation_key>
                  && std::is_copy_constructible_v<crypto::mlkem768::encapsulation_key>);
    static_assert(!std::is_default_constructible_v<crypto::mlkem768::decapsulation_key> && !std::is_default_constructible_v<crypto::mlkem768::encapsulation_key>);
    // the key classes are final over the bases of detail/mlkem_keys.h, which
    // carry the families' lines; == within one set's class, not across sets
    static_assert(std::is_final_v<crypto::mlkem768::encapsulation_key> && std::is_final_v<crypto::mlkem768::decapsulation_key>
                  && std::derived_from<crypto::mlkem768::encapsulation_key, crypto::detail::mlkem::EncapsulationKey<crypto::mlkem768::encapsulation_key>>
                  && std::derived_from<crypto::mlkem1024::decapsulation_key, crypto::detail::mlkem::DecapsulationKey<crypto::mlkem1024::decapsulation_key>>);
    static_assert(std::equality_comparable<crypto::mlkem512::encapsulation_key> && std::equality_comparable<crypto::mlkem1024::decapsulation_key>
                  && !std::equality_comparable_with<crypto::mlkem512::encapsulation_key, crypto::mlkem768::encapsulation_key>
                  && !std::equality_comparable_with<crypto::mlkem768::decapsulation_key, crypto::mlkem1024::decapsulation_key>);
    static_assert(noexcept(std::declval<const crypto::mlkem768::encapsulation_key&>() == std::declval<const crypto::mlkem768::encapsulation_key&>())
                  && !noexcept(std::declval<const crypto::mlkem768::decapsulation_key&>() == std::declval<const crypto::mlkem768::decapsulation_key&>()));

    // A key on a token is a handle of the atomic protocol (atomic<H>: Pkcs11.AKeyIsAHandleOfTheAtomicProtocol)
    static_assert(sgcl::req::handle<crypto::pkcs11::private_key>);

    // The PEM forms of mixin::private_key: on the keys with PKCS #8, the
    // encrypted ones too (Ed448 and X448 have them since DESIGN 647); none
    // on ML-DSA, SLH-DSA and hpke, which have no PKCS #8 here
    template<class T> struct HasPem : std::bool_constant<requires(const T& k) { k.to_pem(); }> {};
    template<class T> struct HasEncryptedPem : std::bool_constant<requires(const T& k, span<const byte> t) {
        k.to_pem(t);
        k.to_pkcs8_der(t);
        T::from_pem(t);
        T::from_pem(t, t);
        T::from_pkcs8_der(t, t);
    }> {};
    using Pkcs8Keys = List<crypto::ed25519::private_key, crypto::ed448::private_key, crypto::p256::private_key, crypto::p384::private_key,
                           crypto::p521::private_key, crypto::p256::ecdh_key, crypto::p384::ecdh_key, crypto::p521::ecdh_key,
                           crypto::rsa::private_key, crypto::x25519::private_key, crypto::x448::private_key>;
    static_assert(all<HasPem>(Pkcs8Keys()) && all<HasEncryptedPem>(Pkcs8Keys()));
    static_assert(!HasPem<crypto::mldsa65::private_key>::value && !HasPem<crypto::slhdsa_sha2_128f::private_key>::value
                  && !HasPem<crypto::hpke::private_key>::value && !HasEncryptedPem<crypto::mldsa44::private_key>::value);

    // The members' layout and the traits of their copies and moves, as they
    // were before the package (2acb20eee, printed by a probe over its
    // headers): the providers that went were empty bases and the ones that
    // stay keep their copies trivial and noexcept. The traits hold on every
    // platform; the sizes and alignments are this machine's (Apple arm64)
#if defined(__APPLE__) && defined(__aarch64__)
#define LAYOUT_SIZE(T, size, align) static_assert(sizeof(T) == size && alignof(T) == align, #T)
#else
#define LAYOUT_SIZE(T, size, align) static_assert(true)
#endif
#define LAYOUT(T, size, align, standard, trivial, nothrow_copy, nothrow_move, nothrow_move_assign) \
    LAYOUT_SIZE(T, size, align); \
    static_assert(std::is_standard_layout_v<T> == bool(standard) && std::is_trivially_copyable_v<T> == bool(trivial) \
                  && std::is_nothrow_copy_constructible_v<T> == bool(nothrow_copy) && std::is_nothrow_move_constructible_v<T> == bool(nothrow_move) \
                  && std::is_nothrow_move_assignable_v<T> == bool(nothrow_move_assign), #T)
    LAYOUT(crypto::ed25519::private_key, 288, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::ed25519::public_key, 192, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::ed448::private_key, 228, 1, 1, 0, 0, 1, 1);
    LAYOUT(crypto::ed448::public_key, 57, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::x25519::private_key, 64, 1, 1, 0, 0, 1, 1);
    LAYOUT(crypto::x25519::public_key, 32, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::x448::private_key, 112, 1, 1, 0, 0, 1, 1);
    LAYOUT(crypto::x448::public_key, 56, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::hpke::private_key, 224, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::hpke::public_key, 144, 4, 1, 1, 1, 1, 1);
    LAYOUT(crypto::p256::private_key, 104, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::p256::public_key, 65, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::p256::ecdh_key, 104, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::p384::private_key, 152, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::p384::public_key, 97, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::p384::ecdh_key, 152, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::p521::private_key, 208, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::p521::public_key, 133, 1, 1, 1, 1, 1, 1);
    LAYOUT(crypto::p521::ecdh_key, 208, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::rsa::private_key, 96, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::rsa::public_key, 72, 8, 1, 0, 1, 1, 1);
    LAYOUT(crypto::mldsa44::private_key, 8, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mldsa44::public_key, 8, 8, 1, 0, 1, 1, 1);
    LAYOUT(crypto::mldsa65::private_key, 8, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mldsa65::public_key, 8, 8, 1, 0, 1, 1, 1);
    LAYOUT(crypto::mldsa87::private_key, 8, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mldsa87::public_key, 8, 8, 1, 0, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_128s::private_key, 608, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_128s::public_key, 568, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_128f::private_key, 608, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_128f::public_key, 568, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_192s::private_key, 648, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_192s::public_key, 592, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_192f::private_key, 648, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_192f::public_key, 592, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_256s::private_key, 688, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_256s::public_key, 616, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_256f::private_key, 688, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_sha2_256f::public_key, 616, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_128s::private_key, 608, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_128s::public_key, 568, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_128f::private_key, 608, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_128f::public_key, 568, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_192s::private_key, 648, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_192s::public_key, 592, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_192f::private_key, 648, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_192f::public_key, 592, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_256s::private_key, 688, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_256s::public_key, 616, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::slhdsa_shake_256f::private_key, 688, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::slhdsa_shake_256f::public_key, 616, 8, 1, 1, 1, 1, 1);
    LAYOUT(crypto::pkcs11::private_key, 8, 8, 1, 0, 1, 1, 1);
    LAYOUT(crypto::cose::key, 208, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_gcm, 1280, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_gcm_siv, 1008, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_ccm, 1008, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_ocb, 1792, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_siv, 2032, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::chacha20_poly1305, 33, 1, 1, 0, 0, 1, 1);
    LAYOUT(crypto::xchacha20_poly1305, 33, 1, 1, 0, 0, 1, 1);
    LAYOUT(crypto::aes_ctr, 1056, 16, 1, 0, 0, 1, 1);
    LAYOUT(crypto::chacha20, 136, 8, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mlkem512::encapsulation_key, 2880, 2, 1, 1, 1, 1, 1);
    LAYOUT(crypto::mlkem512::decapsulation_key, 3746, 2, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mlkem768::encapsulation_key, 5824, 2, 1, 1, 1, 1, 1);
    LAYOUT(crypto::mlkem768::decapsulation_key, 7074, 2, 1, 0, 0, 1, 1);
    LAYOUT(crypto::mlkem1024::encapsulation_key, 9792, 2, 1, 1, 1, 1, 1);
    LAYOUT(crypto::mlkem1024::decapsulation_key, 11426, 2, 1, 0, 0, 1, 1);
#undef LAYOUT
#undef LAYOUT_SIZE

    // The forms that take the members of a family a protocol knows, one
    // template each with the kinds in its requires-clause (DESIGN 647):
    // every kind it names passes, a key of another kind — the module's or a
    // program's member of the family (Min* below) — does not compile.
    // tls::identity::from_key, dkim::signer::from_key, acme::account_key::
    // from_key: tests/net/families.cpp; ssh::private_key::from_key:
    // tests/net/ssh/units.cpp
    template<class K> struct JwkOf : std::bool_constant<std::is_constructible_v<crypto::jose::jwk, K>> {};
    template<class K> struct CoseKeyOf : std::bool_constant<std::is_constructible_v<crypto::cose::key, const K&>> {};
    template<class K> struct CoseSigns : std::bool_constant<requires(const K& k, span<const byte> p) { crypto::cose::sign1(p, k); }> {};
    template<class K> struct AgeRecipientOf : std::bool_constant<std::is_constructible_v<crypto::age::recipient, const K&>> {};
    template<class K> struct AgeIdentityOf : std::bool_constant<std::is_constructible_v<crypto::age::identity, K>> {};
    template<class K> struct X509Signs : std::bool_constant<std::is_convertible_v<const K&, crypto::x509::signing_key>> {};
    template<class K> struct Pkcs11Derives : std::bool_constant<requires(const crypto::pkcs11::private_key& t, const K& peer) { t.derive(peer); }> {};

    using JoseKeys = List<crypto::p256::private_key, crypto::p384::private_key, crypto::p521::private_key, crypto::rsa::private_key,
                          crypto::ed25519::private_key, crypto::ed448::private_key, crypto::x25519::private_key, crypto::x448::private_key,
                          const crypto::p256::public_key&, const crypto::p384::public_key&, const crypto::p521::public_key&, const crypto::rsa::public_key&,
                          const crypto::ed25519::public_key&, const crypto::ed448::public_key&, const crypto::x25519::public_key&,
                          const crypto::x448::public_key&>;
    static_assert(all<JwkOf>(JoseKeys()));
    static_assert(none<JwkOf>(List<crypto::p256::ecdh_key, crypto::mldsa65::private_key, crypto::hpke::private_key, const crypto::mldsa65::public_key&,
                                   const crypto::hpke::public_key&, crypto::aes_gcm, int>()));
    using CoseVerifiers = List<crypto::p256::public_key, crypto::p384::public_key, crypto::p521::public_key, crypto::ed25519::public_key,
                               crypto::ed448::public_key, crypto::rsa::public_key>;
    static_assert(all<CoseKeyOf>(CoseVerifiers()) && none<CoseKeyOf>(List<crypto::x25519::public_key, crypto::mldsa44::public_key, crypto::p256::private_key>()));
    static_assert(all<CoseSigns>(List<crypto::p256::private_key, crypto::p384::private_key, crypto::p521::private_key, crypto::ed25519::private_key,
                                      crypto::ed448::private_key>()));
    static_assert(none<CoseSigns>(List<crypto::rsa::private_key, crypto::x25519::private_key, crypto::mldsa44::private_key>()));   // RSA names its algorithm
    static_assert(all<AgeRecipientOf>(List<crypto::x25519::public_key, crypto::ed25519::public_key, crypto::rsa::public_key>())
                  && none<AgeRecipientOf>(List<crypto::p256::public_key, crypto::x448::public_key, crypto::ed448::public_key>()));
    static_assert(all<AgeIdentityOf>(List<crypto::x25519::private_key, crypto::ed25519::private_key, crypto::rsa::private_key>())
                  && none<AgeIdentityOf>(List<crypto::p256::private_key, crypto::x448::private_key, crypto::ed448::private_key, const crypto::x25519::private_key&>()));
    static_assert(all<X509Signs>(List<crypto::p256::private_key, crypto::p384::private_key, crypto::p521::private_key, crypto::ed25519::private_key,
                                      crypto::ed448::private_key, crypto::rsa::private_key, crypto::pkcs11::private_key>()));
    static_assert(none<X509Signs>(List<crypto::x25519::private_key, crypto::p256::ecdh_key, crypto::mldsa65::private_key, crypto::p256::public_key>()));
    static_assert(all<Pkcs11Derives>(List<crypto::p256::public_key, crypto::p384::public_key, crypto::p521::public_key>())
                  && none<Pkcs11Derives>(List<crypto::x25519::public_key, crypto::ed25519::public_key, crypto::p256::private_key>()));
    // the closed lists are asked before the family, so a probe of std's
    // traits with the class itself is false, not a cycle (DESIGN 744 point 1)
    static_assert(std::is_nothrow_copy_constructible_v<crypto::jose::jwk> && std::is_copy_constructible_v<crypto::cose::key>
                  && std::is_copy_constructible_v<crypto::age::recipient> && std::is_nothrow_move_constructible_v<crypto::age::identity>
                  && std::is_copy_constructible_v<crypto::x509::signing_key>);
    static_assert(!std::is_constructible_v<crypto::cose::key, const crypto::age::recipient&> && !std::is_convertible_v<const crypto::cose::key&, crypto::x509::signing_key>
                  && !std::is_constructible_v<crypto::jose::jwk, const crypto::cose::key&>);
}

// The minimal classes of a program, one per family: the line and the
// contract, nothing else (MIXINS.md §9). Their values are worked out by hand
namespace program {
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::span;
    namespace family = sgcl::crypto::family;

    inline unsigned sum(span<const byte> b) noexcept {
        unsigned s = 0;
        for (byte x : b) {
            s += unsigned(x);
        }
        return s;
    }

    // A "signature": the key's byte plus the sum of the message's bytes,
    // and the message's length, each modulo 256
    struct SignerBody {
        unsigned char key = 0;

        sgcl::vector<byte> sign(span<const byte> m) const {
            return sgcl::vector<byte>{byte((key + sum(m)) & 0xFF), byte(m.size() & 0xFF)};
        }
    };

    struct MinSigner : SignerBody {
        using families = sgcl::families<family::signer>;
    };

    struct VerifierBody {
        unsigned char key = 0;

        [[nodiscard]] bool verify(span<const byte> m, span<const byte> s) const noexcept {
            return s.size() == 2 && s[0] == byte((key + sum(m)) & 0xFF) && s[1] == byte(m.size() & 0xFF);
        }
    };

    struct MinVerifier : VerifierBody {
        using families = sgcl::families<family::verifier>;
    };

    // A private key whose public half is its number doubled
    struct PublicKeyBody {
        int k = 0;
        friend bool operator==(const PublicKeyBody&, const PublicKeyBody&) = default;
    };

    struct MinPublicKey : PublicKeyBody {
        using families = sgcl::families<family::public_key>;
        friend bool operator==(const MinPublicKey&, const MinPublicKey&) = default;
    };

    struct PrivateKeyBody {
        int k = 0;

        MinPublicKey public_key() const noexcept {
            return MinPublicKey{{2 * k}};
        }
    };

    struct MinPrivateKey : PrivateKeyBody {
        using families = sgcl::families<family::private_key>;
    };

    // Diffie-Hellman in the group of 23 with the generator 5, the textbook's
    // numbers: a = 6 gives A = 5^6 mod 23 = 8, b = 15 gives B = 5^15 mod 23 =
    // 19, and both sides get 19^6 mod 23 = 8^15 mod 23 = 2
    inline unsigned power_mod(unsigned g, unsigned e, unsigned p) noexcept {
        unsigned r = 1;
        for (unsigned i = 0; i < e; ++i) {
            r = r * g % p;
        }
        return r;
    }

    struct AgreementPublic {
        unsigned y = 0;
    };

    struct AgreementBody {
        unsigned x = 0;

        AgreementPublic public_key() const noexcept {
            return AgreementPublic{power_mod(5, x, 23)};
        }

        sgcl::expected<unsigned, sgcl::crypto::error> shared_secret(const AgreementPublic& peer) const noexcept {
            if (peer.y == 0) {
                return sgcl::unexpected(sgcl::crypto::error(sgcl::crypto::errc::invalid_key));
            }
            return power_mod(peer.y, x, 23);
        }
    };

    struct MinAgreement : AgreementBody {
        using families = sgcl::families<family::key_agreement>;
    };

    // An AEAD through mixin::aead over its two primitives: the text XORed
    // with key ^ nonce[0], the one-byte tag the sum of the plaintext, the
    // additional data and the nonce's byte, modulo 256
    struct MinAead
    : sgcl::crypto::mixin::aead<MinAead> {
        using families = sgcl::families<family::aead>;

        static constexpr size_t nonce_size = 1;
        static constexpr size_t tag_size = 1;
        static constexpr uint64_t max_plaintext_size = 1u << 20;

        unsigned char key = 0;

    private:
        friend class sgcl::crypto::mixin::aead<MinAead>;

        static constexpr const char* _name = "program::MinAead";

        void _check() const noexcept {
        }

        static unsigned char _tag(const unsigned char* plain, size_t n, const unsigned char* aad, size_t aad_size, unsigned char nonce) noexcept {
            unsigned s = nonce;
            for (size_t i = 0; i < n; ++i) {
                s += plain[i];
            }
            for (size_t i = 0; i < aad_size; ++i) {
                s += aad[i];
            }
            return static_cast<unsigned char>(s & 0xFF);
        }

        void _seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            const unsigned char t = _tag(in, n, aad, aad_size, nonce[0]);
            for (size_t i = 0; i < n; ++i) {
                out[i] = static_cast<unsigned char>(in[i] ^ key ^ nonce[0]);
            }
            out[n] = t;
        }

        bool _open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size,
                   unsigned char* out) const noexcept {
            const unsigned char expected = *tag;
            for (size_t i = 0; i < n; ++i) {
                out[i] = static_cast<unsigned char>(in[i] ^ key ^ nonce[0]);
            }
            if (_tag(out, n, aad, aad_size, nonce[0]) != expected) {
                for (size_t i = 0; i < n; ++i) {
                    out[i] = 0;
                }
                return false;
            }
            return true;
        }
    };

    // A stream cipher whose keystream byte at position i is key + i modulo
    // 256; seek(block) moves to block * 4
    struct CipherBody {
        unsigned char key = 0;
        uint64_t position = 0;

        void xor_key_stream(span<byte> out, span<const byte> in) noexcept {
            for (size_t i = 0; i < in.size(); ++i) {
                out[i] = in[i] ^ byte((key + position++) & 0xFF);
            }
        }

        void seek(uint32_t block) noexcept {
            position = uint64_t(block) * 4;
        }
    };

    struct MinCipher : CipherBody {
        using families = sgcl::families<family::stream_cipher>;
    };

    // A KEM of one byte: the decapsulation key's seed s, its encapsulation
    // key s + 1; an encapsulation's shared key is 3 * ek modulo 256, its
    // ciphertext that key XOR ek
    struct MinEncapsulation {
        unsigned char shared_key = 0;
        sgcl::vector<byte> ciphertext;
    };

    struct EncapsulationBody {
        unsigned char ek = 0;

        sgcl::vector<byte> bytes() const {
            return sgcl::vector<byte>{byte(ek)};
        }

        MinEncapsulation encapsulate() const {
            const auto k = static_cast<unsigned char>(3 * ek);
            return MinEncapsulation{k, sgcl::vector<byte>{byte(k ^ ek)}};
        }
    };

    struct MinEncapsulator : EncapsulationBody {
        using families = sgcl::families<family::encapsulator>;

        static sgcl::expected<MinEncapsulator, sgcl::crypto::error> from_bytes(span<const byte> b) {
            if (b.size() != 1) {
                return sgcl::unexpected(sgcl::crypto::error(sgcl::crypto::errc::invalid_key));
            }
            MinEncapsulator e;
            e.ek = static_cast<unsigned char>(b[0]);
            return e;
        }
    };

    struct MinDecapsulator {
        using families = sgcl::families<family::decapsulator>;

        unsigned char s = 0;

        static MinDecapsulator generate() noexcept {
            return MinDecapsulator{41};
        }

        static sgcl::expected<MinDecapsulator, sgcl::crypto::error> from_seed(span<const byte> b) {
            if (b.size() != 1) {
                return sgcl::unexpected(sgcl::crypto::error(sgcl::crypto::errc::invalid_key));
            }
            return MinDecapsulator{static_cast<unsigned char>(b[0])};
        }

        unsigned char seed() const noexcept {
            return s;
        }

        MinEncapsulator encapsulation_key() const noexcept {
            MinEncapsulator e;
            e.ek = static_cast<unsigned char>(s + 1);
            return e;
        }

        sgcl::expected<unsigned char, sgcl::crypto::error> decapsulate(span<const byte> ct) const {
            if (ct.size() != 1) {
                return sgcl::unexpected(sgcl::crypto::error(sgcl::crypto::errc::malformed));
            }
            return static_cast<unsigned char>(static_cast<unsigned char>(ct[0]) ^ static_cast<unsigned char>(s + 1));
        }
    };

    // The look-alikes: the contract's methods and no line; a liar: the line
    // and not the contract
    using LookAlikeSigner = SignerBody;
    using LookAlikeVerifier = VerifierBody;
    using LookAlikePrivateKey = PrivateKeyBody;
    using LookAlikePublicKey = PublicKeyBody;
    using LookAlikeAgreement = AgreementBody;
    using LookAlikeCipher = CipherBody;
    using LookAlikeEncapsulator = EncapsulationBody;

    struct LookAlikeAead {
        sgcl::vector<byte> seal(span<const byte>, span<const byte>) const;
        sgcl::vector<byte> seal(span<const byte>, span<const byte>, span<const byte>) const;
        sgcl::expected<sgcl::vector<byte>, sgcl::crypto::error> open(span<const byte>, span<const byte>) const;
        sgcl::expected<sgcl::vector<byte>, sgcl::crypto::error> open(span<const byte>, span<const byte>, span<const byte>) const;
        size_t seal_to(span<byte>, span<const byte>, span<const byte>) const;
        sgcl::expected<size_t, sgcl::crypto::error> open_to(span<byte>, span<const byte>, span<const byte>) const;
    };

    struct LookAlikeDecapsulator {
        unsigned char s = 0;
        static LookAlikeDecapsulator generate() noexcept;
        static sgcl::expected<LookAlikeDecapsulator, sgcl::crypto::error> from_seed(span<const byte>);
        unsigned char seed() const noexcept;
        MinEncapsulator encapsulation_key() const noexcept;
        sgcl::expected<unsigned char, sgcl::crypto::error> decapsulate(span<const byte>) const;
    };

    template<class F>
    struct Liar {
        using families = sgcl::families<F>;
    };

    // a signer whose sign is not const (the contract asks it of a const key)
    struct ConstLiar {
        using families = sgcl::families<family::signer>;
        sgcl::vector<byte> sign(span<const byte>);
    };
}

namespace {
    using namespace program;

    // the minimal classes are members, the look-alikes and the liars are not
    static_assert(req::declares<MinSigner, family::signer> && req::declares<MinVerifier, family::verifier>
                  && req::declares<MinPrivateKey, family::private_key> && req::declares<MinPublicKey, family::public_key>
                  && req::declares<MinAgreement, family::key_agreement> && req::declares<MinAead, family::aead>
                  && req::declares<MinCipher, family::stream_cipher> && req::declares<MinEncapsulator, family::encapsulator>
                  && req::declares<MinDecapsulator, family::decapsulator>);
    static_assert(!req::declares<LookAlikeSigner, family::signer> && !req::declares<LookAlikeVerifier, family::verifier>
                  && !req::declares<LookAlikePrivateKey, family::private_key> && !req::declares<LookAlikePublicKey, family::public_key>
                  && !req::declares<LookAlikeAgreement, family::key_agreement> && !req::declares<LookAlikeAead, family::aead>
                  && !req::declares<LookAlikeCipher, family::stream_cipher> && !req::declares<LookAlikeEncapsulator, family::encapsulator>
                  && !req::declares<LookAlikeDecapsulator, family::decapsulator>);
    static_assert(!req::declares<Liar<family::signer>, family::signer> && !req::declares<Liar<family::verifier>, family::verifier>
                  && !req::declares<Liar<family::private_key>, family::private_key> && !req::declares<Liar<family::public_key>, family::public_key>
                  && !req::declares<Liar<family::key_agreement>, family::key_agreement> && !req::declares<Liar<family::aead>, family::aead>
                  && !req::declares<Liar<family::stream_cipher>, family::stream_cipher> && !req::declares<Liar<family::encapsulator>, family::encapsulator>
                  && !req::declares<Liar<family::decapsulator>, family::decapsulator> && !req::declares<ConstLiar, family::signer>);
    // The two providers in the form of MIXINS.md §6: a public default
    // constructor, a copy only for the class that derives it (a provider is
    // never taken by value), which keeps its own copy as it was
    using AeadProvider = crypto::mixin::aead<MinAead>;
    using KeyProvider = crypto::mixin::private_key<crypto::ed25519::private_key>;
    static_assert(std::is_nothrow_default_constructible_v<AeadProvider> && !std::is_copy_constructible_v<AeadProvider>
                  && !std::is_copy_assignable_v<AeadProvider> && std::is_empty_v<AeadProvider>);
    static_assert(std::is_nothrow_default_constructible_v<KeyProvider> && !std::is_copy_constructible_v<KeyProvider>
                  && !std::is_copy_assignable_v<KeyProvider> && std::is_empty_v<KeyProvider>);
    static_assert(std::is_nothrow_copy_constructible_v<MinAead> && std::is_trivially_copyable_v<MinAead> && sizeof(MinAead) == 1);
    static_assert(std::derived_from<crypto::aes_gcm, crypto::mixin::aead<crypto::aes_gcm>>
                  && std::derived_from<crypto::rsa::private_key, crypto::mixin::private_key<crypto::rsa::private_key>>
                  && std::derived_from<crypto::mldsa44::private_key, crypto::mixin::private_key<crypto::mldsa44::private_key>>);
    // the provider is no member and declares nothing: the class's line does
    static_assert(!req::declares<AeadProvider, family::aead> && !req::declares<KeyProvider, family::private_key>);

    // each declares its own family alone
    static_assert(!req::declares<MinSigner, family::private_key> && !req::declares<MinPrivateKey, family::signer>
                  && !req::declares<MinPublicKey, family::verifier> && !req::declares<MinAgreement, family::private_key>);
    // the closed lists refuse a program's member of the family
    static_assert(!JwkOf<MinPrivateKey>::value && !JwkOf<const MinPublicKey&>::value && !CoseKeyOf<MinVerifier>::value && !CoseKeyOf<MinPublicKey>::value
                  && !CoseSigns<MinSigner>::value && !AgeRecipientOf<MinPublicKey>::value && !AgeIdentityOf<MinPrivateKey>::value
                  && !X509Signs<MinSigner>::value && !Pkcs11Derives<MinPublicKey>::value);

    // Functions written once over a family, in the form the library takes
    template<class K>
    auto public_half(const req::declares<family::private_key> auto& k) -> K {
        return k.public_key();
    }

    template<class K>
    requires req::declares<K, family::public_key>
    bool copies_and_compares(const K& k) {
        K copy = k;
        K assigned = copy;
        assigned = k;
        return copy == k && assigned == copy && !(copy != k);
    }

    auto sign_with(const req::declares<family::signer> auto& k, span<const byte> m) {
        return k.sign(m);
    }

    bool verify_with(const req::declares<family::verifier> auto& k, span<const byte> m, span<const byte> s) {
        return k.verify(m, s);
    }

    // A key that signs and has a public half: two families of one object
    template<class K>
    requires req::declares<K, family::signer> && req::declares<K, family::private_key>
    bool signs_and_verifies(const K& key, span<const byte> message) {
        auto sig = sign_with(key, message);
        const span<const byte> s(reinterpret_cast<const byte*>(sig.data()), sig.size());
        if (!verify_with(key.public_key(), message, s)) {
            return false;
        }
        std::vector<unsigned char> bad(reinterpret_cast<const unsigned char*>(sig.data()), reinterpret_cast<const unsigned char*>(sig.data()) + sig.size());
        bad[bad.size() / 2] ^= 1;
        return !verify_with(key.public_key(), message, view(bad));
    }

    bool agree_with(const req::declares<family::key_agreement> auto& mine, const req::declares<family::key_agreement> auto& theirs) {
        auto x = mine.shared_secret(theirs.public_key());
        auto y = theirs.shared_secret(mine.public_key());
        return x && y && *x == *y;
    }

    // every form of the AEAD family: seal and open into new vectors, with
    // and without additional data, seal_to and open_to into the caller's
    // buffer; a forgery refused
    std::string seal_and_open(const req::declares<family::aead> auto& key, const bytes_t& nonce, const std::string& text) {
        const std::string aad = "header";
        auto sealed = key.seal(view(nonce), view(text), view(aad));
        auto opened = key.open(view(nonce), span<const byte>(sealed.data(), sealed.size()), view(aad));
        if (!opened) {
            return "not opened";
        }
        auto bare = key.seal(view(nonce), view(text));
        auto bare_opened = key.open(view(nonce), span<const byte>(bare.data(), bare.size()));
        if (!bare_opened || *bare_opened != *opened) {
            return "the form without additional data differs";
        }
        bytes_t buffer(sealed.size());
        if (key.seal_to(out_view(buffer), view(nonce), view(text)) != bare.size()) {
            return "seal_to: not the sealed length";
        }
        if (std::memcmp(buffer.data(), bare.data(), bare.size()) != 0) {
            return "seal_to: not seal's bytes";
        }
        bytes_t plain(text.size());
        auto n = key.open_to(out_view(plain), view(nonce), view(buffer));
        if (!n || *n != text.size() || std::string(plain.begin(), plain.end()) != text) {
            return "open_to: not the text";
        }
        sealed[0] ^= byte(1);
        if (key.open(view(nonce), span<const byte>(sealed.data(), sealed.size()), view(aad))) {
            return "a forgery opened";
        }
        return std::string(reinterpret_cast<const char*>(opened->data()), opened->size());
    }

    // the keystream XORed twice gives the text back; seek(0) starts it again
    bytes_t keystream_twice(req::declares<family::stream_cipher> auto& encrypt, req::declares<family::stream_cipher> auto& decrypt, const bytes_t& text) {
        bytes_t c(text.size());
        encrypt.xor_key_stream(out_view(c), view(text));
        bytes_t p(text.size());
        decrypt.xor_key_stream(out_view(p), view(c));
        bytes_t again(text.size());
        encrypt.seek(0u);
        encrypt.xor_key_stream(out_view(again), view(text));
        return again == c ? p : bytes_t();
    }

    // an encapsulation to any set's key, its decapsulation by the key's owner
    bool kem_round_trip(const req::declares<family::decapsulator> auto& dk, const req::declares<family::encapsulator> auto& ek) {
        auto e = ek.encapsulate();
        auto k = dk.decapsulate(e.ciphertext);
        return k && *k == e.shared_key;
    }

    // the static forms of the KEM families, through the class as a template
    // parameter: a key generated, its half's bytes read back, its seed read
    // back
    template<class Dk>
    requires req::declares<Dk, family::decapsulator>
    bool kem_static_forms() {
        auto dk = Dk::generate();
        auto ek = dk.encapsulation_key();
        using Ek = decltype(ek);
        static_assert(req::declares<Ek, family::encapsulator>);
        auto again = Ek::from_bytes(ek.bytes());
        if (!again || !kem_round_trip(dk, *again)) {
            return false;
        }
        auto seed = dk.seed();
        if constexpr (requires { seed.bytes(); }) {
            auto same = Dk::from_seed(seed.bytes());
            return same && kem_round_trip(*same, ek);
        } else {
            const byte b[1] = {byte(seed)};
            auto same = Dk::from_seed(span<const byte>(b, 1));
            return same && kem_round_trip(*same, ek);
        }
    }

    // The forms over every member, asked at compile time (a member's call
    // is run below where it is cheap)
    template<class K> struct GivesItsPublicHalf : std::bool_constant<requires(const K& k) { public_half<decltype(k.public_key())>(k); }> {};
    template<class K> struct CopiesAndCompares : std::bool_constant<requires(const K& k) { copies_and_compares(k); }> {};
    template<class K> struct SignsWith : std::bool_constant<requires(const K& k, span<const byte> m) { sign_with(k, m); }> {};
    template<class K> struct VerifiesWith : std::bool_constant<requires(const K& k, span<const byte> m) { verify_with(k, m, m); }> {};
    template<class K> struct SignsAndVerifies : std::bool_constant<requires(const K& k, span<const byte> m) { signs_and_verifies(k, m); }> {};
    template<class K> struct Agrees : std::bool_constant<requires(const K& a, const K& b) { agree_with(a, b); }> {};
    template<class K> struct SealsAndOpens : std::bool_constant<requires(const K& k, const bytes_t& n, const std::string& t) { seal_and_open(k, n, t); }> {};
    template<class K> struct Streams : std::bool_constant<requires(K& a, K& b, const bytes_t& t) { keystream_twice(a, b, t); }> {};
    template<class K> struct KemForms : std::bool_constant<requires { kem_static_forms<K>(); }> {};
    static_assert(all<GivesItsPublicHalf>(PrivateKeys()) && all<CopiesAndCompares>(PublicKeys()) && all<SignsWith>(Signers())
                  && all<VerifiesWith>(Verifiers()) && all<SignsAndVerifies>(SigningKeys()) && all<Agrees>(KeyAgreements())
                  && all<SealsAndOpens>(Aeads()) && all<Streams>(StreamCiphers()) && all<KemForms>(Decapsulators()));
    // and refuse what is no member, a look-alike among them
    static_assert(!SignsWith<LookAlikeSigner>::value && !VerifiesWith<LookAlikeVerifier>::value && !GivesItsPublicHalf<LookAlikePrivateKey>::value
                  && !CopiesAndCompares<LookAlikePublicKey>::value && !Agrees<LookAlikeAgreement>::value && !SealsAndOpens<LookAlikeAead>::value
                  && !Streams<LookAlikeCipher>::value && !KemForms<LookAlikeDecapsulator>::value && !SignsWith<crypto::x25519::private_key>::value
                  && !VerifiesWith<crypto::x25519::public_key>::value && !SignsWith<crypto::pkcs11::session>::value);

    const bytes_t key32 = repeat(7, 32);
}

TEST(Crypto_Families, EverySignerSignsWhatItsPublicKeyVerifies) {
    const std::string m = "the message of every signer";
    EXPECT_TRUE(signs_and_verifies(crypto::ed25519::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::ed448::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::p256::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::p384::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::p521::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::rsa::private_key::generate(2048), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::mldsa44::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::slhdsa_sha2_128f::private_key::generate(), view(m)));
    EXPECT_TRUE(signs_and_verifies(crypto::slhdsa_shake_128f::private_key::generate(), view(m)));
    // the empty message, and the edge of a hash block
    EXPECT_TRUE(signs_and_verifies(crypto::p256::private_key::generate(), span<const byte>()));
    EXPECT_TRUE(signs_and_verifies(crypto::ed448::private_key::generate(), view(repeat(1, 128))));
    // COSE's key verifies through the family what its key's kind signs:
    // Ed25519's signature of the data (EdDSA)
    auto ed = crypto::ed25519::private_key::generate();
    const crypto::cose::key ck(ed.public_key());
    auto sig = sign_with(ed, view(m));
    EXPECT_TRUE(verify_with(ck, view(m), span<const byte>(sig.data(), sig.size())));
    EXPECT_FALSE(verify_with(ck, view(std::string("another message")), span<const byte>(sig.data(), sig.size())));
    EXPECT_FALSE(verify_with(ck, view(m), span<const byte>()));
}

TEST(Crypto_Families, EveryPrivateKeyGivesItsPublicHalf) {
    // the public half through the family is the key's own, a value that
    // copies and compares; two keys' halves differ
    auto check = [](const auto& a, const auto& b) {
        using P = std::remove_cvref_t<decltype(a.public_key())>;
        const P pa = public_half<P>(a);
        EXPECT_TRUE(pa == a.public_key());
        EXPECT_FALSE(pa == public_half<P>(b));
        EXPECT_TRUE(copies_and_compares(pa));
    };
    check(crypto::ed25519::private_key::generate(), crypto::ed25519::private_key::generate());
    check(crypto::ed448::private_key::generate(), crypto::ed448::private_key::generate());
    check(crypto::x25519::private_key::generate(), crypto::x25519::private_key::generate());
    check(crypto::x448::private_key::generate(), crypto::x448::private_key::generate());
    check(crypto::p256::private_key::generate(), crypto::p256::private_key::generate());
    check(crypto::p384::ecdh_key::generate(), crypto::p384::ecdh_key::generate());
    check(crypto::p521::private_key::generate(), crypto::p521::private_key::generate());
    check(crypto::mldsa44::private_key::generate(), crypto::mldsa44::private_key::generate());
    check(crypto::slhdsa_shake_128f::private_key::generate(), crypto::slhdsa_shake_128f::private_key::generate());
    check(crypto::hpke::private_key::generate(crypto::hpke::kem::dhkem_x25519), crypto::hpke::private_key::generate(crypto::hpke::kem::dhkem_x25519));
}

TEST(Crypto_Families, EveryKeyAgreementAgrees) {
    EXPECT_TRUE(agree_with(crypto::x25519::private_key::generate(), crypto::x25519::private_key::generate()));
    EXPECT_TRUE(agree_with(crypto::x448::private_key::generate(), crypto::x448::private_key::generate()));
    EXPECT_TRUE(agree_with(crypto::p256::ecdh_key::generate(), crypto::p256::ecdh_key::generate()));
    EXPECT_TRUE(agree_with(crypto::p384::ecdh_key::generate(), crypto::p384::ecdh_key::generate()));
    EXPECT_TRUE(agree_with(crypto::p521::ecdh_key::generate(), crypto::p521::ecdh_key::generate()));
}

TEST(Crypto_Families, EveryAeadSealsWhatItOpens) {
    const std::string text = "a text sealed by every AEAD of the module";
    EXPECT_EQ(seal_and_open(crypto::aes_gcm(view(key32)), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_gcm_siv(view(key32)), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_ccm(view(repeat(7, 16))), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_ocb(view(repeat(7, 16))), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_siv(view(key32)), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_siv(view(key32)), bytes_t(), text), text);   // the deterministic form: no nonce
    EXPECT_EQ(seal_and_open(crypto::chacha20_poly1305(view(key32)), repeat(1, 12), text), text);
    EXPECT_EQ(seal_and_open(crypto::xchacha20_poly1305(view(key32)), repeat(1, 24), text), text);
    EXPECT_EQ(seal_and_open(crypto::aes_gcm(view(key32)), repeat(1, 12), ""), "");
    EXPECT_EQ(seal_and_open(crypto::aes_siv(view(key32)), repeat(1, 12), ""), "");
}

TEST(Crypto_Families, EveryKemRoundTrips) {
    EXPECT_TRUE(kem_static_forms<crypto::mlkem512::decapsulation_key>());
    EXPECT_TRUE(kem_static_forms<crypto::mlkem768::decapsulation_key>());
    EXPECT_TRUE(kem_static_forms<crypto::mlkem1024::decapsulation_key>());
}

// Every operation of every family on the minimal classes of a program,
// through the same functions: what the library writes over a family runs on
// a class that gives only the contract
TEST(Crypto_Families, TheFamiliesOnAProgramsClasses) {
    // sign and verify: "ab" is 0x61 + 0x62 = 0xC3, plus the key 5: 0xC8; length 2
    MinSigner signer;
    signer.key = 5;
    MinVerifier verifier;
    verifier.key = 5;
    const std::string ab = "ab";
    auto sig = sign_with(signer, view(ab));
    ASSERT_EQ(sig.size(), 2u);
    EXPECT_EQ(unsigned(sig[0]), 0xC8u);
    EXPECT_EQ(unsigned(sig[1]), 2u);
    EXPECT_TRUE(verify_with(verifier, view(ab), span<const byte>(sig.data(), sig.size())));
    EXPECT_FALSE(verify_with(verifier, view(std::string("ba!")), span<const byte>(sig.data(), sig.size())));
    auto empty = sign_with(signer, span<const byte>());   // the empty message: the key alone, length 0
    EXPECT_EQ(unsigned(empty[0]), 5u);
    EXPECT_EQ(unsigned(empty[1]), 0u);
    EXPECT_TRUE(verify_with(verifier, span<const byte>(), span<const byte>(empty.data(), empty.size())));
    EXPECT_FALSE(verify_with(verifier, view(ab), span<const byte>()));
    // the public half: 21 doubled
    MinPrivateKey priv;
    priv.k = 21;
    EXPECT_EQ(public_half<MinPublicKey>(priv).k, 42);
    EXPECT_TRUE(copies_and_compares(public_half<MinPublicKey>(priv)));
    // the agreement: 6 and 15 in the group of 23 agree on 2
    MinAgreement alice;
    alice.x = 6;
    MinAgreement bob;
    bob.x = 15;
    EXPECT_EQ(alice.public_key().y, 8u);
    EXPECT_EQ(bob.public_key().y, 19u);
    EXPECT_EQ(*alice.shared_secret(bob.public_key()), 2u);
    EXPECT_TRUE(agree_with(alice, bob));
    EXPECT_EQ(alice.shared_secret(AgreementPublic{0}).error().code(), crypto::errc::invalid_key);
    // the AEAD through mixin::aead: "Hi" (0x48 0x69) under the key 0x10 and
    // the nonce 0x01 seals to 0x59 0x78, the tag 0x48 + 0x69 + 0x01 = 0xB2
    MinAead aead;
    aead.key = 0x10;
    const bytes_t nonce = {0x01};
    auto sealed = aead.seal(view(nonce), view(std::string("Hi")));
    ASSERT_EQ(sealed.size(), 3u);
    EXPECT_EQ(unsigned(sealed[0]), 0x59u);
    EXPECT_EQ(unsigned(sealed[1]), 0x78u);
    EXPECT_EQ(unsigned(sealed[2]), 0xB2u);
    EXPECT_EQ(seal_and_open(aead, nonce, "a program's AEAD"), "a program's AEAD");
    EXPECT_EQ(seal_and_open(aead, nonce, ""), "");
    // the provider's contract on the program's class: the nonce's length,
    // the room in the output, a tag that does not match
    EXPECT_THROW((void)aead.seal(view(repeat(1, 2)), view(ab)), std::invalid_argument);
    bytes_t small(2);
    EXPECT_THROW((void)aead.seal_to(out_view(small), view(nonce), view(ab)), std::length_error);
    auto forged = sealed;
    forged[2] ^= byte(1);
    bytes_t out(2, 0xEE);
    EXPECT_EQ(aead.open_to(out_view(out), view(nonce), span<const byte>(forged.data(), forged.size())).error().code(), crypto::errc::authentication);
    EXPECT_EQ(out, bytes_t(2, 0));   // nothing of a forgery's text left
    EXPECT_EQ(aead.open(view(nonce), span<const byte>()).error().code(), crypto::errc::authentication);   // shorter than a tag
    // the stream cipher: the keystream 7, 8, 9 over 1, 2, 3 is 6, 10, 10
    MinCipher a;
    a.key = 7;
    MinCipher b;
    b.key = 7;
    const bytes_t text = {1, 2, 3};
    EXPECT_EQ(keystream_twice(a, b, text), text);
    MinCipher c;
    c.key = 7;
    bytes_t ct(3);
    c.xor_key_stream(out_view(ct), view(text));
    EXPECT_EQ(ct, (bytes_t{6, 10, 10}));
    c.seek(1u);   // block 1: position 4, the keystream 11
    bytes_t one(1);
    c.xor_key_stream(out_view(one), view(bytes_t{0}));
    EXPECT_EQ(one, bytes_t{11});
    // the KEM: seed 41, encapsulation key 42, shared key 126, ciphertext 126 ^ 42 = 84
    auto dk = MinDecapsulator::generate();
    auto ek = dk.encapsulation_key();
    auto e = ek.encapsulate();
    EXPECT_EQ(unsigned(e.shared_key), 126u);
    ASSERT_EQ(e.ciphertext.size(), 1u);
    EXPECT_EQ(unsigned(e.ciphertext[0]), 84u);
    EXPECT_TRUE(kem_round_trip(dk, ek));
    EXPECT_TRUE(kem_static_forms<MinDecapsulator>());
    EXPECT_EQ(dk.decapsulate(span<const byte>()).error().code(), crypto::errc::malformed);
    EXPECT_EQ(MinEncapsulator::from_bytes(span<const byte>()).error().code(), crypto::errc::invalid_key);
}

// aes_siv through mixin::aead (DESIGN 647): the SIV in front, as RFC 5297 §6
// lays it out (A.1's vector: siv.cpp); every form of the mixin, in place
// both ways; the output apart from the nonce and the associated data, which
// open reads after it has written; the contract's exceptions of the mixin
TEST(Crypto_Families, AesSivThroughTheMixin) {
    const crypto::aes_siv siv(view(key32));
    const std::string text = "sixteen bytes, and more";
    auto sealed = siv.seal(view(std::string("nonce")), view(text));
    ASSERT_EQ(sealed.size(), text.size() + 16);
    // the tag in front: the ciphertext is AES-CTR under the second key half
    // from the SIV with bits 31 and 63 cleared; flipping a ciphertext bit
    // flips the same plaintext bit before the SIV is checked, so a change
    // past the first 16 bytes and one in them both fail
    auto changed = sealed;
    changed[16] ^= byte(1);
    EXPECT_FALSE(siv.open(view(std::string("nonce")), span<const byte>(changed.data(), changed.size())));
    changed = sealed;
    changed[0] ^= byte(1);
    EXPECT_FALSE(siv.open(view(std::string("nonce")), span<const byte>(changed.data(), changed.size())));
    // seal_to and open_to in place
    bytes_t buffer(text.size() + 16);
    std::memcpy(buffer.data(), text.data(), text.size());
    EXPECT_EQ(siv.seal_to(out_view(buffer), view(std::string("nonce")), view(buffer.data(), text.size())), text.size() + 16);
    EXPECT_EQ(hex(buffer), hex(reinterpret_cast<const unsigned char*>(sealed.data()), sealed.size()));
    auto n = siv.open_to(out_view(buffer), view(std::string("nonce")), view(buffer));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buffer.data()), *n), text);
    // an output over the nonce or the associated data: invalid_argument
    bytes_t record(64);
    EXPECT_THROW((void)siv.seal_to(out_view(record), view(record.data() + 20, 8), view(text)), std::invalid_argument);   // the output is the first 39 bytes
    EXPECT_EQ(siv.seal_to(out_view(record), view(record.data() + 40, 8), view(text)), text.size() + 16);   // a nonce past them is apart
    EXPECT_THROW((void)siv.open_to(out_view(record), view(std::string("nonce")), view(reinterpret_cast<const unsigned char*>(sealed.data()), sealed.size()),
                                   view(record.data() + 2, 4)),
                 std::invalid_argument);
    // too small an output, a shifted overlap, sealed data shorter than a tag
    bytes_t small(text.size() + 15);
    EXPECT_THROW((void)siv.seal_to(out_view(small), view(std::string("nonce")), view(text)), std::length_error);
    EXPECT_THROW((void)siv.seal_to(out_view(buffer), view(std::string("nonce")), view(buffer.data() + 1, 4)), std::invalid_argument);
    EXPECT_EQ(siv.open(view(std::string("nonce")), view(repeat(0, 15))).error().code(), crypto::errc::authentication);
    // a key moved from
    crypto::aes_siv a(view(key32));
    crypto::aes_siv b = std::move(a);
    EXPECT_THROW((void)a.seal(view(std::string("nonce")), view(text)), std::logic_error);
    EXPECT_THROW((void)a.open(view(std::string("nonce")), span<const byte>(sealed.data(), sealed.size())), std::logic_error);
    EXPECT_TRUE(b.open(view(std::string("nonce")), span<const byte>(sealed.data(), sealed.size())));
}

TEST(Crypto_Families, EveryStreamCipherUndoesItself) {
    const bytes_t text = repeat(9, 1000);
    crypto::aes_ctr ce(view(repeat(7, 16)), view(repeat(1, 16)));
    crypto::aes_ctr cd(view(repeat(7, 16)), view(repeat(1, 16)));
    EXPECT_EQ(keystream_twice(ce, cd, text), text);
    crypto::chacha20 he(view(key32), view(repeat(1, 12)));
    crypto::chacha20 hd(view(key32), view(repeat(1, 12)));
    EXPECT_EQ(keystream_twice(he, hd, text), text);
}

// The PEM of the mixin keeps each type's own messages: the prefix of the
// NIST curves and RSA, none for the 25519 and 448 keys; a second label read
// only by the type it belongs to (EC PRIVATE KEY by an ECDSA key, not by an
// ECDH key; RSA PRIVATE KEY by RSA)
TEST(Crypto_Families, ThePemOfTheMixinKeepsEachTypesMessages) {
    auto message = [](const auto& r) { return r ? std::string() : std::string(r.error().message().as_string_view()); };
    // another algorithm's key: unsupported (the module's README, The rules)
    auto ed = crypto::ed25519::private_key::generate();
    EXPECT_EQ(crypto::ed448::private_key::from_pem(ed.to_pem().as_span()).error().code(), crypto::errc::unsupported);
    EXPECT_EQ(crypto::x448::private_key::from_pem(ed.to_pem().as_span()).error().code(), crypto::errc::unsupported);
    // the messages of read_key_pem with no prefix, as Crypto_KeyPem.MessagesNameTheKeyType has them with one
    const std::string x448_block = "-----BEGIN X448 KEY-----\nAAAA\n-----END X448 KEY-----\n";
    EXPECT_EQ(message(crypto::x448::private_key::from_pem(view(x448_block))), "PEM: no private key block");
    auto x = crypto::x448::private_key::generate();
    auto sealed = x.to_pem(crypto::secret_text("pw").as_span(), {.iterations = 1000});
    auto back = crypto::x448::private_key::from_pem(sealed.as_span(), crypto::secret_text("pw").as_span());
    ASSERT_TRUE(back);
    EXPECT_TRUE(*back == x);
    EXPECT_EQ(crypto::x448::private_key::from_pem(sealed.as_span(), crypto::secret_text("wrong").as_span()).error().code(), crypto::errc::authentication);
    EXPECT_EQ(crypto::x448::private_key::from_pem(sealed.as_span()).error().code(), crypto::errc::authentication);
    auto e = crypto::ed448::private_key::generate();
    auto der = e.to_pkcs8_der(crypto::secret_text("pw").as_span(), {.iterations = 1000});
    auto e2 = crypto::ed448::private_key::from_pkcs8_der(der, crypto::secret_text("pw").as_span());
    ASSERT_TRUE(e2);
    EXPECT_TRUE(*e2 == e);
    EXPECT_EQ(crypto::ed448::private_key::from_pkcs8_der(der, crypto::secret_text("").as_span()).error().code(), crypto::errc::authentication);
    // a key moved from: logic_error from every form over its PKCS #8
    auto gone = std::move(e);
    EXPECT_THROW((void)e.to_pem(), std::logic_error);
    EXPECT_THROW((void)e.to_pem(crypto::secret_text("pw").as_span()), std::logic_error);
    EXPECT_THROW((void)e.to_pkcs8_der(crypto::secret_text("pw").as_span()), std::logic_error);
}

namespace {
    // Every form of the two KEM families over one set, at its boundaries:
    // FIPS 203's sizes (§8, Table 3) and the refusals of each form
    template<class Dk, class Ek>
    void kem_forms(size_t ek_size, size_t ct_size) {
        SCOPED_TRACE(typeid(Dk).name());
        auto dk = Dk::generate();
        const Ek ek = dk.encapsulation_key();
        EXPECT_EQ(ek.bytes().size(), ek_size);
        EXPECT_TRUE(kem_round_trip(dk, ek));
        // from_bytes of its own bytes, of none, of one byte short or over
        auto again = Ek::from_bytes(ek.bytes());
        ASSERT_TRUE(again);
        EXPECT_TRUE(*again == ek);
        EXPECT_EQ(Ek::from_bytes(span<const byte>()).error().code(), crypto::errc::invalid_key);
        auto b = ek.bytes();
        EXPECT_EQ(Ek::from_bytes(span<const byte>(b.data(), b.size() - 1)).error().code(), crypto::errc::invalid_key);
        bytes_t longer(b.size() + 1);
        std::memcpy(longer.data(), b.data(), b.size());
        EXPECT_EQ(Ek::from_bytes(view(longer)).error().code(), crypto::errc::invalid_key);
        // a coefficient of q or more (§7.2): the first one 0xFFF
        bytes_t over(b.size());
        std::memcpy(over.data(), b.data(), b.size());
        over[0] = 0xFF;
        over[1] |= 0x0F;
        EXPECT_EQ(Ek::from_bytes(view(over)).error().code(), crypto::errc::invalid_key);
        // from_seed of its own seed, of 63 and 65 bytes, of none
        auto seed = dk.seed();
        auto same = Dk::from_seed(seed.bytes());
        ASSERT_TRUE(same);
        EXPECT_TRUE(*same == dk);
        EXPECT_TRUE(same->encapsulation_key() == ek);
        EXPECT_EQ(Dk::from_seed(span<const byte>(seed.bytes().data(), 63)).error().code(), crypto::errc::invalid_key);
        bytes_t seed65(65);
        EXPECT_EQ(Dk::from_seed(view(seed65)).error().code(), crypto::errc::invalid_key);
        EXPECT_EQ(Dk::from_seed(span<const byte>()).error().code(), crypto::errc::invalid_key);
        // decapsulate of none, of one byte short, of a ciphertext that is no
        // genuine one (a pseudorandom key, §6.3, not the encapsulated one)
        auto e = ek.encapsulate();
        EXPECT_EQ(e.ciphertext.size(), ct_size);
        EXPECT_EQ(dk.decapsulate(span<const byte>()).error().code(), crypto::errc::malformed);
        EXPECT_EQ(dk.decapsulate(span<const byte>(e.ciphertext.data(), e.ciphertext.size() - 1)).error().code(), crypto::errc::malformed);
        auto bad = e.ciphertext;
        bad[0] ^= byte(1);
        auto rejected = dk.decapsulate(span<const byte>(bad.data(), bad.size()));
        ASSERT_TRUE(rejected);
        EXPECT_FALSE(*rejected == e.shared_key);
        // two encapsulations differ; another key's decapsulation does not agree
        EXPECT_FALSE(ek.encapsulate().ciphertext == e.ciphertext);
        auto other = Dk::generate();
        EXPECT_FALSE(other == dk);
        EXPECT_FALSE(other.encapsulation_key() == ek);
        EXPECT_FALSE(*other.decapsulate(span<const byte>(e.ciphertext.data(), e.ciphertext.size())) == e.shared_key);
        // clone, a move, a move onto itself, a key moved from
        auto c = dk.clone();
        EXPECT_TRUE(c == dk);
        Dk moved = std::move(c);
        EXPECT_TRUE(moved == dk);
        EXPECT_THROW((void)c.seed(), std::logic_error);
        EXPECT_THROW((void)c.clone(), std::logic_error);
        EXPECT_THROW((void)c.encapsulation_key(), std::logic_error);
        EXPECT_THROW((void)c.decapsulate(span<const byte>(e.ciphertext.data(), e.ciphertext.size())), std::logic_error);
        EXPECT_THROW((void)(c == dk), std::logic_error);
        EXPECT_THROW((void)(dk == c), std::logic_error);
        Dk& self = moved;
        moved = std::move(self);
        EXPECT_TRUE(moved == dk);
        c = std::move(moved);   // a key moved from, assigned again
        EXPECT_TRUE(c == dk);
        EXPECT_TRUE(kem_round_trip(c, ek));
    }
}

TEST(Crypto_Families, EveryKemFormAtItsBoundaries) {
    kem_forms<crypto::mlkem512::decapsulation_key, crypto::mlkem512::encapsulation_key>(800, 768);
    kem_forms<crypto::mlkem768::decapsulation_key, crypto::mlkem768::encapsulation_key>(1184, 1088);
    kem_forms<crypto::mlkem1024::decapsulation_key, crypto::mlkem1024::encapsulation_key>(1568, 1568);
}

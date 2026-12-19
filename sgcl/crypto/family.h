//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of crypto (DESIGN 734, 786, 788, MIXINS.md §2–§3): a class is
// a member by one line in its body, `using families =
// sgcl::families<crypto::family::signer, …>;`, and its contract met, checked
// where it is passed (req::declares<T, crypto::family::x>). Membership is
// nominal: a type with the methods and no line is refused. Every family is
// static — a key is made, read and written per key, a signature, an
// agreement or an encapsulation per handshake, an AEAD and a stream cipher
// per record — so a function takes the full class, `const
// req::declares<crypto::family::x> auto&` (`req::declares<…> auto&` for a
// stream cipher, whose keystream moves on), and calls the contract's
// methods by name. No interface value exists (DESIGN 786 Q2: the protocols
// that sign — TLS, X.509, JOSE, COSE, DKIM, SSH, ACME — write the
// algorithm and check the key against a certificate, so they take the
// kinds they know, `requires sgcl::detail::OneOf<…>` on the full class, and
// nothing in the library keeps a signer it does not know). The shared code
// is in two providers: mixin::private_key<D> (the PEM and encrypted PKCS #8
// forms) and mixin::aead<D> (seal, open, seal_to, open_to over the class's
// _seal and _open); the other families have none. No family implies
// another: a private key need not sign (x25519) and a signer need not be a
// private key of the family (a key on a PKCS #11 token), and the same for
// the public halves.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>
#include <type_traits>

namespace sgcl::inline v1::crypto {
    class error;   // error.h

    namespace detail {
        // The contracts, each a concept (a compound requirement left
        // unsatisfied in a constexpr variable's initializer crashes Apple
        // clang's AST dump, which tools/header_budget.py and
        // tools/inline_audit.py read; DESIGN 763 point 1)
        template<class R>
        concept AnyExpected = requires(const R& r) {
            r.has_value();
            r.error();
        };

        template<class R>
        concept ClassResult = std::is_class_v<std::remove_cvref_t<R>>;

        template<class K>
        concept PrivateKeyContract = std::movable<K> && requires(const K& k) {
            { k.public_key() } -> ClassResult;
        };

        template<class K>
        concept PublicKeyContract = std::copyable<K> && std::equality_comparable<K>;

        template<class K>
        concept SignerContract = requires(const K& k, span<const byte> m) {
            { k.sign(m) };
        };

        template<class K>
        concept VerifierContract = requires(const K& k, span<const byte> m, span<const byte> s) {
            { k.verify(m, s) } -> std::same_as<bool>;
        };

        template<class K>
        concept KeyAgreementContract = requires(const K& k) {
            { k.shared_secret(k.public_key()) } -> AnyExpected;
        };

        template<class A>
        concept AeadContract = requires(const A& a, span<const byte> n, span<const byte> p, span<byte> out) {
            { a.seal(n, p) } -> std::same_as<vector<byte>>;
            { a.seal(n, p, p) } -> std::same_as<vector<byte>>;
            { a.open(n, p) } -> std::same_as<expected<vector<byte>, error>>;
            { a.open(n, p, p) } -> std::same_as<expected<vector<byte>, error>>;
            { a.seal_to(out, n, p) } -> std::same_as<size_t>;
            { a.open_to(out, n, p) } -> std::same_as<expected<size_t, error>>;
        };

        template<class C>
        concept StreamCipherContract = requires(C& c, span<byte> out, span<const byte> in) {
            { c.xor_key_stream(out, in) };
            { c.seek(0u) };
        };

        template<class E>
        concept EncapsulatorContract = requires(const E& e, span<const byte> b) {
            { E::from_bytes(b) } -> AnyExpected;
            { e.bytes() } -> std::same_as<vector<byte>>;
            { e.encapsulate() } -> ClassResult;
        };

        template<class D>
        concept DecapsulatorContract = requires(const D& d, span<const byte> b) {
            { D::generate() } -> std::same_as<D>;
            { D::from_seed(b) } -> AnyExpected;
            { d.seed() };
            { d.encapsulation_key() } -> ClassResult;
            { d.decapsulate(b) } -> AnyExpected;
        };
    }

    // The tags, each with its contract over the full class: what a function
    // over `const req::declares<crypto::family::x> auto&` may call by name
    namespace family {
        // A private key: movable, and its public half, public_key(), a value
        // of family::public_key's kind (ed25519, ed448, x25519, x448, hpke,
        // p256, p384 and p521's private_key and ecdh_key, rsa, the ML-DSA
        // and SLH-DSA parameter sets). generate() and the forms of each kind
        // are the class's own; the PEM and encrypted PKCS #8 forms of the
        // keys with a PKCS #8 form are mixin::private_key's
        struct private_key {
            template<class T>
            static constexpr bool contract = detail::PrivateKeyContract<T>;
        };

        // A public key of the same kinds: a value, copied freely and
        // compared with == (the bytes of the key); its reading and writing
        // (from_bytes, bytes, from_pkix_der, to_pkix_der, rsa's PKCS #1) are
        // each class's own
        struct public_key {
            template<class T>
            static constexpr bool contract = detail::PublicKeyContract<T>;
        };

        // A signing key: sign(message), the signature in the kind's own
        // form — Ed25519 and Ed448 pure, ECDSA in DER over the curve's hash
        // (SHA-256, SHA-384, SHA-512), RSA PKCS #1 v1.5 over SHA-256, ML-DSA
        // and SLH-DSA with the empty context, SSH by the key's default
        // algorithm — as bytes, or an expected of them where the key can
        // fail (pkcs11::private_key, a key on a token). The signing private
        // keys of the module, pkcs11::private_key and net::ssh::private_key
        struct signer {
            template<class T>
            static constexpr bool contract = detail::SignerContract<T>;
        };

        // A verifying key: [[nodiscard]] verify(message, signature), false
        // and never an exception for a signature of the wrong form, the
        // signature as its signer's sign(message) gives it. The public keys
        // of the signing keys, cose::key and net::ssh::public_key
        struct verifier {
            template<class T>
            static constexpr bool contract = detail::VerifierContract<T>;
        };

        // A key of a key agreement: shared_secret(peer), the peer a public
        // key of its own kind, an expected<secret<N>, error> — a secret to
        // be put through a key derivation (hkdf) before use, an error where
        // the result would be all zeros or the identity (x25519, x448, p256,
        // p384 and p521's ecdh_key)
        struct key_agreement {
            template<class T>
            static constexpr bool contract = detail::KeyAgreementContract<T>;
        };

        // An AEAD: seal(nonce, plaintext[, aad]) and open(nonce, sealed[,
        // aad]) into a new vector, seal_to and open_to into the caller's
        // buffer (aes_gcm, aes_gcm_siv, aes_ccm, aes_ocb, aes_siv,
        // chacha20_poly1305, xchacha20_poly1305); mixin::aead gives the forms
        // over the class's two primitives and checks the contract
        struct aead {
            template<class T>
            static constexpr bool contract = detail::AeadContract<T>;
        };

        // A stream cipher: xor_key_stream(out, in), its keystream XORed into
        // the data, the calls continuing one another; seek(n) to the start of
        // a block (aes_ctr: a uint64_t) or a counter (chacha20: a uint32_t).
        // No authentication (aes_ctr, chacha20)
        struct stream_cipher {
            template<class T>
            static constexpr bool contract = detail::StreamCipherContract<T>;
        };

        // The two halves of a KEM (mlkem512, mlkem768 and mlkem1024's keys).
        // An encapsulation key: from_bytes(bytes) checked, bytes(),
        // encapsulate() a shared key and its ciphertext as the set's own
        // encapsulation
        struct encapsulator {
            template<class T>
            static constexpr bool contract = detail::EncapsulatorContract<T>;
        };

        // A decapsulation key: generate(), from_seed(seed), seed(),
        // encapsulation_key() its public half, decapsulate(ciphertext) the
        // shared key
        struct decapsulator {
            template<class T>
            static constexpr bool contract = detail::DecapsulatorContract<T>;
        };
    }
}

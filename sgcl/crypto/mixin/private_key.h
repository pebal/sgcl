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
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>

#include <concepts>

// The provider of the private keys (DESIGN 647, 788): what the members of
// family::private_key (family.h) with a PKCS #8 form share, the PEM and the
// encrypted forms over it — ed25519, ed448, p256, p384 and p521's
// private_key and ecdh_key, rsa, x25519, x448 derive it; the ML-DSA and
// SLH-DSA parameter sets and hpke derive it too and get none of its forms.
// Each class keeps its own primitive — the key's making, its PKCS #8 DER
// both ways, its public half — and lists the family in its own line; this
// provider declares nothing and gives what is the same for all of them
// once, its bodies in detail::KeyPemForms (detail/key_pem.h):
//
//   from_pem(text) and from_pem(text, password[, options]): the first
//     private key block of the text (its base64 decoded straight into a
//     secret_bytes, never into managed memory), a PRIVATE KEY read by the
//     class's from_pkcs8_der, the class's second label (EC PRIVATE KEY, RSA
//     PRIVATE KEY) by its own reader, any other a malformed block; with a
//     password an ENCRYPTED PRIVATE KEY decrypted first (pkcs8::decrypt),
//     or OpenSSL's traditional encryption;
//   from_pkcs8_der(encrypted_der, password[, options]): an
//     EncryptedPrivateKeyInfo decrypted, then the class's from_pkcs8_der;
//   to_pem(): "PRIVATE KEY" over the class's to_pkcs8_der, a secret_text;
//   to_pem(password[, options]) and to_pkcs8_der(password[, options]): the
//     PKCS #8 sealed under the password (PBES2, AES-256-CBC by default).
//
// A class without a PKCS #8 form (ML-DSA, SLH-DSA, hpke) has none of
// these: each is constrained on the class's to_pkcs8_der() and
// from_pkcs8_der(der). Each is a template over the class (K, D and nothing
// else) so that the constraint is asked only of a call that fits the form
// (a constraint on a plain member named to_pkcs8_der would be asked while
// the constraint itself looks for the class's to_pkcs8_der, and depend on
// itself), and so that the PEM machinery is named only through K: a key
// with PKCS #8 includes detail/key_pem.h, and a key without one (whose
// header the budget of tools/header_budget.txt holds) pays nothing for it.
// The options are an overload rather than a default argument:
// pkcs8::options is declared only (a program that names options includes
// sgcl/crypto/pkcs8.h), so that a key's header does not bring pkcs8.h and,
// through scrypt.h, the hashers' streams. The class tells
// detail::KeyPemForms, a friend, where it has them, the prefix of its error
// messages (_key_prefix(), "sgcl::crypto::p256: ") and a second PEM label
// with its reader (_legacy_pem_label, _from_legacy_der).
//
// The provider in the form of MIXINS.md §6: D is the final class, reached
// by self(); a public default constructor, a protected copy (a provider is
// never taken by value). The class's own form of a name hides the
// provider's by ordinary lookup, so a class whose own to_pkcs8_der hides
// these (every key with PKCS #8 has one) names them with `using`.
namespace sgcl::inline v1::crypto {
    namespace pkcs8 {
        struct options;
    }

    namespace detail {
        // The bodies of the forms below, over a key with PKCS #8: defined
        // in detail/key_pem.h
        template<class K>
        struct KeyPemForms;

        // A key with a PKCS #8 PrivateKeyInfo both ways
        template<class K>
        concept Pkcs8Key = requires(const K& k, span<const byte> der) {
            { k.to_pkcs8_der() } -> std::same_as<secret_bytes>;
            { K::from_pkcs8_der(der) } -> std::same_as<expected<K, error>>;
        };
    }

    namespace mixin {
        template<class D>
        class private_key {
        public:
            private_key() noexcept = default;

            // The key from PEM text (a file's bytes, read_secret's or the
            // program's): the first private key block, its base64 decoded
            // straight into a secret_bytes. Text around the block is passed
            // over; an encrypted key is errc::authentication ("the key is
            // encrypted: from_pem(text, password)")
            template<class K = D>
            static expected<K, error> from_pem(span<const byte> text) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::from_pem(text);
            }

            // The same, an encrypted block decrypted with the password: an
            // ENCRYPTED PRIVATE KEY (pkcs8::decrypt), or the class's second
            // label under OpenSSL's traditional encryption (DEK-Info); a
            // block that is not encrypted read as from_pem(text) reads it.
            // errc::authentication "the key does not decrypt (a wrong
            // password?)" for a wrong password and, the same, for every
            // failure of a decrypted block (bytes that are not one SEQUENCE,
            // the reader's errors: a key of another kind, a bad scalar): no
            // MAC tells a wrong password from damage (RULES 14.32)
            template<class K = D>
            static expected<K, error> from_pem(span<const byte> text, span<const byte> password) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::from_pem(text, password, nullptr);
            }

            template<class K = D>
            static expected<K, error> from_pem(span<const byte> text, span<const byte> password, const pkcs8::options& o) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::from_pem(text, password, &o);
            }

            // An EncryptedPrivateKeyInfo (DER) of the class's key, decrypted
            // with the password (pkcs8::decrypt); every failure after the
            // decryption, the reader's too, is errc::authentication "the key
            // does not decrypt (a wrong password?)", as a wrong password's
            template<class K = D>
            static expected<K, error> from_pkcs8_der(span<const byte> encrypted_der, span<const byte> password) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::from_pkcs8_der(encrypted_der, password, nullptr);
            }

            template<class K = D>
            static expected<K, error> from_pkcs8_der(span<const byte> encrypted_der, span<const byte> password, const pkcs8::options& o) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::from_pkcs8_der(encrypted_der, password, &o);
            }

            // The same of bytes that have an owner (a vector, a slice), read
            // where they lie; the span forms copy them once first (the
            // parse's elements are views of the bytes)
            template<class K = D, class B>
            static expected<K, error> from_pkcs8_der(const B& encrypted_der, span<const byte> password) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> && req::declares<B, sgcl::family::bytes> {
                return detail::KeyPemForms<K>::from_pkcs8_der(slice<const byte>(encrypted_der), password, nullptr);
            }

            template<class K = D, class B>
            static expected<K, error> from_pkcs8_der(const B& encrypted_der, span<const byte> password, const pkcs8::options& o) noexcept
            requires detail::Pkcs8Key<K> && std::same_as<K, D> && req::declares<B, sgcl::family::bytes> {
                return detail::KeyPemForms<K>::from_pkcs8_der(slice<const byte>(encrypted_der), password, &o);
            }

            // An expected of such an object, passed whole
            // (from_pkcs8_der(io::read_file(p), pw)), is taken as its value:
            // read as the object is; without a value, bad_expected_access<E>
            // with the error's message, as from_pkcs8_der(*e, pw) throws
            // (DESIGN 1079)
            template<class K = D, class B, class E>
            static expected<K, error> from_pkcs8_der(const expected<B, E>& encrypted_der, span<const byte> password)
            requires detail::Pkcs8Key<K> && std::same_as<K, D> && req::declares<B, sgcl::family::bytes> {
                return from_pkcs8_der<K>(encrypted_der.value(), password);
            }

            template<class K = D, class B, class E>
            static expected<K, error> from_pkcs8_der(const expected<B, E>& encrypted_der, span<const byte> password, const pkcs8::options& o)
            requires detail::Pkcs8Key<K> && std::same_as<K, D> && req::declares<B, sgcl::family::bytes> {
                return from_pkcs8_der<K>(encrypted_der.value(), password, o);
            }

            // The key as PEM, "PRIVATE KEY" over its PKCS #8, as Go's
            // pem.Encode of x509.MarshalPKCS8PrivateKey and OpenSSL's genpkey
            // write it: a secret_text (text that is a secret, RULES 3.17),
            // never managed memory; read through as_string_view() or as_span()
            template<class K = D>
            secret_text to_pem() const
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::to_pem(self());
            }

            // The key sealed under the password: "ENCRYPTED PRIVATE KEY" over
            // pkcs8::encrypt (PBES2, AES-256-CBC), ciphertext in a string: an
            // encrypted text is no secret
            template<class K = D>
            string to_pem(span<const byte> password) const
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::to_pem(self(), password, nullptr);
            }

            template<class K = D>
            string to_pem(span<const byte> password, const pkcs8::options& o) const
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::to_pem(self(), password, &o);
            }

            // The EncryptedPrivateKeyInfo (DER) of the key under the password
            template<class K = D>
            vector<byte> to_pkcs8_der(span<const byte> password) const
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::to_pkcs8_der(self(), password, nullptr);
            }

            template<class K = D>
            vector<byte> to_pkcs8_der(span<const byte> password, const pkcs8::options& o) const
            requires detail::Pkcs8Key<K> && std::same_as<K, D> {
                return detail::KeyPemForms<K>::to_pkcs8_der(self(), password, &o);
            }

        protected:
            private_key(const private_key&) noexcept = default;
            private_key& operator=(const private_key&) noexcept = default;

        private:
            SGCL_INLINE_HOT const D& self() const noexcept {
                return static_cast<const D&>(*this);
            }
        };
    }
}

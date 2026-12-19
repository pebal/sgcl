//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// PKCS #12 (RFC 7292): a private key and its certificate chain in one file
// sealed by a password, what browsers, Windows, Java and `openssl pkcs12`
// exchange, and Java's stores of secret keys. Read: every password-based
// encryption of the files in use (pkcs8.h lists them: PBES2 with PBKDF2 or
// scrypt and AES, 3DES, DES or RC2; PBES1; the legacy PBEs of PKCS #12,
// two- and three-key 3DES, RC2-128 and RC2-40, which Windows, OpenSSL 1.x
// and older Java write; RC4 refused, named), the MAC of RFC 7292 (HMAC of
// SHA-1 to SHA-512 under the key of its Appendix B; MD5 refused, named) or
// of RFC 9579 (PBMAC1), nested SafeContents (at most 8 deep) and secret
// bags. Written: what OpenSSL 3 writes by default, the key and the
// certificates under PBES2 with PBKDF2-HMAC-SHA-256 and AES-256-CBC, a MAC
// of HMAC-SHA-256; and stores of secret keys as Java's keytool writes them.
//
// Secrets: the password is read where it lies; the decrypted key and the
// secrets go from the cipher into plain memory (a secret_bytes) and from
// there into the module's typed key, never through managed memory; the MAC
// is compared in constant time and the CBC padding checked in constant time.
namespace sgcl::inline v1::crypto {
    class pkcs12;

    namespace detail {
        // The key of a file: its PKCS #8 bytes and the typed key read from
        // them, in plain memory, zeroed by their destructors
        struct Pkcs12Key;     // src/crypto/pkcs12_state.h (the library's alone)
        struct Pkcs12State;   // src/crypto/pkcs12_state.h (the library's alone)

        struct Pkcs12Access {
            static pkcs12 make(tracked_ptr<Pkcs12State> s) noexcept;

            // The handle's state (the library and its white-box tests)
            static const tracked_ptr<Pkcs12State>& state(const pkcs12& p) noexcept;
        };
    }

    // A PKCS #12 file read: its private key, the certificate chain (the
    // leaf first) and the leaf's friendly name. A handle of one word; the
    // key and the secrets lie in plain memory of their own, shared by
    // copies, zeroed by close() (the end of the file's work, for every
    // handle of the state) or when the collector takes the state
    class pkcs12 {
    public:
        // What a file is written and read with
        struct options {
            string friendly_name;                   // encode: the leaf's and the key's friendlyName; empty: none
            uint32_t iterations = 2048;             // encode: PBKDF2's and the MAC's iterations, OpenSSL 3's default
            uint32_t max_iterations = 1000000;      // parse: more in any of the file's derivations is errc::unsupported
            uint64_t max_total_iterations = 4000000;   // parse: more in all of them together (the MAC, every
                                                       // decryption) is errc::unsupported
            bool allow_no_mac = false;              // parse: a file without a MAC read (errc::authentication if not)
        };

        // The contents of a file (DER or BER) under its password: the MAC
        // checked first (errc::authentication for a wrong password, and for
        // a file without a MAC unless options::allow_no_mac), then every bag
        // decrypted. An empty password is tried as RFC 7292 has it (the
        // BMPString's two zero bytes) and as OpenSSL writes `-passout pass:`
        // (no bytes), the form whose MAC verifies used for the bags.
        // A shrouded key bag in BER is read as DER (OpenSSL reads it so).
        // Under a MAC that verified, what a decryption gives fails as it is
        // (a shrouded key bag of bytes that are not one SEQUENCE
        // errc::malformed); in a file without a MAC every failure after a
        // decryption (a shrouded key bag, Java's shrouded secret bag, an
        // EncryptedData part and its bags; a key of another kind too) is
        // errc::authentication "the content does not decrypt (a wrong
        // password?)", a wrong password's answer (RULES 14.32). Not hidden
        // there: the time; a part whose padding does not read returns at
        // once, one that reads goes on to what it holds. Accepted while a
        // query costs the file's derivation and the work after the padding
        // stays small beside it; it stops holding where an outsider submits
        // altered files without a MAC and times many answers, or for a low
        // count. Evening it out would cost every success constant work; such
        // a program limits its attempts or pads the time.
        // errc::malformed for bytes that do not read, errc::unsupported for
        // what the module does not have (RC4, an MD5 MAC, a public-key
        // integrity mode, a key of another kind, SafeContents nested deeper
        // than 8) and for a derivation past options::max_iterations or all of
        // them past options::max_total_iterations, named in the error. A file
        // of certificates alone has no key
        //
        // A file in an object with an owner (a vector, a slice, a string) is
        // read where it lies; a span is copied once into a buffer of its own,
        // since the elements read from it are views into the bytes
        static expected<pkcs12, error> parse(const req::declares<sgcl::family::bytes> auto& file, span<const byte> password) noexcept {
            return _parse_caught(slice<const byte>(file), password, options());
        }

        static expected<pkcs12, error> parse(const req::declares<sgcl::family::bytes> auto& file, span<const byte> password, const options& o) noexcept {
            return _parse_caught(slice<const byte>(file), password, o);
        }

        // An expected of such an object, passed whole (parse(io::read_file(p),
        // pw)), is taken as its value: read as the object is; without a value,
        // bad_expected_access<E> with the error's message, as parse(*e, pw)
        // throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        static expected<pkcs12, error> parse(const expected<B, E>& file, span<const byte> password) {
            return parse(file.value(), password);
        }

        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        static expected<pkcs12, error> parse(const expected<B, E>& file, span<const byte> password, const options& o) {
            return parse(file.value(), password, o);
        }

        static expected<pkcs12, error> parse(span<const byte> file, span<const byte> password) noexcept {
            return parse(file, password, options());
        }

        SGCL_API static expected<pkcs12, error> parse(span<const byte> file, span<const byte> password, const options& o) noexcept;

        // A file of the key and its chain (the leaf first, the key's;
        // std::invalid_argument for a leaf of another key), written as
        // OpenSSL 3 writes one: the certificates and the key under PBES2
        // (PBKDF2-HMAC-SHA-256, AES-256-CBC), a MAC of HMAC-SHA-256, the
        // leaf and the key tied by a localKeyId. The key is the module's of
        // any kind it signs with (p256/p384/p521::private_key,
        // ed25519::private_key, ed448::private_key, rsa::private_key, through x509::signing_key,
        // or another file's pkcs12::signing_key); std::logic_error for a key
        // on a PKCS #11 token (not exported) or a closed file's key
        SGCL_API static vector<byte> encode(const x509::signing_key& key, const x509::chain& chain, span<const byte> password);

        SGCL_API static vector<byte> encode(const x509::signing_key& key, const x509::chain& chain, span<const byte> password, const options& o);

        // The chain, the leaf first; empty for a file without certificates
        SGCL_API const x509::chain& certificates() const noexcept;

        // The friendlyName of the key's bag, else of the leaf's; empty when none
        SGCL_API string friendly_name() const noexcept;

        // The kind of the key; key_kind::none for a file without one
        SGCL_API x509::key_kind key_kind() const noexcept;

        // The key as the module signs with it (x509::create_certificate,
        // cms::sign): it holds the file's state, so it stays valid however
        // long it is kept, and each of its uses is a use of the file's key:
        // after close() it answers crypto::errc::closed where the signing
        // function has an error and throws std::logic_error where it has
        // none; a signature begun before the close() ends with the key.
        // std::logic_error for a file without a key and after close()
        SGCL_API x509::signing_key signing_key() const;

        // The key's PKCS #8 PrivateKeyInfo, in plain memory: what each kind's
        // from_pkcs8_der reads (p256::private_key::from_pkcs8_der(p.key_pkcs8())).
        // std::logic_error for a file without a key and after close()
        SGCL_API secret_bytes key_pkcs8() const;

        // The secret bags (Java's SecretKeyEntry: AES and HMAC keys), in
        // the file's order
        SGCL_API size_t secret_count() const noexcept;

        // The i-th secret's friendlyName (Java's alias); empty when none.
        // std::out_of_range for i >= secret_count()
        SGCL_API string secret_name(size_t i) const;

        // The OID of the i-th secret's algorithm: "2.16.840.1.101.3.4.1"
        // (AES), "1.2.840.113549.2.9" (HMAC-SHA-256); for a secret bag of
        // another type than Java's, the bag's secretTypeId.
        // std::out_of_range for i >= secret_count()
        SGCL_API string secret_algorithm(size_t i) const;

        // The i-th secret's bytes, a copy in plain memory.
        // std::out_of_range for i >= secret_count(), std::logic_error after
        // close()
        SGCL_API secret_bytes secret(size_t i) const;

        // The bytes of the first secret of that friendlyName
        // (case-sensitive). std::logic_error after close()
        SGCL_API optional<secret_bytes> secret(string_view name) const;

        // The end of the file's work: its key and its secrets zeroed and
        // freed at once, or by the last use running on another thread when
        // it ends (a signature through a signing_key()); a second call does
        // nothing (RULES 3.17). Every copy of the handle and every
        // signing_key() made from it see the close. The certificates, the
        // friendly name, key_kind() and the secrets' names and algorithms
        // stay; signing_key(), key_pkcs8() and secret() throw
        // std::logic_error
        SGCL_API void close() noexcept;

        // A secret key of a store: its alias, its algorithm's OID and its
        // bytes, a secret of the entry's own, set by name (.value =
        // key.clone(), secret_bytes(s) of a secret<N>) and zeroed when the
        // entry goes; move-only, as the secret is (DESIGN 838)
        struct secret_entry {
            string name;                     // the alias (friendlyName)
            string algorithm;                // the OID, "2.16.840.1.101.3.4.1"
            secret_bytes value;              // the key's bytes
        };

        // A store of secret keys as Java's keytool writes one (read by
        // KeyStore.getInstance("PKCS12")): each secret a secretBag of a
        // PrivateKeyInfo { algorithm, value } under PBES2
        // (PBKDF2-HMAC-SHA-256 of o.iterations, AES-256-CBC), a friendlyName
        // and a localKeyID per entry, a MAC of HMAC-SHA-256.
        // std::invalid_argument for no entry, an algorithm that is not an
        // OID, iterations of 0
        SGCL_API static vector<byte> encode_secrets(span<const secret_entry> secrets, span<const byte> password);

        SGCL_API static vector<byte> encode_secrets(span<const secret_entry> secrets, span<const byte> password, const options& o);

    private:
        friend struct detail::Pkcs12Access;
        tracked_ptr<detail::Pkcs12State> _s;

        explicit pkcs12(tracked_ptr<detail::Pkcs12State> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_API static expected<pkcs12, error> _parse_caught(const slice<const byte>& file, span<const byte> password, const options& o) noexcept;
        SGCL_API static expected<pkcs12, error> _parse(const slice<const byte>& file, span<const byte> password, const options& o);
    };

    namespace detail {
        inline pkcs12 Pkcs12Access::make(tracked_ptr<Pkcs12State> s) noexcept {
            return pkcs12(std::move(s));
        }

        inline const tracked_ptr<Pkcs12State>& Pkcs12Access::state(const pkcs12& p) noexcept {
            return p._s;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::pkcs12) == 8);
    static_assert(alignof(sgcl::crypto::pkcs12) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/pkcs12.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), its key and the encodings its
// source and the white-box tests read
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/asn1.h>
#include <src/crypto/detail/key_gate.h>
#include <src/crypto/detail/pbe.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace sgcl::inline v1::crypto {
    namespace detail {
        struct Pkcs12Key {
            secret_bytes pkcs8;
            x509::key_kind kind = x509::key_kind::none;
            optional<p256::private_key> p256;
            optional<p384::private_key> p384;
            optional<p521::private_key> p521;
            optional<ed25519::private_key> ed25519;
            optional<ed448::private_key> ed448;
            optional<rsa::private_key> rsa;
            std::vector<unsigned char> public_der;   // the public half's SubjectPublicKeyInfo: no secret, kept past close()

            // The typed key of PKCS #8 bytes: false for none the module has
            SGCL_API bool read(span<const byte> der);

            // A view of the typed key (the file's signing_key binds it to the
            // state's gate)
            SGCL_API x509::signing_key signer() const;

            // The typed key and the PKCS #8 bytes zeroed and let go (close());
            // the kind and the public half stay
            SGCL_API void wipe() noexcept;
        };

        namespace p12 {
            using encoding::asn1;
            using oid = asn1::oid;

            inline constexpr oid data{"1.2.840.113549.1.7.1"};
            inline constexpr oid encrypted_data{"1.2.840.113549.1.7.6"};
            inline constexpr oid key_bag{"1.2.840.113549.1.12.10.1.1"};
            inline constexpr oid shrouded_key_bag{"1.2.840.113549.1.12.10.1.2"};
            inline constexpr oid cert_bag{"1.2.840.113549.1.12.10.1.3"};
            inline constexpr oid x509_certificate{"1.2.840.113549.1.9.22.1"};
            inline constexpr oid friendly_name{"1.2.840.113549.1.9.20"};
            inline constexpr oid local_key_id{"1.2.840.113549.1.9.21"};
            inline constexpr oid pbes2{"1.2.840.113549.1.5.13"};
            inline constexpr oid kdf_pbkdf2{"1.2.840.113549.1.5.12"};
            inline constexpr oid pbmac1{"1.2.840.113549.1.5.14"};
            inline constexpr oid aes128_cbc{"2.16.840.1.101.3.4.1.2"};
            inline constexpr oid aes192_cbc{"2.16.840.1.101.3.4.1.22"};
            inline constexpr oid aes256_cbc{"2.16.840.1.101.3.4.1.42"};
            inline constexpr oid d_sha1{"1.3.14.3.2.26"};
            inline constexpr oid d_sha224{"2.16.840.1.101.3.4.2.4"};
            inline constexpr oid d_sha256{"2.16.840.1.101.3.4.2.1"};
            inline constexpr oid d_sha384{"2.16.840.1.101.3.4.2.2"};
            inline constexpr oid d_sha512{"2.16.840.1.101.3.4.2.3"};
            inline constexpr oid hmac_sha1{"1.2.840.113549.2.7"};
            inline constexpr oid hmac_sha224{"1.2.840.113549.2.8"};
            inline constexpr oid hmac_sha256{"1.2.840.113549.2.9"};
            inline constexpr oid hmac_sha384{"1.2.840.113549.2.10"};
            inline constexpr oid hmac_sha512{"1.2.840.113549.2.11"};
            inline constexpr oid legacy_pbe{"1.2.840.113549.1.12.1"};   // pbeWithSHAAnd*: 3DES, RC2, RC4

            inline constexpr oid secret_bag{"1.2.840.113549.1.12.10.1.5"};
            inline constexpr oid safe_contents_bag{"1.2.840.113549.1.12.10.1.6"};
            inline constexpr oid d_md5{"1.2.840.113549.2.5"};

            inline error bad(const char* what) {
                return error(errc::malformed, string("sgcl::crypto::pkcs12: ") + string(what));
            }

            SGCL_API optional<hash_id> digest_of(const oid& o) noexcept;

            // The password as RFC 7292 Appendix B.1 has it (pbe.h)
            inline secret_bytes bmp_password(span<const byte> password) {
                return pbe::bmp_password(password);
            }

            // A PBES2 AlgorithmIdentifier and the ciphertext of plaintext
            // (PBKDF2-HMAC-SHA-256 of the iterations, AES-256-CBC), salt and IV random
            inline pair<asn1, vector<byte>> pbes2_encrypt(span<const byte> plaintext, span<const byte> password, uint32_t iterations) {
                pkcs8::options o;
                o.iterations = iterations;
                return pbe::encrypt(plaintext, password, o);
            }

            SGCL_API secret_bytes hmac_of(hash_id h, span<const byte> key, span<const byte> data);

            // What a parse may spend: options::max_iterations one derivation,
            // options::max_total_iterations all of a file's together (the
            // MAC, every decryption), so that a file of many encrypted parts
            // cannot cost a derivation each
            SGCL_API pbe::Limits limits_of(const pkcs12::options& o) noexcept;

            // A bag's attributes: friendlyName and localKeyId, copied out of
            // the bytes they were read from (a decrypted part, freed after it)
            struct Attributes {
                string friendly_name;
                std::vector<uint8_t> local_key_id;
            };

            SGCL_API Attributes attributes_of(const asn1& bag);

            // A secret bag: its friendlyName, the OID of its key's algorithm
            // (or of the bag's type), the key's bytes in plain memory
            struct Secret {
                std::string name;
                std::string algorithm;
                secret_bytes value;
            };

            // What a file's bags gave: the key (decrypted), the certificates,
            // the secrets
            struct Found {
                std::unique_ptr<Pkcs12Key> key;
                Attributes key_attributes;
                bool decrypted = false;   // a decryption ran: a shrouded key bag, a shrouded secret bag, an EncryptedData part
                vector<pair<x509::certificate, Attributes>> certificates;
                std::vector<Secret> secrets;
            };

            // The SafeBags of SafeContents, nested SafeContents bags among
            // them (at most MaxNesting deep) read in the file's order on an
            // explicit stack
            inline constexpr int MaxNesting = 8;

            SGCL_API expected<void, error> read_bags(const asn1& safe, span<const byte> password, pbe::Limits& limits, Found& f);

            // The certificates in the chain's order: the leaf (the key's by
            // its localKeyId, else by its public key, else the first), then
            // each one's issuer the file holds, then the rest as they came
            SGCL_API x509::chain order(Found& f);
        }

        struct Pkcs12State {
            x509::chain certificates;
            string friendly_name;
            // rules-lint: ok zeroed at the end of the work: pkcs12::close() runs close_keys, whose gate runs Pkcs12State::wipe -> Pkcs12Key::wipe
            // (each typed key reset, its destructor zeroing it; pkcs8 zeroed); an x509::signing_key the file gave is a view bound to this
            // state's gate (SignerAccess::of_file), answering errc::closed after that close: the file's close() is its end of work too
            std::unique_ptr<Pkcs12Key> key;   // plain: the private key, a secret its holder zeroes (RULES 3.17) (DESIGN 886)
            // rules-lint: ok zeroed at the end of the work: pkcs12::close() runs close_keys, whose gate runs Pkcs12State::wipe (each
            // value resized to 0 and replaced, secret_bytes zeroing its block); an x509::signing_key the file gave is a view bound to this
            // state's gate (SignerAccess::of_file), answering errc::closed after that close: the file's close() is its end of work too
            // plain: the secrets, zeroed by their holder (RULES 3.17), the file's few (DESIGN 886)
            std::vector<p12::Secret> secrets;   // plain memory: the vector's block holds the secret_bytes
            KeyGate gate;                     // the uses of the key and the secrets, close() (DESIGN 1035)
            bool mac_verified = false;        // parse: the file's MAC verified (false: read under allow_no_mac without one) (DESIGN 1062)
            bool decrypted = false;           // parse: a decryption ran, of the key or of anything else (DESIGN 1062 round 2)

            Pkcs12State() = default;
            Pkcs12State(const Pkcs12State&) = delete;
            Pkcs12State& operator=(const Pkcs12State&) = delete;

            // The gate ended first: a use from a destructor of the same
            // sweep answers closed (RULES 3.8; KeyGate's dying test answers
            // so before the state's memory is read at all)
            ~Pkcs12State() {
                gate.retire();
            }

            // The key's secrets and the secret bags' bytes zeroed and let go:
            // by close() or the last use after it (the gate: no use reads
            // them then); the names, kinds and certificates stay
            SGCL_API void wipe() noexcept;
        };

        // The key's PKCS #8 under the file's gate, for a caller that may not
        // throw (net::tls::identity::from_pkcs12, noexcept): errc::closed
        // after the file's close(), errc::malformed for a file without a
        // key; pkcs12::key_pkcs8() throws these (DESIGN 1035 round 2)
        SGCL_API expected<secret_bytes, error> pkcs8_of(const pkcs12& file) noexcept;

        // Whether the file holds the plaintext of a decryption nothing
        // authenticated: a file read without a MAC (options::allow_no_mac) in
        // which any decryption ran — the key's (a shrouded key bag), a
        // secret's, an EncryptedData part's (certificates: a reader that
        // compares the key with the leaf reads that plaintext too) — so that
        // a reader of the file's contents answers every refusal of them as
        // unauthenticated_key_error() (RULES 14.32; DESIGN 849, 1062). false
        // under a MAC that verified, and for a file in which nothing was
        // decrypted (no oracle to hide: the specific error stands). Not
        // gated: set once by parse, no key read
        SGCL_API bool decrypted_unauthenticated(const pkcs12& file) noexcept;

        // parse's one answer after a decryption no MAC authenticated:
        // errc::authentication, "the content does not decrypt (a wrong
        // password?)" under pkcs12's prefix, the words of every such
        // failure of parse
        SGCL_API error unauthenticated_key_error() noexcept;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the one reader of password-based
// encryption that pkcs8 and pkcs12 share. It takes an AlgorithmIdentifier and
// decrypts: PBES2 (RFC 8018 §6.2: PBKDF2 with HMAC-SHA-1 to SHA-512, or scrypt
// of RFC 7914 §7; AES-128/192/256-CBC, DES-EDE3-CBC, DES-CBC, RC2-CBC), PBES1
// (RFC 8018 §6.1: PBKDF1 with MD5 or SHA-1; DES-CBC or RC2-CBC of 64 effective
// bits) and the PBEs of PKCS #12 (RFC 7292 Appendix C: the key and IV by the
// KDF of its Appendix B over the password as a BMPString; two- and three-key
// 3DES, RC2-128, RC2-40). Written: PBES2 with PBKDF2-HMAC-SHA-256 or scrypt
// and AES-256-CBC only.
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/asn1.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::crypto::detail::pbe {
    using encoding::asn1;
    using oid = asn1::oid;

    inline constexpr oid pbes2{"1.2.840.113549.1.5.13"};
    inline constexpr oid kdf_pbkdf2{"1.2.840.113549.1.5.12"};
    inline constexpr oid kdf_scrypt{"1.3.6.1.4.1.11591.4.11"};
    inline constexpr oid pbe_md5_des{"1.2.840.113549.1.5.3"};
    inline constexpr oid pbe_md5_rc2{"1.2.840.113549.1.5.6"};
    inline constexpr oid pbe_sha1_des{"1.2.840.113549.1.5.10"};
    inline constexpr oid pbe_sha1_rc2{"1.2.840.113549.1.5.11"};
    inline constexpr oid pkcs12_pbe{"1.2.840.113549.1.12.1"};   // .1, .2 RC4; .3 3DES; .4 2-key 3DES; .5 RC2-128; .6 RC2-40
    inline constexpr oid aes128_cbc{"2.16.840.1.101.3.4.1.2"};
    inline constexpr oid aes192_cbc{"2.16.840.1.101.3.4.1.22"};
    inline constexpr oid aes256_cbc{"2.16.840.1.101.3.4.1.42"};
    inline constexpr oid des_ede3_cbc{"1.2.840.113549.3.7"};
    inline constexpr oid des_cbc{"1.3.14.3.2.7"};
    inline constexpr oid rc2_cbc{"1.2.840.113549.3.2"};
    inline constexpr oid hmac_sha1{"1.2.840.113549.2.7"};
    inline constexpr oid hmac_sha224{"1.2.840.113549.2.8"};
    inline constexpr oid hmac_sha256{"1.2.840.113549.2.9"};
    inline constexpr oid hmac_sha384{"1.2.840.113549.2.10"};
    inline constexpr oid hmac_sha512{"1.2.840.113549.2.11"};

    // What a decryption may spend and how its errors read: the iterations of
    // one derivation (each), of all a caller's derivations together (left,
    // taken from), scrypt's memory, the prefix of every message and the text
    // of a wrong password
    struct Limits {
        uint64_t each = 0;
        uint64_t left = UINT64_MAX;
        uint64_t max_memory = 0;
        std::string_view who;     // "sgcl::crypto::pkcs8: "
        std::string_view wrong;   // "the key does not decrypt (a wrong password?)"
        std::string_view each_name = "max_iterations";
        std::string_view left_name = "max_total_iterations";
        // an empty password under a PBE of PKCS #12: 0 both forms tried (the
        // BMPString's two zero bytes, then no bytes), 1 the first, 2 the second
        int empty_form = 0;
        // the password checked already (a PKCS #12 MAC that verified under
        // it): a plaintext that does not read is the input's fault alone
        bool verified = false;

        SGCL_API expected<void, error> take(uint64_t iterations) noexcept;

        SGCL_API error bad(std::string_view what) const;

        SGCL_API error unsupported(std::string_view what) const;

        SGCL_API error authentication() const;

        // A failure in what a decryption gave, its padding read: under a
        // password checked already (verified: a PKCS #12 MAC that verified
        // before the decryption) the failure as it is, the input's fault;
        // otherwise exactly authentication(), the code and message of a
        // padding that does not read. Without a MAC nothing tells a wrong
        // password whose padding passes by chance (about one in 256) from
        // damage, and a second answer would be a padding oracle: the classic
        // attack alters the next-to-last block, so the plaintext's header
        // stays and the failure comes later, in the key's reader (RULES
        // 14.32, DESIGN 844). The rule's paths: crypto::pkcs12's shrouded key
        // bag (bytes that are not one SEQUENCE, a key the module does not
        // read), Java's shrouded secret bag (its key does not read) and an
        // EncryptedData part (its SafeContents and every bag in them), each
        // as it is under a MAC that verified and authentication() without
        // one (allow_no_mac); pkcs8::decrypt, from_pem of an ENCRYPTED
        // PRIVATE KEY and of the traditional encrypted PEM answer
        // authentication() for bytes that are not one SEQUENCE, and the
        // password forms of from_pem and from_pkcs8_der (mixin::private_key,
        // jose::jwk::from_pem) for every failure of the key's reader after
        // the decryption (detail::wrong_password_error). Not closed: the
        // success of pkcs8::decrypt itself, which returns any one SEQUENCE;
        // a key derivation per query bounds it, and the answer must reach
        // whoever alters the ciphertext.
        // not_plaintext: of_plaintext(bad(what)), the text built only when
        // verified
        SGCL_API error not_plaintext(std::string_view what) const;

        SGCL_API error of_plaintext(error e) const;
    };

    enum class Cipher : uint8_t { aes, des, des3, rc2 };

    // The CBC decryption of ct under the key (16, 24 or 32 bytes of AES; 8 of
    // DES; 16 or 24 of 3DES, two-key when 16; 1 to 128 of RC2 with rc2_bits
    // effective) and the IV, the PKCS #7 padding of the block size checked in
    // constant time and taken off: errc::authentication when it does not read
    SGCL_API expected<secret_bytes, error> cbc_decrypt(Cipher c, span<const byte> key, span<const byte> iv, unsigned rc2_bits,
                                                       span<const byte> ct, const Limits& l);

    // The plaintext of ciphertext under the encryption alg names, in plain
    // memory. errc::authentication for a padding that is not PKCS #7's (a
    // wrong password), errc::unsupported (named) for what is not read here,
    // errc::malformed for parameters that do not read
    SGCL_API expected<secret_bytes, error> decrypt(const asn1& alg, span<const byte> ciphertext, span<const byte> password, Limits& limits);

    // The key a KDF AlgorithmIdentifier (PBKDF2 or scrypt) derives from the
    // password: n bytes, or its keyLength when n is 0 (errc::malformed when
    // it names none, or one other than n)
    SGCL_API expected<secret_bytes, error> derive_key(const asn1& kdf, span<const byte> password, size_t n, Limits& limits);

    // A PBES2 AlgorithmIdentifier and the ciphertext of plaintext: the KDF
    // of o (PBKDF2-HMAC-SHA-256 of o.iterations, or scrypt of o.scrypt) and
    // AES-256-CBC, a random 16-byte salt and IV. std::invalid_argument for
    // iterations of 0 or scrypt costs out of range
    SGCL_API pair<asn1, vector<byte>> encrypt(span<const byte> plaintext, span<const byte> password, const pkcs8::options& o);

    // The password as RFC 7292 Appendix B.1 has it: a BMPString, big-endian
    // UTF-16 and two zero bytes; a password that is not UTF-8 is taken byte
    // by byte, as OpenSSL takes it
    SGCL_API secret_bytes bmp_password(span<const byte> password);

    // RFC 7292 Appendix B.2 with the hash h: n bytes for the purpose id (1 a
    // key, 2 an IV, 3 a MAC key)
    SGCL_API secret_bytes pkcs12_kdf(hash_id h, uint8_t id, span<const byte> bmp, span<const byte> salt, uint32_t iterations, size_t n);

    // Whether the bytes are exactly one DER SEQUENCE (its length and nothing
    // after it): a decrypted PrivateKeyInfo that reads
    SGCL_API bool is_one_sequence(span<const byte> b) noexcept;

    // A decrypted key (a PrivateKeyInfo, PKCS #8; RFC 1421's RSAPrivateKey
    // or ECPrivateKey) as the DER key readers take it, or nullopt for bytes
    // that are not one SEQUENCE. The plaintext is the BER encoding of the
    // key (PKCS #8, from memory), and OpenSSL reads it so (RULES §5, read
    // leniently): one DER SEQUENCE is returned as it is; BER that DER's
    // form needs writing for (indefinite lengths, strings in pieces,
    // lengths in more bytes than they need) is written in its definite form
    // straight into the secret_bytes returned, which zeroes it when it lets
    // go of it, a failed write included (RULES 3.17), the plaintext zeroed
    // as it goes; what reads as neither but is one SEQUENCE by its header
    // (is_one_sequence) is returned as it is, for the readers to judge as
    // before. Bytes whose header is not a SEQUENCE's over all of them
    // (DER's or any of BER's length forms) are refused by the header alone,
    // O(1), before any walk. Linear in the bytes: the walks of
    // encoding::asn1, explicit stacks, its max_depth
    SGCL_API optional<secret_bytes> key_sequence(secret_bytes plain);
}

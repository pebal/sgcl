//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// The encodings of RSA's messages (RFC 8017): EMSA-PKCS1-v1_5 and EMSA-PSS
// for signatures (§9.2, §9.1), EME-OAEP for encryption (§7.1), with MGF1
// (§B.2.1) over the hash a hash_id names. They work on bytes: what goes
// through the modular arithmetic is their caller's.
//
// What is secret: nothing in the signature encodings (the digest is
// public, the salt is sent). In OAEP decoding the whole encoded message is
// (it comes out of the private operation), and so is which of its checks
// failed — the leading byte, the hash of the label, the separator:
// Manger's attack (CRYPTO 2001) recovers a plaintext from an oracle that
// tells a bad leading byte from the rest. oaep_decode reads every byte and
// folds every check into one mask, with no branch before the end.
namespace sgcl::inline v1::crypto::detail::rsa_pad {
    SGCL_INLINE_HOT span<const byte> view(const unsigned char* p, size_t n) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    // The digest of the parts, in order, into out (digest_size(id) bytes);
    // the hasher's state is zeroed afterwards (what OAEP hashes is secret)
    template<size_t N>
    void hash_parts(hash_id id, unsigned char* out, const span<const byte> (&parts)[N]) {
        visit_hash(id, [&](auto t) {
            typename decltype(t)::type h;
            for (const auto& p : parts) {
                h.update(p);
            }
            auto d = h.value();
            std::memcpy(out, d.data(), d.size());
            secure_zero(d.data(), d.size());
            secure_zero_object(h);
        });
    }

    // MGF1 (RFC 8017 §B.2.1) of the seed, len bytes of it XORed into out:
    // Hash(seed || C) for the counters C = 0, 1, 2... as four bytes
    SGCL_API void mgf1_xor(hash_id id, const unsigned char* seed, size_t seed_len, unsigned char* out, size_t len);

    // The body of the DER OBJECT IDENTIFIER of a digest: NIST's hash
    // algorithms 2.16.840.1.101.3.4.2.x, SHA-1 1.3.14.3.2.26
    SGCL_API size_t digest_oid(hash_id id, unsigned char* out);

    // DigestInfo ::= SEQUENCE { SEQUENCE { OID, NULL }, OCTET STRING } of
    // the digest, T of RFC 8017 §9.2 step 2 (every entry of its note 1 has
    // the NULL, and so has every signer met in practice); its length
    SGCL_API size_t digest_info(hash_id id, const unsigned char* digest, size_t hlen, unsigned char* out);

    // The longest DigestInfo: SHA-512's, 19 + 64 bytes
    inline constexpr size_t max_digest_info = 96;

    // EMSA-PKCS1-v1_5 (RFC 8017 §9.2): 00 01 FF...FF 00 || T in em_len
    // bytes; false when T and the eleven bytes around it do not fit
    SGCL_API bool pkcs1_encode(hash_id id, const unsigned char* digest, size_t hlen, unsigned char* em, size_t em_len);

    // EMSA-PSS-ENCODE (RFC 8017 §9.1.1) of the digest with the salt, the
    // message em_bits long (the modulus's bits less one) in
    // ceil(em_bits / 8) bytes; MGF1 over the same hash, as Go and OpenSSL
    // by default. False when the salt and the digest do not fit
    SGCL_API bool pss_encode(hash_id id, const unsigned char* digest, size_t hlen, const unsigned char* salt, size_t slen, unsigned char* em, size_t em_bits);

    // The steps of EMSA-PSS-VERIFY (RFC 8017 §9.1.2) before the salt: the
    // trailer BC, the bits above em_bits clear, DB unmasked in place (its
    // length in db_len, H at em + db_len). False when em cannot be one
    SGCL_API bool pss_unmask(hash_id id, size_t hlen, unsigned char* em, size_t em_bits, size_t& db_len);

    // The last step: H against the hash of 00 x 8 || mHash || salt
    SGCL_API bool pss_check(hash_id id, const unsigned char* digest, size_t hlen, const unsigned char* h, const unsigned char* salt, size_t slen);

    // EMSA-PSS-VERIFY (RFC 8017 §9.1.2) with the salt's length read from
    // the message, as Go's PSSSaltLengthAuto: the first byte of DB that is
    // not zero must be the 01 before the salt, and every length from 0 up
    // is taken. em is em_len = ceil(em_bits / 8) bytes and is unmasked in
    // place. Nothing here is secret
    SGCL_API bool pss_verify(hash_id id, const unsigned char* digest, size_t hlen, unsigned char* em, size_t em_bits);

    // EMSA-PSS-VERIFY as RFC 8017 §9.1.2 writes it, the salt's length
    // given (sLen): DB must be emLen - hLen - sLen - 2 zeros, then 01, then
    // a salt of exactly salt_len bytes; a length that leaves no room is
    // false. What a certificate's RSASSA-PSS-params name (Go's
    // PSSSaltLengthEqualsHash, OpenSSL's check of the parameters)
    SGCL_API bool pss_verify(hash_id id, const unsigned char* digest, size_t hlen, unsigned char* em, size_t em_bits, size_t salt_len);

    // EME-OAEP encoding (RFC 8017 §7.1.1 step 2) of the message into k
    // bytes: 00 || maskedSeed || maskedDB, DB = lHash || PS || 01 || M.
    // The label's hash and the seed's length are id's, the masks MGF1 over
    // mgf. The message must fit (m_len <= k - 2 hLen - 2)
    SGCL_API void oaep_encode(hash_id id, hash_id mgf, const unsigned char* msg, size_t m_len, const unsigned char* label, size_t l_len, const unsigned char* seed, unsigned char* em, size_t k);

    // EME-OAEP decoding (RFC 8017 §7.1.2 step 3) of the k bytes of em, in
    // place, in constant time: every byte is read and every check — the
    // leading 00, the label's hash, the zeros and the 01 after it — is
    // folded into one mask with no branch on any of them. All ones when em
    // is an encoding, the message then at em + *offset to the end; the
    // offset is set either way (the caller branches on the mask alone). k
    // must be at least 2 hLen + 2
    SGCL_API uint64_t oaep_decode(hash_id id, hash_id mgf, unsigned char* em, size_t k, const unsigned char* label, size_t l_len, size_t* offset);
}

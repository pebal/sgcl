//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/pem.h>

#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>

// The certificates of a test server (test.h): a test CA and a leaf it
// signed, made when the server starts, each with a P-256 key of its own
// (RFC 5280: version 3, ecdsa-with-SHA256, the CA's basicConstraints and
// keyUsage critical, the leaf's names in subjectAltName — localhost,
// 127.0.0.1 and ::1 — and its extKeyUsage serverAuth and clientAuth, the
// key identifiers). Valid from an hour ago for a year. DER written forward
// here: the certificates are public, and the leaf's key leaves through
// the key's own PEM (a secret_bytes), never through these strings.
namespace sgcl::inline v1::net::http::detail {
    struct TestCertificates {
        string ca_pem;          // the CA's certificate: what a client trusts
        string leaf_pem;        // the leaf's, the server's chain (the leaf, then the CA)
        crypto::secret_text key_pem;   // the leaf's private key, PKCS #8 in PEM
    };

    // A TLV of DER: the tag, the length in its shortest form, the content
    inline std::string der(unsigned char tag, std::string_view content) {
        std::string out;
        out.reserve(content.size() + 6);
        out += char(tag);
        const size_t n = content.size();
        if (n < 0x80) {
            out += char(n);
        } else {
            unsigned char k = 0;
            for (size_t l = n; l; l >>= 8) {
                ++k;
            }
            out += char(0x80 | k);
            for (int i = k - 1; i >= 0; --i) {
                out += char((n >> (8 * i)) & 0xFF);
            }
        }
        out += content;
        return out;
    }

    SGCL_INLINE_HOT std::string der_oid(std::string_view encoded) {
        return der(0x06, encoded);
    }

    // A Name of one RDN: the common name as a UTF8String
    inline std::string der_name(std::string_view common_name) {
        std::string atv = der_oid("\x55\x04\x03") + der(0x0c, common_name);
        return der(0x30, der(0x31, der(0x30, atv)));
    }

    // UTCTime YYMMDDHHMMSSZ of seconds since 1970 (RFC 5280 §4.1.2.5.1:
    // the years to 2049)
    SGCL_API std::string der_time(int64_t unix_seconds);

    SGCL_API std::string der_extension(std::string_view oid, bool critical, std::string_view value);

    // A key's identifier (RFC 5280 §4.2.1.2): 20 bytes of the SHA-256 of
    // its SubjectPublicKeyInfo
    inline std::string key_id(const vector<byte>& spki) {
        auto d = crypto::sha256::of(spki.as_slice());
        return std::string(reinterpret_cast<const char*>(d.data()), 20);
    }

    inline std::string as_text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // The certificate of `subject_key`, signed by `issuer_key`: the
    // TBSCertificate, the algorithm, the signature
    SGCL_API std::string make_certificate(std::string_view subject, std::string_view issuer, const crypto::p256::private_key& subject_key,
                                        const crypto::p256::private_key& issuer_key, bool ca, int64_t now);

    inline string certificate_pem(const std::string& certificate) {
        vector<byte> bytes(certificate.size());
        sgcl::detail::copy_bytes(bytes.data(), certificate.data(), certificate.size());
        return encoding::pem(string("CERTIFICATE"), std::move(bytes)).to_string();
    }

    // A fresh CA and leaf
    SGCL_API TestCertificates make_test_certificates(int64_t now);
}

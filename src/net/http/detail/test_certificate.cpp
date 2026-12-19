//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/test_certificate.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha256.h>
#include <src/net/http/detail/test_certificate.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    std::string der_time(int64_t unix_seconds) {
        std::time_t t = std::time_t(unix_seconds);
        std::tm tm{};
        gmtime_r(&t, &tm);
        char text[16];
        std::snprintf(text, sizeof text, "%02d%02d%02d%02d%02d%02dZ", tm.tm_year % 100, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        return der(0x17, std::string_view(text, 13));
    }

    std::string der_extension(std::string_view oid, bool critical, std::string_view value) {
        std::string body = der_oid(oid);
        if (critical) {
            body += der(0x01, std::string_view("\xFF", 1));
        }
        body += der(0x04, value);
        return der(0x30, body);
    }

    std::string make_certificate(std::string_view subject, std::string_view issuer, const crypto::p256::private_key& subject_key,
                                        const crypto::p256::private_key& issuer_key, bool ca, int64_t now) {
        static constexpr std::string_view EcdsaSha256 = "\x2A\x86\x48\xCE\x3D\x04\x03\x02";
        const std::string algorithm = der(0x30, der_oid(EcdsaSha256));
        auto serial_bytes = crypto::random::bytes(16);
        std::string serial = as_text(serial_bytes);
        serial[0] = char((uint8_t(serial[0]) & 0x7F) | 0x40);   // positive, sixteen bytes in its shortest form
        const auto spki = subject_key.public_key().to_pkix_der();
        const auto issuer_spki = issuer_key.public_key().to_pkix_der();
        std::string extensions;
        if (ca) {
            extensions += der_extension("\x55\x1D\x13", true, der(0x30, der(0x01, std::string_view("\xFF", 1))));    // basicConstraints: CA
            extensions += der_extension("\x55\x1D\x0F", true, der(0x03, std::string_view("\x01\x86", 2)));           // keyUsage: digitalSignature, keyCertSign, cRLSign
            extensions += der_extension("\x55\x1D\x0E", false, der(0x04, key_id(spki)));                             // subjectKeyIdentifier
        } else {
            extensions += der_extension("\x55\x1D\x13", true, der(0x30, ""));                                         // basicConstraints: not a CA
            extensions += der_extension("\x55\x1D\x0F", true, der(0x03, std::string_view("\x07\x80", 2)));           // keyUsage: digitalSignature
            extensions += der_extension("\x55\x1D\x25", false,
                                        der(0x30, der_oid("\x2B\x06\x01\x05\x05\x07\x03\x01") + der_oid("\x2B\x06\x01\x05\x05\x07\x03\x02")));   // serverAuth, clientAuth
            std::string names = der(0x82, "localhost") + der(0x87, std::string_view("\x7F\x00\x00\x01", 4))
                                + der(0x87, std::string_view("\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\x01", 16));
            extensions += der_extension("\x55\x1D\x11", false, der(0x30, names));                                     // subjectAltName
            extensions += der_extension("\x55\x1D\x0E", false, der(0x04, key_id(spki)));
            extensions += der_extension("\x55\x1D\x23", false, der(0x30, der(0x80, key_id(issuer_spki))));            // authorityKeyIdentifier
        }
        std::string tbs = der(0xA0, der(0x02, std::string_view("\x02", 1)));   // version 3
        tbs += der(0x02, serial);
        tbs += algorithm;
        tbs += der_name(issuer);
        tbs += der(0x30, der_time(now - 3600) + der_time(now + 365 * 86400));
        tbs += der_name(subject);
        tbs += as_text(spki);
        tbs += der(0xA3, der(0x30, extensions));
        tbs = der(0x30, tbs);
        auto digest = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(tbs.data()), tbs.size()));
        auto signature = issuer_key.sign_digest(span<const byte>(digest.data(), digest.size()));
        std::string bits(1, '\0');
        bits += as_text(signature);
        return der(0x30, tbs + algorithm + der(0x03, bits));
    }

    TestCertificates make_test_certificates(int64_t now) {
        auto ca_key = crypto::p256::private_key::generate();
        auto leaf_key = crypto::p256::private_key::generate();
        TestCertificates out;
        out.ca_pem = certificate_pem(make_certificate("sgcl test CA", "sgcl test CA", ca_key, ca_key, true, now));
        out.leaf_pem = certificate_pem(make_certificate("sgcl test server", "sgcl test CA", leaf_key, ca_key, false, now));
        out.key_pem = leaf_key.to_pem();
        return out;
    }
}

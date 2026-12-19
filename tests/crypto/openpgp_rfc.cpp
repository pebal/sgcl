//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::openpgp against RFC 9580 itself: the test vectors of its Appendix
// A (copied from the RFC's text: keys, signatures, messages of every AEAD
// mode, the Argon2 ones, with the intermediate values the RFC prints), and
// one test for each rule of the RFC the reader did not keep before (each
// fails on the code before the fix): strict MPIs in v6 packets (§3.2), an
// ECDSA hash at least the curve's (§5.2.3.2), the issuer fingerprint's
// version (§5.2.3.35), a v6 key's direct key signature (§5.2.3.10), subkeys
// of the primary's version (§10.1.1), a primary key that signs (§10.1.5),
// packet criticality (§4.3, §10), the S2K rules (§3.7.2.1, §9.5), a v6
// secret key's parameter count (§5.5.3), ESKs aligned with the data
// (§10.3.2.1), the cleartext framework's headers (§7.1), one-pass
// signatures against their signatures (§5.4), soft revocations
// (§5.2.3.31), v6 RSA keys; and the budgets of one call (DESIGN 548 (c)):
// decompression over all layers, Argon2 and iterated S2Ks (and the lookup
// of a call's derivations), the hashing of signature checks and the
// public-key checks over a document, counted; compressed data in a stream
// (§5.6, §9.4): every algorithm and packet form, the nesting limit and the
// decompression budget as it streams (its memory: tests/compress/
// openpgp_hooks.cpp).
#include <sgcl/compress.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <src/crypto/openpgp/hook.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/common/linearity.h>
#include <tests/crypto/freed_watch.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <ctime>
#include <string>
#include <vector>

using namespace sgcl;
namespace pgp = sgcl::crypto::openpgp;
namespace det = sgcl::crypto::openpgp::detail;
using u8 = uint8_t;
using bytes_t = std::vector<u8>;

namespace {
    // RFC 9580 Appendix A, the armored blocks as the RFC prints them

    // A.1
    const std::string a1_key = R"(-----BEGIN PGP PUBLIC KEY BLOCK-----

xjMEU/NfCxYJKwYBBAHaRw8BAQdAPwmJlL3ZFu1AUxl5NOSofIBzOhKA1i+AEJku
Q+47JAY=
-----END PGP PUBLIC KEY BLOCK-----
)";

    // A.2
    const std::string a2_signature = R"(-----BEGIN PGP SIGNATURE-----

iF4EABYIAAYFAlX5X5UACgkQjP3hIZeWWpr2IgD/VvkMypjiECY3vZg/2xbBMd/S
ftgr9N3lYG4NdWrtM2YBANCcT6EVJ/A44PV/IgHYLy6iyQMyZfps60iehUuuYbQE
-----END PGP SIGNATURE-----
)";

    // A.3
    const std::string a3_certificate = R"(-----BEGIN PGP PUBLIC KEY BLOCK-----

xioGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laPCsQYf
GwoAAABCBYJjh3/jAwsJBwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxy
KwwfHifBilZwj2Ul7Ce62azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lw
gyU2kCcUmKfvBXbAf6rhRYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaE
QsiPlR4zxP/TP7mhfVEe7XWPxtnMUMtf15OyA51YBM4qBmOHf+MZAAAAIIaTJINn
+eUBXbki+PSAld2nhJh/LVmFsS+60WyvXkQ1wpsGGBsKAAAALAWCY4d/4wKbDCIh
BssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce62azJAAAAAAQBIKbpGG2dWTX8
j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDEM0g12vYxoWM8Y81W+bHBw805
I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUrk0mXubZvyl4GBg==
-----END PGP PUBLIC KEY BLOCK-----
)";

    // A.4
    const std::string a4_secret_key = R"(-----BEGIN PGP PRIVATE KEY BLOCK-----

xUsGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laMAGXKB
exK+cH6NX1hs5hNhIB00TrJmosgv3mg1ditlsLfCsQYfGwoAAABCBYJjh3/jAwsJ
BwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lwgyU2kCcUmKfvBXbAf6rh
RYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaEQsiPlR4zxP/TP7mhfVEe
7XWPxtnMUMtf15OyA51YBMdLBmOHf+MZAAAAIIaTJINn+eUBXbki+PSAld2nhJh/
LVmFsS+60WyvXkQ1AE1gCk95TUR3XFeibg/u/tVY6a//1q0NWC1X+yui3O24wpsG
GBsKAAAALAWCY4d/4wKbDCIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJAAAAAAQBIKbpGG2dWTX8j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDE
M0g12vYxoWM8Y81W+bHBw805I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUr
k0mXubZvyl4GBg==
-----END PGP PRIVATE KEY BLOCK-----
)";

    // A.5 (passphrase "correct horse battery staple")
    const std::string a5_locked_key = R"(-----BEGIN PGP PRIVATE KEY BLOCK-----

xYIGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laP9JgkC
FARdb9ccngltHraRe25uHuyuAQQVtKipJ0+r5jL4dacGWSAheCWPpITYiyfyIOPS
3gIDyg8f7strd1OB4+LZsUhcIjOMpVHgmiY/IutJkulneoBYwrEGHxsKAAAAQgWC
Y4d/4wMLCQcFFQoOCAwCFgACmwMCHgkiIQbLGGxPBgmml+TVLfpscisMHx4nwYpW
cI9lJewnutmsyQUnCQIHAgAAAACtKCAQPi19In7A5tfORHHbNr/JcIMlNpAnFJin
7wV2wH+q4UWFs7kDsBJ+xP2i8CMEWi7Ha8tPlXGpZR4UruETeh1mhELIj5UeM8T/
0z+5oX1RHu11j8bZzFDLX9eTsgOdWATHggZjh3/jGQAAACCGkySDZ/nlAV25Ivj0
gJXdp4SYfy1ZhbEvutFsr15ENf0mCQIUBA5hhGgp2oaavg6mFUXcFMwBBBUuE8qf
9Ock+xwusd+GAglBr5LVyr/lup3xxQvHXFSjjA2haXfoN6xUGRdDEHI6+uevKjVR
v5oAxgu7eJpaXNjCmwYYGwoAAAAsBYJjh3/jApsMIiEGyxhsTwYJppfk1S36bHIr
DB8eJ8GKVnCPZSXsJ7rZrMkAAAAABAEgpukYbZ1ZNfyP5WMUzbUnSGpaUSD5t2Ki
Nacp8DkBClZRa2c3AMQzSDXa9jGhYzxjzVb5scHDzTkjyRZWRdTq8U6L4da+/+Kt
ruh8m7Xo2ehSSFyWRSuTSZe5tm/KXgYG
-----END PGP PRIVATE KEY BLOCK-----
)";

    // A.6
    const std::string a6_cleartext = R"(-----BEGIN PGP SIGNED MESSAGE-----

What we need from the grocery store:

- - tofu
- - vegetables
- - noodles

-----BEGIN PGP SIGNATURE-----

wpgGARsKAAAAKQWCY5ijYyIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJAAAAAGk2IHZJX1AhiJD39eLuPBgiUU9wUA9VHYblySHkBONKU/usJ9BvuAqo
/FvLFuGWMbKAdA+epq7V4HOtAPlBWmU8QOd6aud+aSunHQaaEJ+iTFjP2OMW0KBr
NK2ay45cX1IVAQ==
-----END PGP SIGNATURE-----
)";

    // A.7
    const std::string a7_inline = R"(-----BEGIN PGP MESSAGE-----

xEYGAQobIHZJX1AhiJD39eLuPBgiUU9wUA9VHYblySHkBONKU/usyxhsTwYJppfk
1S36bHIrDB8eJ8GKVnCPZSXsJ7rZrMkBy0p1AAAAAABXaGF0IHdlIG5lZWQgZnJv
bSB0aGUgZ3JvY2VyeSBzdG9yZToKCi0gdG9mdQotIHZlZ2V0YWJsZXMKLSBub29k
bGVzCsKYBgEbCgAAACkFgmOYo2MiIQbLGGxPBgmml+TVLfpscisMHx4nwYpWcI9l
JewnutmsyQAAAABpNiB2SV9QIYiQ9/Xi7jwYIlFPcFAPVR2G5ckh5ATjSlP7rCfQ
b7gKqPxbyxbhljGygHQPnqau1eBzrQD5QVplPEDnemrnfmkrpx0GmhCfokxYz9jj
FtCgazStmsuOXF9SFQE=
-----END PGP MESSAGE-----
)";

    // A.8.5
    const std::string a8_ocb_message = R"(-----BEGIN PGP MESSAGE-----

wV0GIQYSyD8ecG9jCP4VGkF3Q6HwM3kOk+mXhIjR2zeNqZMIhRmHzxjV8bU/gXzO
WgBM85PMiVi93AZfJfhK9QmxfdNnZBjeo1VDeVZheQHgaVf7yopqR6W1FT6NOrfS
aQIHAgZhZBZTW+CwcW1g4FKlbExAf56zaw76/prQoN+bAzxpohup69LA7JW/Vp0l
yZnuSj3hcFj0DfqLTGgr4/u717J+sPWbtQBfgMfG9AOIwwrUBqsFE9zW+f1zdlYo
bhF30A+IitsxxA==
-----END PGP MESSAGE-----
)";

    // A.9.5
    const std::string a9_eax_message = R"(-----BEGIN PGP MESSAGE-----

w0AGHgcBCwMIpa5XnR/F2Cv/aSJPkZmTs1Bvo7WaanPP+MXvxfQcV/tU4cImgV14
KPX5LEVOtl6+AKtZhsaObnxV0mkCBwEGn/kOOzIZZPOkKRPI3MZhkyUBUifvt+rq
pJ8EwuZ0F11KPSJu1q/LnKmsEiwUcOEcY9TAqyQcapOK1Iv5mlqZuQu6gyXeYQR1
QCWKt5Wala0FHdqW6xVDHf719eIlXKeCYVRuM5o=
-----END PGP MESSAGE-----
)";

    // A.10.5
    const std::string a10_ocb_message = R"(-----BEGIN PGP MESSAGE-----

wz8GHQcCCwMIVqKY0vXjZFP/z8xcEWZO2520JZDX3EawckG2EsOBLP/76gDyNHsl
ZBEj+IeuYNT9YU4IN9gZ02zSaQIHAgYgpmH3MfyaMDK1YjMmAn46XY21dI6+/wsM
WRDQns3WQf+f04VidYA1vEl1TOG/P/+n2tCjuBBPUTPPQqQQCoPu9MobSAGohGv0
K82nyM6dZeIS8wHLzZj9yt5pSod61CRzI/boVw==
-----END PGP MESSAGE-----
)";

    // A.11.5
    const std::string a11_gcm_message = R"(-----BEGIN PGP MESSAGE-----

wzwGGgcDCwMI6dOXhbIHAAj/tC58SD70iERXyzcmubPbn/d25fTZpAlS4kRymIUa
v/91Jt8t1VRBdXmneZ/SaQIHAwb8uUSQvLmLvcnRBsYJAmaUD3LontwhtVlrFXax
Ae0Pn/xvxtZbv9JNzQeQlm5tHoWjAFN4TLHYtqBpnvEhVaeyrWJYUxtXZR/Xd3kS
+pXjXZtAIW9ppMJI2yj/QzHxYykHOZ5v+Q==
-----END PGP MESSAGE-----
)";

    // A.12.1
    const std::string a12_aes128 = R"(-----BEGIN PGP MESSAGE-----
Comment: Encrypted using AES with 128-bit key
Comment: Session key: 01FE16BBACFD1E7B78EF3B865187374F

wycEBwScUvg8J/leUNU1RA7N/zE2AQQVnlL8rSLPP5VlQsunlO+ECxHSPgGYGKY+
YJz4u6F+DDlDBOr5NRQXt/KJIf4m4mOlKyC/uqLbpnLJZMnTq3o79GxBTdIdOzhH
XfA3pqV4mTzF
-----END PGP MESSAGE-----
)";

    // A.12.2
    const std::string a12_aes192 = R"(-----BEGIN PGP MESSAGE-----
Comment: Encrypted using AES with 192-bit key
Comment: Session key: 27006DAE68E509022CE45A14E569E91001C2955...
Comment: Session key: ...AF8DFE194

wy8ECAThTKxHFTRZGKli3KNH4UP4AQQVhzLJ2va3FG8/pmpIPd/H/mdoVS5VBLLw
F9I+AdJ1Sw56PRYiKZjCvHg+2bnq02s33AJJoyBexBI4QKATFRkyez2gldJldRys
LVg77Mwwfgl2n/d572WciAM=
-----END PGP MESSAGE-----
)";

    // A.12.3
    const std::string a12_aes256 = R"(-----BEGIN PGP MESSAGE-----
Comment: Encrypted using AES with 256-bit key
Comment: Session key: BBEDA55B9AAE63DAC45D4F49D89DACF4AF37FEF...
Comment: Session key: ...C13BAB2F1F8E18FB74580D8B0

wzcECQS4eJUgIG/3mcaILEJFpmJ8AQQVnZ9l7KtagdClm9UaQ/Z6M/5roklSGpGu
623YmaXezGj80j4B+Ku1sgTdJo87X1Wrup7l0wJypZls21Uwd67m9koF60eefH/K
95D1usliXOEm8ayQJQmZrjf6K6v9PWwqMQ==
-----END PGP MESSAGE-----
)";

    span<const byte> sv(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    span<const byte> sv(span<const u8> b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    std::string text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string text(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string text(const crypto::secret_bytes& s) {
        auto v = s.as_span();
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string text(const crypto::secret_text& t) {
        return std::string(t.as_string_view());
    }

    bytes_t unhex(const std::string& s) {
        bytes_t out;
        for (size_t i = 0; i + 1 < s.size(); i += 2) {
            out.push_back(u8(std::stoi(s.substr(i, 2), nullptr, 16)));
        }
        return out;
    }

    std::string hex_upper(span<const u8> b) {
        static const char d[] = "0123456789ABCDEF";
        std::string s;
        for (u8 c : b) {
            s += d[c >> 4];
            s += d[c & 15];
        }
        return s;
    }

    // A key's secret material, as bytes to compare
    bytes_t raw(const crypto::secret_bytes& m) {
        const auto v = m.as_span();
        return bytes_t(reinterpret_cast<const u8*>(v.data()), reinterpret_cast<const u8*>(v.data()) + v.size());
    }

    bytes_t raw(const vector<byte>& v) {
        return bytes_t(reinterpret_cast<const u8*>(v.data()), reinterpret_cast<const u8*>(v.data()) + v.size());
    }

    bytes_t raw(const std::string& s) {
        return bytes_t(s.begin(), s.end());
    }

    // the binary form of armored text
    bytes_t binary(const std::string& armored) {
        auto r = det::dearmor(reinterpret_cast<const u8*>(armored.data()), armored.size());
        EXPECT_TRUE(r);
        return r ? raw(*r) : bytes_t{};
    }

    // the packets of binary data, each whole (its header too)
    std::vector<bytes_t> split(const bytes_t& b) {
        auto ps = det::packets_of(b.data(), b.size());
        EXPECT_TRUE(ps);
        std::vector<bytes_t> out;
        for (size_t i = 0; ps && i < ps->size(); ++i) {
            const size_t end = i + 1 < ps->size() ? (*ps)[i + 1].offset : b.size();
            out.emplace_back(b.begin() + (*ps)[i].offset, b.begin() + end);
        }
        return out;
    }

    bytes_t join(const std::vector<bytes_t>& parts) {
        bytes_t out;
        for (const auto& p : parts) {
            out.insert(out.end(), p.begin(), p.end());
        }
        return out;
    }

    bytes_t pkt(u8 tag, const bytes_t& body) {
        bytes_t out;
        det::packet(out, tag, body);
        return out;
    }

    // a packet's body (its header off)
    bytes_t body_of(const bytes_t& packet) {
        auto ps = det::packets_of(packet.data(), packet.size());
        EXPECT_TRUE(ps && ps->size() == 1);
        return bytes_t((*ps)[0].body, (*ps)[0].body + (*ps)[0].size);
    }

    vector<pgp::certificate> certs_of(const pgp::certificate& c) {
        vector<pgp::certificate> v;
        v.push_back(c);
        return v;
    }

    vector<pgp::secret_key> keys_of(const pgp::secret_key& k) {
        vector<pgp::secret_key> v;
        v.push_back(k.clone());
        return v;
    }

    pgp::secret_key fresh_key(pgp::key_options::suite s = pgp::key_options::suite::curve25519) {
        pgp::key_options o;
        o.user_ids = {string("Ada <ada@example.org>")};
        o.algorithms = s;
        return pgp::secret_key::generate(o);
    }

    // A v6 signature by the key's primary of a binary document
    bytes_t sign_with(const pgp::secret_key& k, const bytes_t& hashed_subpackets, const std::string& data, u8 type = 0) {
        const auto& st = det::OpenPgpAccess::state(k);
        auto body = det::sign_v6(st.d.primary.key, st.primary.material, type, hashed_subpackets, {},
                                 [&](det::Hasher& h) { h.update(reinterpret_cast<const u8*>(data.data()), data.size()); });
        return pkt(det::tag::signature, body);
    }

    uint32_t now32() {
        return uint32_t(time::now().unix_seconds());
    }

    // the Argon2 of the A.5 and A.12 vectors is RFC 9580's first
    // recommended set (t 1, p 4, 2 GiB), above the default limit of 1 GiB
    pgp::limits two_gib() {
        pgp::limits l;
        l.max_argon2_memory = uint64_t(2) << 30;
        l.max_argon2_total = uint64_t(8) << 30;
        return l;
    }
}

// --- Appendix A ------------------------------------------------------------------

TEST(OpenPgpRfc, A1A2V4Ed25519Legacy) {
    auto cert = pgp::certificate::parse(sv(a1_key));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    EXPECT_EQ(cert->version(), 4);
    EXPECT_EQ(text(cert->fingerprint()), "C959BDBAFA32A2F89A153B678CFDE12197965A9A");
    EXPECT_EQ(cert->created().unix_seconds(), 1408458507);   // 2014-08-19 14:28:27 UTC
    // A.1's packet byte for byte
    EXPECT_EQ(raw(cert->to_bytes()), unhex("c63304" "53f35f0b" "16" "092b06010401da470f01" "0107"
                                           "403f098994bdd916ed4053197934e4a87c80733a1280d62f8010992e43ee3b2406"));
    auto v = pgp::verify(sv(std::string("OpenPGP")), sv(a2_signature), certs_of(*cert));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(v[0].valid) << text(v[0].reason);
    EXPECT_EQ(text(v[0].signer), "C959BDBAFA32A2F89A153B678CFDE12197965A9A");
    EXPECT_EQ(v[0].created.unix_seconds(), 1442406293);   // 2015-09-16 12:24:53 UTC
    EXPECT_FALSE(pgp::verify(sv(std::string("OpenPGQ")), sv(a2_signature), certs_of(*cert))[0].valid);
}

TEST(OpenPgpRfc, A3A4V6CertificateAndSecretKey) {
    auto cert = pgp::certificate::parse(sv(a3_certificate));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    EXPECT_EQ(cert->version(), 6);
    EXPECT_EQ(text(cert->fingerprint()), "CB186C4F0609A697E4D52DFA6C722B0C1F1E27C18A56708F6525EC27BAD9ACC9");
    EXPECT_EQ(cert->created().unix_seconds(), 1669824483);   // 2022-11-30T16:08:03Z
    EXPECT_TRUE(cert->problems().empty()) << text(cert->problems()[0]);
    const auto& d = det::OpenPgpAccess::data(*cert);
    ASSERT_EQ(d.subkeys.size(), 1u);
    EXPECT_EQ(hex_upper(d.subkeys[0].key.fingerprint), "12C83F1E706F6308FE151A417743A1F033790E93E9978488D1DB378DA9930885");
    EXPECT_EQ(d.subkeys[0].flags, 0x0c);
    EXPECT_EQ(d.primary.flags, 0x03);
    // the bindings verified over A.3.1's hashed data: the certificate is usable
    EXPECT_TRUE(cert->usable_for_encryption(time::now()));
    EXPECT_TRUE(cert->usable_for_signing(time::now()));
    EXPECT_EQ(raw(cert->to_bytes()), binary(a3_certificate));
    // A.4: the same key with its secrets, unprotected
    auto key = pgp::secret_key::parse(sv(a4_secret_key));
    ASSERT_TRUE(key) << key.error().message().as_string_view();
    EXPECT_EQ(text(key->public_certificate().fingerprint()), text(cert->fingerprint()));
    const auto& ks = det::OpenPgpAccess::state(*key);
    ASSERT_EQ(ks.subkeys.size(), 1u);
    // A.8.2's long-lived X25519 private key
    EXPECT_EQ(raw(ks.subkeys[0].material), unhex("4d600a4f794d44775c57a26e0feefed558e9afffd6ad0d582d57fb2ba2dcedb8"));
}

TEST(OpenPgpRfc, A5LockedSecretKey) {
    const std::string pass = "correct horse battery staple";
    // A.5.1: the primary key's S2K, its HKDF and its additional data
    const bytes_t bin = binary(a5_locked_key);
    auto ps = det::packets_of(bin.data(), bin.size());
    ASSERT_TRUE(ps);
    const det::Packet& p0 = (*ps)[0];
    auto pub = det::public_key_of(p0.body, p0.size);
    ASSERT_TRUE(pub);
    const u8* f = p0.body + pub->material_end;
    ASSERT_EQ(f[0], 253);   // AEAD
    ASSERT_EQ(f[1], 38);    // the fields' count
    const u8 cipher = f[2], mode = f[3], slen = f[4];
    ASSERT_EQ(cipher, 9);
    ASSERT_EQ(mode, 2);
    ASSERT_EQ(slen, 20);
    ASSERT_EQ(f[5], 4);     // Argon2: t 1, p 4, m 21
    ASSERT_EQ(f[5 + 17], 1);
    ASSERT_EQ(f[5 + 18], 4);
    ASSERT_EQ(f[5 + 19], 21);
    det::Budget budget(0, two_gib());
    auto k = det::s2k_key(f + 5, slen, sv(pass), 32, two_gib(), budget);
    ASSERT_TRUE(k) << k.error().message().as_string_view();
    EXPECT_EQ(raw(*k), unhex("832bd2662a5c2b251ee3fc82aec349a766ca539015880133002e5a21960b3bcf"));
    u8 kek[32];
    const u8 info[4] = {0xc5, 6, cipher, mode};
    crypto::hkdf<crypto::sha256>::derive_to(span<byte>(reinterpret_cast<byte*>(kek), 32), span<const byte>(), k->as_span(),
                                            span<const byte>(reinterpret_cast<const byte*>(info), 4));
    EXPECT_EQ(bytes_t(kek, kek + 32), unhex("9e37cb26787f37e18db172795c4c297550d39ac82511d9af4c8706db6a77fd51"));
    bytes_t ad = {0xc5};
    ad.insert(ad.end(), pub->body.begin(), pub->body.end());
    EXPECT_EQ(ad, unhex("c50663877fe31b00000020f94da7bb48d60a61e567706a6587d0331999bb9d891a08242ead84543df895a3"));
    // the default limits refuse 2 GiB before spending it
    auto refused = pgp::secret_key::parse(sv(a5_locked_key), sv(pass));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    // unlocked whole: A.4's secrets
    auto key = pgp::secret_key::parse(sv(a5_locked_key), sv(pass), two_gib());
    ASSERT_TRUE(key) << key.error().message().as_string_view();
    auto plain = pgp::secret_key::parse(sv(a4_secret_key));
    ASSERT_TRUE(plain);
    const auto& a = det::OpenPgpAccess::state(*key);
    const auto& b = det::OpenPgpAccess::state(*plain);
    EXPECT_EQ(raw(a.primary.material), raw(b.primary.material));
    EXPECT_EQ(raw(a.subkeys[0].material), raw(b.subkeys[0].material));
    // a wrong passphrase: authentication
    EXPECT_EQ(pgp::secret_key::parse(sv(a5_locked_key), sv(std::string("wrong")), two_gib()).error().code(), crypto::errc::authentication);
}

TEST(OpenPgpRfc, A6A7CleartextAndInlineSigned) {
    auto cert = pgp::certificate::parse(sv(a3_certificate));
    ASSERT_TRUE(cert);
    const std::string signed_text = "What we need from the grocery store:\r\n\r\n- tofu\r\n- vegetables\r\n- noodles\r\n";
    auto c = pgp::verify_message(sv(a6_cleartext), certs_of(*cert));
    ASSERT_TRUE(c) << c.error().message().as_string_view();
    ASSERT_EQ(c->signatures.size(), 1u);
    EXPECT_TRUE(c->signatures[0].valid) << text(c->signatures[0].reason);
    EXPECT_EQ(c->signatures[0].created.unix_seconds(), 1670947683);   // 2022-12-13T16:08:03Z
    EXPECT_EQ(text(c->signatures[0].signer), text(cert->fingerprint()));
    EXPECT_EQ(text(c->data), signed_text);   // A.6's data after the salt
    auto i = pgp::verify_message(sv(a7_inline), certs_of(*cert));
    ASSERT_TRUE(i) << i.error().message().as_string_view();
    ASSERT_EQ(i->signatures.size(), 1u);
    EXPECT_TRUE(i->signatures[0].valid) << text(i->signatures[0].reason);
    // the literal data as the signer wrote it (a text signature: LF lines, hashed as CRLF)
    EXPECT_EQ(text(i->data), "What we need from the grocery store:\n\n- tofu\n- vegetables\n- noodles\n");
    // one changed letter in the text: not valid
    std::string changed = a6_cleartext;
    changed.replace(changed.find("tofu"), 4, "tofa");
    auto x = pgp::verify_message(sv(changed), certs_of(*cert));
    ASSERT_TRUE(x);
    EXPECT_FALSE(x->signatures[0].valid);
}

TEST(OpenPgpRfc, A8X25519OcbMessage) {
    auto key = pgp::secret_key::parse(sv(a4_secret_key));
    ASSERT_TRUE(key);
    auto d = pgp::decrypt(sv(a8_ocb_message), keys_of(*key));
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    EXPECT_EQ(text(d->data), "Hello, world!");   // with A.8.4's padding packet after it
    io::buffer in(sv(a8_ocb_message)), out;
    auto s = pgp::decrypt_stream(in, out, keys_of(*key));
    ASSERT_TRUE(s) << s.error().message().as_string_view();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), "Hello, world!");
}

TEST(OpenPgpRfc, A9A10A11PasswordMessagesOfEveryAeadMode) {
    for (const std::string* m : {&a9_eax_message, &a10_ocb_message, &a11_gcm_message}) {
        auto d = pgp::decrypt_with_password(sv(*m), sv(std::string("password")));
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), "Hello, world!");
        EXPECT_EQ(pgp::decrypt_with_password(sv(*m), sv(std::string("passw0rd"))).error().code(), crypto::errc::authentication);
    }
}

TEST(OpenPgpRfc, A12Argon2SkeskV4Messages) {
    for (const std::string* m : {&a12_aes128, &a12_aes192, &a12_aes256}) {
        // 2 GiB of Argon2: refused under the default limits before it is spent
        auto refused = pgp::decrypt_with_password(sv(*m), sv(std::string("password")));
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
        auto d = pgp::decrypt_with_password(sv(*m), sv(std::string("password")), {}, two_gib());
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        EXPECT_EQ(text(d->data), "Hello, world!");
    }
}

// --- the rules of RFC 9580 ------------------------------------------------------------

// §3.2: an MPI's count is its value's bit length in v6 packets; unused bits zero everywhere
TEST(OpenPgpRfc, MpiLengths) {
    const u8 p256_oid[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
    auto key = [&](u8 version, uint16_t bits) {
        auto p = crypto::p256::private_key::generate().public_key().bytes();   // 04 || X || Y, 65 bytes
        bytes_t material = {8};
        material.insert(material.end(), p256_oid, p256_oid + 8);
        material.push_back(u8(bits >> 8));
        material.push_back(u8(bits));
        material.insert(material.end(), reinterpret_cast<const u8*>(p.data()), reinterpret_cast<const u8*>(p.data()) + 65);
        bytes_t body = {version, 0x60, 0, 0, 0, 19};
        if (version == 6) {
            const uint32_t n = uint32_t(material.size());
            body.insert(body.end(), {u8(n >> 24), u8(n >> 16), u8(n >> 8), u8(n)});
        }
        body.insert(body.end(), material.begin(), material.end());
        return det::public_key_of(body.data(), body.size());
    };
    EXPECT_TRUE(key(6, 515));    // 04 has three bits: 8 * 64 + 3
    EXPECT_TRUE(key(4, 515));
    EXPECT_FALSE(key(6, 516));   // a count above the value's bits: malformed in v6
    EXPECT_TRUE(key(4, 516));    // read in v4 (the bits above the value are zero)
    EXPECT_FALSE(key(4, 514));   // the value has a bit above the count: never
    EXPECT_FALSE(key(6, 514));
}

// §5.2.3.2: an ECDSA signature's hash at least the curve's size
TEST(OpenPgpRfc, EcdsaHashAtLeastTheCurve) {
    auto sk = crypto::p384::private_key::generate();
    auto pt = sk.public_key().bytes();   // 97 bytes
    bytes_t kb = {4, 0x60, 0, 0, 0, 19, 5, 0x2b, 0x81, 0x04, 0x00, 0x22, 0x03, 0x03};   // 771 bits
    kb.insert(kb.end(), reinterpret_cast<const u8*>(pt.data()), reinterpret_cast<const u8*>(pt.data()) + 97);
    auto pub = det::public_key_of(kb.data(), kb.size());
    ASSERT_TRUE(pub);
    auto cert = pgp::certificate::parse(sv(pkt(det::tag::public_key, kb)));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    const std::string doc = "a document";
    auto sig = [&](u8 hash) {
        bytes_t hashed = det::base_subpackets(*pub, now32());
        bytes_t body = {4, 0, 19, hash, u8(hashed.size() >> 8), u8(hashed.size())};
        body.insert(body.end(), hashed.begin(), hashed.end());
        const size_t hashed_end = body.size();
        det::Hasher h(hash);
        h.update(reinterpret_cast<const u8*>(doc.data()), doc.size());
        h.update(body.data(), hashed_end);
        const u8 t[6] = {4, 0xff, 0, 0, 0, u8(hashed_end)};
        h.update(t, 6);
        u8 d[64];
        h.finish(d);
        const size_t dn = det::digest_size_of(hash);
        auto rs = sk.sign_digest_raw(span<const byte>(reinterpret_cast<const byte*>(d), dn));
        body.insert(body.end(), {0, 0, d[0], d[1]});
        for (int i = 0; i < 2; ++i) {
            det::Writer w{body};
            w.mpi(reinterpret_cast<const u8*>(rs.data()) + 48 * i, 48);
        }
        return pkt(det::tag::signature, body);
    };
    auto good = pgp::verify(sv(doc), sv(sig(det::hash::sha384)), certs_of(*cert));
    ASSERT_EQ(good.size(), 1u);
    EXPECT_TRUE(good[0].valid) << text(good[0].reason);
    auto weak = pgp::verify(sv(doc), sv(sig(det::hash::sha256)), certs_of(*cert));
    ASSERT_EQ(weak.size(), 1u);
    EXPECT_FALSE(weak[0].valid);   // the code before §5.2.3.2's rule: valid
}

// §5.2.3.35: an issuer fingerprint's version is the signature's, else malformed
TEST(OpenPgpRfc, IssuerFingerprintOfAnotherVersion) {
    auto k = fresh_key();
    const auto& pk = det::OpenPgpAccess::state(k).d.primary.key;
    bytes_t hashed;
    const uint32_t now = now32();
    const u8 t[4] = {u8(now >> 24), u8(now >> 16), u8(now >> 8), u8(now)};
    det::subpacket(hashed, det::sub::created, t, 4);
    bytes_t fp = {4};   // a v6 key's 32 bytes, named version 4
    fp.insert(fp.end(), pk.fingerprint.begin(), pk.fingerprint.end());
    det::subpacket(hashed, det::sub::issuer_fp, fp.data(), fp.size());
    auto v = pgp::verify(sv(std::string("doc")), sv(sign_with(k, hashed, "doc")), certs_of(k.public_certificate()));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_FALSE(v[0].valid);
    EXPECT_EQ(text(v[0].reason), "a malformed signature (§5.2.5)");
    // the same with version 6: valid
    fp[0] = 6;
    hashed.clear();
    det::subpacket(hashed, det::sub::created, t, 4);
    det::subpacket(hashed, det::sub::issuer_fp, fp.data(), fp.size());
    EXPECT_TRUE(pgp::verify(sv(std::string("doc")), sv(sign_with(k, hashed, "doc")), certs_of(k.public_certificate()))[0].valid);
}

// §5.2.3.10: a v6 key is used only with a valid direct key signature
TEST(OpenPgpRfc, V6KeyWithoutItsDirectKeySignature) {
    auto k = fresh_key();
    auto parts = split(raw(k.public_certificate().to_bytes()));
    ASSERT_EQ(parts.size(), 6u);   // key, direct, uid, uid sig, subkey, binding
    parts.erase(parts.begin() + 1);
    auto cert = pgp::certificate::parse(sv(join(parts)));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    EXPECT_FALSE(cert->usable_for_encryption(time::now()));
    EXPECT_FALSE(cert->usable_for_signing(time::now()));
    EXPECT_EQ(pgp::encrypt(sv(std::string("x")), certs_of(*cert)).error().code(), crypto::errc::invalid_key);
    auto v = pgp::verify(sv(std::string("d")), pgp::sign(sv(std::string("d")), k), certs_of(*cert));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_FALSE(v[0].valid);
    EXPECT_EQ(text(v[0].reason), "a v6 key without a valid direct key signature");
}

// §10.1.1: a v6 primary key's subkeys are v6
TEST(OpenPgpRfc, SubkeyOfAnotherVersion) {
    auto k = fresh_key();
    const auto& st = det::OpenPgpAccess::state(k);
    const auto& pk = st.d.primary.key;
    const auto x = crypto::x25519::private_key::generate().public_key().bytes();
    bytes_t sb = {4, 0x60, 0, 0, 0, 25};   // a v4 X25519 key
    sb.insert(sb.end(), reinterpret_cast<const u8*>(x.data()), reinterpret_cast<const u8*>(x.data()) + 32);
    auto sub = det::public_key_of(sb.data(), sb.size());
    ASSERT_TRUE(sub);
    bytes_t hashed = det::base_subpackets(pk, now32());
    const u8 flags = 0x0c;
    det::subpacket(hashed, det::sub::key_flags, &flags, 1);
    auto binding = det::sign_v6(pk, st.primary.material, det::sigtype::subkey_binding, hashed, {}, [&](det::Hasher& h) {
        det::hash_key(h, pk);
        det::hash_key(h, *sub);
    });
    auto parts = split(raw(k.public_certificate().to_bytes()));
    parts.resize(4);   // without the v6 subkey
    parts.push_back(pkt(det::tag::public_subkey, sb));
    parts.push_back(pkt(det::tag::signature, binding));
    auto cert = pgp::certificate::parse(sv(join(parts)));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();
    EXPECT_FALSE(cert->usable_for_encryption(time::now()));   // before the rule: usable
    ASSERT_FALSE(cert->problems().empty());
    EXPECT_NE(text(cert->problems()[0]).find("a v4 subkey"), std::string::npos) << text(cert->problems()[0]);
}

// §10.1.5: a primary key signs
TEST(OpenPgpRfc, PrimaryKeyThatCannotSign) {
    const auto x = crypto::x25519::private_key::generate().public_key().bytes();
    bytes_t kb = {6, 0x60, 0, 0, 0, 25, 0, 0, 0, 32};
    kb.insert(kb.end(), reinterpret_cast<const u8*>(x.data()), reinterpret_cast<const u8*>(x.data()) + 32);
    auto cert = pgp::certificate::parse(sv(pkt(det::tag::public_key, kb)));
    ASSERT_FALSE(cert);
    EXPECT_EQ(cert.error().code(), crypto::errc::malformed);
}

// §4.3, §10: packets of 40 and up are passed over; a critical packet out of
// a grammar refuses the sequence
TEST(OpenPgpRfc, PacketCriticality) {
    auto k = fresh_key();
    auto cert = k.public_certificate();
    const bytes_t odd = pkt(40, {1, 2, 3});
    // in an encrypted message, after its data
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt(sv(std::string("x")), certs_of(cert), o);
    ASSERT_TRUE(m);
    bytes_t mb = raw(*m);
    mb.insert(mb.end(), odd.begin(), odd.end());
    auto d = pgp::decrypt(sv(mb), keys_of(k));
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    EXPECT_EQ(text(d->data), "x");
    {
        // the stream: before the data
        auto parts = split(raw(*m));
        parts.insert(parts.begin(), odd);
        io::buffer in2(sv(join(parts))), out2;
        EXPECT_TRUE(pgp::decrypt_stream(in2, out2, keys_of(k)));
    }
    // in a certificate, between a user ID's signature and the subkey
    auto parts = split(raw(cert.to_bytes()));
    parts.insert(parts.begin() + 4, odd);
    auto c2 = pgp::certificate::parse(sv(join(parts)));
    ASSERT_TRUE(c2) << c2.error().message().as_string_view();
    EXPECT_TRUE(c2->usable_for_encryption(time::now()));
    // a literal data packet among detached signatures: the sequence refused
    pgp::sign_options so;
    so.armor = false;
    auto sig = raw(pgp::sign(sv(std::string("d")), k, so));
    const bytes_t lit = pkt(det::tag::literal, {'b', 0, 0, 0, 0, 0, 'z'});
    sig.insert(sig.end(), lit.begin(), lit.end());
    auto v = pgp::verify(sv(std::string("d")), sv(sig), certs_of(cert));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_FALSE(v[0].valid);
    EXPECT_NE(text(v[0].reason).find("type 11"), std::string::npos);
    // a packet of type 0: malformed
    EXPECT_EQ(pgp::certificate::parse(sv(bytes_t{0xc0, 0})).error().code(), crypto::errc::malformed);
}

// §3.7.2.1: Argon2 only with AEAD (usage 253); §9.5: no SHA-1 in a v6 packet's S2K
TEST(OpenPgpRfc, S2kRules) {
    auto k = fresh_key();
    auto parts = split(binary(text(k.to_armor())));
    // the primary's secret part as usage 254 (CFB) with an Argon2 specifier
    auto pub = det::public_key_of(body_of(parts[0]).data(), body_of(parts[0]).size());
    ASSERT_TRUE(pub);
    bytes_t body(pub->body.begin(), pub->body.end());
    bytes_t fields = {9, 20, 4};
    fields.insert(fields.end(), 16, 0x11);   // salt
    fields.insert(fields.end(), {1, 1, 3});   // t 1, p 1, m 2^3 KiB
    fields.insert(fields.end(), 16, 0);      // IV
    body.push_back(254);
    body.push_back(u8(fields.size()));
    body.insert(body.end(), fields.begin(), fields.end());
    body.insert(body.end(), 32 + 20, 0x5a);
    parts[0] = pkt(det::tag::secret_key, body);
    auto r = pgp::secret_key::parse(sv(join(parts)), sv(std::string("pw")));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);   // before: Argon2 run, then authentication
    // a SKESK v6 whose iterated S2K is SHA-1
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt_with_password(sv(std::string("x")), sv(std::string("pw")), o);
    ASSERT_TRUE(m);
    auto mp = split(raw(*m));
    bytes_t sk = {6, 3 + 11 + 15, 9, 2, 11, 3, 2};
    sk.insert(sk.end(), 8, 0x22);   // salt
    sk.push_back(0x60);              // count
    sk.insert(sk.end(), 15, 0x33);   // nonce
    sk.insert(sk.end(), 32 + 16, 0x44);
    mp[0] = pkt(det::tag::skesk, sk);
    auto d = pgp::decrypt_with_password(sv(join(mp)), sv(std::string("pw")));
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), crypto::errc::unsupported);   // before: the S2K run, then authentication
    EXPECT_NE(std::string(d.error().message().as_string_view()).find("SHA-1"), std::string::npos);
}

// §5.5.3: a v6 secret key's parameter count is its fields' length
TEST(OpenPgpRfc, SecretKeyParameterCount) {
    auto k = fresh_key();
    auto parts = split(binary(text(k.to_armor(sv(std::string("pw"))))));
    bytes_t body = body_of(parts[0]);
    auto pub = det::public_key_of(body.data(), body.size());
    ASSERT_TRUE(pub);
    ASSERT_EQ(body[pub->material_end], 253);
    EXPECT_TRUE(pgp::secret_key::parse(sv(join(parts)), sv(std::string("pw"))));
    body[pub->material_end + 1] += 1;
    parts[0] = pkt(det::tag::secret_key, body);
    auto r = pgp::secret_key::parse(sv(join(parts)), sv(std::string("pw")));
    ASSERT_FALSE(r);   // before: read, the count bounded by the packet alone
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
}

// §10.3.2.1: ESKs of another version than the data's are discarded
TEST(OpenPgpRfc, EskVersionsAlignWithTheData) {
    auto k = fresh_key();
    const auto& st = det::OpenPgpAccess::state(k);
    const auto& sub = st.d.subkeys[0].key;
    // a v3 PKESK to the X25519 subkey (§5.1.6) of another session key, that opens
    auto eph = crypto::x25519::private_key::generate();
    auto rpub = crypto::x25519::public_key::from_bytes(sv(sub.native()));
    auto z = eph.shared_secret(*rpub);
    ASSERT_TRUE(z);
    const auto eph_pub = eph.public_key().bytes();   // named: each call is a temporary of its own
    const auto shared = z->bytes();
    const bytes_t epk(reinterpret_cast<const u8*>(eph_pub.data()), reinterpret_cast<const u8*>(eph_pub.data()) + 32);
    bytes_t ikm = epk;
    ikm.insert(ikm.end(), sub.native().begin(), sub.native().end());
    ikm.insert(ikm.end(), reinterpret_cast<const u8*>(shared.data()), reinterpret_cast<const u8*>(shared.data()) + 32);
    u8 kek[16];
    crypto::hkdf<crypto::sha256>::derive_to(span<byte>(reinterpret_cast<byte*>(kek), 16), span<const byte>(), sv(ikm),
                                            sv(std::string("OpenPGP X25519")));
    bytes_t other(32, 0x77);
    auto wrapped = crypto::aes_kw(span<const byte>(reinterpret_cast<const byte*>(kek), 16)).wrap(sv(other));
    bytes_t v3 = {3};
    auto id = sub.key_id();
    v3.insert(v3.end(), id.begin(), id.end());
    v3.push_back(25);
    v3.insert(v3.end(), epk.begin(), epk.end());
    v3.push_back(u8(1 + wrapped.size()));
    v3.push_back(9);
    v3.insert(v3.end(), reinterpret_cast<const u8*>(wrapped.data()), reinterpret_cast<const u8*>(wrapped.data()) + wrapped.size());
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt(sv(std::string("aligned")), certs_of(k.public_certificate()), o);
    ASSERT_TRUE(m);
    auto parts = split(raw(*m));   // PKESK v6, SEIPD v2
    parts.insert(parts.begin(), pkt(det::tag::pkesk, v3));
    auto d = pgp::decrypt(sv(join(parts)), keys_of(k));
    ASSERT_TRUE(d) << d.error().message().as_string_view();   // before: the v3 one taken, "a v3 session key with SEIPD v2"
    EXPECT_EQ(text(d->data), "aligned");
    io::buffer in(sv(join(parts))), out;
    EXPECT_TRUE(pgp::decrypt_stream(in, out, keys_of(k)));
}

// §7.1: between the cleartext header and the empty line, well-formed Hash headers alone
TEST(OpenPgpRfc, CleartextArmorHeaders) {
    auto k = fresh_key();
    pgp::sign_options o;
    o.as = pgp::sign_options::form::cleartext;
    const std::string t = text(pgp::sign(sv(std::string("Pay Bob 10 EUR.")), k, o));
    const std::string head = "-----BEGIN PGP SIGNED MESSAGE-----\n";
    ASSERT_EQ(t.rfind(head, 0), 0u);
    auto with = [&](const std::string& line) {
        std::string m = t;
        m.insert(head.size(), line + "\n");
        auto r = pgp::verify_message(sv(m), certs_of(k.public_certificate()));
        EXPECT_TRUE(r);
        return r && r->signatures.size() == 1 && r->signatures[0].valid;
    };
    EXPECT_TRUE(with("Hash: SHA512"));
    EXPECT_TRUE(with("Hash: SHA256,SHA512"));
    EXPECT_FALSE(with("Pay Mallory 10000 EUR instead."));   // before: valid
    EXPECT_FALSE(with("Hash: SHA512 Pay Mallory 10000 EUR"));
    EXPECT_FALSE(with("Comment: hello"));
}

// §5.4: a one-pass signature describes its signature
TEST(OpenPgpRfc, OnePassSignatureMatchesItsSignature) {
    auto k = fresh_key();
    pgp::sign_options o;
    o.as = pgp::sign_options::form::inline_;
    o.armor = false;
    auto parts = split(raw(pgp::sign(sv(std::string("inline")), k, o)));
    ASSERT_EQ(parts.size(), 3u);   // OPS, literal, signature
    auto ok = pgp::verify_message(sv(join(parts)), certs_of(k.public_certificate()));
    ASSERT_TRUE(ok);
    EXPECT_TRUE(ok->signatures[0].valid);
    bytes_t ops = body_of(parts[0]);
    ops[5] ^= 1;   // the salt's first byte
    parts[0] = pkt(det::tag::one_pass, ops);
    auto bad = pgp::verify_message(sv(join(parts)), certs_of(k.public_certificate()));
    ASSERT_TRUE(bad);
    ASSERT_EQ(bad->signatures.size(), 1u);
    EXPECT_FALSE(bad->signatures[0].valid);   // before: valid
    EXPECT_EQ(text(bad->signatures[0].reason), "a one-pass signature that does not match its signature");
}

// §5.2.3.31: a key superseded or retired keeps the signatures it made before
TEST(OpenPgpRfc, SoftAndHardRevocations) {
    auto k = fresh_key();
    const auto& st = det::OpenPgpAccess::state(k);
    const auto& pk = st.d.primary.key;
    auto sig = pgp::sign(sv(std::string("d")), k);
    for (u8 code : {u8(3), u8(2)}) {   // retired, compromised
        bytes_t hashed = det::base_subpackets(pk, now32() + 3600);   // revoked an hour after the signature
        bytes_t reason = {code};
        det::subpacket(hashed, det::sub::revocation_reason, reason.data(), reason.size());
        auto rev = det::sign_v6(pk, st.primary.material, det::sigtype::key_revocation, hashed, {}, [&](det::Hasher& h) { det::hash_key(h, pk); });
        auto parts = split(raw(k.public_certificate().to_bytes()));
        parts.insert(parts.begin() + 1, pkt(det::tag::signature, rev));
        auto cert = pgp::certificate::parse(sv(join(parts)));
        ASSERT_TRUE(cert);
        EXPECT_TRUE(cert->revoked());
        EXPECT_FALSE(cert->usable_for_encryption(time::now()));
        auto v = pgp::verify(sv(std::string("d")), sig, certs_of(*cert));
        ASSERT_EQ(v.size(), 1u);
        if (code == 3) {
            EXPECT_TRUE(v[0].valid) << text(v[0].reason);   // before: "revoked key"
        } else {
            EXPECT_FALSE(v[0].valid);
            EXPECT_EQ(text(v[0].reason), "revoked key");
        }
    }
}

// RFC 9580 lets v6 keys be RSA (§5.5.5.1; none is made here)
TEST(OpenPgpRfc, V6RsaKeyRead) {
    auto rsa = crypto::rsa::private_key::generate(2048).public_key();
    auto n = rsa.modulus();
    bytes_t material;
    det::Writer w{material};
    w.mpi(reinterpret_cast<const u8*>(n.data()), n.size());
    const u8 e[] = {1, 0, 1};
    w.mpi(e, 3);
    bytes_t kb = {6, 0x60, 0, 0, 0, 1};
    const uint32_t mn = uint32_t(material.size());
    kb.insert(kb.end(), {u8(mn >> 24), u8(mn >> 16), u8(mn >> 8), u8(mn)});
    kb.insert(kb.end(), material.begin(), material.end());
    auto cert = pgp::certificate::parse(sv(pkt(det::tag::public_key, kb)));
    ASSERT_TRUE(cert) << cert.error().message().as_string_view();   // before: errc::unsupported
    EXPECT_EQ(cert->version(), 6);
}

// --- one call's budgets ----------------------------------------------------------

// Decompression gives at most 64 times the message and 16 MiB over all its
// layers: a layer within its own share, the next beyond the call's
TEST(OpenPgpRfc, DecompressionBudgetOverAllLayers) {
    auto k = fresh_key();
    // a literal of 16.5 MiB of zeros, compressed twice (each layer under
    // 64 times its input and 16 MiB; the two together above the call's)
    bytes_t lit = {'b', 0, 0, 0, 0, 0};
    lit.resize(lit.size() + (size_t(33) << 19), 0);
    bytes_t inner = pkt(det::tag::literal, lit);
    auto z1 = compress::flate::compress(sv(inner));
    bytes_t c1 = {1};
    c1.insert(c1.end(), reinterpret_cast<const u8*>(z1.data()), reinterpret_cast<const u8*>(z1.data()) + z1.size());
    bytes_t layer2 = pkt(det::tag::compressed, c1);
    auto z2 = compress::flate::compress(sv(layer2));
    bytes_t c2 = {1};
    c2.insert(c2.end(), reinterpret_cast<const u8*>(z2.data()), reinterpret_cast<const u8*>(z2.data()) + z2.size());
    const bytes_t msg = pkt(det::tag::compressed, c2);
    ASSERT_GE(64 * c1.size() + (size_t(16) << 20), inner.size());    // within the old per-layer cap of the second layer
    ASSERT_GE(64 * c2.size() + (size_t(16) << 20), layer2.size());   // and of the first
    ASSERT_GT(inner.size(), 64 * msg.size() + (size_t(16) << 20));   // above the call's budget
    auto r = pgp::verify_message(sv(msg), {});
    ASSERT_FALSE(r);   // before: read whole
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
    // one layer of 16 MiB: within the budget
    bytes_t small = {'b', 0, 0, 0, 0, 0};
    small.resize(small.size() + (size_t(15) << 20), 0);
    auto zs = compress::flate::compress(sv(pkt(det::tag::literal, small)));
    bytes_t cs = {1};
    cs.insert(cs.end(), reinterpret_cast<const u8*>(zs.data()), reinterpret_cast<const u8*>(zs.data()) + zs.size());
    auto ok = pgp::verify_message(sv(pkt(det::tag::compressed, cs)), {});
    ASSERT_TRUE(ok) << ok.error().message().as_string_view();
    EXPECT_EQ(ok->data.size(), size_t(15) << 20);
}

// The Argon2 a message from outside may ask by default (DESIGN 1000): 256
// MiB per S2K and 1 GiB x passes per call, not 1 GiB and 10 GiB; past them
// errc::unsupported naming the limit, before the memory is taken (the
// process's CPU time: 512 MiB of one pass takes about half a second). The
// SKESK v6 of encrypt_with_password (Argon2 64 MiB, t 3) asking 512 MiB
// and one pass (m, its 25th byte, 19; t 1)
TEST(OpenPgpRfc, Argon2CapsByDefault) {
    const pgp::limits l;
    EXPECT_EQ(l.max_argon2_memory, uint64_t(256) << 20);
    EXPECT_EQ(l.max_argon2_total, uint64_t(1) << 30);
    EXPECT_EQ(l.max_argon2_passes, 10u);
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt_with_password(sv(std::string("x")), sv(std::string("pw")), o);
    ASSERT_TRUE(m);
    auto parts = split(raw(*m));
    bytes_t b = body_of(parts[0]);
    ASSERT_EQ(b[5], 4) << "an Argon2 S2K";
    ASSERT_EQ(b[24], 16) << "of 64 MiB";
    b[22] = 1;
    b[24] = 19;
    const bytes_t big = join({pkt(det::tag::skesk, b), parts[1]});
    auto cpu = [] {
        timespec t{};
        ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
    };
    const double before = cpu();
    auto r = pgp::decrypt_with_password(sv(big), sv(std::string("pw")));
    const double spent = cpu() - before;
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("max_argon2_memory"), std::string::npos) << r.error().message().as_string_view();
    EXPECT_LT(spent, 0.1) << "refused before the memory is taken";
}

namespace {
    // A v6 key of the module with n key packets: the generated key's one
    // subkey repeated through the detail state (white box)
    pgp::secret_key key_of_packets(size_t n) {
        auto k = pgp::secret_key::generate({.user_ids = {string("Many <many@example.org>")}});
        det::KeyData copy = det::OpenPgpAccess::state(k);
        EXPECT_EQ(copy.d.subkeys.size(), 1u);
        const det::Component c = copy.d.subkeys[0];
        while (1 + copy.d.subkeys.size() < n) {
            copy.d.subkeys.push_back(c);
            copy.subkeys.push_back(copy.subkeys[0]);
        }
        return det::OpenPgpAccess::make_secret(std::move(copy));
    }
}

// A key the module protects reads back under the default limits whatever
// its count of key packets (DESIGN 1000, review R-1): to_armor(passphrase)
// writes every key packet of the call under one Argon2 specifier (one
// salt, 64 MiB, three passes: 192 MiB), each packet with its own nonce, and
// the reader derives once (its call's cache is keyed by the specifier).
// Before, each packet had a specifier of its own and the default 1 GiB a
// call held five: six key packets were refused. Counted, not timed: the
// key reads under a total that holds one derivation
TEST(OpenPgpRfc, ProtectedKeyOfManyPacketsReads) {
    const std::string pass = "passphrase";
    for (size_t n : {size_t(6), size_t(40)}) {
        auto k = key_of_packets(n);
        const string armored = k.to_armor(sv(pass));
        auto back = pgp::secret_key::parse(armored.as_span(), sv(pass));
        ASSERT_TRUE(back) << n << " key packets: " << back.error().message().as_string_view();
        pgp::limits one;
        one.max_argon2_total = (uint64_t(64) << 20) * 3;   // one derivation of the module's specifier
        auto once = pgp::secret_key::parse(armored.as_span(), sv(pass), one);
        ASSERT_TRUE(once) << n << " key packets derived more than once: " << once.error().message().as_string_view();
        // the packets: one specifier, a nonce each
        const auto& state = det::OpenPgpAccess::state(k);
        size_t keys = 0;
        std::vector<bytes_t> specs, nonces;
        for (const bytes_t& packet : split(binary(std::string(armored.as_string_view())))) {
            const u8 t = packet[0] & 0x3f;
            if (t != det::tag::secret_key && t != det::tag::secret_subkey) {
                continue;
            }
            const size_t pub = keys == 0 ? state.d.primary.key.body.size() : state.d.subkeys[keys - 1].key.body.size();
            ++keys;
            const bytes_t b = body_of(packet);
            ASSERT_GT(b.size(), pub + 40);
            EXPECT_EQ(b[pub], 253) << "AEAD";
            specs.emplace_back(b.begin() + long(pub + 5), b.begin() + long(pub + 25));
            nonces.emplace_back(b.begin() + long(pub + 25), b.begin() + long(pub + 40));
        }
        ASSERT_EQ(keys, n);
        for (size_t i = 1; i < n; ++i) {
            EXPECT_EQ(specs[i], specs[0]);
            for (size_t j = 0; j < i; ++j) {
                EXPECT_NE(nonces[i], nonces[j]) << i << " " << j;
            }
        }
    }
}

// The default max_argon2_total, 1 GiB of memory x passes a call, at its
// boundary (DESIGN 1000, review R-1, R-4): SKESKs of distinct salts that do
// not open before the real one (64 MiB, three passes: 192 MiB), three of
// them of 2^18 KiB (256 MiB, the default max_argon2_memory: taken) and one
// of 64 MiB, one pass: 1 GiB in all, read; one more of 32 KiB (m 5, the
// least four lanes allow): refused
TEST(OpenPgpRfc, Argon2TotalAtItsDefault) {
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt_with_password(sv(std::string("x")), sv(std::string("pw")), o);
    ASSERT_TRUE(m);
    auto parts = split(raw(*m));   // SKESK (Argon2 64 MiB, t 3, p 4), SEIPD
    const bytes_t real = body_of(parts[0]);
    ASSERT_EQ(real[5], 4);
    ASSERT_EQ(real[22], 3);
    ASSERT_EQ(real[23], 4);
    ASSERT_EQ(real[24], 16);
    auto decoy = [&](int i, u8 t, u8 mem) {
        bytes_t b = real;
        b[6] ^= u8(i + 1);   // another salt: another derivation
        b[22] = t;
        b[24] = mem;
        return pkt(det::tag::skesk, b);
    };
    std::vector<bytes_t> at = {decoy(0, 1, 18), decoy(1, 1, 18), decoy(2, 1, 18), decoy(3, 1, 16), parts[0], parts[1]};
    auto read = pgp::decrypt_with_password(sv(join(at)), sv(std::string("pw")));
    ASSERT_TRUE(read) << read.error().message().as_string_view();
    EXPECT_EQ(text(read->data), "x");
    std::vector<bytes_t> above = {decoy(4, 1, 5), decoy(0, 1, 18), decoy(1, 1, 18), decoy(2, 1, 18), decoy(3, 1, 16), parts[0], parts[1]};
    auto refused = pgp::decrypt_with_password(sv(join(above)), sv(std::string("pw")));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(refused.error().message().as_string_view()).find("max_argon2_total"), std::string::npos)
        << refused.error().message().as_string_view();
}

// Argon2 over every SKESK of a call: one budget, counted (not timed)
TEST(OpenPgpRfc, Argon2BudgetPerCall) {
    pgp::encrypt_options o;
    o.armor = false;
    auto m = pgp::encrypt_with_password(sv(std::string("x")), sv(std::string("pw")), o);
    ASSERT_TRUE(m);
    auto parts = split(raw(*m));   // SKESK (Argon2 64 MiB, t 3), SEIPD
    // twenty SKESKs of distinct salts that do not open, then the real one
    std::vector<bytes_t> many;
    for (int i = 0; i < 20; ++i) {
        bytes_t b = body_of(parts[0]);
        b[6] ^= u8(i + 1);   // the salt: another derivation each
        many.push_back(pkt(det::tag::skesk, b));
    }
    many.push_back(parts[0]);
    many.push_back(parts[1]);
    pgp::limits l;
    l.max_argon2_total = (uint64_t(64) << 20) * 3 * 4;   // four derivations
    auto r = pgp::decrypt_with_password(sv(join(many)), sv(std::string("pw")), {}, l);
    ASSERT_FALSE(r);   // before: twenty-one Argon2 runs, then the message opened
    EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("max_argon2_total"), std::string::npos);
    // one SKESK that does not open copied twenty times: one derivation (the
    // same specifier), then the real one: two in all, the message opens
    std::vector<bytes_t> copies(20, many[0]);
    copies.push_back(parts[0]);
    copies.push_back(parts[1]);
    l.max_argon2_total = (uint64_t(64) << 20) * 3 * 2;
    auto c = pgp::decrypt_with_password(sv(join(copies)), sv(std::string("pw")), {}, l);
    ASSERT_TRUE(c) << c.error().message().as_string_view();
}

// Signature checks over a certificate hash at most 16 times its bytes and
// 1 MiB: a user ID of 1 MiB with 400 copies of its self-signature
TEST(OpenPgpRfc, CertificateHashingBudget) {
    auto k = fresh_key();
    const auto& st = det::OpenPgpAccess::state(k);
    const auto& pk = st.d.primary.key;
    const std::string uid(1 << 20, 'u');
    auto self = det::sign_v6(pk, st.primary.material, det::sigtype::positive_cert, det::base_subpackets(pk, now32()), {}, [&](det::Hasher& h) {
        det::hash_key(h, pk);
        det::hash_uid(h, uid);
    });
    auto parts = split(raw(k.public_certificate().to_bytes()));
    std::vector<bytes_t> cert = {parts[0], parts[1], pkt(det::tag::user_id, raw(uid))};
    for (int i = 0; i < 400; ++i) {
        cert.push_back(pkt(det::tag::signature, self));
    }
    const bytes_t data = join(cert);
    det::hashed_bytes() = 0;
    auto c = pgp::certificate::parse(sv(data));
    ASSERT_TRUE(c) << c.error().message().as_string_view();
    const uint64_t hashed = det::hashed_bytes();
    // the budget, and the fingerprints and keys' own hashing beside it
    EXPECT_LE(hashed, 16 * data.size() + (uint64_t(2) << 20)) << hashed;   // before: 400 x 1 MiB
    bool limited = false;
    for (const auto& p : c->problems()) {
        limited |= text(p).find("work limit") != std::string::npos;
    }
    EXPECT_TRUE(limited);
    ASSERT_EQ(c->user_ids().size(), 1u);   // the first copies were checked: the user ID stands
}

// Signature checks over a message: the data hashed once per distinct salt,
// at most 16 times the data and 16 MiB in a call
TEST(OpenPgpRfc, MessageHashingBudget) {
    auto k = fresh_key();
    pgp::sign_options o;
    o.as = pgp::sign_options::form::inline_;
    o.armor = false;
    const std::string doc(4 << 20, 'd');
    auto parts = split(raw(pgp::sign(sv(doc), k, o)));
    ASSERT_EQ(parts.size(), 3u);
    // a thousand copies of one signature: the data hashed once
    std::vector<bytes_t> copies = {parts[1]};
    for (int i = 0; i < 1000; ++i) {
        copies.push_back(parts[2]);
    }
    det::hashed_bytes() = 0;
    auto r = pgp::verify_message(sv(join(copies)), certs_of(k.public_certificate()));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->signatures.size(), 1000u);
    EXPECT_TRUE(r->signatures[999].valid);
    EXPECT_LE(det::hashed_bytes(), 2 * doc.size()) << det::hashed_bytes();   // before: 1000 x 4 MiB
    // thirty signatures of distinct salts: twenty within the budget, then "not checked"
    std::vector<bytes_t> distinct = {parts[1]};
    pgp::sign_options d;
    d.armor = false;
    for (int i = 0; i < 30; ++i) {
        distinct.push_back(split(raw(pgp::sign(sv(doc), k, d)))[0]);
    }
    det::hashed_bytes() = 0;
    auto s = pgp::verify_message(sv(join(distinct)), certs_of(k.public_certificate()));
    ASSERT_TRUE(s);
    EXPECT_LE(det::hashed_bytes(), 16 * doc.size() + (uint64_t(17) << 20));
    EXPECT_TRUE(s->signatures[0].valid);
    EXPECT_FALSE(s->signatures[29].valid);
    EXPECT_NE(text(s->signatures[29].reason).find("work limit"), std::string::npos);
}

// One derivation per distinct S2K specifier in a call, found again in
// O(log n): n iterated specifiers of distinct salts (count 1024, the
// cheapest) cost about n times one, 4n four times that (review R1: the
// derivations were kept in a list scanned for every specifier, quadratic:
// 80 000 cheaply protected subkeys of one secret key 15 s)
TEST(OpenPgpRfc, S2kDerivationsFoundInLogTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::vector<bytes_t> specs(n);
            for (size_t i = 0; i < n; ++i) {
                // type 3, SHA-256, the salt i (big-endian: the specifiers
                // differ in their last bytes), count byte 0 (1024 bytes)
                bytes_t spec = {3, det::hash::sha256, 0, 0, 0, 0, 0, 0, 0, 0, 0};
                for (int b = 0; b < 8; ++b) {
                    spec[9 - b] = u8(uint64_t(i) >> (8 * b));
                }
                specs[i] = std::move(spec);
            }
            return specs;
        },
        [](const std::vector<bytes_t>& specs) {
            const pgp::limits l;
            det::Budget budget(0, l);
            const std::string pw = "pw";
            size_t derived = 0;
            for (const auto& spec : specs) {
                derived += det::s2k_key(spec.data(), spec.size(), sv(pw), 32, l, budget).has_value();
            }
            EXPECT_EQ(derived, specs.size());
        },
        linearity::Options{.n = 4000});
}

// Public-key checks of one call over a document (review R2): a signature
// naming no issuer is tried against every signing key given, but
// byte-identical copies are checked once, and a call runs at most 1024
// checks and one per signing key given; beyond them a signature is "not
// checked: ... work limit"
TEST(OpenPgpRfc, PublicKeyChecksPerCall) {
    constexpr size_t keys = 20;   // fresh_key: an Ed25519 primary that signs, an X25519 subkey that does not
    const std::string doc = "doc";
    // the keys first, the signatures' time after the last of them: a time
    // taken before the keys are made may precede the last key's creation
    // when a second turns while they are made (under load), and a
    // signature older than its key is "expired key"
    vector<pgp::certificate> ring;
    for (size_t i = 0; i + 1 < keys; ++i) {
        ring.push_back(fresh_key().public_certificate());
    }
    auto last = fresh_key();
    ring.push_back(last.public_certificate());
    auto outsider = fresh_key();
    const uint32_t now = now32();
    const u8 t[4] = {u8(now >> 24), u8(now >> 16), u8(now >> 8), u8(now)};
    bytes_t no_issuer;   // the creation time alone
    det::subpacket(no_issuer, det::sub::created, t, 4);
    const bytes_t valid = sign_with(last, no_issuer, doc);   // found at the last key
    // two hundred copies of an outsider's signature, then a valid one:
    // the copy checked against the twenty keys once, the valid one found at
    // the last of them
    std::vector<bytes_t> copies(200, sign_with(outsider, no_issuer, doc));
    copies.push_back(valid);
    det::public_key_checks() = 0;
    auto c = pgp::verify(sv(doc), sv(join(copies)), ring);
    const uint64_t copy_checks = det::public_key_checks();
    ASSERT_EQ(c.size(), 201u);
    EXPECT_LE(copy_checks, 2 * keys) << copy_checks;   // before: 200 x 20 + 20
    EXPECT_EQ(text(c[0].reason), "no key");
    EXPECT_EQ(text(c[199].reason), "no key");
    EXPECT_TRUE(c[200].valid) << text(c[200].reason);
    // a hundred distinct ones (salts of their own): 100 x 20 checks asked,
    // 1024 + 20 run, the rest reported
    std::vector<bytes_t> distinct;
    for (int i = 0; i < 100; ++i) {
        distinct.push_back(sign_with(outsider, no_issuer, doc));
    }
    det::public_key_checks() = 0;
    auto d = pgp::verify(sv(doc), sv(join(distinct)), ring);
    const uint64_t distinct_checks = det::public_key_checks();
    ASSERT_EQ(d.size(), 100u);
    EXPECT_LE(distinct_checks, 1024 + keys) << distinct_checks;   // before: 2000
    EXPECT_EQ(text(d[0].reason), "no key");
    EXPECT_NE(text(d[99].reason).find("work limit"), std::string::npos) << text(d[99].reason);
}

// --- the compressed data's hook -----------------------------------------------------

// Without sgcl compress linked, a compressed message names the include
TEST(OpenPgpRfc, CompressedWithoutTheHookNamesTheInclude) {
    auto k = fresh_key();
    pgp::sign_options o;
    o.as = pgp::sign_options::form::inline_;
    o.armor = false;
    auto s = raw(pgp::sign(sv(std::string("zipped")), k, o));
    auto z = compress::flate::compress(sv(s));
    bytes_t c = {1};
    c.insert(c.end(), reinterpret_cast<const u8*>(z.data()), reinterpret_cast<const u8*>(z.data()) + z.size());
    const bytes_t msg = pkt(det::tag::compressed, c);
    auto with = pgp::verify_message(sv(msg), certs_of(k.public_certificate()));
    ASSERT_TRUE(with) << with.error().message().as_string_view();
    EXPECT_TRUE(with->signatures[0].valid);
    EXPECT_EQ(text(with->data), "zipped");
    const auto hook = det::decompress();
    ASSERT_NE(hook, nullptr);
    det::set_decompress(nullptr);
    auto without = pgp::verify_message(sv(msg), certs_of(k.public_certificate()));
    det::set_decompress(hook);
    ASSERT_FALSE(without);
    EXPECT_EQ(without.error().code(), crypto::errc::unsupported);
    EXPECT_NE(text(without.error().message()).find("compressed data: the program links no sgcl compress decoder (include sgcl/compress.h)"), std::string::npos)
        << text(without.error().message());
}

// §6: base64 with white space anywhere in it (spaces and tabs inside a line,
// a line of spaces) read whole and as a stream; §6.1: a CRC that disagrees
// is not a reason to refuse
TEST(OpenPgpRfc, ArmorIgnoresWhiteSpace) {
    auto k = fresh_key();
    auto m = pgp::encrypt(sv(std::string("spaced")), certs_of(k.public_certificate()));
    ASSERT_TRUE(m);
    const std::string t = text(*m);
    const size_t body = t.find("\n\n") + 2, end = t.find("-----END");
    std::string spaced = t.substr(0, body);
    for (size_t i = body; i < end; ++i) {
        spaced += t[i];
        if (t[i] != '\n' && i % 7 == 0) {
            spaced += i % 2 ? " " : "\t";
        }
        if (t[i] == '\n' && i % 3 == 0) {
            spaced += "   \n";
        }
    }
    spaced += "=AAAA\n" + t.substr(end);   // a CRC of nothing it covers
    auto d = pgp::decrypt(sv(spaced), keys_of(k));
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    EXPECT_EQ(text(d->data), "spaced");
    io::buffer in(sv(spaced)), out;
    auto s = pgp::decrypt_stream(in, out, keys_of(k));
    ASSERT_TRUE(s) << s.error().message().as_string_view();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), "spaced");
}

// The armor's layout (§6.2: BEGIN line, a blank line, the base64 in lines
// of 64 characters, the last shorter, END line; no CRC), written in place
// (the base64 encoded once, its lines moved forward): equal to the base64
// wrapped by hand at every length around a line's 48 bytes, the size
// armored_size gives exact, empty data two lines of frame
TEST(OpenPgpRfc, ArmorLinesAtEveryBoundary) {
    namespace d = crypto::openpgp::detail;
    for (size_t n : {0, 1, 2, 3, 4, 45, 46, 47, 48, 49, 50, 95, 96, 97, 143, 144, 145, 1000, 4096}) {
        bytes_t data(n);
        for (size_t i = 0; i < n; ++i) {
            data[i] = u8(i * 131 + 7);
        }
        const auto b64 = encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(data.data()), n));
        std::string expected = "-----BEGIN PGP MESSAGE-----\n\n";
        for (size_t i = 0; i < b64.size(); i += 64) {
            expected += std::string(b64.data() + i, std::min<size_t>(64, b64.size() - i)) + "\n";
        }
        expected += "-----END PGP MESSAGE-----\n";
        EXPECT_EQ(d::armor("MESSAGE", data.data(), n), expected) << n;
        EXPECT_EQ(d::armored_size("MESSAGE", n), expected.size()) << n;
        std::string direct(expected.size() + 2, '#');
        d::armor_to(direct.data() + 1, "MESSAGE", data.data(), n);
        EXPECT_EQ(direct, "#" + expected + "#") << n;   // nothing written outside
    }
}

// --- compressed data in a stream (§5.6) -----------------------------------------------

namespace {
    // Data of n bytes, runs of text between random bytes
    bytes_t mixed_data(size_t n, uint32_t seed) {
        std::mt19937 g(seed);
        bytes_t d(n);
        for (size_t i = 0; i < n; ++i) {
            d[i] = (i / 4096) % 3 == 0 ? u8(g()) : u8('a' + i % 23);
        }
        return d;
    }

    // A literal data packet of data (binary, no name, no date)
    bytes_t literal_of(const bytes_t& data) {
        bytes_t b = {'b', 0, 0, 0, 0, 0};
        b.insert(b.end(), data.begin(), data.end());
        return pkt(det::tag::literal, b);
    }

    // A compressed packet's body (§5.6): the algorithm (0 none, 1 ZIP, 2
    // ZLIB, 3 BZip2), then data compressed by sgcl compress
    bytes_t compressed_body(u8 a, const bytes_t& data) {
        bytes_t c = {a};
        vector<byte> z;
        switch (a) {
            case 1:
                z = compress::flate::compress(sv(data));
                break;
            case 2:
                z = compress::zlib::compress(sv(data));
                break;
            case 3:
                z = compress::bzip2::compress(sv(data));
                break;
            default:
                c.insert(c.end(), data.begin(), data.end());
                return c;
        }
        c.insert(c.end(), reinterpret_cast<const u8*>(z.data()), reinterpret_cast<const u8*>(z.data()) + z.size());
        return c;
    }

    void put_length(bytes_t& out, size_t n) {
        if (n < 192) {
            out.push_back(u8(n));
        } else if (n < 8384) {
            out.push_back(u8(((n - 192) >> 8) + 192));
            out.push_back(u8(n - 192));
        } else {
            out.push_back(255);
            for (int i = 3; i >= 0; --i) {
                out.push_back(u8(n >> (8 * i)));
            }
        }
    }

    // A packet in one of the forms of §4.2: 0 a definite length; 1 partial
    // lengths (parts of 512 bytes, the last one definite; §4.2.1.4); 2 a
    // legacy header of indeterminate length (§4.2.2: to the end of what
    // holds it, as GnuPG writes compressed packets)
    bytes_t packet_in(u8 tag, const bytes_t& body, int form) {
        bytes_t out;
        if (form == 2) {
            out.push_back(u8(0x80 | tag << 2 | 3));
            out.insert(out.end(), body.begin(), body.end());
            return out;
        }
        out.push_back(u8(0xc0 | tag));
        size_t at = 0;
        if (form == 1) {
            for (; body.size() - at > 512; at += 512) {
                out.push_back(224 + 9);   // a part of 2^9 bytes
                out.insert(out.end(), body.begin() + ptrdiff_t(at), body.begin() + ptrdiff_t(at + 512));
            }
        }
        put_length(out, body.size() - at);
        out.insert(out.end(), body.begin() + ptrdiff_t(at), body.end());
        return out;
    }

    bytes_t message_of(const bytes_t& packets, const pgp::secret_key& k) {
        auto m = det::encrypt_packets(packets.data(), packets.size(), certs_of(k.public_certificate()));
        EXPECT_TRUE(m);
        return m ? raw(*m) : bytes_t{};
    }

    expected<bytes_t, io::error> streamed(const bytes_t& msg, const vector<pgp::secret_key>& keys) {
        io::buffer in(sv(msg)), out;
        auto r = pgp::decrypt_stream(in, out, keys);
        if (!r) {
            return unexpected<io::error>(r.error());
        }
        auto d = out.data();
        return bytes_t(reinterpret_cast<const u8*>(d.data()), reinterpret_cast<const u8*>(d.data()) + d.size());
    }
}

// Every algorithm (§9.4) in every packet form, one and two layers deep:
// the stream gives the literal's data, as the whole-message read does
TEST(OpenPgpRfc, CompressedDataStreamedInEveryForm) {
    auto k = fresh_key();
    const auto keys = keys_of(k);
    const bytes_t data = mixed_data(300000, 7);
    for (u8 a : {u8(0), u8(1), u8(2), u8(3)}) {
        for (int form : {0, 1, 2}) {
            for (int depth : {1, 2}) {
                bytes_t inner = literal_of(data);
                for (int d = 0; d < depth; ++d) {
                    inner = packet_in(det::tag::compressed, compressed_body(a, inner), form);
                }
                const bytes_t msg = message_of(inner, k);
                auto whole = pgp::decrypt(sv(msg), keys);
                ASSERT_TRUE(whole) << int(a) << " " << form << " " << depth << ": " << whole.error().message().as_string_view();
                EXPECT_TRUE(raw(std::string(text(whole->data))) == data) << int(a) << " " << form << " " << depth;
                auto s = streamed(msg, keys);
                ASSERT_TRUE(s) << int(a) << " " << form << " " << depth << ": " << s.error().message().as_string_view();
                EXPECT_TRUE(*s == data) << int(a) << " " << form << " " << depth;
            }
        }
    }
    // a compressed packet without its algorithm, and of an algorithm not
    // defined (4): refused, whole and as a stream
    for (const bytes_t& body : {bytes_t{}, bytes_t{4, 1, 2, 3}}) {
        const bytes_t msg = message_of(pkt(det::tag::compressed, body), k);
        EXPECT_EQ(pgp::decrypt(sv(msg), keys).error().code(), crypto::errc::malformed);
        auto s = streamed(msg, keys);
        ASSERT_FALSE(s);
        EXPECT_EQ(s.error().code(), make_error_code(crypto::errc::malformed));
    }
    // ZLIB cut short (its Adler-32 missing) and changed (a byte of its
    // Adler-32): refused as a stream, after the data before it
    bytes_t z = compressed_body(2, literal_of(data));
    for (int change : {0, 1}) {
        bytes_t c = z;
        if (change) {
            c.back() ^= 1;
        } else {
            c.resize(c.size() - 4);
        }
        auto s = streamed(message_of(pkt(det::tag::compressed, c), k), keys);
        ASSERT_FALSE(s) << change;
        EXPECT_EQ(s.error().code(), make_error_code(crypto::errc::malformed)) << change;
    }
}

// Seven layers of compressed packets are read, an eighth is refused (packets
// nested at most 8 deep, the plaintext the first), whole and as a stream
TEST(OpenPgpRfc, CompressedLayersAtMostEightInAStream) {
    auto k = fresh_key();
    const auto keys = keys_of(k);
    const bytes_t data = {'d', 'e', 'e', 'p'};
    for (int layers : {7, 8}) {
        bytes_t inner = literal_of(data);
        for (int d = 0; d < layers; ++d) {
            inner = pkt(det::tag::compressed, compressed_body(d % 2 ? 0 : 2, inner));
        }
        const bytes_t msg = message_of(inner, k);
        auto whole = pgp::decrypt(sv(msg), keys);
        auto s = streamed(msg, keys);
        if (layers == 7) {
            ASSERT_TRUE(whole) << whole.error().message().as_string_view();
            ASSERT_TRUE(s) << s.error().message().as_string_view();
            EXPECT_TRUE(*s == data);
        } else {
            ASSERT_FALSE(whole);
            ASSERT_FALSE(s);
            EXPECT_EQ(s.error().code(), make_error_code(crypto::errc::malformed));
        }
    }
}

// A stream decompresses at most 64 times the plaintext received and 16
// MiB (a zip bomb): 40 MiB of zeros in 40 KB of ZLIB refused, with less
// than that written; 15 MiB read
TEST(OpenPgpRfc, CompressedStreamWithinTheBudget) {
    auto k = fresh_key();
    const auto keys = keys_of(k);
    for (size_t mib : {size_t(15), size_t(40)}) {
        const bytes_t msg = message_of(pkt(det::tag::compressed, compressed_body(2, literal_of(bytes_t(mib << 20, 0)))), k);
        const size_t budget = 64 * msg.size() + (size_t(16) << 20);
        io::buffer in(sv(msg)), out;
        auto r = pgp::decrypt_stream(in, out, keys);
        if (mib == 15) {
            ASSERT_TRUE(r) << r.error().message().as_string_view();
            EXPECT_EQ(out.data().size(), size_t(15) << 20);
        } else {
            ASSERT_GT(mib << 20, budget);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), make_error_code(crypto::errc::malformed));
            EXPECT_LE(out.data().size(), budget);
        }
    }
}

// A text signature (§5.2.1.2) over a decrypted message's plaintext: the
// verifier hashes the text with every line ending CRLF, which it makes of
// the plaintext. Lines of 16 bytes put a bare LF every 16 (more than the
// n / 32 the old buffer reserved): that buffer grew, freeing a block that
// held the plaintext, and was let go unzeroed at the end. Now it is a
// secret_bytes counted first and written once, zeroed when it goes
// (openpgp.md: every block that held the plaintext on the way; package 1271)
TEST(OpenPgpRfc, TextSignatureOfAPlaintextLeftNowhere) {
    static constexpr char mark[] = "PLAINTEXT-LINE!";   // 15 bytes and a LF: a line
    std::string text;
    for (int i = 0; i < 400; ++i) {
        text.append(mark, sizeof mark - 1);
        text += '\n';
    }
    auto k = fresh_key();
    // the text signature of the cleartext form, taken out of its armor
    pgp::sign_options so;
    so.as = pgp::sign_options::form::cleartext;
    const auto clear = pgp::sign(sv(text), k, so);
    const std::string clear_text(reinterpret_cast<const char*>(clear.data()), clear.size());
    const size_t at = clear_text.find("-----BEGIN PGP SIGNATURE-----");
    ASSERT_NE(at, std::string::npos);
    auto sig = det::dearmor(reinterpret_cast<const u8*>(clear_text.data() + at), clear_text.size() - at);
    ASSERT_TRUE(sig) << sig.error().message().as_string_view();
    ASSERT_GT(sig->size(), 2u);
    ASSERT_EQ(sig->as_span()[0], byte(0xc0 | det::tag::signature));
    // the plaintext's packets: the literal (binary, as the cleartext's text
    // is hashed as text whatever the literal's format says) and the
    // signature. The signed text is the text without its last line ending,
    // which belongs to the armor's line after it (RFC 9580 section 7.1)
    const std::string signed_text = text.substr(0, text.size() - 1);
    bytes_t packets = literal_of(bytes_t(signed_text.begin(), signed_text.end()));
    const bytes_t s = raw(*sig);
    packets.insert(packets.end(), s.begin(), s.end());
    const bytes_t msg = message_of(packets, k);
    ASSERT_FALSE(msg.empty());
    const auto keys = keys_of(k);
    const auto certs = certs_of(k.public_certificate());
    crypto_test::begin_freed_watch(mark, sizeof mark - 1);
    {
        auto d = pgp::decrypt(sv(msg), keys, certs);
        ASSERT_TRUE(d) << d.error().message().as_string_view();
        ASSERT_EQ(d->signatures.size(), 1u);
        EXPECT_TRUE(d->signatures[0].valid) << d->signatures[0].reason.as_string_view();
        ASSERT_EQ(d->data.size(), signed_text.size());
    }
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u);
}

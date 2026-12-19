//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// MD5 (RFC 1321): the test suite of §A.5, a million 'a', the lengths about
// the padding's edge fed at once and a byte at a time, HMAC-MD5 of RFC 2202
// §2, and the hasher's place in the module (crypto_digest, hmac<md5>).
// OpenSSL on random data of every length, in pieces, and the shape of a
// hasher run through the typed suites of sha.cpp and mac.cpp (md5 is in
// digest_common.h's Digests).
#include <tests/crypto/digest_common.h>

using namespace crypto_test;

TEST(Crypto_Md5, Rfc1321TestSuite) {
    struct Case {
        const char* message;
        const char* digest;
    };
    const Case cases[] = {
        {"", "d41d8cd98f00b204e9800998ecf8427e"},
        {"a", "0cc175b9c0f1b6a831c399e269772661"},
        {"abc", "900150983cd24fb0d6963f7d28e17f72"},
        {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
        {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
        {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f"},
        {"12345678901234567890123456789012345678901234567890123456789012345678901234567890",
         "57edf4a22be3c955ac49da2e2107b67a"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(hex(crypto::md5::of(c.message)), c.digest) << c.message;
        crypto::md5 h;
        for (const char* p = c.message; *p; ++p) {
            h.update(std::string_view(p, 1));
        }
        EXPECT_EQ(hex(h.value()), c.digest) << c.message;
    }
    EXPECT_EQ(hex(crypto::md5::of(view(repeat('a', 1000000)))), "7707d6ae4e027c70eea2a935c2296f21");
}

// 55, 56, 63, 64, 119, 120 bytes: the length field fits the last block, or
// does not and takes one more
TEST(Crypto_Md5, PaddingEdges) {
    for (size_t n : {55u, 56u, 57u, 63u, 64u, 65u, 119u, 120u, 127u, 128u}) {
        bytes_t data = repeat('x', n);
        std::string expected = hex(ossl_digest<crypto::md5>(data.data(), n));
        EXPECT_EQ(hex(crypto::md5::of(view(data))), expected) << n;
        crypto::md5 h;
        feed(h, data, 1);
        EXPECT_EQ(hex(h.value()), expected) << n;
    }
}

// RFC 2202 §2: HMAC-MD5, the seven cases (case 5's tag cut to 96 bits)
TEST(Crypto_Md5, HmacRfc2202) {
    struct Case {
        bytes_t key, data;
        const char* tag;
    };
    const Case cases[] = {
        {repeat(0x0b, 16), text("Hi There"), "9294727a3638bb1c13f48ef8158bfc9d"},
        {text("Jefe"), text("what do ya want for nothing?"), "750c783e6ab0b503eaa86e310a5db738"},
        {repeat(0xaa, 16), repeat(0xdd, 50), "56be34521d144c88dbb8c733f0e8b3f6"},
        {unhex("0102030405060708090a0b0c0d0e0f10111213141516171819"), repeat(0xcd, 50), "697eaf0aca3a3aea3a75164746ffaa79"},
        {repeat(0x0c, 16), text("Test With Truncation"), "56461ef2342edc00f9bab995690efd4c"},
        {repeat(0xaa, 80), text("Test Using Larger Than Block-Size Key - Hash Key First"), "6b1ab7fe4bd7bf8f0b62e6ce61b9d0cd"},
        {repeat(0xaa, 80), text("Test Using Larger Than Block-Size Key and Larger Than One Block-Size Data"),
         "6f630fad67cda0ee1fb1f562db3aa53e"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(hex(crypto::hmac<crypto::md5>::of(view(c.data), view(c.key))), c.tag);
    }
}

TEST(Crypto_Md5, TheModulesDigest) {
    static_assert(crypto::detail::digest_type<crypto::md5>);
    static_assert(crypto::md5::digest_size == 16 && crypto::md5::block_size == 64);
    static_assert(noexcept(crypto::md5()) && noexcept(crypto::md5().value()) && noexcept(crypto::md5::of("")));
    // a moved-from hasher is a copy: it goes on as it was
    crypto::md5 a;
    a.update("abc");
    crypto::md5 b = std::move(a);
    EXPECT_EQ(hex(a.value()), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(hex(b.value()), "900150983cd24fb0d6963f7d28e17f72");
    // an update of nothing (a null slice) changes nothing
    b.update(sgcl::slice<const byte>());
    EXPECT_EQ(hex(b.value()), "900150983cd24fb0d6963f7d28e17f72");
}

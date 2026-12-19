//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Argon2 (RFC 9106): the RFC's three vectors (§5), OpenSSL's ARGON2D, ARGON2I
// and ARGON2ID KDFs on random parameters (the lanes on the scheduler's
// workers and on the calling thread, outputs through both forms of H'), the
// reference implementation's PHC strings, and the edges: every option at
// its limit and one past it, a wrong password, a secret, and strings that
// are not Argon2's or ask too much.
#include <sgcl/encoding/base64.h>
#include <tests/common/text_bytes.h>
#include <tests/crypto/digest_common.h>

#include <sgcl/crypto/argon2.h>

#include <gtest/gtest.h>

#include <ctime>
#include <stdexcept>
#include <type_traits>
#include <utility>

using namespace crypto_test;

namespace {
    const char* argon2_ossl_name(crypto::argon2::variant v) {
        switch (v) {
            case crypto::argon2::variant::d: return "ARGON2D";
            case crypto::argon2::variant::i: return "ARGON2I";
            case crypto::argon2::variant::id: return "ARGON2ID";
        }
        return "";
    }

    bytes_t ossl_argon2(crypto::argon2::variant v, const bytes_t& password, const bytes_t& salt, const bytes_t& secret,
                        const bytes_t& ad, uint32_t m, uint32_t t, uint32_t p, size_t n) {
        EVP_KDF* kdf = EVP_KDF_fetch(nullptr, argon2_ossl_name(v), nullptr);
        EVP_KDF_CTX* c = EVP_KDF_CTX_new(kdf);
        uint32_t threads = 1, version = 0x13;
        OSSL_PARAM params[10];
        int i = 0;
        params[i++] = OSSL_PARAM_construct_octet_string("pass", nonnull(password), password.size());
        params[i++] = OSSL_PARAM_construct_octet_string("salt", nonnull(salt), salt.size());
        if (!secret.empty()) {
            params[i++] = OSSL_PARAM_construct_octet_string("secret", nonnull(secret), secret.size());
        }
        if (!ad.empty()) {
            params[i++] = OSSL_PARAM_construct_octet_string("ad", nonnull(ad), ad.size());
        }
        params[i++] = OSSL_PARAM_construct_uint32("iter", &t);
        params[i++] = OSSL_PARAM_construct_uint32("threads", &threads);
        params[i++] = OSSL_PARAM_construct_uint32("lanes", &p);
        params[i++] = OSSL_PARAM_construct_uint32("memcost", &m);
        params[i++] = OSSL_PARAM_construct_uint32("version", &version);
        params[i] = OSSL_PARAM_construct_end();
        bytes_t out(n);
        int ok = EVP_KDF_derive(c, out.data(), n, params);
        EVP_KDF_CTX_free(c);
        EVP_KDF_free(kdf);
        if (ok != 1) {
            throw std::runtime_error("EVP_KDF_derive ARGON2");
        }
        return out;
    }

    sgcl::string phc_of(const std::string& s) {
        return sgcl::string(s.data(), s.size());
    }

    crypto::errc code_of(const sgcl::expected<void, crypto::error>& r) {
        return r ? crypto::errc(0) : r.error().code();
    }

    // The bytes as the options' secret, which holds its own
    crypto::secret_bytes owned(const bytes_t& b) {
        crypto::secret_bytes s(b.size());
        sgcl::span<byte> to = s.as_span();
        for (size_t i = 0; i < b.size(); ++i) {
            to[i] = byte(b[i]);
        }
        return s;
    }
}

TEST(Crypto_Argon2, Rfc9106Vectors) {
    bytes_t password(32, 1), salt(16, 2), secret(8, 3), ad(12, 4);
    const std::pair<crypto::argon2::variant, const char*> vectors[] = {
        {crypto::argon2::variant::d, "512b391b6f1162975371d30919734294f868e3be3984f3c1a13a4db9fabe4acb"},
        {crypto::argon2::variant::i, "c814d9d1dc7f37aa13f0d77f2494bda1c8de6b016dd388d29952a4c4672b6ce8"},
        {crypto::argon2::variant::id, "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659"},
    };
    for (auto& [variant, expected] : vectors) {
        crypto::argon2::options o{.variant = variant, .iterations = 3, .memory = 32, .parallelism = 4,
                                 .secret = owned(secret), .associated_data = kept_bytes(view(ad))};
        EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, o)), expected);
        bytes_t out(32);
        crypto::argon2::derive_to(out_view(out), view(password), view(salt), o);
        EXPECT_EQ(hex(out), expected);
    }
}

TEST(Crypto_Argon2, AgainstOpenSsl) {
    random_source r(9106);
    const crypto::argon2::variant variants[] = {crypto::argon2::variant::d, crypto::argon2::variant::i,
                                               crypto::argon2::variant::id};
    for (int k = 0; k < 24; ++k) {
        crypto::argon2::variant v = variants[k % 3];
        uint32_t p = 1 + uint32_t(r.below(5));
        uint32_t m = 8 * p + uint32_t(r.below(300));
        uint32_t t = 1 + uint32_t(r.below(3));
        // tags through H' of one hash, several, and a last piece of 1..64 bytes
        const size_t sizes[] = {4, 16, 32, 64, 65, 96, 127, 200, 1024};
        size_t n = sizes[k % 9];
        bytes_t password = r.bytes(r.below(40)), salt = r.bytes(8 + r.below(30));
        bytes_t secret = k % 4 == 0 ? r.bytes(1 + r.below(20)) : bytes_t();
        bytes_t ad = k % 5 == 0 ? r.bytes(1 + r.below(20)) : bytes_t();
        crypto::argon2::options o{.variant = v, .iterations = t, .memory = m, .parallelism = p,
                                 .secret = owned(secret), .associated_data = kept_bytes(view(ad))};
        EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), n, o)), hex(ossl_argon2(v, password, salt, secret, ad, m, t, p, n)))
            << k << " m=" << m << " t=" << t << " p=" << p << " n=" << n;
    }
}

TEST(Crypto_Argon2, LanesOnTheWorkers) {
    // segments of 64 blocks and more: the lanes run through parallel_for
    bytes_t password = text("correct horse battery staple"), salt = text("0123456789abcdef");
    for (uint32_t p : {2u, 4u, 7u}) {
        uint32_t m = 4 * 64 * p + 100;
        for (auto v : {crypto::argon2::variant::i, crypto::argon2::variant::id}) {
            EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, {.variant = v, .iterations = 2, .memory = m, .parallelism = p})),
                      hex(ossl_argon2(v, password, salt, {}, {}, m, 2, p, 32)))
                << p;
        }
    }
}

TEST(Crypto_Argon2, LimitsOfTheOptions) {
    bytes_t salt8(8, 1), salt7(7, 1);
    EXPECT_NO_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 4, {.iterations = 1, .memory = 8, .parallelism = 1}));
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt7), 32, {.iterations = 1, .memory = 8, .parallelism = 1}), std::invalid_argument);
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 3, {.iterations = 1, .memory = 8, .parallelism = 1}), std::invalid_argument);
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 0, .memory = 8, .parallelism = 1}), std::invalid_argument);
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 1, .memory = 8, .parallelism = 0}), std::invalid_argument);
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 1, .memory = 15, .parallelism = 2}), std::invalid_argument);
    EXPECT_THROW(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 1, .memory = 1u << 30, .parallelism = 1u << 24}), std::invalid_argument);
    bytes_t out3(3);
    EXPECT_THROW(crypto::argon2::derive_to(out_view(out3), text_bytes("pw"), view(salt8), {.iterations = 1, .memory = 8, .parallelism = 1}), std::invalid_argument);
    // 8 KiB a lane at the least, a memory not a multiple of 4p rounded down
    EXPECT_EQ(hex(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 1, .memory = 16, .parallelism = 2})),
              hex(ossl_argon2(crypto::argon2::variant::id, text("pw"), salt8, {}, {}, 16, 1, 2, 32)));
    EXPECT_EQ(hex(crypto::argon2::derive(crypto::secret_text("pw").as_span(), view(salt8), 32, {.iterations = 1, .memory = 37, .parallelism = 3})),
              hex(ossl_argon2(crypto::argon2::variant::id, text("pw"), salt8, {}, {}, 37, 1, 3, 32)));
    // an empty password
    EXPECT_EQ(hex(crypto::argon2::derive(crypto::secret_text("").as_span(), view(salt8), 32, {.iterations = 1, .memory = 8, .parallelism = 1})),
              hex(ossl_argon2(crypto::argon2::variant::id, {}, salt8, {}, {}, 8, 1, 1, 32)));
    // the output over the password: hashed whole before a byte is written
    bytes_t buf = text("password and more");
    bytes_t expected = ossl_argon2(crypto::argon2::variant::id, buf, salt8, {}, {}, 8, 1, 1, buf.size());
    crypto::argon2::derive_to(out_view(buf), view(buf), view(salt8), {.iterations = 1, .memory = 8, .parallelism = 1});
    EXPECT_EQ(hex(buf), hex(expected));
}

// options: the costs stand as t, m, p (argon2_hash's and Go's IDKey's
// order); by name and in braces without names each lands where it says
TEST(Crypto_Argon2, OptionsOrder) {
    crypto::argon2::options named{.variant = crypto::argon2::variant::i, .iterations = 2, .memory = 64, .parallelism = 1};
    EXPECT_EQ(named.iterations, 2u);
    EXPECT_EQ(named.memory, 64u);
    EXPECT_EQ(named.parallelism, 1u);
    crypto::argon2::options braced{crypto::argon2::variant::i, 2, 64, 1};
    EXPECT_EQ(braced.variant, crypto::argon2::variant::i);
    EXPECT_EQ(braced.iterations, 2u);
    EXPECT_EQ(braced.memory, 64u);
    EXPECT_EQ(braced.parallelism, 1u);
    crypto::argon2::options defaults;
    EXPECT_EQ(defaults.variant, crypto::argon2::variant::id);
    EXPECT_EQ(defaults.iterations, 3u);
    EXPECT_EQ(defaults.memory, 65536u);
    EXPECT_EQ(defaults.parallelism, 4u);
    // the same hash, against OpenSSL with t and m given apart
    bytes_t password = text("password"), salt = text("somesalt");
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, braced)),
              hex(ossl_argon2(crypto::argon2::variant::i, password, salt, {}, {}, 64, 2, 1, 32)));
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, named)),
              hex(crypto::argon2::derive(view(password), view(salt), 32, braced)));
    // the PHC string writes them as m, t, p
    sgcl::string phc = crypto::argon2::generate(crypto::secret_text("pw").as_span(), {.iterations = 1, .memory = 8, .parallelism = 1});
    EXPECT_EQ(std::string(phc.as_string_view().substr(0, 24)), "$argon2id$v=19$m=8,t=1,p");
}

TEST(Crypto_Argon2, PhcGenerateAndVerify) {
    crypto::argon2::options o{.iterations = 2, .memory = 1024, .parallelism = 2};
    sgcl::string phc = crypto::argon2::generate(crypto::secret_text("correct horse battery staple").as_span(), o);
    std::string s(phc.data(), phc.size());
    EXPECT_EQ(s.substr(0, 30), "$argon2id$v=19$m=1024,t=2,p=2$");
    EXPECT_EQ(s.size(), 30u + 22 + 1 + 43);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("correct horse battery staple"), phc));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("correct horse battery stapl"), phc)), crypto::errc::authentication);
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes(""), phc)), crypto::errc::authentication);
    // two strings of one password differ by their salt
    EXPECT_NE(std::string(crypto::argon2::generate(crypto::secret_text("x").as_span(), o).data(), 40), std::string(crypto::argon2::generate(crypto::secret_text("x").as_span(), o).data(), 40));
    // a secret: needed again at verify
    bytes_t pepper(32, 7);
    crypto::argon2::options peppered{.iterations = 2, .memory = 1024, .parallelism = 2};
    peppered.secret = owned(pepper);
    sgcl::string with = crypto::argon2::generate(crypto::secret_text("pw").as_span(), peppered);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), with, view(pepper)));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), with)), crypto::errc::authentication);
    // associated data has no place in the string
    bytes_t ad(4, 1);
    crypto::argon2::options with_ad{.iterations = 2, .memory = 1024, .parallelism = 2};
    with_ad.associated_data = kept_bytes(view(ad));
    EXPECT_THROW(crypto::argon2::generate(crypto::secret_text("pw").as_span(), with_ad), std::invalid_argument);
    // the other variants
    for (auto v : {crypto::argon2::variant::i, crypto::argon2::variant::d}) {
        crypto::argon2::options ov{.variant = v, .iterations = 2, .memory = 1024, .parallelism = 2};
        sgcl::string h = crypto::argon2::generate(crypto::secret_text("pw").as_span(), ov);
        EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), h));
        EXPECT_EQ(std::string(h.data(), 8), v == crypto::argon2::variant::i ? "$argon2i" : "$argon2d");
    }
}

// options::secret is held by the options: a pepper assigned from a
// temporary (a view of it would have been left on bytes zeroed at the end
// of the statement) and a named one moved in hash as the bytes given
// apart; the options move, never copy, and serve any number of calls
TEST(Crypto_Argon2, OptionsOwnTheSecret) {
    static_assert(!std::is_copy_constructible_v<crypto::argon2::options>);
    static_assert(!std::is_copy_assignable_v<crypto::argon2::options>);
    static_assert(std::is_nothrow_move_constructible_v<crypto::argon2::options>);
    static_assert(std::is_aggregate_v<crypto::argon2::options>);
    bytes_t password = text("password"), salt = text("somesalt"), pepper(32, 7);
    const std::string want = hex(ossl_argon2(crypto::argon2::variant::id, password, salt, pepper, {}, 64, 1, 1, 32));
    // assigned from a temporary into a named options, used after the statement
    crypto::argon2::options o{.iterations = 1, .memory = 64, .parallelism = 1};
    o.secret = owned(pepper);
    EXPECT_EQ(o.secret.size(), 32u);
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, o)), want);
    // used twice: read through a const reference, nothing taken
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, o)), want);
    EXPECT_EQ(o.secret.size(), 32u);
    // in the braces from a temporary
    crypto::argon2::options braced{.iterations = 1, .memory = 64, .parallelism = 1, .secret = owned(pepper)};
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, braced)), want);
    // a named secret_bytes moved in: the source left empty
    crypto::secret_bytes named = owned(pepper);
    crypto::argon2::options moved{.iterations = 1, .memory = 64, .parallelism = 1, .secret = std::move(named)};
    EXPECT_TRUE(named.empty());
    bytes_t out(32);
    crypto::argon2::derive_to(out_view(out), view(password), view(salt), moved);
    EXPECT_EQ(hex(out), want);
    // the options moved whole: the secret goes with them
    crypto::argon2::options taken = std::move(moved);
    EXPECT_TRUE(moved.secret.empty());
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, taken)), want);
    // generate with the held pepper, verify with the bytes
    sgcl::string phc = crypto::argon2::generate(crypto::secret_text("pw").as_span(), taken);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), phc, view(pepper)));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc)), crypto::errc::authentication);
    // an empty secret is no secret
    crypto::argon2::options none{.iterations = 1, .memory = 64, .parallelism = 1, .secret = crypto::secret_bytes()};
    EXPECT_EQ(hex(crypto::argon2::derive(view(password), view(salt), 32, none)),
              hex(ossl_argon2(crypto::argon2::variant::id, password, salt, {}, {}, 64, 1, 1, 32)));
}

TEST(Crypto_Argon2, PhcStringsOfOthers) {
    // the reference implementation's (and Python's argon2-cffi's) strings
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("password"), "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc"));
    // made here from OpenSSL's tag: argon2i and argon2d, a salt and a hash of other lengths
    bytes_t salt = text("a longer salt of 28 bytes!!!");
    for (auto v : {crypto::argon2::variant::i, crypto::argon2::variant::d}) {
        bytes_t tag = ossl_argon2(v, text("secret pw"), salt, {}, {}, 256, 3, 2, 50);
        std::string s = std::string(v == crypto::argon2::variant::i ? "$argon2i" : "$argon2d") + "$v=19$m=256,t=3,p=2$";
        sgcl::string b1 = sgcl::encoding::base64::raw_standard.encode(view(salt));
        sgcl::string b2 = sgcl::encoding::base64::raw_standard.encode(view(tag));
        s += std::string(b1.data(), b1.size()) + "$" + std::string(b2.data(), b2.size());
        EXPECT_TRUE(crypto::argon2::verify(text_bytes("secret pw"), phc_of(s))) << s;
        EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("secret pX"), phc_of(s))), crypto::errc::authentication);
    }
}

TEST(Crypto_Argon2, PhcStringsRefused) {
    const std::string good = "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    const std::pair<std::string, crypto::errc> cases[] = {
        {"", crypto::errc::malformed},
        {"$", crypto::errc::malformed},
        {"argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2x$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=16$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$v=019$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=065536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$t=2,m=65536,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1,keyid=x$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc$", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ=$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29t!XNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$c2FsdA$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},   // a salt of 4 bytes
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$AQID", crypto::errc::malformed},   // a hash of 3 bytes
        {"$argon2id$v=19$m=65536,t=0,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=0$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=7,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=4194305,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$v=19$m=65536,t=65537,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$v=19$m=65536,t=2,p=256$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$v=19$m=99999999999,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::malformed},
        {"$argon2id$v=19$m=65536,t=2,p=1$" + std::string(90, 'A') + "$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc", crypto::errc::unsupported},
        {"$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$" + std::string(90, 'A'), crypto::errc::unsupported},
    };
    for (auto& [s, code] : cases) {
        EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("password"), phc_of(s))), code) << s;
    }
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("password"), phc_of(good)));
}

// verify's limits (audit crypto-sym 8): a stored string from a user may ask
// 4 GiB and 2^16 passes; past the caller's limits it is errc::unsupported
// at once, nothing allocated. At each limit the string verifies, one past
// it is refused, and the default limits are the format's own caps
TEST(Crypto_Argon2, VerifyLimits) {
    // asks 4 GiB and 2^16 passes: refused under smaller limits before a block is filled
    const std::string greedy = "$argon2id$v=19$m=4194304,t=65536,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("password"), phc_of(greedy), {}, {.max_memory = 65536})), crypto::errc::unsupported);
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("password"), phc_of(greedy), {}, {.max_iterations = 3})), crypto::errc::unsupported);
    const std::string lanes = "$argon2id$v=19$m=65536,t=2,p=200$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("password"), phc_of(lanes), {}, {.max_parallelism = 4})), crypto::errc::unsupported);
    // the boundaries: a string of m=64, t=2, p=2
    const crypto::argon2::options o{.iterations = 2, .memory = 64, .parallelism = 2};
    sgcl::string phc = crypto::argon2::generate(crypto::secret_text("pw").as_span(), o);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), phc, {}, {.max_memory = 64, .max_iterations = 2, .max_parallelism = 2}));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc, {}, {.max_memory = 63})), crypto::errc::unsupported);
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc, {}, {.max_iterations = 1})), crypto::errc::unsupported);
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc, {}, {.max_parallelism = 1})), crypto::errc::unsupported);
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc, {}, {.max_memory = 0, .max_iterations = 0, .max_parallelism = 0})),
              crypto::errc::unsupported);
    // the limits are checked after the string is read: a malformed one stays malformed
    // ("$argon2id$" alone is not that: a string with no version is unsupported, PhcStringsRefused)
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc_of("$argon2id$v=19$m=65536"), {}, {.max_memory = 0})), crypto::errc::malformed);
    // the defaults (DESIGN 1000): 256 MiB and 10 passes, the module's caps
    // for a derivation from outside; the lanes the format's own
    const crypto::argon2::limits none;
    EXPECT_EQ(none.max_memory, 256u * 1024);
    EXPECT_EQ(none.max_iterations, 10u);
    EXPECT_EQ(none.max_parallelism, 255u);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), phc));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pX"), phc, {}, {.max_memory = 64})), crypto::errc::authentication);
}

// The default limits (DESIGN 1000): a stored string asking more than 256 MiB
// or 10 passes is refused before any memory is taken, unless the program
// raises the limit; the format's caps (4 GiB, 2^16 passes) were the
// defaults, a string of hours of work. 10 and 11 passes, 256 MiB and one
// KiB more; the refusal's work by the process's CPU time (256 MiB of
// Argon2 takes a few tenths of a second)
TEST(Crypto_Argon2, VerifyLimitsByDefault) {
    const crypto::argon2::options ten{.iterations = 10, .memory = 64, .parallelism = 1};
    const crypto::argon2::options eleven{.iterations = 11, .memory = 64, .parallelism = 1};
    const sgcl::string at = crypto::argon2::generate(text_bytes("pw"), ten);
    const sgcl::string past = crypto::argon2::generate(text_bytes("pw"), eleven);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), at));
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), past)), crypto::errc::unsupported);
    EXPECT_TRUE(crypto::argon2::verify(text_bytes("pw"), past, {}, {.max_iterations = 11}));
    auto cpu = [] {
        timespec t{};
        ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
    };
    // 256 MiB and 1 KiB more, one pass: refused at once; the hash is not the password's
    const std::string over = "$argon2id$v=19$m=262145,t=1,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    const double before = cpu();
    auto r = crypto::argon2::verify(text_bytes("password"), phc_of(over));
    const double spent = cpu() - before;
    EXPECT_EQ(code_of(r), crypto::errc::unsupported);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("max_memory"), std::string::npos) << r.error().message().as_string_view();
    EXPECT_LT(spent, 0.05) << "refused before the memory is taken";
    // at 256 MiB the string is tried (and does not verify)
    const std::string cap = "$argon2id$v=19$m=262144,t=1,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("password"), phc_of(cap))), crypto::errc::authentication);
}

// RFC 9106 §3.1: a password, a secret and associated data are at most
// 2^32 - 1 bytes; a longer one was hashed with its length cut to 32 bits
// (audit crypto-sym 9). derive refuses it with std::invalid_argument, and
// verify answers errc::authentication: no hash of the RFC was made of it.
// The slices only claim the length: the check comes before a byte is read
TEST(Crypto_Argon2, PasswordPastTwoToThe32) {
    if constexpr (sizeof(size_t) >= 8) {
        const std::byte one{0};
        const sgcl::span<const byte> huge(&one, size_t(1) << 32);
        bytes_t salt8(8, 1);
        const crypto::argon2::options o{.iterations = 1, .memory = 8, .parallelism = 1};
        EXPECT_THROW(crypto::argon2::derive(huge, view(salt8), 32, o), std::invalid_argument);
        bytes_t out(32);
        EXPECT_THROW(crypto::argon2::derive_to(out_view(out), huge, view(salt8), o), std::invalid_argument);
        EXPECT_THROW(crypto::argon2::generate(huge, o), std::invalid_argument);
        sgcl::string phc = crypto::argon2::generate(crypto::secret_text("pw").as_span(), o);
        EXPECT_EQ(code_of(crypto::argon2::verify(huge, phc)), crypto::errc::authentication);
        EXPECT_EQ(code_of(crypto::argon2::verify(text_bytes("pw"), phc, huge)), crypto::errc::authentication);
    }
}

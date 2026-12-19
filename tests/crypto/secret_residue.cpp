//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the module's secret paths leave on the stack below their caller
// (DESIGN 1484, the probe of DESIGN 1483: F1, F3, C1, C3). A hasher of the
// module is a plain value without a destructor, and value() finishes a
// copy of it on the caller's frame: a password, a shared secret, a seed or
// a private exponent absorbed stays in its block buffer, the digest in its
// chaining words; the curves' projective points tell of the scalar's
// digits; OpenPGP's EAX and CFB helpers kept a tag and a keystream block.
// Each test makes one call of one place below the test's frame
// (stack_search.h: the region cleared first, the call made with the
// caller's callee-saved registers zeroed) and reads the region back at
// every byte for an 8-byte run of what that place must not leave: the
// expected bytes come from the specification's own construction, computed
// in the test before the region is cleared (RFC 9580 §3.7.1.3, RFC 8018
// §5.1, EVP_BytesToKey, RFC 7292 B.2, RFC 7518 §4.6.2, SEC 1 §3.6.1,
// RFC 8032 §5.2.5 and §5.2.6, FIPS 202, the age spec's ssh-ed25519,
// OpenSSH's PROTOCOL.key for bcrypt_pbkdf).
//
// Searched only in an optimized build without a sanitizer
// (SGCL_TEST_STACK_WORDS): -O0 keeps every local in memory. On every
// processor and on both roads (tests_crypto, tests_crypto_portable).
//
// White-box (tests/CMakeLists.txt, sgcl_white_box_sources): Ed448's base
// multiplication and scalar reduction (src/crypto/curve448.cpp) and
// OpenPGP's rsa_key_of and cfb_decrypt, which the library does not export.
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/aes.h>
#include <sgcl/crypto/detail/ec_keys.h>
#include <sgcl/crypto/detail/sha512.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/sha512.h>
#include <src/crypto/detail/bcrypt_pbkdf.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/field448.h>
#include <src/crypto/detail/pbe.h>
#include <src/crypto/detail/secret_digest.h>
#include <src/crypto/jose_state.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/crypto/stack_search.h>

#include <gtest/gtest.h>

#include <bit>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace sgcl;

// Ed448's base multiplication and scalar reduction, the library's
// (src/crypto/curve448.cpp; tests/crypto/ecc_dudect.cpp declares the first
// the same way)
namespace sgcl::inline v1::crypto::detail::c448 {
    struct Point {
        f448::Fe x, y, z;
    };

    Point base_mul(const unsigned char* s) noexcept;
    void sc_reduce(unsigned char* out, const unsigned char* in, size_t n) noexcept;
}

#if defined(SGCL_TEST_STACK_WORDS)
namespace {
    namespace pgp = crypto::openpgp::detail;
    using u8 = unsigned char;
    using bytes_t = std::vector<u8>;

    bytes_t random_bytes(std::mt19937_64& rng, size_t n) {
        bytes_t b(n);
        for (auto& x : b) {
            x = u8(rng());
        }
        return b;
    }

    span<const byte> view(const void* p, size_t n) {
        return span<const byte>(static_cast<const byte*>(p), n);
    }

    span<const byte> view(const bytes_t& b) {
        return view(b.data(), b.size());
    }

    span<const byte> view(const std::string& s) {
        return view(s.data(), s.size());
    }

    std::set<uint64_t> runs_of(std::initializer_list<span<const byte>> secrets) {
        std::set<uint64_t> runs;
        for (auto s : secrets) {
            stack_search::add_runs(runs, s.data(), s.size());
        }
        return runs;
    }

    // SHA-512's message schedule of a message of n < 112 bytes (one block,
    // FIPS 180-4 §5.1.2 and §6.4.2): W0..W79 and W + K, those that depend on
    // the message (the words holding its bytes, every word from W16)
    std::set<uint64_t> sha512_schedule_words(const u8* m, size_t n) {
        u8 b[128] = {};
        std::memcpy(b, m, n);
        b[n] = 0x80;
        crypto::detail::store_be64(b + 120, uint64_t(n) * 8);
        uint64_t w[80];
        for (int t = 0; t < 16; ++t) {
            w[t] = crypto::detail::load_be64(b + 8 * t);
        }
        for (int t = 16; t < 80; ++t) {
            const uint64_t s0 = std::rotr(w[t - 15], 1) ^ std::rotr(w[t - 15], 8) ^ (w[t - 15] >> 7);
            const uint64_t s1 = std::rotr(w[t - 2], 19) ^ std::rotr(w[t - 2], 61) ^ (w[t - 2] >> 6);
            w[t] = s1 + w[t - 7] + s0 + w[t - 16];
        }
        std::set<uint64_t> words;
        for (int t = 0; t < 80; ++t) {
            if (t >= 16 || size_t(8 * t) < n) {
                words.insert(w[t]);
                words.insert(w[t] + crypto::detail::sha512_k[t]);
            }
        }
        return words;
    }

    template<class T>
    span<const byte> object_bytes(const T& t) {
        return view(&t, sizeof t);
    }

    // A DER length, short or long form
    void der_length(bytes_t& out, size_t n) {
        if (n < 128) {
            out.push_back(u8(n));
        } else if (n < 256) {
            out.insert(out.end(), {0x81, u8(n)});
        } else {
            out.insert(out.end(), {0x82, u8(n >> 8), u8(n)});
        }
    }

    void der(bytes_t& out, u8 tag, const bytes_t& content) {
        out.push_back(tag);
        der_length(out, content.size());
        out.insert(out.end(), content.begin(), content.end());
    }

    // The INTEGERs of a DER SEQUENCE (PKCS #1's RSAPrivateKey), their
    // leading zeros dropped
    std::vector<bytes_t> der_integers(span<const byte> d) {
        const auto* p = reinterpret_cast<const u8*>(d.data());
        size_t at = 0;
        auto length = [&]() {
            size_t n = p[at++];
            if (n & 0x80) {
                const size_t k = n & 0x7f;
                n = 0;
                for (size_t i = 0; i < k; ++i) {
                    n = n << 8 | p[at++];
                }
            }
            return n;
        };
        std::vector<bytes_t> out;
        ++at;   // SEQUENCE
        (void)length();
        while (at < d.size()) {
            ++at;   // INTEGER
            size_t n = length();
            size_t from = at;
            while (n > 1 && p[from] == 0) {
                ++from;
                --n;
            }
            out.emplace_back(p + from, p + from + n);
            at = from + n;
        }
        return out;
    }

    void mpi(bytes_t& out, const bytes_t& v) {
        const size_t bits = 8 * v.size() - size_t(__builtin_clz(unsigned(v[0])) - 24);
        out.push_back(u8(bits >> 8));
        out.push_back(u8(bits));
        out.insert(out.end(), v.begin(), v.end());
    }
}

// F1 a: an iterated and salted S2K (RFC 9580 §3.7.1.3), the path of a
// SKESK v4 message under a password and of a passphrase-protected secret
// key: the key is the digest of a hasher that held the password and the
// salt. Before: Hasher::finish's value() left the finishing copy and the
// digest, the key, below its caller
TEST(Crypto_SecretResidue, IteratedS2kLeavesNoKeyOrPassword) {
    const std::string password = "correct horse battery staple, iterated";
    std::mt19937_64 rng(1484);
    const bytes_t salt = random_bytes(rng, 8);
    // SHA-1, SHA2-256, SHA2-512, SHA3-256, SHA3-512 (RFC 9580 §9.5)
    for (u8 hash : {u8(2), u8(8), u8(10), u8(12), u8(14)}) {
        SCOPED_TRACE(int(hash));
        bytes_t spec = {3, hash};
        spec.insert(spec.end(), salt.begin(), salt.end());
        spec.push_back(0x10);   // 32 << 6 bytes: 2048
        pgp::Budget budget(0, crypto::openpgp::limits{});
        auto key = pgp::s2k_key(spec.data(), spec.size(), view(password), 32, crypto::openpgp::limits{}, budget, false);
        ASSERT_TRUE(key) << key.error().message().as_string_view();
        const auto runs = runs_of({key->as_span(), view(password)});
        const auto call = [&] {
            pgp::Budget b(0, crypto::openpgp::limits{});
            auto k = pgp::s2k_key(spec.data(), spec.size(), view(password), 32, crypto::openpgp::limits{}, b, false);
            __asm__ __volatile__("" : : "r"(&k) : "memory");
        };
        EXPECT_EQ(stack_search::runs_left_by(runs, call), 0u)
            << "the key's depth@offset: " << stack_search::where_left_by(runs, key->as_span().data(), 32, call);
    }
}

// F1 b: an OpenPGP RSA secret key's implicit-rejection key, SHA-256 over a
// label and d. Before: the hasher, its finishing copy and the key stayed,
// the buffer with d's last bytes
TEST(Crypto_SecretResidue, OpenPgpRsaKeyLeavesNoExponent) {
    auto rsa = crypto::rsa::private_key::generate(2048);
    const auto der = rsa.to_pkcs1_der();
    const auto ints = der_integers(der.as_span());
    ASSERT_EQ(ints.size(), 9u);   // version, n, e, d, p, q, dP, dQ, qInv
    const bytes_t &n = ints[1], &e = ints[2], &d = ints[3], &p1 = ints[4], &q1 = ints[5], &qinv = ints[8];
    // OpenPGP's p < q and u = p^-1 mod q: PKCS #1's q and p, its qInv
    bytes_t body = {4, 0, 0, 0, 1, 1};
    mpi(body, n);
    mpi(body, e);
    auto pub = pgp::public_key_of(body.data(), body.size());
    ASSERT_TRUE(pub) << pub.error().message().as_string_view();
    crypto::secret_bytes rejection;
    auto key = pgp::rsa_key_of(*pub, d.data(), d.size(), q1.data(), q1.size(), p1.data(), p1.size(), qinv.data(), qinv.size(), rejection);
    ASSERT_TRUE(key);
    ASSERT_EQ(rejection.size(), 32u);
    const bytes_t kr(reinterpret_cast<const u8*>(rejection.as_span().data()), reinterpret_cast<const u8*>(rejection.as_span().data()) + 32);
    const auto runs = runs_of({view(d.data() + d.size() - 48, 48), view(kr)});
    crypto::secret_bytes again;
    EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
        auto k = pgp::rsa_key_of(*pub, d.data(), d.size(), q1.data(), q1.size(), p1.data(), p1.size(), qinv.data(), qinv.size(), again);
        __asm__ __volatile__("" : : "r"(k.get()) : "memory");
    }), 0u);
    EXPECT_TRUE(std::memcmp(again.as_span().data(), kr.data(), 32) == 0);
}

// F1 c: PBES1 (RFC 8018 §5.1), T_1 = Hash(P || S): the password in the
// hasher's buffer. An EncryptedPrivateKeyInfo of each digest whose
// ciphertext does not decrypt: the derivation runs first
TEST(Crypto_SecretResidue, Pbes1LeavesNoPassword) {
    const std::string password = "a PBES1 password, 31 bytes long";
    std::mt19937_64 rng(5);
    for (u8 last : {u8(0x03), u8(0x0a)}) {   // pbeWithMD5AndDES-CBC, pbeWithSHA1AndDES-CBC
        SCOPED_TRACE(int(last));
        bytes_t params, alg, epki, seq;
        der(params, 0x04, random_bytes(rng, 8));
        der(params, 0x02, {0x01});
        der(alg, 0x06, {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x05, last});
        der(alg, 0x30, params);
        der(seq, 0x30, alg);
        der(seq, 0x04, random_bytes(rng, 16));
        der(epki, 0x30, seq);
        auto r = crypto::pkcs8::decrypt(view(epki), view(password));   // a ciphertext of random bytes: refused, or by chance read
        (void)r;
        const auto runs = runs_of({view(password)});
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            auto x = crypto::pkcs8::decrypt(view(epki), view(password));
            __asm__ __volatile__("" : : "r"(&x) : "memory");
        }), 0u);
    }
}

// F1 d: OpenSSL's traditional encrypted PEM, EVP_BytesToKey's
// D_1 = MD5(password || salt): the password in the hasher's buffer
TEST(Crypto_SecretResidue, TraditionalPemLeavesNoPassword) {
    const std::string password = "a traditional PEM's password";
    std::mt19937_64 rng(6);
    const bytes_t iv = random_bytes(rng, 16);
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string iv_hex;
    for (u8 b : iv) {
        iv_hex += hex[b >> 4];
        iv_hex += hex[b & 15];
    }
    const std::string pem = "-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC," + iv_hex +
                            "\n\nq83vEjRWeJCrze8SNFZ4kKvN7xI0VniQq83vEjRWeJA=\n-----END RSA PRIVATE KEY-----\n";
    crypto::md5 h;
    h.update(view(password));
    h.update(view(iv.data(), 8));
    const auto key = h.value();
    const auto runs = runs_of({view(password), view(key.data(), key.size())});
    EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
        auto k = crypto::rsa::private_key::from_pem(view(pem), view(password));
        __asm__ __volatile__("" : : "r"(&k) : "memory");
    }), 0u);
}

// C1 a and C3: Ed448's key from its seed, SHAKE256(seed, 114) (RFC 8032
// §5.2.5): the scalar and the prefix in the sponge's rate; the projective
// point of the scalar (the public key before its encoding)
TEST(Crypto_SecretResidue, Ed448KeyLeavesNoScalarOrPoint) {
    std::mt19937_64 rng(7);
    const bytes_t seed = random_bytes(rng, 57);
    auto h = crypto::shake256::of(view(seed), 114);
    u8 clamped[57], reduced[57];
    std::memcpy(clamped, h.as_span().data(), 57);
    clamped[0] &= 252;
    clamped[55] |= 128;
    clamped[56] = 0;
    crypto::detail::c448::sc_reduce(reduced, clamped, 57);
    const auto point = crypto::detail::c448::base_mul(reduced);
    const auto runs = runs_of({h.as_span(), object_bytes(point)});
    const auto derive = [&] {
        auto k = crypto::ed448::private_key::from_seed(view(seed));
        __asm__ __volatile__("" : : "r"(&k) : "memory");
    };
    bytes_t both(reinterpret_cast<const u8*>(h.as_span().data()), reinterpret_cast<const u8*>(h.as_span().data()) + 114);
    both.insert(both.end(), reinterpret_cast<const u8*>(&point), reinterpret_cast<const u8*>(&point) + sizeof point);
    EXPECT_EQ(stack_search::runs_left_by(runs, derive), 0u) << "depth@offset (the digest's 114 bytes, then the point): "
                                                           << stack_search::where_left_by(runs, both.data(), both.size(), derive);
}

// C1 g and C3: an Ed448 signature (RFC 8032 §5.2.6): r from
// SHAKE256(dom4 || prefix || M, 114), the first of hash_dom4's two calls,
// and the projective point r·B
TEST(Crypto_SecretResidue, Ed448SignLeavesNoNonce) {
    std::mt19937_64 rng(8);
    const bytes_t seed = random_bytes(rng, 57), message = random_bytes(rng, 40);
    auto key = crypto::ed448::private_key::from_seed(view(seed));
    ASSERT_TRUE(key);
    auto expanded = crypto::shake256::of(view(seed), 114);
    crypto::shake256 x;
    const u8 dom[10] = {'S', 'i', 'g', 'E', 'd', '4', '4', '8', 0, 0};
    x.update(view(dom, 10));
    x.update(view(expanded.as_span().data() + 57, 57));
    x.update(view(message));
    auto h = x.read(114);
    u8 r[57];
    crypto::detail::c448::sc_reduce(r, reinterpret_cast<const u8*>(h.as_span().data()), 114);
    const auto point = crypto::detail::c448::base_mul(r);
    const auto runs = runs_of({h.as_span(), view(r, 57), object_bytes(point)});
    EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
        auto s = key->sign(view(message));
        __asm__ __volatile__("" : : "r"(&s) : "memory");
    }), 0u);
}

// C1 b: JWE's Concat KDF (RFC 7518 §4.6.2) over Z of P-256 with no apu or
// apv: 59 bytes, Z whole in the hasher's buffer
TEST(Crypto_SecretResidue, ConcatKdfLeavesNoSharedSecret) {
    std::mt19937_64 rng(9);
    const bytes_t z = random_bytes(rng, 32);
    const auto runs = runs_of({view(z)});
    EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
        auto k = crypto::detail::concat_kdf(view(z), "A128GCM", {}, {}, 16);
        __asm__ __volatile__("" : : "r"(&k) : "memory");
    }), 0u);
}

// C1 c: CMS's ANSI X9.63 KDF (RFC 5753): Z, the counter and the
// SharedInfo in the hasher's buffer, for each hash
TEST(Crypto_SecretResidue, X963LeavesNoSharedSecret) {
    std::mt19937_64 rng(10);
    const bytes_t z = random_bytes(rng, 32), info = random_bytes(rng, 23);
    for (auto id : {crypto::hash_id::sha256, crypto::hash_id::sha384, crypto::hash_id::sha512}) {
        SCOPED_TRACE(int(id));
        const auto runs = runs_of({view(z)});
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            auto k = crypto::detail::cms::x963(id, view(z), view(info), 32);
            __asm__ __volatile__("" : : "r"(&k) : "memory");
        }), 0u);
    }
}

// C1 d: RFC 7292 B.2, A = H^c(D || I): every A_i (the key itself for
// c = 1) in the words of a hasher
TEST(Crypto_SecretResidue, Pkcs12KdfLeavesNoKey) {
    std::mt19937_64 rng(11);
    const std::string password = "a PKCS #12 password";
    const bytes_t salt = random_bytes(rng, 8);
    auto bmp = crypto::detail::pbe::bmp_password(view(password));
    for (auto id : {crypto::hash_id::sha1, crypto::hash_id::sha256}) {
        SCOPED_TRACE(int(id));
        auto a1 = crypto::detail::pbe::pkcs12_kdf(id, 3, bmp.as_span(), view(salt), 1, 20);
        auto a2 = crypto::detail::pbe::pkcs12_kdf(id, 3, bmp.as_span(), view(salt), 2, 20);
        const auto runs = runs_of({a1.as_span(), a2.as_span()});
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            auto k = crypto::detail::pbe::pkcs12_kdf(id, 3, bmp.as_span(), view(salt), 2, 20);
            __asm__ __volatile__("" : : "r"(&k) : "memory");
        }), 0u);
    }
}

// C1 e: an age identity of an SSH Ed25519 key, its X25519 scalar the
// first half of SHA-512(seed): the seed in the one-shot's buffer, the
// digest in its words
TEST(Crypto_SecretResidue, AgeSshIdentityLeavesNoSeed) {
    std::mt19937_64 rng(12);
    const bytes_t seed = random_bytes(rng, 32);
    const auto digest = crypto::sha512::of(view(seed));
    const auto runs = runs_of({view(seed), view(digest.data(), digest.size())});
    EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
        auto key = crypto::ed25519::private_key::from_seed(view(seed));
        crypto::age::identity id(std::move(*key));
        __asm__ __volatile__("" : : "r"(&id) : "memory");
    }), 0u);
}

// C1 f: the one-shot XOFs return their output as a secret, and their
// sponge's rate held its first block
TEST(Crypto_SecretResidue, XofOneShotsLeaveNoOutput) {
    std::mt19937_64 rng(13);
    const bytes_t data = random_bytes(rng, 40), custom = random_bytes(rng, 5);
    const auto check = [&](const char* name, crypto::secret_bytes want, const auto& f) {
        SCOPED_TRACE(name);
        const auto runs = runs_of({want.as_span()});
        const auto call = [&] {
            auto out = f();
            __asm__ __volatile__("" : : "r"(&out) : "memory");
        };
        EXPECT_EQ(stack_search::runs_left_by(runs, call), 0u)
            << "depth@offset: " << stack_search::where_left_by(runs, want.as_span().data(), want.as_span().size(), call);
    };
    check("shake128", crypto::shake128::of(view(data), 32), [&] { return crypto::shake128::of(view(data), 32); });
    check("shake256", crypto::shake256::of(view(data), 64), [&] { return crypto::shake256::of(view(data), 64); });
    check("cshake128", crypto::cshake128::of(view(data), 32, view(custom)), [&] { return crypto::cshake128::of(view(data), 32, view(custom)); });
    check("cshake256", crypto::cshake256::of(view(data), 64, view(custom)), [&] { return crypto::cshake256::of(view(data), 64, view(custom)); });
    check("turboshake128", crypto::turboshake128::of(view(data), 32), [&] { return crypto::turboshake128::of(view(data), 32); });
    check("turboshake256", crypto::turboshake256::of(view(data), 64), [&] { return crypto::turboshake256::of(view(data), 64); });
    check("kt128", crypto::kt128::of(view(data), 32, view(custom)), [&] { return crypto::kt128::of(view(data), 32, view(custom)); });
    check("kt256", crypto::kt256::of(view(data), 64, view(custom)), [&] { return crypto::kt256::of(view(data), 64, view(custom)); });
}

// F1 a, C1: a SHA-3 digest of a secret finished through secret_digest.h,
// in place (finish_secret) and from a hasher going on (digest_secret).
// Before: the clearing after it took hmac.h's test, which never clears
// for Keccak, and the permutation's frames kept lanes of the final state,
// the digest, on both roads. SHA-256 and SHA-512 beside them
TEST(Crypto_SecretResidue, FinishSecretLeavesNoDigest) {
    std::mt19937_64 rng(17);
    const bytes_t secret = random_bytes(rng, 40);
    const auto check = [&](const char* name, auto h0) {
        using H = decltype(h0);
        SCOPED_TRACE(name);
        H ref;
        ref.update(view(secret));
        const auto d = ref.value();
        const auto runs = runs_of({view(d.data(), d.size())});
        const auto finish = [&] {
            u8 out[H::digest_size];
            H h;
            h.update(view(secret));
            crypto::detail::finish_secret(h, out);
            __asm__ __volatile__("" : : "r"(out) : "memory");
            crypto::detail::secure_zero(out, sizeof out);
        };
        EXPECT_EQ(stack_search::runs_left_by(runs, finish), 0u)
            << "finish_secret, the digest's depth@offset: " << stack_search::where_left_by(runs, d.data(), d.size(), finish);
        const auto digest = [&] {
            u8 out[H::digest_size];
            H h;
            h.update(view(secret));
            crypto::detail::digest_secret(h, out);
            __asm__ __volatile__("" : : "r"(out), "r"(&h) : "memory");
            crypto::detail::secure_zero(out, sizeof out);
            crypto::detail::secure_zero_object(h);
        };
        EXPECT_EQ(stack_search::runs_left_by(runs, digest), 0u)
            << "digest_secret, the digest's depth@offset: " << stack_search::where_left_by(runs, d.data(), d.size(), digest);
    };
    check("sha3_224", crypto::sha3_224());
    check("sha3_256", crypto::sha3_256());
    check("sha3_384", crypto::sha3_384());
    check("sha3_512", crypto::sha3_512());
    check("sha256", crypto::sha256());
    check("sha512", crypto::sha512());
}

// bcrypt_pbkdf (OpenSSH's PROTOCOL.key): SHA-512 of the passphrase, then
// in each round after the first SHA-512 of the key block bcrypt hashed.
// Before: both finished with no clearing after them, and SHA-512's
// portable compression kept its message schedule below the call (FIPS
// 180-4 §6.4.2: the words W0..W79 of the last block and W + K, those that
// depend on the secret). Here 2 rounds and a 32-byte key: one block hashed
TEST(Crypto_SecretResidue, BcryptPbkdfLeavesNoSchedule) {
    std::mt19937_64 rng(18);
    const bytes_t pass = random_bytes(rng, 40), salt = random_bytes(rng, 16);
    const auto pass_digest = crypto::sha512::of(view(pass));
    crypto::sha512 hs;
    hs.update(view(salt));
    const u8 one[4] = {0, 0, 0, 1};
    hs.update(view(one, 4));
    const auto salt_digest = hs.value();
    u8 block[32];
    crypto::detail::bcrypt_hash(reinterpret_cast<const u8*>(pass_digest.data()), reinterpret_cast<const u8*>(salt_digest.data()), block);
    const auto call = [&] {
        u8 key[32];
        const bool ok = crypto::detail::bcrypt_pbkdf(pass.data(), pass.size(), salt.data(), salt.size(), 2, key, sizeof key);
        __asm__ __volatile__("" : : "r"(key), "r"(ok) : "memory");
        crypto::detail::secure_zero(key, sizeof key);
    };
    const auto pass_words = sha512_schedule_words(pass.data(), pass.size());
    const auto block_words = sha512_schedule_words(block, 32);
    EXPECT_EQ(stack_search::runs_left_by(pass_words, call), 0u) << "the passphrase's schedule";
    EXPECT_EQ(stack_search::runs_left_by(block_words, call), 0u) << "the block's schedule";
    // the search's control, on a road whose compression keeps its schedule
    // in memory: the passphrase's SHA-512 finished as bcrypt_pbkdf did,
    // with no clearing after it, leaves words of its schedule
    constexpr int fixed = crypto::detail::HashAccess::stack_cleared_fixed<crypto::sha512>();
    if (fixed == 1 || (fixed < 0 && crypto::detail::HashAccess::stack_cleared<crypto::sha512>())) {
        EXPECT_GT(stack_search::runs_left_by(pass_words, [&] {
            crypto::sha512 h;
            h.update(view(pass));
            u8 d[64];
            crypto::detail::HashAccess::finish(h, d);
            __asm__ __volatile__("" : : "r"(d) : "memory");
            crypto::detail::secure_zero_object(h);
            crypto::detail::secure_zero(d, sizeof d);
        }), 0u) << "the control";
    }
}

// C3: ECDSA's nonce point k·G (SEC 1 §4.1.3) and a key's d·G in their
// projective form. k is RFC 6979's with a fixed k' (§3.6), computed here
// as sign computes it
TEST(Crypto_SecretResidue, EcdsaLeavesNoProjectivePoint) {
    using C = crypto::detail::P256;
    using Ecdsa = crypto::detail::Ecdsa<C>;
    using E = crypto::detail::Curve<C>;
    using H = crypto::sha256;
    constexpr size_t size = C::size;
    std::mt19937_64 rng(14);
    bytes_t d_bytes = random_bytes(rng, size), digest = random_bytes(rng, 32), extra = random_bytes(rng, size);
    d_bytes[0] &= 0x7f;   // below n
    const auto d = crypto::detail::ec_from_be<C>(d_bytes.data());
    // the first candidate (step h of RFC 6979 §3.2), in range as a 255-bit value is
    const auto e = Ecdsa::reduce_n(Ecdsa::bits2int(digest.data(), digest.size()));
    u8 x_oct[size], h_oct[size], kb[size];
    crypto::detail::ec_to_be<C>(x_oct, d);
    crypto::detail::ec_to_be<C>(h_oct, e);
    {
        crypto::detail::HmacDrbg<H> drbg(x_oct, h_oct, size, extra.data(), extra.size());
        drbg.next(kb, size);
    }
    ASSERT_TRUE(Ecdsa::in_range(Ecdsa::bits2int(kb, size)));
    const auto nonce_point = E::base_mult(kb);
    const auto key_point = E::base_mult(d_bytes.data());
    {
        const auto runs = runs_of({object_bytes(nonce_point)});
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            u8 sig[2 * size];
            Ecdsa::sign<H>(sig, d, digest.data(), digest.size(), extra.data(), extra.size());
            __asm__ __volatile__("" : : "r"(sig) : "memory");
        }), 0u) << "sign";
    }
    {
        const auto runs = runs_of({object_bytes(key_point)});
        const auto set = [&] {
            crypto::detail::EcKeyCore<C> core;
            const bool ok = core.set(d_bytes.data());
            __asm__ __volatile__("" : : "r"(&core), "r"(ok) : "memory");
            crypto::detail::secure_zero_object(core);
        };
        EXPECT_EQ(stack_search::runs_left_by(runs, set), 0u)
            << "set, depth@offset: " << stack_search::where_left_by(runs, &key_point, sizeof key_point, set);
    }
}

// C3: the public half of an Ed25519 private key keeps -A for as long as it
// lives, copied freely: in the affine form from_bytes gives (Z = 1), never
// in the ladder's projective form, which tells of the scalar's digits
TEST(Crypto_SecretResidue, Ed25519PublicHalfIsAffine) {
    std::mt19937_64 rng(15);
    for (int i = 0; i < 8; ++i) {
        const bytes_t seed = random_bytes(rng, 32);
        auto key = crypto::ed25519::private_key::from_seed(view(seed));
        ASSERT_TRUE(key);
        const auto pub = key->public_key();
        auto decoded = crypto::ed25519::public_key::from_bytes(view(pub.bytes().data(), 32));
        ASSERT_TRUE(decoded);
        EXPECT_TRUE(std::memcmp(&pub, &*decoded, sizeof pub) == 0) << i;
    }
}

// F3: OpenPGP's EAX open of a forgery computes the valid tag of what was
// offered; CFB's last keystream block covers a session key's last bytes
TEST(Crypto_SecretResidue, OpenPgpEaxAndCfbLeaveNoTagOrKeystream) {
    std::mt19937_64 rng(16);
    const bytes_t key = random_bytes(rng, 16), nonce = random_bytes(rng, 16), ad = random_bytes(rng, 13), plain = random_bytes(rng, 37);
    bytes_t sealed(plain.size() + 16), out(plain.size());
    ASSERT_TRUE(pgp::aead_seal(7, pgp::aead::eax, key.data(), nonce.data(), ad.data(), ad.size(), plain.data(), plain.size(), sealed.data()));
    const bytes_t tag(sealed.end() - 16, sealed.end());
    bytes_t forged = sealed;
    forged.back() ^= 1;
    {
        const auto runs = runs_of({view(tag)});
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            const bool ok = pgp::aead_open(7, pgp::aead::eax, key.data(), nonce.data(), ad.data(), ad.size(), forged.data(), forged.size(), out.data());
            __asm__ __volatile__("" : : "r"(ok) : "memory");
        }), 0u) << "eax open";
    }
    // a SKESK v4's encrypted session key: 1 + 16 bytes, two blocks of CFB
    const bytes_t esk = random_bytes(rng, 17);
    crypto::aes a(view(key));
    array<byte, 16> reg{};
    const auto ks0 = a.encrypt_block(reg);
    std::memcpy(reg.data(), esk.data(), 16);
    const auto ks1 = a.encrypt_block(reg);
    {
        const auto runs = runs_of({view(ks0.data(), 16), view(ks1.data(), 16)});
        const u8 iv[16] = {};
        EXPECT_EQ(stack_search::runs_left_by(runs, [&] {
            pgp::cfb_decrypt(7, key.data(), iv, esk.data(), esk.size(), out.data());
        }), 0u) << "cfb";
    }
}
#else
TEST(Crypto_SecretResidue, SearchedOnlyInAnOptimizedBuild) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer";
}
#endif

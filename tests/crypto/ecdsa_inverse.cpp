//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ECDSA verification's inverse of s, variable time (ec_inverse_public.h):
// equal to the constant-time exponentiation (Mont::inverse, what signing
// keeps) on random values and at the ends of the range, modulo the three
// curves' orders and P-256's and P-384's primes; and signatures whose s is
// 1 or n - 1 (made by choosing the digest, e = k s - r d mod n, in
// tools/ecdsa_edge_oracle.py: an affine arithmetic of Python's integers,
// its output the table below), which verify, while s = 0, s = n, s + n and
// r + n refuse. Wycheproof's
// ECDSA files run through the same verification in ecc.cpp.
#include <tests/crypto/ecc_common.h>

#include <random>

using namespace ecc_test;

namespace {
    namespace d = sgcl::crypto::detail;

    template<class M>
    typename M::element below(std::mt19937_64& rng) {
        constexpr size_t N = M::N;
        typename M::element a;
        for (;;) {
            for (auto& w : a) {
                w = rng();
            }
            const int top = 63 - __builtin_clzll(M::k.m[N - 1]);
            a[N - 1] &= top == 63 ? ~uint64_t(0) : (uint64_t(1) << (top + 1)) - 1;
            if (d::limbs_less_mask(a, M::k.m) != 0) {
                return a;
            }
        }
    }

    template<class M>
    void against_fermat(int count) {
        constexpr size_t N = M::N;
        std::mt19937_64 rng(20261009);
        auto check = [](const typename M::element& a) {
            const auto vt = d::inverse_public_vartime<N>(a, M::k.m);
            const auto ct = M::from_mont(M::inverse(M::to_mont(a)));
            ASSERT_TRUE(vt == ct);
            // a a^-1 = 1
            typename M::element one{};
            one[0] = 1;
            typename M::element p;
            M::mul(p, M::to_mont(a), M::to_mont(vt));
            ASSERT_TRUE(M::from_mont(p) == one);
        };
        typename M::element a{};
        for (uint64_t small : {1, 2, 3, 4, 5, 7, 255, 256, 65537}) {
            a = {};
            a[0] = small;
            check(a);
        }
        for (uint64_t back : {1, 2, 3, 4, 1000}) {
            d::Limbs<N> b{};
            b[0] = back;
            d::limbs_sub(a, M::k.m, b);
            check(a);
        }
        a = {};
        a[N - 1] = uint64_t(1) << 1;   // a power of two near the top
        check(a);
        for (int i = 0; i < count; ++i) {
            a = below<M>(rng);
            if (d::limbs_zero_mask(a) != 0) {
                continue;
            }
            check(a);
        }
        // sparse values: long runs of zero bits, the skips of the variable-time steps
        for (int i = 0; i < count / 10; ++i) {
            a = {};
            a[rng() % N] = uint64_t(1) << (rng() % 63) | 1;
            if (d::limbs_less_mask(a, M::k.m) != 0) {
                check(a);
            }
        }
    }
}

TEST(Crypto_EcdsaInverse, EqualsTheConstantTimeInverse) {
    against_fermat<d::Curve<d::P256>::S>(20000);
    against_fermat<d::Curve<d::P256>::F>(20000);
    against_fermat<d::Curve<d::P384>::S>(10000);
    against_fermat<d::Curve<d::P384>::F>(10000);
    against_fermat<d::Curve<d::P521>::S>(5000);
}

TEST(Crypto_EcdsaInverse, ZeroGivesZero) {
    using S = d::Curve<d::P256>::S;
    EXPECT_TRUE(d::inverse_public_vartime<4>(S::element{}, S::k.m) == S::element{});
}

namespace {
    struct EdgeVector {
        const char* curve;
        int target;   // 1: s = 1; 2: s = n - 1
        const char* point;
        const char* digest;
        const char* sig;   // r || s
    };
    constexpr int s1 = 1, sn1 = 2;

    // python3 tools/ecdsa_edge_oracle.py
    const EdgeVector edge_vectors[] = {
        {"P256", s1, "04706c4cb9d9d20ce7f99a65b9086d4dfc27afb13c6a70920810c41d0eed662f7f859b3fc92194e4057cc13eeade282c3a80bb1df8c001acca8e524c1a1d1b930b",
         "fe063665028cb66c4f423fdd2bb46bfe1f8903784857cf1791d901be61e63519",
         "a659f23580178f56d3f8df479e29517b0a1be320dde545cb85e28fe9636bb8620000000000000000000000000000000000000000000000000000000000000001"},
        {"P256", sn1, "04706c4cb9d9d20ce7f99a65b9086d4dfc27afb13c6a70920810c41d0eed662f7f859b3fc92194e4057cc13eeade282c3a80bb1df8c001acca8e524c1a1d1b930b",
         "179b7ff87f1c6a7bc6f1f4785e1fac34ea28cf255e7b0d6670eb4dfbe67e4c39",
         "4bd3df973e0967e81ce1d1459e912d160cb77ff9ac611a07b98fad5da11db29dffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632550"},
        {"P384", s1, "04b8204ade943697b3858f5d8305cc5b03f0f2d63e97b1c9751926542be0eb2b24eaec640a700b117b3b76425de51d90cb6306b8243ea9d955725026e50a65b9a70e66570eb88a52bb2007c4a3898e0903da70409d71fe781e91d0d94fdedf85a4",
         "37b2981c211064ef7949cb4cd055d9ee136ccd6a2ea2a8f6b0c23c87f19eda80931efc2ab404c2b842e38b93d390ae6d",
         "0726323746802e70ef5bbcd61bacb1afade5220dcc3ee73e78c309b9af940b487664c49030a7bc53f8dca9f402ea6a44000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001"},
        {"P384", sn1, "04b8204ade943697b3858f5d8305cc5b03f0f2d63e97b1c9751926542be0eb2b24eaec640a700b117b3b76425de51d90cb6306b8243ea9d955725026e50a65b9a70e66570eb88a52bb2007c4a3898e0903da70409d71fe781e91d0d94fdedf85a4",
         "6f4b8359f959aa7aced92150ece61edaea47b471d8c517ce40ed412ad2fb7854db30a01ea05e56db4827231b09295d87",
         "50a92d6f25d3b11e3c54b70f77c12025360c7a124794e1af877330d1c78a6c538fbc4adc99da30b6821cc8e1bcc5c8dbffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52972"},
        {"P521", s1, "0400d982972c2bac310af9708251e10ddda105129707e59c5d81e52165ecff3912406aa64b19b32ab53dfc3454e9d8e3809f0915ab29b266c69a61969a8ec8a3c95bab01cd470eadda6d4cadd6c9331fc65fac78221ffe78bc2471db76a907f7b8a2dd17a3dfe98105755b26c29dcecd445161ac5533dd12568c4c3275d82600839e0f4fe5",
         "01d116e191f35f0c114ed81af594251fd0d4c1507fcc65872dffd2220c0504fad8f50daa628349f5a2c7d9070950f5ff918e88b2e6bcb9af35a3f98a1b12728d6e00",
         "01b983b6997cec5744f1877fafbeadc683db759bb813194ab78528b35a128ee27e82eba219a0a33c4bf9d09e0621c98f1d86708354995f0e2c03dfee55daa560fd49000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001"},
        {"P521", sn1, "0400d982972c2bac310af9708251e10ddda105129707e59c5d81e52165ecff3912406aa64b19b32ab53dfc3454e9d8e3809f0915ab29b266c69a61969a8ec8a3c95bab01cd470eadda6d4cadd6c9331fc65fac78221ffe78bc2471db76a907f7b8a2dd17a3dfe98105755b26c29dcecd445161ac5533dd12568c4c3275d82600839e0f4fe5",
         "ef9401713e9842791752d6e8187f999617f68eb73507a7350ca2d728f1d2e14f53c336f5958af90712fbaadc2d378e372137ae75b9baec2a147e8a829579cc850000",
         "00af8ab4e3b5b4b049d2f131682e9a881e606656811765be6fbc98d7dec3d2c2410393c1f23651b57063a7db828d17c1b4ab425c3c54f823d000ca6b1102474308f501fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffa51868783bf2f966b7fcc0148f709a5d03bb5c9b8899c47aebb6fb71e91386408"},
    };

    // big-endian a + b (b the curve's order), the same size
    bytes_t plus(const bytes_t& a, const bytes_t& b) {
        bytes_t r(a.size());
        unsigned carry = 0;
        for (size_t i = a.size(); i-- > 0;) {
            const unsigned v = unsigned(a[i]) + b[i] + carry;
            r[i] = (unsigned char)v;
            carry = v >> 8;
        }
        return r;
    }

    template<class T>
    void edge(const EdgeVector& v) {
        SCOPED_TRACE(std::string(v.curve) + (v.target == s1 ? " s = 1" : " s = n - 1"));
        auto key = T::public_key::from_bytes(view(unhex(v.point)));
        ASSERT_TRUE(key.has_value());
        const bytes_t digest = unhex(v.digest);
        const bytes_t sig = unhex(v.sig);
        EXPECT_TRUE(key->verify_digest_raw(view(digest), view(sig)));
        // the same in DER through to_der of the raw form
        const bytes_t r(sig.begin(), sig.begin() + long(T::size));
        const bytes_t s(sig.begin() + long(T::size), sig.end());
        bytes_t n(T::size);
        crypto::detail::ec_to_be<typename T::curve>(n.data(), crypto::detail::Curve<typename T::curve>::S::k.m);
        auto with = [&](const bytes_t& rr, const bytes_t& ss) {
            bytes_t x = rr;
            x.insert(x.end(), ss.begin(), ss.end());
            return key->verify_digest_raw(view(digest), view(x));
        };
        // another s fails; s + n (the same s modulo n), s = 0, s = n refused
        bytes_t s2 = s;
        s2.back() ^= 2;
        EXPECT_FALSE(with(r, s2));
        EXPECT_FALSE(with(r, plus(s, n)));
        EXPECT_FALSE(with(r, bytes_t(T::size, 0)));
        EXPECT_FALSE(with(r, n));
        EXPECT_FALSE(with(r, bytes_t(T::size, 0xff)));
        // r + n refused as well (x mod n = r is checked on r itself)
        EXPECT_FALSE(with(plus(r, n), s));
        // another digest fails
        bytes_t d2 = digest;
        d2[0] ^= 1;
        EXPECT_FALSE(key->verify_digest_raw(view(d2), view(sig)));
    }
}

TEST(Crypto_EcdsaInverse, SignaturesWithSOneAndNMinusOne) {
    int seen = 0;
    for (const auto& v : edge_vectors) {
        const std::string c = v.curve;
        if (c == "P256") {
            edge<P256>(v);
        } else if (c == "P384") {
            edge<P384>(v);
        } else {
            edge<P521>(v);
        }
        ++seen;
    }
    EXPECT_EQ(seen, 6);
}

TEST(Crypto_EcdsaInverse, SignedAndVerifiedOnRandomKeys) {
    // the verification's inverse against signing's own: signatures of
    // random keys over random digests verify, and fail with one bit changed
    std::mt19937_64 rng(7);
    for (int i = 0; i < 200; ++i) {
        bytes_t digest(32);
        for (auto& b : digest) {
            b = (unsigned char)rng();
        }
        auto k = crypto::p256::private_key::generate();
        auto sig = to_bytes(k.sign_digest_raw(view(digest)));
        ASSERT_TRUE(k.public_key().verify_digest_raw(view(digest), view(sig)));
        sig[rng() % sig.size()] ^= (unsigned char)(1u << (rng() % 8));
        EXPECT_FALSE(k.public_key().verify_digest_raw(view(digest), view(sig)));
        auto k3 = crypto::p384::private_key::generate();
        auto sig3 = to_bytes(k3.sign_digest_raw(view(digest)));
        EXPECT_TRUE(k3.public_key().verify_digest_raw(view(digest), view(sig3)));
        auto k5 = crypto::p521::private_key::generate();
        auto sig5 = to_bytes(k5.sign_digest_raw(view(digest)));
        EXPECT_TRUE(k5.public_key().verify_digest_raw(view(digest), view(sig5)));
    }
}

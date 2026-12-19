//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The watch of net_secret_watch.h held to what it says (package 1349, round
// 1; the review's W1 and W3): its search of the managed pages finds a secret
// by any piece of a form, so a form a line end cuts (a P-256 key's PKCS #8
// PEM, whose first line ends inside the scalar's base64) and a secret heard
// beside another (TLS 1.2's key with its IV, one secret to the probe) are
// found when they lie there, and nothing is found when nothing was put
// there. Each case both ways: a managed copy made by the road, and the same
// road without it.
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/p256.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

using namespace sgcl;
using namespace secret_watch;

// A P-256 key's PEM text in managed memory: its scalar's base64 crosses the
// first line end, so no whole form of it lies there; the watch finds a
// piece. The DER's bytes managed are found too; nothing managed, nothing
// found
TEST(NetSecretWatch_Tests, TheManagedSearchSeesAPemKey) {
    const auto key = crypto::p256::private_key::generate();
    const crypto::secret_text pem = key.to_pem();
    const crypto::secret_bytes der = key.to_pkcs8_der();
    const std::string_view text = pem.as_string_view();
    ASSERT_EQ(text.substr(0, 27), "-----BEGIN PRIVATE KEY-----");
    // the line end inside the scalar's base64: the DER puts the scalar at
    // bytes 36..67, base64 characters 48..90, and the body's first line ends
    // after 64
    ASSERT_EQ(text[28 + 64], '\n');
    auto watched = [&](int kind) {
        Known k;
        Scalar(key).add_to(k, "pem key");
        const Outcome o = run(k, false, [&] {
            if (kind == 1) {
                const string copy = string(text);   // a managed copy of the PEM text, as a defect would make
                EXPECT_FALSE(copy.empty());
            } else if (kind == 2) {
                const vector<byte> copy(der.as_span().begin(), der.as_span().end());
                EXPECT_FALSE(copy.empty());
            } else {
                const string other("no key here, a text of the same road");
                EXPECT_FALSE(other.empty());
            }
        });
        return o;
    };
    // the control first: a copy's bytes stay in its slot after its sweep,
    // where a later search would find them
    const Outcome none = watched(0);
    EXPECT_EQ(none.managed, 0u) << none.managed_found;
    const Outcome in_pem = watched(1);
    EXPECT_GT(in_pem.managed, 0u) << "the PEM text's pieces not seen";
    EXPECT_NE(in_pem.managed_found.find("base64"), std::string::npos) << in_pem.managed_found;
    const Outcome in_der = watched(2);
    EXPECT_GT(in_der.managed, 0u) << "the DER's bytes not seen";
}

// TLS 1.2's key and IV heard as one secret: the key alone in managed memory
// is found by a piece of twelve bytes; nothing put there, nothing found
TEST(NetSecretWatch_Tests, TheManagedSearchSeesAPartOfASecret) {
    unsigned char key_and_iv[28];
    for (size_t i = 0; i < sizeof key_and_iv; ++i) {
        key_and_iv[i] = static_cast<unsigned char>(0xA5 ^ (i * 37 + 11));
    }
    auto watched = [&](bool put) {
        Known k;
        k.add("key and iv", key_and_iv, sizeof key_and_iv);
        return run(k, false, [&] {
            if (put) {
                const vector<byte> key(reinterpret_cast<const byte*>(key_and_iv), reinterpret_cast<const byte*>(key_and_iv) + 16);
                EXPECT_EQ(key.size(), 16u);
            }
        });
    };
    const Outcome none = watched(false);   // the control first, as above
    EXPECT_EQ(none.managed, 0u) << none.managed_found;
    const Outcome put = watched(true);
    EXPECT_GT(put.managed, 0u) << "the key alone not seen";
    EXPECT_NE(put.managed_found.find("bytes"), std::string::npos) << put.managed_found;
    crypto::detail::secure_zero(key_and_iv, sizeof key_and_iv);
}

// A secret named with its bytes outside the managed search (package 1607:
// a form a received head holds, DESIGN 1406): its bytes in managed memory
// are not counted there, its hex is; in a freed block its bytes still are.
// Each way against a control with nothing put there
TEST(NetSecretWatch_Tests, TheFormsNamedOutsideAreLeftOutOfTheManagedSearchAlone) {
    unsigned char token[24];
    for (size_t i = 0; i < sizeof token; ++i) {
        token[i] = static_cast<unsigned char>(0x3C ^ (i * 53 + 7));
    }
    auto watched = [&](int kind) {
        Known k;
        k.add_outside("bearer token", token, sizeof token, FormBytes, "as a received Authorization holds it");
        return run(k, false, [&] {
            const auto* b = reinterpret_cast<const byte*>(token);
            if (kind == 1) {
                const vector<byte> copy(b, b + sizeof token);   // the bytes in managed memory: outside
                EXPECT_EQ(copy.size(), sizeof token);
            } else if (kind == 2) {
                static const char digits[] = "0123456789abcdef";
                std::string hex;   // plain memory, made at its size: no block a growth frees
                hex.reserve(2 * sizeof token);
                for (unsigned char c : token) {
                    hex.push_back(digits[c >> 4]);
                    hex.push_back(digits[c & 15]);
                }
                const string copy(hex);   // the hex in managed memory: searched
                EXPECT_EQ(copy.size(), 2 * sizeof token);
                crypto::detail::secure_zero(hex.data(), hex.size());
            } else if (kind == 3) {
                // the bytes in a freed block: searched (the block escapes,
                // so that the compiler keeps its new and its delete)
                auto* freed = static_cast<unsigned char*>(::operator new(sizeof token));
                std::memcpy(freed, token, sizeof token);
                asm volatile("" : : "r"(freed) : "memory");
                ::operator delete(freed);
            } else {
                const string other("a road that holds no form of the token");
                EXPECT_FALSE(other.empty());
            }
        });
    };
    const Outcome none = watched(0);   // the control first, as above
    EXPECT_EQ(none.managed, 0u) << none.managed_found;
    EXPECT_EQ(none.freed.with_secret, 0u);
    const Outcome bytes = watched(1);
    EXPECT_EQ(bytes.managed, 0u) << "a form named outside searched: " << bytes.managed_found;
    const Outcome hex = watched(2);
    EXPECT_GT(hex.managed, 0u) << "the hex, not named outside, not seen";
    EXPECT_NE(hex.managed_found.find("hex"), std::string::npos) << hex.managed_found;
    const Outcome freed = watched(3);
    EXPECT_GT(freed.freed.with_secret, 0u) << "the bytes in a freed block not seen";
    crypto::detail::secure_zero(token, sizeof token);
}

// A form that lay in managed memory before the road (another test's text of
// the same secret) is named as another test's leftover, not as the road's,
// and still counted: the verdict is the same (package 1618). The same form
// made by the road is named as before. Two secrets, one a case, so that the
// road's copy is no leftover of the other case; and a control
TEST(NetSecretWatch_Tests, AFormThereBeforeTheRoadIsNamedAsALeftover) {
    unsigned char left[24];
    unsigned char made[24];
    for (size_t i = 0; i < sizeof left; ++i) {
        left[i] = static_cast<unsigned char>(0x6B ^ (i * 29 + 5));
        made[i] = static_cast<unsigned char>(0xD2 ^ (i * 41 + 13));
    }
    // the hex of a secret in a managed string, built in plain memory at its
    // size first (no block a growth frees holds a piece of it)
    auto managed_hex = [](const unsigned char* s, size_t n) {
        static const char digits[] = "0123456789abcdef";
        std::string hex;
        hex.reserve(2 * n);
        for (size_t i = 0; i < n; ++i) {
            hex.push_back(digits[s[i] >> 4]);
            hex.push_back(digits[s[i] & 15]);
        }
        const string copy(hex);
        crypto::detail::secure_zero(hex.data(), hex.size());
        return copy;
    };
    auto watched = [&](const unsigned char* secret, bool in_road) {
        Known k;
        k.add("secret", secret, sizeof left);
        return run(k, false, [&] {
            if (in_road) {
                const string copy = managed_hex(secret, sizeof left);   // the road's own copy
                EXPECT_EQ(copy.size(), 2 * sizeof left);
            } else {
                const string other("a road that holds no form of the secret");
                EXPECT_FALSE(other.empty());
            }
        });
    };
    const Outcome none = watched(made, false);   // the control first, as above
    EXPECT_EQ(none.managed, 0u) << none.managed_found;
    const Outcome by_road = watched(made, true);
    EXPECT_GT(by_road.managed, 0u) << "the road's hex not seen";
    EXPECT_EQ(by_road.before, 0u) << by_road.managed_found;
    EXPECT_NE(by_road.managed_found.find("hex"), std::string::npos) << by_road.managed_found;
    EXPECT_EQ(by_road.managed_found.find("before the road"), std::string::npos) << by_road.managed_found;
    {
        const string earlier = managed_hex(left, sizeof left);   // there before the road and through it
        const Outcome leftover = watched(left, false);
        EXPECT_GT(leftover.managed, 0u) << "a leftover is counted all the same";
        EXPECT_EQ(leftover.before, leftover.managed) << leftover.managed_found;
        EXPECT_NE(leftover.managed_found.find("in managed memory before the road, another test's leftover: secret #0 hex"), std::string::npos)
            << leftover.managed_found;
        EXPECT_EQ(earlier.size(), 2 * sizeof left);
    }
    crypto::detail::secure_zero(left, sizeof left);
    crypto::detail::secure_zero(made, sizeof made);
}

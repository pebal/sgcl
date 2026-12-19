//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The exports of a private key's text in net (package 1340, rules_lint K4):
// acme::account_key::to_pem, dkim::signer::private_key_pem and
// ssh::private_key::to_openssh return a crypto::secret_text, the text in
// plain memory zeroed when the result goes. A file of its own: its
// static_asserts do not compile against the forms before the package, which
// the old-code check of net_close_secrets.cpp builds.
#include <sgcl/core/collector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/ssh/keys.h>
#include <tests/crypto/freed_watch.h>
#include <tests/expected_access.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <cstring>
#include <functional>
#include <type_traits>
#include <utility>

using namespace sgcl;

// The three exports of a private key's text return a secret_text (package
// 1340: they returned a secret_bytes, text in a byte form): the text lies in
// plain memory zeroed when the result goes, never in managed memory, and no
// block is freed with the key in it. Each export runs under the quarantine
// of entry 1271 (freed_watch.h), which keeps every block of operator new
// freed on any thread meanwhile and searches it for the seed in every form,
// its base64 at each alignment among them (a PEM body or OpenSSH's file
// holds the seed so), any 16 characters of it, so that a body broken into
// lines is found too
TEST(NetSecretExports_Tests, PemExportsLeaveNoKeyBehind) {
    static_assert(std::is_same_v<decltype(std::declval<const net::acme::account_key&>().to_pem()), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(std::declval<const net::dkim::signer&>().private_key_pem()), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(std::declval<const net::ssh::private_key&>().to_openssh()), crypto::secret_text>);
    const auto key = crypto::ed25519::private_key::generate();
    unsigned char seed[32];
    {
        const auto sd = key.seed();
        std::memcpy(seed, sd.bytes().data(), sizeof seed);
    }
    const auto acme = value_of(net::acme::account_key::from_key(key));
    const auto dkim = value_of(net::dkim::signer::from_key("example.com", "sel", key));
    const auto ssh = net::ssh::private_key::from_key(key, "me@host");
    struct Export {
        const char* what;
        std::function<crypto::secret_text()> f;
    };
    const Export exports[] = {
        {"acme::account_key::to_pem", [&] { return acme.to_pem(); }},
        {"dkim::signer::private_key_pem", [&] { return dkim.private_key_pem(); }},
        {"ssh::private_key::to_openssh", [&] { return ssh.to_openssh(); }},
    };
    for (const Export& e : exports) {
        collector::force_collect(true);
        crypto_test::begin_quarantine();
        {
            const crypto::secret_text text = e.f();
            EXPECT_FALSE(text.empty()) << e.what;   // no ASSERT: the quarantine ends below either way
            if (!text.empty()) {
                const auto b = text.as_span();
                managed_scan::bytes_t pattern(reinterpret_cast<const unsigned char*>(b.data()), reinterpret_cast<const unsigned char*>(b.data()) + b.size());
                EXPECT_EQ(managed_scan::occurrences(pattern), 0u) << e.what << ": the text in managed memory";
                crypto::detail::secure_zero(pattern.data(), pattern.size());
            }
        }
        const crypto_test::quarantine_secret secret{seed, sizeof seed};
        const crypto_test::quarantine_result q = crypto_test::end_quarantine(&secret, 1);
        EXPECT_EQ(q.with_secret, 0u) << e.what << ": a block freed with the key in it, as " << q.form;
        EXPECT_EQ(q.missed, 0u) << e.what << ": blocks freed past the quarantine's room, not searched";
    }
    crypto::detail::secure_zero(seed, sizeof seed);
}

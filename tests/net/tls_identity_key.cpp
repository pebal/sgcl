//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls::identity::from_key (DESIGN 647): a chain and a key the program holds,
// of each kind TLS signs with (Ed25519, Ed448, ECDSA on P-256, P-384 and
// P-521, RSA), served in a full handshake that a client verifies under the
// CA; the program's key left the program's; an empty chain, the key of
// another certificate and a key moved from refused as from_pem refuses
// them; a key of another kind not compiled. A key on a PKCS #11 token (the
// test token, tests/crypto/pkcs11_token: OpenSSL's cryptography behind the
// Cryptoki ABI) of each kind it makes, signing each handshake on the
// token: a server's in TLS 1.3 (CertificateVerify) and 1.2
// (ServerKeyExchange), a client's in both (CertificateVerify); the token's
// error ending the handshake with internal_error, and the next handshake
// served once the token is back (DESIGN 663). An RSA key whose signature
// does not verify under its own public key (its p no prime) refused, and a
// handshake's signing with it failed, never the program's end (DESIGN 1151).
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/ssh/keys.h>
#include <tests/common/pkcs11_token.h>
#include <tests/common/text_bytes.h>
#include <src/net/tls_state.h>
#include <src/net/tls/detail/handshake.h>

#include <stdexcept>
#include <string>
#include <thread>

using namespace sgcl;

namespace {
    // A CA, and leaves it issues for the public keys of the tests' keys
    struct Ca {
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        optional<crypto::x509::certificate> root;
        crypto::x509::certificate_pool pool;

        Ca() {
            crypto::x509::certificate_template t;
            t.common_name = "from_key test root";
            t.is_ca = true;
            root = value_of(crypto::x509::create_certificate(t, key));
            pool.add(*root);
        }

        crypto::x509::certificate leaf(const vector<byte>& spki) const {
            crypto::x509::certificate_template t;
            t.dns_names = {string("key.test")};
            return value_of(crypto::x509::create_certificate(t, spki.as_slice(), *root, key));
        }
    };

    async::task<> answer(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            (void)co_await c->async_write("ok\n");
            (void)co_await c->async_close();
        }
    }

    std::string line_of(const net::connection& c) {
        auto l = c.read_line();
        if (!l || !*l) {
            return "";
        }
        return std::string((*l)->data(), (*l)->size());
    }

    // The identity of the key served, and a client of the CA's names it
    template<class K>
    void serves(const Ca& ca, const K& key, const char* kind) {
        SCOPED_TRACE(kind);
        auto id = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(key.public_key().to_pkix_der())}, key);
        ASSERT_TRUE(id.has_value()) << id.error().message().as_string_view();
        EXPECT_EQ(id->certificates().size(), 1u);
        net::tls::config sc;
        sc.identities = {*id};
        auto l = net::tls::listen("127.0.0.1:0", sc);
        ASSERT_TRUE(l.has_value()) << l.error().message().as_string_view();
        auto serving = async::spawn(answer(*l));
        net::tls::config cc;
        cc.server_name = "key.test";
        cc.roots = ca.pool;
        auto c = net::tls::connect(string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), cc);
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        EXPECT_EQ(line_of(*c), "ok");
        (void)c->close();
        (void)l->close();
        serving.wait();
        // the program's key is still the program's
        auto again = key.sign(text_bytes("still the program's"));
        EXPECT_TRUE(key.public_key().verify(text_bytes("still the program's"), span<const byte>(again.data(), again.size())));
    }

    template<class K>
    constexpr bool tls_takes = requires(const crypto::x509::chain& c, const K& k) { net::tls::identity::from_key(c, k); };
}

TEST(TlsIdentityKey, EveryKindServesAHandshake) {
    Ca ca;
    serves(ca, crypto::ed25519::private_key::generate(), "Ed25519");
    serves(ca, crypto::ed448::private_key::generate(), "Ed448");
    serves(ca, crypto::p256::private_key::generate(), "P-256");
    serves(ca, crypto::p384::private_key::generate(), "P-384");
    serves(ca, crypto::p521::private_key::generate(), "P-521");
    serves(ca, crypto::rsa::private_key::generate(2048), "RSA");
}

TEST(TlsIdentityKey, WhatIsRefused) {
    static_assert(tls_takes<crypto::ed25519::private_key> && tls_takes<crypto::ed448::private_key> && tls_takes<crypto::p256::private_key>
                  && tls_takes<crypto::p384::private_key> && tls_takes<crypto::p521::private_key> && tls_takes<crypto::rsa::private_key>);
    static_assert(!tls_takes<crypto::x25519::private_key> && !tls_takes<crypto::p256::ecdh_key> && !tls_takes<crypto::mldsa65::private_key>
                  && !tls_takes<net::ssh::private_key> && !tls_takes<crypto::ed25519::public_key> && !tls_takes<int>);
    Ca ca;
    auto key = crypto::p256::private_key::generate();
    // an empty chain
    auto none = net::tls::identity::from_key(crypto::x509::chain(), key);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), crypto::errc::malformed);
    EXPECT_EQ(std::string(none.error().message().as_string_view()).find("no certificate in the chain") != std::string::npos, true) << none.error().message().as_string_view();
    // the leaf of another key, as from_pem refuses it
    auto other = crypto::p256::private_key::generate();
    auto leaf = ca.leaf(other.public_key().to_pkix_der());
    auto wrong = net::tls::identity::from_key(crypto::x509::chain{leaf}, key);
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error().code(), crypto::errc::malformed);
    auto pem = encoding::pem("CERTIFICATE", vector<byte>(leaf.raw().begin(), leaf.raw().end())).to_string();
    auto wrong_pem = net::tls::identity::from_pem(pem, key.to_pem().as_span());
    ASSERT_FALSE(wrong_pem.has_value());
    EXPECT_EQ(std::string(wrong.error().message().as_string_view()), std::string(wrong_pem.error().message().as_string_view()));
    // a key of another kind than the leaf's, and the right one beside it
    auto ed = crypto::ed25519::private_key::generate();
    EXPECT_FALSE(net::tls::identity::from_key(crypto::x509::chain{leaf}, ed).has_value());
    EXPECT_TRUE(net::tls::identity::from_key(crypto::x509::chain{leaf}, other).has_value());
    // a key moved from
    auto gone = std::move(other);
    EXPECT_THROW((void)net::tls::identity::from_key(crypto::x509::chain{leaf}, other), std::logic_error);
    EXPECT_TRUE(net::tls::identity::from_key(crypto::x509::chain{leaf}, gone).has_value());
}

namespace {
    // An RSAPrivateKey whose prime1 is no prime: the product of two primes
    // of 512 bits, prime2 a prime of 1024 (OpenSSL 3's `openssl prime
    // -generate`), d = e^-1 mod lcm(p - 1, q - 1) and dP, dQ, qInv from it.
    // Its numbers pass the reader's checks (n = p q, qInv q = 1 mod p, dP =
    // d mod (p - 1), e dP = 1 mod (p - 1), the same for q), and `openssl rsa
    // -check` refuses it ("p not prime"). A signature does not invert mod p
    // (x^(e dP) = x for 49 of its residues, 2^-1018 of them), so the
    // signer's own check of its result fails: crypto's std::runtime_error,
    // which tls's key_matches and a handshake's signing met inside noexcept
    // functions (DESIGN 1151). Made by a script of the package's scratchpad
    // (Python's integers and the primes above; the PEM is all the test needs)
    constexpr const char* CompositeRsaKey = R"(-----BEGIN RSA PRIVATE KEY-----
MIIEpQIBAAKCAQEAravfYvB4kIYCjPQx6jybwN9BGhtVizHAYK3Zdir5AGodSrMT
OmQAT4BJODSDdf4nwRsHHaNQwzIOybHxi1lONHqbplo27mrpp7/T3DBqvF6Zl9RX
meqgT8Z9VDZ3RxqHstNoMAur0d/UzN7h+6IULkcNzZrF/n+65YpPOczaebfVeGHm
8gkOHVAnERwO0qsITZ4jjgWN/i8pVveRYGMcneBBTo9sixCg8P9iySip74WBeGol
xjb7Sv38Vg24mi6cVVu9gAwgSMb4NqWWgYL+G1YhQRA60vwc4ZiuHuQn5ZaESUeh
vKdr8cEwMles2TS9J5J5cGk1om67peTtQJw2gQIDAQABAoIBAAJO0v05WrIkTxiI
7o3hPXpNbTZ32ltAb2ue0SbocMkq39XxixtJn2sZtmoMYUUvj18vU65MOzibgRtN
5aVsq8+iOSXM3pyB/WC+OZucOsWN5fF2Kq4wB5kvzH69P44JbKK5e6cMd1LRbD5H
EE6RVj58MWiD+pwZyJsgIKfmZe6GoiXo5bl05uqwDrNZAaoIensBdSOxy+rU++cu
K4DFP1x2Brf9wnt8DBSD5Lp5SzUwUPMK6IFuTK9PIPCbgufUznjRLEstbSI+v/bW
7V44+ukcMFjGAErgkFdiTTZinOFDo8KKnT4bNHaKfBBJzB62oECzkfXkhi4KF6te
G3twZHECgYEAuduyh7INnflEfrF3s1IgaAzz9OPwB2J3lhCRQr01DCI0nIah4kQ+
p4qv2Rud4FylXdKk857cKr4RE+iRwXMqV0bQH4P/QXy3ihD9D72liWDKmtepyGAY
2+UhackoBRJwV2HCLiNiZDpoBGcKKNtjv2qj0KvFidFWGy8oXj+e4TkCgYEA7zbF
efGVrEZYtCJ9blPLtLX3X4lm13p1AGbusSA6ZVKG6+K1IqOM87kQPnFmVYUzPE6J
GEj4dOgBMLefCfAC7m4CglMKslx+eq/X7+2gCB1aq29lsV0nVd8aYIXlHLZvVe4A
I2jucYl1px7+t4B5rO4MX5ZSxDhJxsL7gbB2J4kCgYEAmIzbXMWop6GRtuuzdFxU
fRMkqjztJyKLRYETudPTVsI8rL1U4oNhaeNLssgYLa/di8T533zk+bBIFC8wc7gz
aK+W5EdTnEzh2VFYZTMkTD5GDhI2KWG3BcZsRof1cTRRQWfcGkKw39OQzQxGKoLo
vJSrIPvch+Jq6qUqXTGbFwECgYEAvVfbI1Snpf7gg2SxZ7yIBvfpYAOAFZrmNXVE
BYt+7WhPRzLhMRPHo7qeMu7Lk3GlRlzbgw9vKgnht1AAYHtLtrH45nMYimlP64h4
IX8zJnklpYC9O5CCbCP12uTgnsOAiMGj9mM+KTwmliugblsQ9GJQBPEVfh8Xtm3r
aZHlVBECgYEAt6++PSDFrWhsefpVznu9JvngpuipfmLukFG2VqcVoOfjinl031hx
kM8u0yfghKxAEzOPRGZV82S/PI6Zg5H/IMRzVcDaUZ7F7tFErClhZCvWmjR1N+jP
gAeIgEz/cNQ43VQ6WB8ySmM2MmzlCfrmwxeMUIrLXQvVbgYNMpmcUag=
-----END RSA PRIVATE KEY-----
)";
}

// A key whose signature never verifies under its own public key is
// refused as not the leaf's by from_key and from_pem, and a handshake's
// signing with it answers false (internal_error): on f2d7b6648 each ended
// the program (std::terminate out of the noexcept key_matches and the
// noexcept _finished of a client's certificate)
TEST(TlsIdentityKey, AKeyWhoseSignatureDoesNotVerifyIsRefused) {
    auto key = crypto::rsa::private_key::from_pem(text_bytes(CompositeRsaKey));
    ASSERT_TRUE(key.has_value()) << key.error().message().as_string_view();   // the reader's checks pass
    Ca ca;
    auto leaf = ca.leaf(key->public_key().to_pkix_der());
    auto by_key = net::tls::identity::from_key(crypto::x509::chain{leaf}, *key);
    ASSERT_FALSE(by_key.has_value());
    EXPECT_EQ(by_key.error().code(), crypto::errc::malformed);
    EXPECT_NE(std::string(by_key.error().message().as_string_view()).find("the private key is not the leaf certificate's"), std::string::npos)
        << by_key.error().message().as_string_view();
    auto pem = encoding::pem("CERTIFICATE", vector<byte>(leaf.raw().begin(), leaf.raw().end())).to_string();
    auto by_pem = net::tls::identity::from_pem(pem, text_bytes(CompositeRsaKey));
    ASSERT_FALSE(by_pem.has_value());
    EXPECT_EQ(std::string(by_pem.error().message().as_string_view()), std::string(by_key.error().message().as_string_view()));
}

// The signing a handshake does with such a key (a server's
// CertificateVerify, a client's, reached from the noexcept _finished of a
// client): false, nothing written, the alert internal_error; on f2d7b6648
// crypto's std::runtime_error out of the signing
TEST(TlsIdentityKey, AHandshakesSignatureThatDoesNotVerifyFails) {
    auto key = crypto::rsa::private_key::from_pem(text_bytes(CompositeRsaKey));
    ASSERT_TRUE(key.has_value()) << key.error().message().as_string_view();
    Ca ca;
    auto leaf = ca.leaf(key->public_key().to_pkix_der());
    std::vector<std::vector<byte>> chain = {std::vector<byte>(leaf.raw().begin(), leaf.raw().end())};
    auto id = net::tls::detail::identity_of(chain, *key);
    ASSERT_FALSE(id.schemes.empty());
    std::vector<byte> out;
    net::tls::detail::Builder w(out);
    static constexpr uint8_t content[] = "the content of a CertificateVerify";
    EXPECT_FALSE(id.sign(id.key, id.schemes[0], net::tls::detail::bytes_of(content, sizeof content), w));
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(net::tls::detail::not_signed(net::tls::detail::IdentitySign::failed).description, net::tls::detail::AlertDescription::internal_error);
    // a key of the same size that agrees signs: the path is the fault's alone
    auto good = crypto::rsa::private_key::generate(2048);
    auto good_id = net::tls::detail::identity_of(chain, good);
    EXPECT_TRUE(good_id.sign(good_id.key, good_id.schemes[0], net::tls::detail::bytes_of(content, sizeof content), w));
    EXPECT_EQ(out.size(), good.size());
}

#if defined(SGCL_TEST_PKCS11_TOKEN)
namespace {
    using pkcs11_test::control;

    crypto::pkcs11::session token_session() {
        return pkcs11_test::session();
    }

    vector<byte> spki_of(const crypto::pkcs11::private_key& k) {
        return crypto::x509::signing_key(k).public_key_der();
    }

    // A handshake to the server of the identity: its line, or the client's error
    expected<std::string, io::error> handshake(const Ca& ca, const net::tls::identity& id, net::tls::version max,
                                              const optional<net::tls::identity>& client = {}) {
        net::tls::config sc;
        sc.identities = {id};
        if (client) {
            sc.client_auth = net::tls::client_auth::require;
            sc.client_roots = ca.pool;
        }
        auto l = net::tls::listen("127.0.0.1:0", sc);
        if (!l) {
            return unexpected(l.error());
        }
        auto serving = async::spawn(answer(*l));
        net::tls::config cc;
        cc.server_name = "key.test";
        cc.roots = ca.pool;
        cc.max_version = max;
        if (client) {
            cc.identities = {*client};
        }
        auto c = net::tls::connect(string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), cc);
        expected<std::string, io::error> r = c ? expected<std::string, io::error>(line_of(*c)) : unexpected(c.error());
        if (c) {
            (void)c->close();
        }
        (void)l->close();
        serving.wait();
        return r;
    }
}

TEST(TlsIdentityKey, ATokensKeyServesEveryHandshake) {
    static_assert(tls_takes<crypto::pkcs11::private_key>);
    Ca ca;
    auto s = token_session();
    const crypto::x509::key_kind kinds[] = {crypto::x509::key_kind::ed25519, crypto::x509::key_kind::p256, crypto::x509::key_kind::p384,
                                            crypto::x509::key_kind::p521, crypto::x509::key_kind::rsa};
    for (auto kind : kinds) {
        SCOPED_TRACE(int(kind));
        auto k = s.generate(kind, {.label = "tls", .bits = 2048});
        ASSERT_TRUE(k.has_value()) << k.error().message().as_string_view();
        auto id = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(spki_of(*k))}, *k);
        ASSERT_TRUE(id.has_value()) << id.error().message().as_string_view();
        auto r13 = handshake(ca, *id, net::tls::version::tls13);
        ASSERT_TRUE(r13.has_value()) << r13.error().message().as_string_view();
        EXPECT_EQ(*r13, "ok");
        // TLS 1.2's ServerKeyExchange: the suites of ECDSA and RSA (an Ed25519 leaf has none in 1.2 here)
        if (kind != crypto::x509::key_kind::ed25519) {
            auto r12 = handshake(ca, *id, net::tls::version::tls12);
            ASSERT_TRUE(r12.has_value()) << r12.error().message().as_string_view();
            EXPECT_EQ(*r12, "ok");
        }
    }
}

TEST(TlsIdentityKey, ATokensKeyIsAClientsCertificate) {
    Ca ca;
    auto skey = crypto::p256::private_key::generate();
    auto sid = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(skey.public_key().to_pkix_der())}, skey);
    ASSERT_TRUE(sid.has_value());
    auto s = token_session();
    for (auto kind : {crypto::x509::key_kind::p256, crypto::x509::key_kind::rsa}) {
        SCOPED_TRACE(int(kind));
        auto k = s.generate(kind, {.label = "client", .bits = 2048});
        ASSERT_TRUE(k.has_value());
        auto cid = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(spki_of(*k))}, *k);
        ASSERT_TRUE(cid.has_value()) << cid.error().message().as_string_view();
        for (auto max : {net::tls::version::tls13, net::tls::version::tls12}) {
            auto r = handshake(ca, *sid, max, *cid);
            ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
            EXPECT_EQ(*r, "ok");
        }
    }
}

TEST(TlsIdentityKey, ATokensErrorEndsTheHandshake) {
    Ca ca;
    auto s = token_session();
    auto k = s.generate(crypto::x509::key_kind::p256, {.label = "removed"});
    ASSERT_TRUE(k.has_value());
    auto id = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(spki_of(*k))}, *k);
    ASSERT_TRUE(id.has_value());
    // the server's token removed: its handshake ends with internal_error,
    // which the client reads as the server's alert, in 1.3 and in 1.2
    control(1);
    for (auto max : {net::tls::version::tls13, net::tls::version::tls12}) {
        auto r = handshake(ca, *id, max);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(net::tls::alert_of(r.error()), net::tls::alert::internal_error) << r.error().message().as_string_view();
        EXPECT_TRUE(net::tls::is_remote(r.error())) << r.error().message().as_string_view();
    }
    control(2);
    auto back = handshake(ca, *id, net::tls::version::tls13);
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(*back, "ok");
    // a client's token removed: its own handshake ends with internal_error
    auto skey = crypto::ed25519::private_key::generate();
    auto sid = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(skey.public_key().to_pkix_der())}, skey);
    ASSERT_TRUE(sid.has_value());
    control(1);
    for (auto max : {net::tls::version::tls13, net::tls::version::tls12}) {
        auto r = handshake(ca, *sid, max, *id);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(net::tls::alert_of(r.error()), net::tls::alert::internal_error) << r.error().message().as_string_view();
        EXPECT_FALSE(net::tls::is_remote(r.error())) << r.error().message().as_string_view();
    }
    control(2);
}

TEST(TlsIdentityKey, WhatIsRefusedOfAToken) {
    Ca ca;
    auto s = token_session();
    auto k = s.generate(crypto::x509::key_kind::p256, {.label = "refused"});
    ASSERT_TRUE(k.has_value());
    // an empty chain; the leaf of another key; of another kind
    auto none = net::tls::identity::from_key(crypto::x509::chain(), *k);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), crypto::errc::malformed);
    auto other = crypto::p256::private_key::generate();
    auto wrong = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(other.public_key().to_pkix_der())}, *k);
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error().code(), crypto::errc::malformed);
    EXPECT_NE(std::string(wrong.error().message().as_string_view()).find("the private key is not the leaf certificate's"), std::string::npos);
    auto ed = crypto::ed25519::private_key::generate();
    EXPECT_FALSE(net::tls::identity::from_key(crypto::x509::chain{ca.leaf(ed.public_key().to_pkix_der())}, *k).has_value());
    // from_key asks the token for nothing: a removed token's key is taken,
    // its first handshake then ends with internal_error
    control(1);
    auto taken = net::tls::identity::from_key(crypto::x509::chain{ca.leaf(spki_of(*k))}, *k);
    ASSERT_TRUE(taken.has_value());
    control(2);
}
#endif

namespace {
    // A leaf of the CA's for the name, of the key given
    crypto::x509::certificate leaf_for(const Ca& ca, const vector<byte>& spki, const char* name) {
        crypto::x509::certificate_template t;
        t.dns_names = {string(name)};
        return value_of(crypto::x509::create_certificate(t, spki.as_slice(), *ca.root, ca.key));
    }

    // A handshake over a pair of connections in memory: the server's result
    // and the client's
    struct Both {
        expected<net::connection, io::error> server = unexpected(io::error(io::errc::closed, "", ""));
        expected<net::connection, io::error> client = unexpected(io::error(io::errc::closed, "", ""));
    };

    Both in_memory_handshake(const net::tls::config& sc, const net::tls::config& cc) {
        auto [c, s] = net::connection::in_memory();
        // the server's result made in a managed object, not in this thread's stack
        auto served = make_tracked<expected<net::connection, io::error>>(unexpected(io::error(io::errc::closed, "", "")));
        const net::connection server_end = s;
        std::thread server([&] { *served = net::tls::server(server_end, sc); });
        Both b;
        b.client = net::tls::client(c, cc);
        if (!b.client) {
            (void)c.close();
        }
        server.join();
        b.server = *served;
        if (b.server) {
            (void)b.server->close();
        }
        if (b.client) {
            (void)b.client->close();
        }
        return b;
    }
}

// identity::close() (DESIGN 1101, RULES 3.17): the end of the identity's
// work, for every copy of the handle (the server's config among them): a
// handshake that needs its signature ends, the server's side with
// io::errc::closed and the client's with the server's internal_error; the
// listener goes on serving the config's other identity; the chain stays
// (certificates()); the key is destroyed at once; a second close() does
// nothing. A config made after the close is the same. A client identity closed: its
// CertificateVerify is not made, the client's handshake ends with
// io::errc::closed. On 347bf2d48 there was no close() (a compile failure)
TEST(TlsIdentityKey, CloseEndsTheIdentitysHandshakes) {
    Ca ca;
    auto ka = crypto::p256::private_key::generate();
    auto kb = crypto::ed25519::private_key::generate();
    auto a = value_of(net::tls::identity::from_key(crypto::x509::chain{leaf_for(ca, ka.public_key().to_pkix_der(), "a.test")}, ka));
    auto b = value_of(net::tls::identity::from_key(crypto::x509::chain{leaf_for(ca, kb.public_key().to_pkix_der(), "b.test")}, kb));
    const net::tls::identity copy = a;
    net::tls::config sc;
    sc.identities = {a, b};
    auto l = net::tls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value()) << l.error().message().as_string_view();
    auto serving = async::spawn(answer(*l));
    const std::string at = "127.0.0.1:" + std::to_string(l->local_endpoint().port());
    auto dial = [&](const char* name) {
        net::tls::config cc;
        cc.server_name = name;
        cc.roots = ca.pool;
        return net::tls::connect(string(at), cc);
    };
    {
        auto c = dial("a.test");
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        EXPECT_EQ(line_of(*c), "ok");
    }
    a.close();
    a.close();
    EXPECT_EQ(copy.certificates().size(), 1u);
    EXPECT_EQ(net::tls::detail::IdentityAccess::state(copy).key, nullptr) << "the key destroyed at close()";
    // the listener's handshake for a.test: the server's internal_error, the next for b.test served
    auto refused = dial("a.test");
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(net::tls::alert_of(refused.error()), net::tls::alert::internal_error) << refused.error().message().as_string_view();
    auto served = dial("b.test");
    ASSERT_TRUE(served.has_value()) << served.error().message().as_string_view();
    EXPECT_EQ(line_of(*served), "ok");
    (void)l->close();
    serving.wait();
    // the server's side of it: io::errc::closed; a config made after the close the same
    net::tls::config cc;
    cc.server_name = "a.test";
    cc.roots = ca.pool;
    net::tls::config late;
    late.identities = {copy};
    for (const net::tls::config* s : {&sc, &late}) {
        auto h = in_memory_handshake(*s, cc);
        ASSERT_FALSE(h.server.has_value());
        EXPECT_EQ(h.server.error().code(), io::errc::closed) << h.server.error().message().as_string_view();
        EXPECT_NE(std::string(h.server.error().message().as_string_view()).find("the identity's private key is closed"), std::string::npos)
            << h.server.error().message().as_string_view();
        ASSERT_FALSE(h.client.has_value());
    }
    // a client's identity closed: its CertificateVerify is not made
    auto kc = crypto::p256::private_key::generate();
    auto client_id = value_of(net::tls::identity::from_key(crypto::x509::chain{leaf_for(ca, kc.public_key().to_pkix_der(), "client.test")}, kc));
    net::tls::config mutual;
    mutual.identities = {b};
    mutual.client_auth = net::tls::client_auth::require;
    mutual.client_roots = ca.pool;
    net::tls::config with_id;
    with_id.server_name = "b.test";
    with_id.roots = ca.pool;
    with_id.identities = {client_id};
    ASSERT_TRUE(in_memory_handshake(mutual, with_id).client.has_value());
    client_id.close();
    auto h = in_memory_handshake(mutual, with_id);
    ASSERT_FALSE(h.client.has_value());
    EXPECT_EQ(h.client.error().code(), io::errc::closed) << h.client.error().message().as_string_view();
}

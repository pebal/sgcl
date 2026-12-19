//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net::acme under the watch (package 1349; RULES 3.17,
// section 13 point 3; net_secret_watch.h): account keys made of each kind,
// from a key the program holds and from PEM, refused and closed; every
// request of a client in its blocking and its task form, each signed with
// the account's key, an account registered with an External Account
// Binding (a wrong MAC key refused first), a fault of the CA half-way, a
// certificate obtained, renewed's window asked, revoked by the account and
// by its key, the key rolled over, the client closed; a manager obtaining
// certificates with its options' key, its own key and a MAC key; the test
// server made, moved, asked and closed. Over the simulated network, in
// memory: no socket of the machine. The secrets searched for: every account
// key's private scalar or seed, the MAC key (its base64url text is a form of
// it, searched with the others), the keys of the certificates and of
// tls-alpn-01's identity; in a block freed on any thread during the road
// and its collection, and in the managed pages. Not searched: the test
// server's CA keys, which nothing public reaches.
#include <sgcl/async/coroutine.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/manager.h>
#include <sgcl/net/acme/test_server.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/time/datetime.h>
#include <src/net/acme/manager_state.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/net_secret_watch.h>
#include <tests/net/acme/rsa2047_key.h>
#if defined(__APPLE__)
#include <tests/crypto/live_heap.h>
#endif

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace sgcl;
using namespace secret_watch;
namespace acme = sgcl::net::acme;
namespace tls = sgcl::net::tls;

namespace {
    // A CA's MAC key of the External Account Binding: its bytes and its
    // base64url text as the CA gives it, both on the stack
    struct MacKey {
        unsigned char raw[32] = {};
        char text[44] = {};
        size_t size = 0;

        explicit MacKey(unsigned seed) {
            uint32_t x = (0x9E3779B9u * (seed + 1)) ^ 0x41434D45u;   // "ACME": bytes no other test makes (package 1618)
            for (auto& c : raw) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                c = uint8_t(x);
            }
            size = encoding::base64::raw_url.encode_to(span<char>(text, sizeof text), span<const byte>(reinterpret_cast<const byte*>(raw), sizeof raw));
        }

        ~MacKey() {
            crypto::detail::secure_zero(raw, sizeof raw);
            crypto::detail::secure_zero(text, sizeof text);
        }

        crypto::secret_text secret() const {
            return crypto::secret_text(std::string_view(text, size));
        }
    };

    // The private half of an account key, read back through its PEM: the
    // scalar of an ECDSA key, the seed of an Ed25519 one
    void add_account_key(Known& k, const char* group, const acme::account_key& key) {
        const crypto::secret_text pem = key.to_pem();
        switch (key.algorithm()) {
            case acme::key_algorithm::es256:
                Scalar(value_of(crypto::p256::private_key::from_pem(pem.as_span()))).add_to(k, group);
                break;
            case acme::key_algorithm::es384:
                Scalar(value_of(crypto::p384::private_key::from_pem(pem.as_span()))).add_to(k, group);
                break;
            case acme::key_algorithm::eddsa: {
                const auto seed = value_of(crypto::ed25519::private_key::from_pem(pem.as_span())).seed();
                k.add(group, seed.bytes());
                break;
            }
            case acme::key_algorithm::rs256:
                ADD_FAILURE() << group << ": an RSA key is not read back here";
                break;
        }
    }

    acme::test_server::options server_options(const MacKey& mac) {
        acme::test_server::options so;
        so.skip_validation = true;
        so.require_external_account = true;
        so.external_accounts.push_back(acme::external_account{string("kid-1"), mac.secret()});
        return so;
    }

    crypto::x509::certificate_request csr_of(const crypto::p256::private_key& key, const char* name) {
        crypto::x509::certificate_request_template t;
        t.dns_names = {string(name)};
        return value_of(crypto::x509::create_certificate_request(t, key));
    }
}

// --- the account key ---------------------------------------------------------

// Keys made of each kind ACME signs with but RSA, from a key the program
// holds and from its PEM, an X25519 key's PEM refused (a kind ACME does
// not sign with) and text that is no key, the getters and ==, close(): the
// private halves nowhere, to_pem() refused after close()
TEST(NetAcmeSecretsWatch_Tests, AccountKeysLeaveNoKeyBehind) {
    Known k;
    size_t same = 0;
    const Outcome o = run(k, false, [&] {
        acme::account_key a;
        acme::account_key b(acme::key_algorithm::es384);
        acme::account_key e(acme::key_algorithm::eddsa);
        add_account_key(k, "account key", a);
        add_account_key(k, "account key", b);
        add_account_key(k, "account key", e);
        const auto held = crypto::p256::private_key::generate();
        Scalar(held).add_to(k, "account key");
        auto f = value_of(acme::account_key::from_key(held));
        auto g = value_of(acme::account_key::from_pem(held.to_pem().as_span()));
        const auto agreement = crypto::x25519::private_key::generate();   // a key ACME does not sign with
        k.add("refused key", agreement.bytes().bytes());
        EXPECT_FALSE(acme::account_key::from_pem(agreement.to_pem().as_span()).has_value());
        EXPECT_FALSE(acme::account_key::from_pem(bytes_of("-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n")).has_value());
        EXPECT_EQ(a.algorithm(), acme::key_algorithm::es256);
        EXPECT_EQ(b.algorithm(), acme::key_algorithm::es384);
        EXPECT_EQ(e.algorithm(), acme::key_algorithm::eddsa);
        EXPECT_FALSE(f.jwk().empty());
        EXPECT_EQ(f.thumbprint().size(), 43u);
        EXPECT_EQ(f.key_authorization("token-of-the-watch").as_string_view(),
                  std::string("token-of-the-watch.") + std::string(f.thumbprint().as_string_view()));
        same += f == g ? 1 : 0;
        same += a == b ? 1 : 0;
        for (auto* key : {&a, &b, &e, &f, &g}) {
            key->close();
        }
        EXPECT_THROW((void)a.to_pem(), std::logic_error);
        EXPECT_FALSE(f.jwk().empty());   // the public half answers as before
    });
    EXPECT_EQ(same, 1u);
    EXPECT_EQ(k.parts_of("account key"), 7u);   // three ECDSA scalars both ways, an Ed25519 seed (f and g are the held key)
    expect_clean("acme::account_key", k, o);
}

// --- the client: blocking forms ------------------------------------------------

namespace {
    struct Road {
        size_t steps = 0;    // the requests answered as the road expects
        size_t refused = 0;  // the refusals answered as expected
    };

    // Every request of the client's blocking form, in the order a program
    // makes them, the test server's own questions between them
    SGCL_NOINLINE void blocking_road(const acme::test_server& ca, const MacKey& mac, const MacKey& wrong, Known& k, Road& r) {
        acme::account_key key;
        add_account_key(k, "account key", key);
        acme::client c(ca.directory_url(), key);
        acme::client other(ca.directory_url(), key, acme::client::options{});
        auto step = [&](bool ok) { r.steps += ok ? 1 : 0; };
        step(c.directory().has_value());
        step(c.directory_url() == ca.directory_url());
        step(c.key() == key);
        // a wrong MAC key refused, then the binding taken
        r.refused += c.register_account({.terms_agreed = true, .external_account = acme::external_account{string("kid-1"), wrong.secret()}}) ? 0 : 1;
        step(c.register_account({.contact = {string("mailto:watch@example.test")}, .terms_agreed = true,
                                 .external_account = acme::external_account{string("kid-1"), mac.secret()}})
                 .has_value());
        step(!c.account_url().empty());
        step(c.account().has_value());
        step(c.update_account({string("mailto:other@example.test")}).has_value());
        // a fault of the CA half-way: the order refused once
        ca.fail_next(acme::errc::server_internal, 1, string("new-order"));
        r.refused += c.new_order({string("watch.test")}) ? 0 : 1;
        auto ord = c.new_order({string("watch.test")});
        ASSERT_TRUE(ord.has_value());
        auto az = c.authorization(ord->authorizations[0]);
        ASSERT_TRUE(az.has_value());
        auto ch = c.challenge(az->challenges[0].url);
        ASSERT_TRUE(ch.has_value());
        step(c.key_authorization(ch->token).as_string_view().starts_with(ch->token.as_string_view()));
        step(!c.dns01_value(ch->token).empty());
        step(acme::client::http01_path(ch->token).as_string_view().ends_with(ch->token.as_string_view()));
        auto alpn = c.tls_alpn01_identity(ch->token, string("watch.test"));
        ASSERT_TRUE(alpn.has_value());
        add_identity_key(k, "certificate key", *alpn);
        alpn->close();
        step(c.accept(*ch).has_value());
        step(c.wait_authorization(ord->authorizations[0]).has_value());
        auto ready = c.wait_order(ord->url);
        ASSERT_TRUE(ready.has_value());
        const auto leaf_key = crypto::p256::private_key::generate();
        Scalar(leaf_key).add_to(k, "certificate key");
        auto fin = c.finalize(*ready, csr_of(leaf_key, "watch.test"));
        ASSERT_TRUE(fin.has_value()) << fin.error().message().as_string_view();
        auto chain = c.certificate(fin->certificate);
        ASSERT_TRUE(chain.has_value());
        step(c.order(ord->url).has_value());
        step(c.renewal_info(chain->certificates[0]).has_value());
        auto id = value_of(tls::identity::from_key(chain->certificates, leaf_key));
        step(c.revoke(id, acme::revocation_reason::key_compromise).has_value());   // by the certificate's key
        r.refused += c.revoke(chain->certificates[0]) ? 0 : 1;                       // by the account: revoked already
        id.close();
        step(ca.revoked(chain->certificates[0]));
        // a second order's authorization deactivated
        auto second = c.new_order({string("second.test")});
        ASSERT_TRUE(second.has_value());
        step(c.deactivate_authorization(second->authorizations[0]).has_value());
        // the key rolled over, then the account deactivated
        acme::account_key next(acme::key_algorithm::eddsa);
        add_account_key(k, "account key", next);
        step(c.change_key(next).has_value());
        step(c.key() == next);
        step(c.deactivate_account().has_value());
        c.close();
        other.close();
        r.refused += c.account() ? 0 : 1;   // after close(): io::errc::closed
        key.close();
        next.close();
    }
}

// Every blocking request of acme::client (each signed with the account's
// key), its getters and the challenges' values, against the test server,
// whose own questions run between them
TEST(NetAcmeSecretsWatch_Tests, ClientRequestsLeaveNoKeyBehind) {
    net::simulated_network sim;
    sim.install();
    const MacKey mac(1), wrong(2);
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    k.add("wrong mac key", wrong.raw, sizeof wrong.raw);
    Road r;
    const Outcome o = run(k, false, [&] {
        acme::test_server ca(server_options(mac));
        blocking_road(ca, mac, wrong, k, r);
        EXPECT_GE(ca.orders(), 2u);
        EXPECT_EQ(ca.certificates(), 1u);
        ca.close();
    });
    EXPECT_EQ(r.steps, 20u);
    EXPECT_EQ(r.refused, 4u);
    EXPECT_EQ(k.parts_of("account key"), 3u);   // the P-256 key's scalar both ways, the Ed25519 seed
    EXPECT_GE(k.parts_of("certificate key"), 4u);
    expect_clean("acme::client's requests", k, o);
}

// --- the client: task forms ----------------------------------------------------

namespace {
    template<class T>
    auto done(async::task<T> t) {
        return async::spawn(std::move(t)).wait();
    }

    SGCL_NOINLINE void task_road(const acme::test_server& ca, const MacKey& mac, Known& k, Road& r) {
        acme::account_key key(acme::key_algorithm::es384);
        add_account_key(k, "account key", key);
        acme::client c(ca.directory_url(), key);
        auto step = [&](bool ok) { r.steps += ok ? 1 : 0; };
        step(done(c.async_directory()).has_value());
        step(done(c.async_register_account({.terms_agreed = true, .external_account = acme::external_account{string("kid-1"), mac.secret()}}))
                 .has_value());
        step(done(c.async_account()).has_value());
        step(done(c.async_update_account({string("mailto:task@example.test")})).has_value());
        auto ord = done(c.async_new_order({string("task.test")}));
        ASSERT_TRUE(ord.has_value());
        auto az = done(c.async_authorization(ord->authorizations[0]));
        ASSERT_TRUE(az.has_value());
        auto ch = done(c.async_challenge(az->challenges[0].url));
        ASSERT_TRUE(ch.has_value());
        step(done(c.async_accept(*ch)).has_value());
        step(done(c.async_wait_authorization(ord->authorizations[0])).has_value());
        auto ready = done(c.async_wait_order(ord->url));
        ASSERT_TRUE(ready.has_value());
        const auto leaf_key = crypto::p256::private_key::generate();
        Scalar(leaf_key).add_to(k, "certificate key");
        auto fin = done(c.async_finalize(*ready, csr_of(leaf_key, "task.test")));
        ASSERT_TRUE(fin.has_value()) << fin.error().message().as_string_view();
        auto chain = done(c.async_certificate(fin->certificate));
        ASSERT_TRUE(chain.has_value());
        step(done(c.async_order(ord->url)).has_value());
        step(done(c.async_renewal_info(chain->certificates[0])).has_value());
        step(done(c.async_revoke(chain->certificates[0], acme::revocation_reason::superseded)).has_value());   // by the account
        auto id = value_of(tls::identity::from_key(chain->certificates, leaf_key));
        r.refused += done(c.async_revoke(id)) ? 0 : 1;   // by its key: revoked already
        id.close();
        auto second = done(c.async_new_order({string("second.task.test")}));
        ASSERT_TRUE(second.has_value());
        step(done(c.async_deactivate_authorization(second->authorizations[0])).has_value());
        acme::account_key next;
        add_account_key(k, "account key", next);
        step(done(c.async_change_key(next)).has_value());
        step(done(c.async_deactivate_account()).has_value());
        c.close();
        key.close();
        next.close();
    }
}

// Every task form of acme::client's requests
TEST(NetAcmeSecretsWatch_Tests, ClientTasksLeaveNoKeyBehind) {
    net::simulated_network sim;
    sim.install();
    const MacKey mac(3);
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    Road r;
    const Outcome o = run(k, false, [&] {
        acme::test_server ca(server_options(mac));
        task_road(ca, mac, k, r);
        ca.close();
    });
    EXPECT_EQ(r.steps, 12u);
    EXPECT_EQ(r.refused, 1u);
    EXPECT_EQ(k.parts_of("account key"), 4u);
    expect_clean("acme::client's tasks", k, o);
}

// --- the manager ---------------------------------------------------------------

// A manager with its options' key and a MAC key obtains a certificate for
// each form of the call (tls-alpn-01, the CA validating at once), hands
// out its client both ways, its config and its handler; one of the names
// alone, made and closed (nothing sent); one of a host policy that makes
// its own account key. Every identity the program got closed, then the
// managers. The own account key is held no longer than the manager's
// work: no plain block in use holds it after close() (macOS, whose heap
// the search walks: live_heap.h)
TEST(NetAcmeSecretsWatch_Tests, ManagerLeavesNoKeyBehind) {
#if defined(__APPLE__)
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under a sanitizer that replaces malloc (live_heap.h): opened before the keys it looks for are made
#endif
    net::simulated_network sim;
    sim.install();
    const MacKey mac(4);
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    size_t obtained = 0;
    size_t own_key_after_close = 0;
    const Outcome o = run(k, false, [&] {
        acme::test_server ca(server_options(mac));
        acme::account_key key;
        add_account_key(k, "account key", key);
        acme::manager::options mo;
        mo.directory_url = ca.directory_url();
        mo.accept_terms = true;
        mo.key = key;
        mo.external_account = acme::external_account{string("kid-1"), mac.secret()};
        mo.challenges = {string("tls-alpn-01")};
        acme::manager m({string("a.test"), string("b.test")}, mo);
        const tls::config served = m.tls_config();
        EXPECT_TRUE(bool(served.identity_for));
        EXPECT_TRUE(bool(m.http_handler()));
        auto a = m.certificate(string("a.test"));
        auto b = done(m.async_certificate(string("b.test")));
        ASSERT_TRUE(a.has_value()) << a.error().message().as_string_view();
        ASSERT_TRUE(b.has_value()) << b.error().message().as_string_view();
        add_identity_key(k, "certificate key", *a);
        add_identity_key(k, "certificate key", *b);
        obtained += 2;
        EXPECT_FALSE(m.certificate(string("c.test")).has_value());   // no name of the manager's
        EXPECT_TRUE(m.client().has_value());
        EXPECT_TRUE(done(m.async_client()).has_value());
        a->close();
        b->close();
        m.close();
        // the names alone: Let's Encrypt's directory, nothing sent until a call
        acme::manager names(vector<string>{string("x.test")});
        names.close();
        // a host policy, the manager's own account key
        acme::manager::options po = mo;
        po.key.reset();
        po.host_policy = [](const string&) { return true; };
        acme::manager own(po);
        auto c = own.certificate(string("c.test"));
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        add_identity_key(k, "certificate key", *c);
        obtained += 1;
        Scalar mine;
        {
            const acme::account_key own_key = value_of(own.client()).key();
            const crypto::secret_text pem = own_key.to_pem();
            mine.read(value_of(crypto::p256::private_key::from_pem(pem.as_span())).to_sec1_der().as_span());
        }
        mine.add_to(k, "account key");
        c->close();
        own.close();
#if defined(__APPLE__)
        own_key_after_close = crypto_test::live_blocks_holding(mine.be, mine.n) + crypto_test::live_blocks_holding(mine.le, mine.n);
#endif
        key.close();
        mo.external_account.reset();
        po.external_account.reset();
        ca.close();
    });
    EXPECT_EQ(obtained, 3u);
    EXPECT_EQ(own_key_after_close, 0u) << "the manager's own account key still in plain memory after its close()";
    expect_clean("acme::manager", k, o);
}

namespace {
    // The manager's own key: present in its state, and closed (its to_pem()
    // refused); a white box (detail::ManagerAccess)
    struct OwnKey {
        bool present = false;
        bool closed = false;
    };

    OwnKey own_key_of(const acme::manager& m) {
        auto& st = acme::detail::ManagerAccess::state(m);
        std::lock_guard<std::mutex> g(st.lock);
        OwnKey r;
        r.present = st.own_key.has_value();
        if (r.present) {
            try {
                (void)st.own_key->to_pem();
            } catch (const std::logic_error&) {
                r.closed = true;
            }
        }
        return r;
    }

    acme::manager::options own_options(const acme::test_server& ca, const MacKey& mac, const sgcl_test::TempDir& cache) {
        acme::manager::options po;
        po.directory_url = ca.directory_url();
        po.accept_terms = true;
        po.external_account = acme::external_account{string("kid-1"), mac.secret()};
        po.challenges = {string("tls-alpn-01")};
        po.host_policy = [](const string&) { return true; };
        po.cache = string(cache.str());
        return po;
    }
}

// The manager's own key over two attempts (the review's probe of package
// 1349, round 0): the CA refuses the first registration, the second attempt
// reads the key the first wrote to the cache into a handle of its own; the
// first attempt's key closed when its registration failed (and, had it not
// been, when the second's replaced it), so no plain block in use holds it
// after close(); a second name, for c.test's failure is kept for its
// backoff (macOS: the heap's walk, live_heap.h)
TEST(NetAcmeSecretsWatch_Tests, ManagerAttemptsCloseTheirOwnKeys) {
#if defined(__APPLE__)
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under a sanitizer that replaces malloc (live_heap.h): opened before the keys it looks for are made
#endif
    net::simulated_network sim;
    sim.install();
    const MacKey mac(8);
    const sgcl_test::TempDir dir("sgcl-acme-own");
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    bool first_failed = false, second_ok = false;
    size_t first_live = 0;
    const Outcome o = run(k, false, [&] {
        acme::test_server ca(server_options(mac));
        acme::manager::options po = own_options(ca, mac, dir);
        acme::manager own(po);
        ca.fail_next(acme::errc::server_internal, 1, string("new-account"));
        first_failed = !own.certificate(string("c.test")).has_value();
        Scalar first;
        {
            auto file = crypto::read_secret((dir / "acme_account+key").string());
            ASSERT_TRUE(file.has_value());
            first.read(value_of(crypto::p256::private_key::from_pem(file->as_span())).to_sec1_der().as_span());
        }
        first.add_to(k, "account key");
        auto b = own.certificate(string("d.test"));
        second_ok = b.has_value();
        if (b) {
            add_identity_key(k, "certificate key", *b);
            b->close();
        }
        own.close();
#if defined(__APPLE__)
        first_live = crypto_test::live_blocks_holding(first.be, first.n) + crypto_test::live_blocks_holding(first.le, first.n);
#endif
        po.external_account.reset();
        ca.close();
    });
    EXPECT_TRUE(first_failed);
    EXPECT_TRUE(second_ok);
    EXPECT_EQ(first_live, 0u) << "an attempt's own account key still in plain memory after the manager's close()";
    expect_clean("acme::manager, two attempts", k, o);
}

// The manager's own key made for a cache it cannot write (a directory
// without write permission): the attempt fails with the write's error, its
// key kept where close() finds it and closed before the error is returned
// (read through the manager's state: the key never leaves the attempt);
// close() then finds it closed
TEST(NetAcmeSecretsWatch_Tests, ManagerClosesTheKeyOfACacheItCannotWrite) {
    net::simulated_network sim;
    sim.install();
    const MacKey mac(9);
    const sgcl_test::TempDir dir("sgcl-acme-cache");
    std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    OwnKey after_failure, after_close;
    bool failed = false;
    const Outcome o = run(k, false, [&] {
        acme::test_server ca(server_options(mac));
        acme::manager::options po = own_options(ca, mac, dir);
        acme::manager own(po);
        failed = !own.certificate(string("c.test")).has_value();
        after_failure = own_key_of(own);
        own.close();
        after_close = own_key_of(own);
        po.external_account.reset();
        ca.close();
    });
    std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_all);
    EXPECT_TRUE(failed) << "the cache was written: the road did not run";
    EXPECT_TRUE(after_failure.present) << "the attempt's key was never kept where close() finds it";
    EXPECT_TRUE(after_failure.closed) << "the attempt's key open after its cache write failed";
    EXPECT_TRUE(after_close.closed);
    expect_clean("acme::manager, a cache it cannot write", k, o);
}

namespace {
    // A private number of an RSA key (its PKCS #1 DER's INTEGER of the
    // index: 3 the private exponent, 4 the first prime), big-endian and
    // reversed (as limbs hold it), leading zeros left out
    struct RsaNumber {
        unsigned char be[512] = {};
        unsigned char le[512] = {};
        size_t n = 0;

        RsaNumber(const crypto::rsa::private_key& key, int index) {
            const crypto::secret_bytes der = key.to_pkcs1_der();
            const auto* p = reinterpret_cast<const unsigned char*>(der.as_span().data());
            size_t at = 0;
            auto length = [&]() {
                size_t l = p[at++];
                if (l & 0x80) {
                    size_t c = l & 0x7F;
                    l = 0;
                    while (c--) {
                        l = (l << 8) | p[at++];
                    }
                }
                return l;
            };
            ++at;   // SEQUENCE
            (void)length();
            for (int field = 0; field <= index; ++field) {
                ++at;   // INTEGER
                const size_t l = length();
                if (field == index) {
                    size_t s = at, m = l;
                    while (m > 0 && p[s] == 0) {
                        ++s;
                        --m;
                    }
                    n = m < sizeof be ? m : 0;
                    std::memcpy(be, p + s, n);
                    for (size_t i = 0; i < n; ++i) {
                        le[i] = be[n - 1 - i];
                    }
                }
                at += l;
            }
        }

        ~RsaNumber() {
            crypto::detail::secure_zero(be, sizeof be);
            crypto::detail::secure_zero(le, sizeof le);
        }
    };
}

// An RSA key under 2048 bits refused by both entries (package 1349, review
// D2): from_key clones the program's key into a JWK of its own, and the
// clone is closed before the refusal returns, so no plain block in use
// holds the key but the program's own; from_pem closes the key it read.
// Counted as the blocks in use holding the private exponent before and
// after each refusal (its private exponent and first prime, both byte
// orders), the collector parked (macOS, live_heap.h); the program's key the
// control
TEST(NetAcmeSecretsWatch_Tests, RefusedKeysAreClosedAtOnce) {
#if defined(__APPLE__)
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under a sanitizer that replaces malloc (live_heap.h): opened before the program's key, the control, is made
#endif
    const auto small = acme_test::rsa2047_key();
    const RsaNumber d(small, 3), p(small, 4);
    ASSERT_GT(d.n, 200u);
    ASSERT_GT(p.n, 100u);
    const crypto::secret_text pem = small.to_pem();
    Known k;
    for (const RsaNumber* x : {&d, &p}) {
        k.add("rsa key", x->be, x->n);
        k.add("rsa key", x->le, x->n);
    }
    size_t before = 0, after_key = 0, after_pem = 0;
    const Outcome o = run(k, false, [&] {
#if defined(__APPLE__)
        auto live = [&] {
            size_t n = 0;
            for (const RsaNumber* x : {&d, &p}) {
                n += crypto_test::live_blocks_holding(x->be, x->n) + crypto_test::live_blocks_holding(x->le, x->n);
            }
            return n;
        };
        before = live();
#endif
        auto by_key = acme::account_key::from_key(small);
        ASSERT_FALSE(by_key.has_value());
        EXPECT_EQ(by_key.error().code(), crypto::errc::unsupported);
#if defined(__APPLE__)
        after_key = live();
#endif
        auto by_pem = acme::account_key::from_pem(pem.as_span());
        ASSERT_FALSE(by_pem.has_value());
        EXPECT_EQ(by_pem.error().code(), crypto::errc::unsupported);
#if defined(__APPLE__)
        after_pem = live();
#endif
    });
#if defined(__APPLE__)
    EXPECT_GT(before, 0u) << "the control: the program's own key not seen";
#endif
    EXPECT_EQ(after_key, before) << "from_key's clone of a refused key held until the sweep";
    EXPECT_EQ(after_pem, before) << "from_pem's key of a refused PEM held until the sweep";
    // the freed blocks and the managed pages: the road frees what it made
    EXPECT_FALSE(k.over());
    EXPECT_EQ(o.freed.with_secret, 0u) << o.freed.form;
    EXPECT_EQ(o.freed.missed, 0u);
    EXPECT_EQ(o.managed, 0u) << o.managed_found;
}

// --- the test server -------------------------------------------------------------

// The test server made of each form, moved both ways, asked, its faults and
// renewal window set, an account bound with the MAC key it holds, then
// closed and destroyed; it is not copied
TEST(NetAcmeSecretsWatch_Tests, TestServerLeavesNoKeyBehind) {
    static_assert(!std::is_copy_constructible_v<acme::test_server>);
    static_assert(!std::is_copy_assignable_v<acme::test_server>);
    net::simulated_network sim;
    sim.install();
    const MacKey mac(5);
    Known k;
    k.add("mac key", mac.raw, sizeof mac.raw);
    size_t answered = 0;
    const Outcome o = run(k, false, [&] {
        {
            acme::test_server plain;
            EXPECT_FALSE(plain.directory_url().empty());
            plain.close();
        }
        acme::test_server first(server_options(mac));
        acme::test_server ca(std::move(first));
        EXPECT_TRUE(first.directory_url().empty());   // moved from: no URL
        first.close();                                 // nothing
        acme::test_server spare;
        spare = std::move(ca);
        acme::account_key key;
        add_account_key(k, "account key", key);
        acme::client c(spare.directory_url(), key);
        answered += c.register_account({.terms_agreed = true, .external_account = acme::external_account{string("kid-1"), mac.secret()}}) ? 1 : 0;
        const auto now = time::now();
        spare.set_renewal_window(now, now + std::chrono::hours(24));
        spare.fail_next(acme::errc::bad_nonce, 1);
        answered += c.account() ? 1 : 0;   // a badNonce answered by a retry
        answered += !spare.roots().certificates().empty() ? 1 : 0;
        answered += spare.orders() == 0 && spare.certificates() == 0 ? 1 : 0;
        const auto stranger = crypto::p256::private_key::generate();
        crypto::x509::certificate_template t;
        t.dns_names = {string("never.test")};
        answered += spare.revoked(value_of(crypto::x509::create_certificate(t, stranger))) ? 0 : 1;
        c.close();
        key.close();
        spare.close();
    });
    EXPECT_EQ(answered, 5u);
    expect_clean("acme::test_server", k, o);
}

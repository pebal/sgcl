//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net::dtls under the watch (package 1349; RULES 3.17,
// section 13 point 3; net_secret_watch.h): associations of DTLS 1.3 and 1.2
// made by every form of the client (connect, a socket of the program's,
// their task forms) against listeners of every form (an address, a socket
// of the program's, the task form), messages each way in both forms, the
// keying material of both ends, every getter and deadline, a handshake
// refused half-way, then every association and listener closed. Over the
// simulated network, in memory: no socket of the machine. The secrets
// searched for: the server's key, every traffic secret with its key and IV
// and DTLS 1.2's key blocks as the TLS layer's probe tells them, the
// listeners' cookie keys (read from their state, a white box), and the
// keying material; in a block freed on any thread during the road and its
// collection, and in the managed pages.
#include <sgcl/async/coroutine.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>
#include <src/net/dtls_state.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <string>

using namespace sgcl;
using namespace secret_watch;
namespace tls = sgcl::net::tls;
namespace dtls = sgcl::net::dtls;

namespace {
    string at(const dtls::listener& l) {
        return string("127.0.0.1:" + std::to_string(l.local_endpoint().port()));
    }

    // The listener's cookie keys (the current one and the one before; one
    // never made is zeros, not a secret)
    void add_cookie_keys(Known& k, const dtls::listener& l) {
        auto& st = *net::dtls::detail::DtlsAccess::state(l);
        std::lock_guard<std::mutex> g(st.lock);
        for (const auto& key : st.keys) {
            bool zero = true;
            for (uint8_t b : key) {
                zero = zero && b == 0;
            }
            if (!zero) {
                k.add("cookie key", key, sizeof key);
            }
        }
    }

    struct Used {
        size_t messages = 0;
        bool exported = false;
    };

    // An association used at both ends: a message each way in each form,
    // the keying material (equal), the getters and deadlines, then closed
    SGCL_NOINLINE void use(const dtls::connection& c, const dtls::connection& s, Known& k, Used& u) {
        const vector<byte> ping(16, byte('p'));
        vector<byte> room(2048);
        EXPECT_TRUE(c.send(span<const byte>(ping.data(), ping.size())).has_value());
        auto n = s.receive(span<byte>(room.data(), room.size()));
        u.messages += n && *n == ping.size() ? 1 : 0;
        EXPECT_TRUE(async::spawn(s.async_send(ping.as_slice())).wait().has_value());
        n = async::spawn(c.async_receive(room.as_slice())).wait();
        u.messages += n && *n == ping.size() ? 1 : 0;
        auto a = c.export_keying_material("EXTRACTOR-dtls_srtp", span<const byte>(), 32);
        auto b = s.export_keying_material("EXTRACTOR-dtls_srtp", span<const byte>(), 32);
        if (a && b && std::memcmp(a->as_span().data(), b->as_span().data(), 32) == 0) {
            k.add("exported", a->as_span());
            u.exported = true;
        }
        EXPECT_FALSE(c.export_keying_material("", span<const byte>(), 0).has_value());   // refused: no length
        EXPECT_GT(c.max_message_size(), 0u);
        EXPECT_EQ(c.remote_endpoint().port(), s.local_endpoint().port());
        EXPECT_EQ(c.srtp_profile(), s.srtp_profile());
        EXPECT_EQ(c.state().version, s.state().version);
        const time_point later = sgcl::clock::now() + std::chrono::seconds(60);
        c.set_read_deadline(later);
        c.set_write_deadline(later);
        EXPECT_EQ(c.read_deadline(), later);
        EXPECT_EQ(c.write_deadline(), later);
        c.set_read_deadline(time_point());
        c.set_write_deadline(time_point());
        EXPECT_TRUE(bool(c));
        EXPECT_FALSE(c == s);
        EXPECT_TRUE(c.close().has_value());
        EXPECT_TRUE(c.is_closed());
        (void)s.close();
        EXPECT_TRUE(s.is_closed());
        EXPECT_FALSE(c.export_keying_material("EXTRACTOR-dtls_srtp", span<const byte>(), 32).has_value());   // closed: zeroed
    }
}

// Every form of the client against every form of the listener, DTLS 1.3
// and 1.2, a handshake refused half-way (the client trusts another CA), and
// the empty handles and their comparisons
TEST(NetDtlsSecretsWatch_Tests, AssociationsLeaveNoSecretBehind) {
    Pki pki;
    const Pki::Leaf leaf = pki.leaf("watch.test");
    Pki stranger;
    net::simulated_network sim;
    sim.install();
    Known k;
    Scalar(leaf.key).add_to(k, "server key");
    Used u;
    size_t made = 0;
    const Outcome o = run(k, true, [&] {
        auto id = value_of(tls::identity::from_key(leaf.chain, leaf.key));
        tls::config sc;
        sc.identities = {id};
        tls::config cc13;
        cc13.server_name = "watch.test";
        cc13.roots = pki.pool;
        tls::config cc12 = cc13;
        cc12.max_version = tls::version::tls12;
        dtls::options opts;
        opts.srtp_profiles = {0x0001, 0x0007};
        vector<dtls::listener> listeners;
        listeners.push_back(value_of(dtls::listen("127.0.0.1:0", sc, opts)));
        listeners.push_back(value_of(dtls::listen(value_of(net::udp::bind("127.0.0.1:0")), sc, opts)));
        listeners.push_back(value_of(async::spawn(dtls::async_listen(string("127.0.0.1:0"), sc, opts)).wait()));
        // connect (1.3) to the first, async_connect (1.2) to the second,
        // client over a socket (1.3) to the third, async_client (1.2) to the
        // first again
        auto c1 = dtls::connect(at(listeners[0]), cc13, opts);
        auto s1 = listeners[0].accept();
        auto c2 = async::spawn(dtls::async_connect(at(listeners[1]), cc12, opts)).wait();
        auto s2 = async::spawn(listeners[1].async_accept()).wait();
        auto c3 = dtls::client(value_of(net::udp::connect(at(listeners[2]))), cc13, opts);
        auto s3 = listeners[2].accept();
        auto c4 = async::spawn(dtls::async_client(value_of(net::udp::connect(at(listeners[0]))), cc12, opts)).wait();
        auto s4 = listeners[0].accept();
        for (auto* p : {&c1, &c2, &c3, &c4, &s1, &s2, &s3, &s4}) {
            EXPECT_TRUE(p->has_value()) << (*p ? "" : p->error().message().as_string_view());
        }
        for (const auto& l : listeners) {
            add_cookie_keys(k, l);
        }
        if (c1 && s1 && c2 && s2 && c3 && s3 && c4 && s4) {
            made = 4;
            EXPECT_EQ(c1->state().version, tls::version::tls13);
            EXPECT_EQ(c2->state().version, tls::version::tls12);
            use(*c1, *s1, k, u);
            use(*c2, *s2, k, u);
            use(*c3, *s3, k, u);
            use(*c4, *s4, k, u);
        }
        // refused half-way: the server's chain not under the client's roots
        tls::config lost = cc13;
        lost.roots = stranger.pool;
        EXPECT_FALSE(dtls::connect(at(listeners[1]), lost, opts).has_value());
        // the empty handles
        dtls::connection none;
        dtls::listener nobody;
        EXPECT_FALSE(bool(none));
        EXPECT_FALSE(bool(nobody));
        EXPECT_TRUE(none == dtls::connection());
        EXPECT_TRUE(nobody == dtls::listener());
        EXPECT_FALSE(listeners[0] == listeners[1]);
        for (auto& l : listeners) {
            EXPECT_TRUE(l.close().has_value());
            EXPECT_TRUE(l.is_closed());
        }
        id.close();
    });
    EXPECT_EQ(made, 4u);
    EXPECT_EQ(u.messages, 8u);
    EXPECT_EQ(k.parts_of("exported"), 4u);
    EXPECT_GE(k.parts_of("cookie key"), 3u);
    EXPECT_GE(k.parts_of("traffic secret"), 4u);   // DTLS 1.3's, both associations
    EXPECT_GE(k.parts_of("derived secret"), 4u);   // DTLS 1.2's key blocks and master secrets
    expect_clean("dtls's associations and listeners", k, o);
}

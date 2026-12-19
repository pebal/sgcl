//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net::tls under the watch (package 1349; RULES 3.17,
// section 13 point 3; net_secret_watch.h): an identity's key read from each
// of its forms, refused, and closed; an ECH key made, read back, opening a
// hello, and closed; the ticket keys made, rotated, sealing and opening a
// ticket, and closed; handshakes of TLS 1.3 and 1.2 at both ends (the
// blocking and the task forms, a client certificate, a session resumed, the
// keying material exported), one that fails half-way and a connection whose
// transport closes under a read; the listeners and connects; the key log.
// Every exchange runs between the library's own client and server over the
// simulated network, in memory: no socket of the machine. The secrets each
// watch searches for are the keys the test made, those the TLS layer's
// probe tells as the handshakes make them (each traffic secret with its key
// and IV, the resumption master secrets, the tickets' PSKs, the ticket keys,
// TLS 1.2's pre-master and master secrets and key blocks), the keying
// material, and the passwords; each in a block freed on any thread during
// the road and its collection, and in the managed pages.
#include <sgcl/async/coroutine.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

using namespace sgcl;
using namespace secret_watch;
namespace tls = sgcl::net::tls;

namespace {
    // The simulated network installed, a TCP listener of the main host on it
    struct Network {
        net::simulated_network sim;
        optional<net::listener> tcp;

        Network() {
            sim.install();
            tcp = value_of(net::tcp::listen("127.0.0.1:0"));
        }

        ~Network() {
            if (tcp) {
                (void)tcp->close();
            }
        }

        string address() const {
            return string("127.0.0.1:" + std::to_string(tcp->local_endpoint().port()));
        }

        // A TCP pair: the client's end connected, the server's accepted
        pair<net::connection, net::connection> pair_of() const {
            auto c = value_of(net::tcp::connect(address()));
            auto s = value_of(tcp->accept());
            return pair<net::connection, net::connection>(c, s);
        }
    };

    async::task<bool> read_fails(net::connection s) {
        auto line = co_await s.async_read_line();
        co_return !line || !*line;
    }

    struct Exchange {
        bool done = false;
        bool resumed = false;
        bool exported = false;
    };

    // One exchange: the client's handshake on this thread and the server's
    // in a task (client_here), or the other way; a line each way (the
    // client's read takes the server's tickets), the keying material of both
    // ends (equal) named to the watch, both ends closed
    SGCL_NOINLINE Exchange exchange(const Network& n, const tls::config& sc, const tls::config& cc, bool client_here, Known& k) {
        Exchange x;
        auto [t, u] = n.pair_of();
        auto [c, s] = [&] {
            if (client_here) {
                auto st = async::spawn(tls::async_server(u, sc));
                auto cr = tls::client(t, cc);
                return std::make_pair(std::move(cr), st.wait());
            }
            auto ct = async::spawn(tls::async_client(t, cc));
            auto sr = tls::server(u, sc);
            return std::make_pair(ct.wait(), std::move(sr));
        }();
        EXPECT_TRUE(c.has_value()) << (c ? "" : c.error().message().as_string_view());
        EXPECT_TRUE(s.has_value()) << (s ? "" : s.error().message().as_string_view());
        if (!c || !s) {
            return x;
        }
        EXPECT_TRUE(c->write(string("ping\n")).has_value());
        auto line = s->read_line();
        EXPECT_TRUE(line && *line && (*line)->as_string_view() == "ping");
        EXPECT_TRUE(s->write(string("pong\n")).has_value());
        line = c->read_line();
        EXPECT_TRUE(line && *line && (*line)->as_string_view() == "pong");
        auto a = tls::export_keying_material(*c, "EXPERIMENTAL secret watch", bytes_of("context"), 32);
        auto b = tls::export_keying_material(*s, "EXPERIMENTAL secret watch", bytes_of("context"), 32);
        if (a && b && a->size() == 32 && std::memcmp(a->as_span().data(), b->as_span().data(), 32) == 0) {
            k.add("exported", a->as_span());
            x.exported = true;
        }
        x.resumed = tls::state_of(*c)->resumed;
        EXPECT_TRUE(c->close().has_value());
        (void)s->close();
        x.done = true;
        return x;
    }

    // A handshake that fails half-way: the client trusts another CA, so it
    // refuses the server's chain after both ends installed their handshake
    // keys; both answer the failure
    SGCL_NOINLINE void refused(const Network& n, const tls::config& sc, const tls::config& cc) {
        auto [t, u] = n.pair_of();
        auto st = async::spawn(tls::async_server(u, sc));
        auto c = tls::client(t, cc);
        auto s = st.wait();
        EXPECT_FALSE(c.has_value());
        EXPECT_FALSE(s.has_value());
    }

    // A connection whose transport is closed under the server's read, no
    // close_notify: the server's read fails, its keys go with the failure
    SGCL_NOINLINE void cut(const Network& n, const tls::config& sc, const tls::config& cc) {
        auto [t, u] = n.pair_of();
        auto st = async::spawn(tls::async_server(u, sc));
        auto c = tls::client(t, cc);
        auto s = st.wait();
        ASSERT_TRUE(c && s);
        auto reading = async::spawn(read_fails(*s));
        (void)t.close();
        EXPECT_TRUE(reading.wait());
        (void)c->close();
        (void)s->close();
    }

    tls::config server_config(const Pki& pki, const tls::identity& id) {
        tls::config sc;
        sc.identities = {id};
        sc.client_roots = pki.pool;
        return sc;
    }

    tls::config client_config(const Pki& pki) {
        tls::config cc;
        cc.server_name = "watch.test";
        cc.roots = pki.pool;
        return cc;
    }
}

// --- the identity --------------------------------------------------------

// Every reader of an identity (PEM, PEM under a password, PKCS #12 read and
// in one line, a key the program holds, the three constructors), its
// refusals (another certificate's key, a wrong password, a key that does
// not read, a file under another password, a constructor's throw), the
// holder's own getters and staple, and close() of each: the key's scalar
// (both byte orders) and the password nowhere
TEST(NetTlsSecretsWatch_Tests, IdentityReadersLeaveNoKeyBehind) {
    Pki pki;
    const Pki::Leaf mine = pki.leaf("watch.test");
    const Pki::Leaf other = pki.leaf("other.test");
    const Scalar s(mine.key);
    const crypto::secret_text password("a password of the identity watch");
    const crypto::secret_text key_pem = mine.key.to_pem();
    const string sealed_pem = mine.key.to_pem(password.as_span());   // ciphertext, a string
    const vector<byte> p12 = crypto::pkcs12::encode(mine.key, mine.chain, password.as_span(), {.iterations = 1});
    Known k;
    s.add_to(k, "identity key");
    k.add("password", password.as_string_view());
    size_t made = 0;
    const Outcome o = run(k, false, [&] {
        vector<tls::identity> ids;
        auto keep = [&](expected<tls::identity, io::error> r) {
            EXPECT_TRUE(r.has_value()) << (r ? "" : r.error().message().as_string_view());
            if (r) {
                ids.push_back(*r);
            }
        };
        keep(tls::identity::from_pem(mine.chain_pem, key_pem.as_span()));
        keep(tls::identity::from_pem(mine.chain_pem, sealed_pem.as_span(), password.as_span()));
        auto file = crypto::pkcs12::parse(span<const byte>(p12.data(), p12.size()), password.as_span());
        ASSERT_TRUE(file.has_value());
        keep(tls::identity::from_pkcs12(*file));
        keep(tls::identity::from_pkcs12(p12.as_slice(), password.as_span()));
        keep(tls::identity::from_key(mine.chain, mine.key));
        ids.push_back(tls::identity(*file));
        ids.push_back(tls::identity(mine.chain_pem, key_pem.as_span()));
        ids.push_back(tls::identity(mine.chain_pem, sealed_pem.as_span(), password.as_span()));
        made = ids.size();
        // the holder's own: the chain and the staple, no secret
        for (const auto& id : ids) {
            EXPECT_EQ(id.certificates().size(), 1u);
            EXPECT_TRUE(id.ocsp_staple().empty());
        }
        EXPECT_TRUE(ids[0].set_ocsp_staple(span<const byte>()).has_value());   // empty: cleared
        EXPECT_FALSE(ids[0].set_ocsp_staple(bytes_of("not an OCSP response")).has_value());
        // refused
        EXPECT_FALSE(tls::identity::from_pem(other.chain_pem, key_pem.as_span()).has_value());
        EXPECT_FALSE(tls::identity::from_pem(mine.chain_pem, sealed_pem.as_span(), bytes_of("another password of the watch")).has_value());
        EXPECT_FALSE(tls::identity::from_pem(mine.chain_pem, bytes_of("-----BEGIN PRIVATE KEY-----\nMIGHAgEAMBMGByqGSM49AgEGCCqGSM49\n-----END PRIVATE KEY-----\n")).has_value());
        EXPECT_FALSE(tls::identity::from_key(other.chain, mine.key).has_value());
        EXPECT_FALSE(tls::identity::from_pkcs12(p12.as_slice(), bytes_of("another password of the watch")).has_value());
        EXPECT_THROW((void)tls::identity(other.chain_pem, key_pem.as_span()), std::invalid_argument);
        // the end of their work: every key zeroed now, the file's too
        for (auto& id : ids) {
            id.close();
        }
        file->close();
    });
    EXPECT_EQ(made, 8u);
    expect_clean("tls::identity's readers", k, o);
}

// --- ECH ---------------------------------------------------------------------

// Two keys made (each form of generate), one read back from its bytes, one
// refused (another config's key), the getters, a handshake whose hello the
// server opens with the key, then close(): the HPKE private keys nowhere,
// and private_key() refused after it
TEST(NetTlsSecretsWatch_Tests, EchKeysLeaveNoKeyBehind) {
    Pki pki;
    const Pki::Leaf front = pki.leaf("public.test");
    const Pki::Leaf hidden = pki.leaf("secret.test");
    Network n;
    Known k;
    bool accepted = false;
    const Outcome o = run(k, true, [&] {
        auto key = tls::ech_key::generate("public.test");
        auto second = tls::ech_key::generate("public.test", tls::ech_key::options{.config_id = 7, .retry = false});
        {
            const crypto::secret_bytes a = key.private_key();
            const crypto::secret_bytes b = second.private_key();
            k.add("ech key", a.as_span());
            k.add("ech key", b.as_span());
            const vector<byte> config = key.config();
            auto again = tls::ech_key::from_bytes(span<const byte>(config.data(), config.size()), a.as_span());
            ASSERT_TRUE(again.has_value());
            EXPECT_EQ(again->config_id(), key.config_id());
            again->close();
            const vector<byte> other = second.config();
            EXPECT_FALSE(tls::ech_key::from_bytes(span<const byte>(other.data(), other.size()), a.as_span()).has_value());
            EXPECT_FALSE(tls::ech_key::from_bytes(bytes_of("not a config"), a.as_span()).has_value());
        }
        EXPECT_EQ(second.config_id(), 7);
        EXPECT_EQ(key.public_name().as_string_view(), "public.test");
        EXPECT_TRUE(key.retry());
        EXPECT_FALSE(second.retry());
        EXPECT_FALSE(tls::ech_config_list({key, second}).empty());
        // a hello sealed to the key, opened by the server
        tls::config sc;
        sc.identities = {value_of(tls::identity::from_key(front.chain, front.key)), value_of(tls::identity::from_key(hidden.chain, hidden.key))};
        sc.ech_keys = {key};
        tls::config cc;
        cc.server_name = "secret.test";
        cc.roots = pki.pool;
        cc.ech_config_list = tls::ech_config_list({key});
        auto [t, u] = n.pair_of();
        auto st = async::spawn(tls::async_server(u, sc));
        auto c = tls::client(t, cc);
        auto s = st.wait();
        ASSERT_TRUE(c && s);
        accepted = tls::state_of(*c)->ech_accepted;
        (void)c->close();
        (void)s->close();
        key.close();
        second.close();
        EXPECT_THROW((void)key.private_key(), std::logic_error);
        for (auto& id : sc.identities) {
            id.close();
        }
    });
    EXPECT_TRUE(accepted);
    EXPECT_EQ(k.parts_of("ech key"), 2u);
    EXPECT_GE(k.parts_of("traffic secret"), 4u);
    expect_clean("tls::ech_key", k, o);
}

// --- the ticket keys -----------------------------------------------------------

// Keys made (the probe tells each as it is made) and rotated, a ticket
// sealed under the current key and a session resumed by it, then close():
// a third handshake is a full one; the ticket keys, the resumption secrets
// and the tickets' PSKs nowhere
TEST(NetTlsSecretsWatch_Tests, TicketKeysLeaveNoKeyBehind) {
    Pki pki;
    const Pki::Leaf leaf = pki.leaf("watch.test");
    Network n;
    Known k;
    Exchange first, second, third;
    const Outcome o = run(k, true, [&] {
        auto id = value_of(tls::identity::from_key(leaf.chain, leaf.key));
        tls::ticket_keys keys;
        keys.rotate();
        tls::config sc = server_config(pki, id);
        sc.ticket_keys = keys;
        tls::config cc = client_config(pki);
        cc.session_cache = tls::session_cache();
        first = exchange(n, sc, cc, true, k);
        second = exchange(n, sc, cc, false, k);
        keys.close();
        keys.rotate();   // nothing after close()
        third = exchange(n, sc, cc, true, k);
        cc.session_cache->clear();
        id.close();
    });
    EXPECT_TRUE(first.done && second.done && third.done);
    EXPECT_FALSE(first.resumed);
    EXPECT_TRUE(second.resumed);
    EXPECT_FALSE(third.resumed);
    EXPECT_GE(k.parts_of("derived secret"), 4u);   // two ticket keys and a rotated one, the resumption secrets, the PSKs
    expect_clean("tls::ticket_keys", k, o);
}

// --- handshakes ------------------------------------------------------------------

namespace {
    // The handshakes of one version: a client certificate asked for and
    // sent, the client's blocking form against the server's task and the
    // other way, the second resuming the first's session; a handshake
    // refused half-way; a transport cut under a read
    SGCL_NOINLINE void handshakes(tls::version v, const char* what) {
        Pki pki;
        const Pki::Leaf server_leaf = pki.leaf("watch.test");
        const Pki::Leaf client_leaf = pki.leaf("client.test");
        Pki stranger;
        Network n;
        Known k;
        Scalar(server_leaf.key).add_to(k, "server key");
        Scalar(client_leaf.key).add_to(k, "client key");
        Exchange first, second;
        const Outcome o = run(k, true, [&] {
            auto sid = value_of(tls::identity::from_key(server_leaf.chain, server_leaf.key));
            auto cid = value_of(tls::identity::from_key(client_leaf.chain, client_leaf.key));
            tls::config sc = server_config(pki, sid);
            sc.client_auth = tls::client_auth::require;
            tls::config cc = client_config(pki);
            cc.identities = {cid};
            cc.max_version = v;
            cc.session_cache = tls::session_cache();
            first = exchange(n, sc, cc, true, k);
            second = exchange(n, sc, cc, false, k);
            tls::config lost = cc;
            lost.roots = stranger.pool;
            lost.session_cache.reset();
            refused(n, sc, lost);
            tls::config fresh = cc;
            fresh.session_cache.reset();
            cut(n, sc, fresh);
            cc.session_cache->clear();
            sid.close();
            cid.close();
        });
        EXPECT_TRUE(first.done && first.exported) << what;
        EXPECT_TRUE(second.done && second.exported) << what;
        EXPECT_FALSE(first.resumed) << what;
        EXPECT_TRUE(second.resumed) << what;
        EXPECT_EQ(k.parts_of("exported"), 2u) << what;
        if (v == tls::version::tls13) {
            EXPECT_GE(k.parts_of("traffic secret"), 8u) << what;   // four a handshake, the resumed one's apart
        } else {
            EXPECT_GE(k.parts_of("derived secret"), 6u) << what;   // the pre-master and master secrets, the key blocks
        }
        expect_clean(what, k, o);
    }
}

// client, async_client, server, async_server and export_keying_material,
// TLS 1.3
TEST(NetTlsSecretsWatch_Tests, Tls13HandshakesLeaveNoSecretBehind) {
    handshakes(tls::version::tls13, "TLS 1.3's handshakes");
}

// The same of TLS 1.2 (the client kept to it)
TEST(NetTlsSecretsWatch_Tests, Tls12HandshakesLeaveNoSecretBehind) {
    handshakes(tls::version::tls12, "TLS 1.2's handshakes");
}

// listen of an address, of the program's listener and its task form;
// connect and its task form: a handshake each
TEST(NetTlsSecretsWatch_Tests, ListenersAndConnectsLeaveNoSecretBehind) {
    Pki pki;
    const Pki::Leaf leaf = pki.leaf("watch.test");
    Network n;
    Known k;
    Scalar(leaf.key).add_to(k, "server key");
    size_t served = 0;
    const Outcome o = run(k, true, [&] {
        auto id = value_of(tls::identity::from_key(leaf.chain, leaf.key));
        const tls::config sc = server_config(pki, id);
        const tls::config cc = client_config(pki);
        auto inner = value_of(net::tcp::listen("127.0.0.1:0"));
        vector<net::listener> listeners;
        listeners.push_back(value_of(tls::listen("127.0.0.1:0", sc)));
        listeners.push_back(value_of(tls::listen(inner, sc)));
        listeners.push_back(value_of(async::spawn(tls::async_listen(string("127.0.0.1:0"), sc)).wait()));
        bool blocking = true;
        for (auto& l : listeners) {
            const string at = string("127.0.0.1:" + std::to_string(l.local_endpoint().port()));
            auto c = blocking ? tls::connect(at, cc) : async::spawn(tls::async_connect(at, cc)).wait();
            blocking = !blocking;
            EXPECT_TRUE(c.has_value()) << (c ? "" : c.error().message().as_string_view());
            auto s = l.accept();
            if (c && s) {
                EXPECT_TRUE(c->write(string("ping\n")).has_value());
                auto line = s->read_line();
                served += line && *line ? 1 : 0;
                auto a = tls::export_keying_material(*c, "EXPERIMENTAL secret watch", span<const byte>(), 32);
                if (a) {
                    k.add("exported", a->as_span());
                }
                (void)c->close();
                (void)s->close();
            }
            (void)l.close();
        }
        (void)inner.close();
        id.close();
    });
    EXPECT_EQ(served, 3u);
    EXPECT_EQ(k.parts_of("exported"), 3u);
    expect_clean("tls::listen and tls::connect", k, o);
}

// --- the key log -----------------------------------------------------------------

namespace {
    // The program's key log: its lines copied into static storage of its
    // own, so that what the library leaves of them is the library's
    struct Log {
        inline static char text[8192] = {};
        inline static std::atomic<size_t> used = 0;
    };
}

// config::key_log at both ends of a handshake of each version: the lines
// reach the program's writer (a control), and the secrets they carry, in
// hex, lie nowhere else
TEST(NetTlsSecretsWatch_Tests, KeyLogLeavesNoSecretBehind) {
    Pki pki;
    const Pki::Leaf leaf = pki.leaf("watch.test");
    Network n;
    Known k;
    Log::used = 0;
    const Outcome o = run(k, true, [&] {
        auto id = value_of(tls::identity::from_key(leaf.chain, leaf.key));
        io::writer log([](span<const byte> d) {
            const size_t at = Log::used.fetch_add(d.size());
            if (at + d.size() <= sizeof Log::text) {
                std::memcpy(Log::text + at, d.data(), d.size());
            }
        });
        tls::config sc = server_config(pki, id);
        sc.key_log = log;
        tls::config cc = client_config(pki);
        cc.key_log = log;
        (void)exchange(n, sc, cc, true, k);
        cc.max_version = tls::version::tls12;
        (void)exchange(n, sc, cc, false, k);
        id.close();
    });
    const std::string_view text(Log::text, std::min(Log::used.load(), sizeof Log::text));
    EXPECT_NE(text.find("CLIENT_TRAFFIC_SECRET_0 "), std::string_view::npos);
    EXPECT_NE(text.find("CLIENT_RANDOM "), std::string_view::npos);
    crypto::detail::secure_zero(Log::text, sizeof Log::text);
    expect_clean("tls::config::key_log", k, o);
}

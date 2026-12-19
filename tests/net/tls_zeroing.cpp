//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The zeroing probe of the TLS connection (ZeroingProbe, record.h): every
// traffic secret the connections take (install and KeyUpdate) is recorded
// with the key and IV made of it, and every block the record layer lets go
// of — a record's block given back to its list, a buffer, the connection's
// block of secrets after its destructor, before its memory is freed — is
// searched for them. Our client and our server over the loopback exchange
// lines and a record larger than the reader's buffer, close, and are
// collected: no secret, key or IV is left in any block. The exchange is made
// twice, the second resuming the first's session (a cache on the client),
// and the secrets of resumption (the derived hook: the resumption master
// secrets, the tickets' PSKs, the ticket key) are searched for too.
#include <tests/types.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>
#include <tests/source_root.h>

#include <sgcl/net/tls.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace tls = sgcl::net::tls;

namespace {
    using bytes_t = std::vector<uint8_t>;

    struct Seen {
        std::mutex lock;
        std::vector<bytes_t> secrets;   // the traffic secrets, their keys and IVs
        size_t installs = 0, blocks = 0, connection_blocks = 0, found = 0, derived = 0;
    };

    Seen& seen() {
        static Seen s;
        return s;
    }

    void on_derived(const void* p, size_t n) {
        auto& z = seen();
        std::lock_guard<std::mutex> g(z.lock);
        z.secrets.emplace_back(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
        ++z.derived;
    }

    void on_install(tls::detail::Cipher c, const tls::detail::Secret& s) {
        auto& z = seen();
        std::lock_guard<std::mutex> g(z.lock);
        ++z.installs;
        z.secrets.emplace_back(s.bytes, s.bytes + s.size);
        tls::detail::TrafficKeys keys;
        tls::detail::traffic_keys(tls::detail::hash_of(c), keys, s, tls::detail::key_size(c));
        z.secrets.emplace_back(keys.key, keys.key + keys.key_size);
        z.secrets.emplace_back(keys.iv, keys.iv + 12);
    }

    size_t occurrences(const uint8_t* p, size_t n, const std::vector<bytes_t>& patterns) {
        size_t hits = 0;
        for (auto& pat : patterns) {
            if (std::search(p, p + n, pat.begin(), pat.end()) != p + n) {
                ++hits;
            }
        }
        return hits;
    }

    void on_release(const void* p, size_t n, tls::detail::ZeroingProbe::Kind k) {
        auto& z = seen();
        std::lock_guard<std::mutex> g(z.lock);
        ++z.blocks;
        if (k == tls::detail::ZeroingProbe::connection_block) {
            ++z.connection_blocks;
        }
        z.found += occurrences(static_cast<const uint8_t*>(p), n, z.secrets);
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // One exchange over our client and server, everything dropped at its end
    SGCL_NOINLINE void exchange(const net::listener& l, const tls::config& scfg, const tls::config& ccfg) {
        std::string served;
        std::thread server([&] {
            auto a = l.accept();
            if (!a) {
                return;
            }
            auto s = tls::server(*a, scfg);
            if (!s) {
                return;
            }
            // a line, then 40 000 bytes read 100 at a time (a record larger
            // than the reader's buffer: the plaintext block), then the end
            auto line = s->read_line();
            if (line && *line) {
                served = std::string((*line)->as_string_view());
            }
            (void)s->write(sgcl::string("reply\n"));
            byte buf[100];
            size_t total = 0;
            while (total < 40000) {
                auto n = s->read(buf);
                if (!n || *n == 0) {
                    break;
                }
                total += *n;
            }
            (void)s->read(buf);   // the close_notify
            (void)s->close();
        });
        // (the blocking connect to an endpoint and the handshake on this
        // thread: no worker's stack keeps a word of the connection)
        auto t = net::tcp::connect(l.local_endpoint());
        ASSERT_TRUE(t.has_value());
        auto c = tls::client(*t, ccfg);
        ASSERT_TRUE(c.has_value());
        ASSERT_TRUE(c->write(sgcl::string("hello\n")).has_value());
        auto reply = c->read_line();
        ASSERT_TRUE(reply && *reply);
        ASSERT_TRUE(c->write(sgcl::string(std::string(40000, 'k'))).has_value());
        (void)c->close();
        server.join();
        EXPECT_EQ(served, "hello");
    }

    // Two exchanges, the second resumed (TLS 1.2 when the client is kept to it)
    SGCL_NOINLINE void exchanges(bool tls12) {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l.has_value());
        tls::config scfg;
        scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        ccfg.session_cache = tls::session_cache();
        if (tls12) {
            ccfg.max_version = tls::version::tls12;
        }
        exchange(*l, scfg, ccfg);
        exchange(*l, scfg, ccfg);
        (void)l->close();
    }
}

TEST(TlsZeroing, NoSecretLeftInTheBlocksAConnectionLetsGo) {
    // the probe finds what it looks for (a control)
    {
        bytes_t secret = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        bytes_t block(64, 0);
        std::copy(secret.begin(), secret.end(), block.begin() + 20);
        EXPECT_EQ(occurrences(block.data(), block.size(), {secret}), 1u);
        std::fill(block.begin(), block.end(), 0);
        EXPECT_EQ(occurrences(block.data(), block.size(), {secret}), 0u);
    }
    auto& z = seen();
    // the connections of the tests before collected first: counted apart
    // from this test's two (every block is searched all the same)
    tls::detail::ZeroingProbe::released.store(&on_release);
    size_t before = 0;
    for (int i = 0; i < 100; ++i) {
        collector::clear_stack();
        collector::force_collect(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::lock_guard<std::mutex> g(z.lock);
        if (i >= 5 && z.connection_blocks == before) {
            break;
        }
        before = z.connection_blocks;
    }
    {
        std::lock_guard<std::mutex> g(z.lock);
        z.connection_blocks = 0;
    }
    tls::detail::ZeroingProbe::installed.store(&on_install);
    tls::detail::ZeroingProbe::released.store(&on_release);
    tls::detail::ZeroingProbe::derived.store(&on_derived);
    std::thread([] { exchanges(false); }).join();   // its stack gone with it
    // the connections collected: their blocks of secrets released (a
    // collection each 20 ms until the blocks the checks below want are in;
    // 1500 rounds, 30 s, a net, not a measure)
    for (int i = 0; i < 1500; ++i) {
        collector::clear_stack();
        collector::force_collect(true);
        {
            std::lock_guard<std::mutex> g(z.lock);
            if (z.connection_blocks >= 4 && z.blocks >= 8) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    tls::detail::ZeroingProbe::installed.store(nullptr);
    tls::detail::ZeroingProbe::released.store(nullptr);
    tls::detail::ZeroingProbe::derived.store(nullptr);
    std::lock_guard<std::mutex> g(z.lock);
    // both sides, both connections: handshake read and write, application read and write
    EXPECT_GE(z.installs, 16u);
    EXPECT_GE(z.derived, 9u);              // two resumption master secrets and two PSKs a side, a ticket key
    EXPECT_GE(z.connection_blocks, 4u);   // the clients' and the servers', after their collection
    EXPECT_GE(z.blocks, 8u);
    EXPECT_EQ(z.found, 0u) << "a secret, a key or an IV left in a block a connection let go of";
}

// The same of TLS 1.2 at both ends (the server's 1.2, the client's): the
// ECDHE pre-master secret, the master secret (of the full handshake and of
// the ticket resumed), each direction's key and IV (install12), the
// client's session and the ticket key are searched for in every block the
// connections let go of
TEST(TlsZeroing, NoSecretOf12LeftInTheBlocksAConnectionLetsGo) {
    auto& z = seen();
    tls::detail::ZeroingProbe::released.store(&on_release);
    size_t before = 0;
    for (int i = 0; i < 100; ++i) {   // the connections of the tests before collected first
        collector::clear_stack();
        collector::force_collect(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::lock_guard<std::mutex> g(z.lock);
        if (i >= 5 && z.connection_blocks == before) {
            break;
        }
        before = z.connection_blocks;
    }
    {
        std::lock_guard<std::mutex> g(z.lock);
        z.secrets.clear();
        z.installs = z.blocks = z.connection_blocks = z.found = z.derived = 0;
    }
    tls::detail::ZeroingProbe::installed.store(&on_install);
    tls::detail::ZeroingProbe::released.store(&on_release);
    tls::detail::ZeroingProbe::derived.store(&on_derived);
    std::thread([] { exchanges(true); }).join();
    for (int i = 0; i < 1500; ++i) {   // 30 s, a net
        collector::clear_stack();
        collector::force_collect(true);
        {
            std::lock_guard<std::mutex> g(z.lock);
            if (z.connection_blocks >= 4 && z.blocks >= 8) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    tls::detail::ZeroingProbe::installed.store(nullptr);
    tls::detail::ZeroingProbe::released.store(nullptr);
    tls::detail::ZeroingProbe::derived.store(nullptr);
    std::lock_guard<std::mutex> g(z.lock);
    // the full handshake: the server's pre-master and master, two keys a
    // side, the client's session, the ticket key (8); the resumed one: the
    // server's master of the ticket, two keys a side, the client's session
    // kept again (6)
    EXPECT_GE(z.derived, 14u);
    EXPECT_EQ(z.installs, 0u);   // no 1.3 traffic secret
    EXPECT_GE(z.connection_blocks, 4u);
    EXPECT_GE(z.blocks, 8u);
    EXPECT_EQ(z.found, 0u) << "a secret, a key or an IV of 1.2 left in a block a connection let go of";
}

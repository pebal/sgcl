//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// No freed block holds a secret of net::ssh (RULES 3.17, §13 point 3, DESIGN
// 1040): the freed-block watch (freed_watch.h) over every block the program's
// operator delete frees, on every thread, while each step runs.
//  - A private key's file (to_openssh, with and without a passphrase; save)
//    and an agent's add request: the key's secret bytes, their base64 in the
//    unencrypted file, the passphrase (module review C2: a vector's growth
//    freed a block with the Ed25519 seed).
//  - A connection's packet buffers (fix-list 991): a password login and a
//    known payload in an SSH_MSG_IGNORE (which the reader drops, so that its
//    plaintext lies only in the transport's buffers), one larger than the
//    read buffer's first block so that the buffer grows; then the
//    connection ended and collected.
#include <tests/net/ssh/helpers.h>
#include <tests/net/ssh/freed_watch.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/core/collector.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/ssh/client_state.h>
#include <src/net/ssh/detail/conn.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace d = sgcl::net::ssh::detail;

namespace {
    // A secret of the key and where it lies in the unencrypted file's blob
    struct Secret {
        std::string name;
        std::vector<unsigned char> bytes;
    };

    std::vector<unsigned char> pattern_bytes(size_t n, unsigned seed) {
        std::vector<unsigned char> b(n);
        uint32_t x = (0x9E3779B9u * (seed + 1)) ^ 0x53534846u;   // "SSHF": bytes no other test makes (package 1618)
        for (auto& c : b) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            c = static_cast<unsigned char>(x);
        }
        return b;
    }

    // The INTEGERs of an RSA key's PKCS #1 DER: version, n, e, d, p, q, ...
    // (the test reads its own key's d and p, to search them)
    std::vector<std::vector<unsigned char>> der_integers(span<const byte> der) {
        std::vector<std::vector<unsigned char>> out;
        const auto* p = reinterpret_cast<const unsigned char*>(der.data());
        size_t at = 0, n = der.size();
        auto length = [&](size_t& len) {
            unsigned char l = p[at++];
            if (l < 0x80) {
                len = l;
                return;
            }
            len = 0;
            for (int i = 0; i < (l & 0x7F); ++i) {
                len = len << 8 | p[at++];
            }
        };
        size_t len;
        ++at;   // SEQUENCE
        length(len);
        while (at < n && p[at] == 0x02) {
            ++at;
            length(len);
            size_t from = at;
            while (len > 1 && p[from] == 0) {   // its sign's zero dropped
                ++from;
                --len;
            }
            out.emplace_back(p + from, p + from + len);
            at = from + len;
        }
        return out;
    }

    // The test's own copies of a key zeroed before they are freed: a block
    // the test let go unzeroed could be taken by the library next, its tail
    // past what the library wrote still holding the test's copy, and the
    // watch reads whole blocks
    template<class C>
    void scrub(C& c) noexcept {
        if (!c.empty()) {
            crypto::detail::secure_zero(c.data(), c.size() * sizeof(c[0]));
        }
    }

    // The file's base64 body, its lines joined (one block, never grown;
    // the caller scrubs it)
    std::string base64_body(span<const byte> text) {
        const std::string_view t(reinterpret_cast<const char*>(text.data()), text.size());
        std::string body;
        body.reserve(t.size());
        size_t from = t.find('\n') + 1;
        size_t end = t.find("-----END");
        for (size_t i = from; i < end; ++i) {
            if (t[i] != '\n') {
                body += t[i];
            }
        }
        return body;
    }

    // Each secret's bytes in windows of 16 every 8, and their base64 in the
    // unencrypted file: the characters that encode the secret's bytes alone,
    // in windows of 12 every 4 (the encoder's one line, and the file's lines
    // wherever a window does not hold a line's end)
    FreedPatterns patterns_of(const std::vector<Secret>& secrets, span<const byte> clear_file) {
        FreedPatterns p;
        std::string b64 = base64_body(clear_file);
        auto blob = encoding::base64::standard.decode(b64);
        for (const auto& s : secrets) {
            p.add_windows(s.bytes.data(), s.bytes.size(), 16, 8);
            if (!blob) {
                continue;
            }
            const auto* bb = reinterpret_cast<const unsigned char*>(blob->data());
            const unsigned char* at = std::search(bb, bb + blob->size(), s.bytes.begin(), s.bytes.end());
            if (at == bb + blob->size()) {
                continue;
            }
            const size_t pos = size_t(at - bb);
            const size_t c0 = (pos + 2) / 3 * 4, c1 = (pos + s.bytes.size()) / 3 * 4;
            for (size_t c = c0; c + 12 <= c1; c += 4) {
                p.add(std::string_view(b64).substr(c, 12));   // in a line of the file too, unless it holds the line's end
            }
        }
        scrub(b64);
        if (blob) {
            scrub(*blob);
        }
        return p;
    }

    struct KeyCase {
        const char* name;
        net::ssh::private_key key;
        std::vector<Secret> secrets;
    };

    sgcl::vector<KeyCase> key_cases() {
        sgcl::vector<KeyCase> out;
        auto seed = pattern_bytes(32, 1);
        auto ed = crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), 32)).value();
        out.push_back({"ed25519", net::ssh::private_key::from_key(ed, "freed-watch ed25519"), {{"seed", seed}}});
        scrub(seed);
        auto d = pattern_bytes(32, 2);
        d[0] &= 0x7F;   // below the order
        auto p256 = crypto::p256::private_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(d.data()), 32)).value();
        out.push_back({"p256", net::ssh::private_key::from_key(p256, "freed-watch p256"), {{"d", d}}});
        scrub(d);
        auto rsa = crypto::rsa::private_key::generate(2048);
        auto der = rsa.to_pkcs1_der();
        auto ints = der_integers(der.as_span());
        std::vector<Secret> rs;
        if (ints.size() >= 6) {
            rs.push_back({"d", ints[3]});
            rs.push_back({"p", ints[4]});
            rs.push_back({"q", ints[5]});
        }
        for (auto& i : ints) {
            scrub(i);
        }
        out.push_back({"rsa", net::ssh::private_key::from_key(rsa, "freed-watch rsa"), rs});
        return out;
    }

    constexpr std::string_view Passphrase = "freed-watch passphrase Qx7!pL2#";

    // The blocks freed by one step that hold a pattern
    template<class F>
    size_t freed_holding(const FreedPatterns& p, F&& step) {
        FreedWatch w(p);
        step();
        w.stop();
        if (FreedWatch::blocks()) {
            std::printf("freed block: %s\n", FreedWatch::last().c_str());
        }
        return FreedWatch::blocks();
    }
}

TEST(SshFreedSecrets, AKeyFileLeavesNoKeyInAFreedBlock) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    auto dir = temp_dir("freed_keys");
    for (auto& kc : key_cases()) {
        ASSERT_FALSE(kc.secrets.empty()) << kc.name;
        const auto clear = kc.key.to_openssh();
        FreedPatterns p = patterns_of(kc.secrets, clear.as_span());
        p.add(Passphrase);
        ASSERT_FALSE(p.full()) << kc.name;
        ASSERT_GT(p.count, 4u) << kc.name;
        // the file read back is the key: the patterns name what it holds
        auto back = net::ssh::private_key::parse(clear.as_span());
        ASSERT_TRUE(back) << kc.name;
        EXPECT_EQ(back->public_key(), kc.key.public_key()) << kc.name;
        EXPECT_EQ(freed_holding(p, [&] { (void)kc.key.to_openssh(); }), 0u) << kc.name << " to_openssh()";
        EXPECT_EQ(freed_holding(p, [&] { (void)kc.key.to_openssh(Passphrase); }), 0u) << kc.name << " to_openssh(passphrase)";
        const std::string path = (dir / (std::string(kc.name) + ".key")).string();
        EXPECT_EQ(freed_holding(p, [&] { ASSERT_TRUE(kc.key.save(path)); }), 0u) << kc.name << " save";
        EXPECT_EQ(freed_holding(p, [&] { ASSERT_TRUE(kc.key.save(path, Passphrase)); }), 0u) << kc.name << " save(passphrase)";
        auto loaded = net::ssh::private_key::load(path, Passphrase);
        ASSERT_TRUE(loaded) << kc.name;
        EXPECT_EQ(loaded->public_key(), kc.key.public_key()) << kc.name;
    }
    std::filesystem::remove_all(dir);
}

// The reader's road (DESIGN 1579): a file read back, and one refused at its
// base64's end (its last character before the end line one outside the
// alphabet, so that the rest was decoded first) and one refused after it (a
// byte of the private section's padding changed): no block freed while the
// file is read holds a key's bytes or their base64 — the text taken out of
// its lines, the bytes decoded, the parts a key is made of (RSA's DER)
TEST(SshFreedSecrets, AKeyFileReadLeavesNoKeyInAFreedBlock) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    for (auto& kc : key_cases()) {
        ASSERT_FALSE(kc.secrets.empty()) << kc.name;
        const auto clear = kc.key.to_openssh();
        FreedPatterns p = patterns_of(kc.secrets, clear.as_span());
        ASSERT_FALSE(p.full()) << kc.name;
        ASSERT_GT(p.count, 4u) << kc.name;
        std::string refused(clear.as_string_view());   // the test's copies, scrubbed before they are freed
        const size_t end = refused.find("-----END");
        refused[end - 2] = '!';
        // the public key outside the sealed section (PROTOCOL.key: the magic
        // of 15 bytes, "none", "none", "", the count, then the key's blob)
        // its last byte changed: the private section is read whole, the key
        // made of it, and then refused against that blob
        std::string late;
        {
            std::string b64 = base64_body(clear.as_span());
            auto blob = encoding::base64::standard.decode(b64);
            ASSERT_TRUE(blob) << kc.name;
            auto* bb = reinterpret_cast<unsigned char*>(blob->data());
            const size_t at = 15 + 8 + 8 + 4 + 4;
            const size_t len = size_t(bb[at]) << 24 | size_t(bb[at + 1]) << 16 | size_t(bb[at + 2]) << 8 | bb[at + 3];
            bb[at + 4 + len - 1] ^= 1;
            std::string changed(encoding::base64::standard.encode(span<const byte>(blob->data(), blob->size())).as_string_view());
            late.reserve(changed.size() + changed.size() / 70 + 80);
            late = "-----BEGIN OPENSSH PRIVATE KEY-----\n";
            for (size_t i = 0; i < changed.size(); i += 70) {
                late.append(changed, i, 70);
                late += '\n';
            }
            late += "-----END OPENSSH PRIVATE KEY-----\n";
            scrub(b64);
            scrub(*blob);
            scrub(changed);
        }
        const auto read = [&](const std::string& s) {
            return net::ssh::private_key::parse(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        };
        EXPECT_EQ(freed_holding(p, [&] { ASSERT_TRUE(net::ssh::private_key::parse(clear.as_span())); }), 0u) << kc.name << " parse";
        EXPECT_EQ(freed_holding(p, [&] { ASSERT_FALSE(read(refused)); }), 0u) << kc.name << " parse of a base64 refused at its end";
        EXPECT_EQ(freed_holding(p, [&] { ASSERT_FALSE(read(late)); }), 0u) << kc.name << " parse refused after the private section";
        scrub(refused);
        scrub(late);
    }
}

TEST(SshFreedSecrets, AnAgentsAddLeavesNoKeyInAFreedBlock) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    if (!have("/usr/bin/ssh-agent")) {
        GTEST_SKIP() << "no ssh-agent";
    }
    // the agent listening (a connect succeeds), and ended with its
    // directory on every path out of the test
    SshAgent agent("freed_agent");
    ASSERT_TRUE(agent.running) << "ssh-agent did not listen on " << agent.sock;
    {
        auto a = net::ssh::agent::connect(sgcl::string(agent.sock));
        ASSERT_TRUE(a) << text(a.error().message());
        for (auto& kc : key_cases()) {
            const auto clear = kc.key.to_openssh();
            FreedPatterns p = patterns_of(kc.secrets, clear.as_span());
            EXPECT_EQ(freed_holding(p, [&] { ASSERT_TRUE(a->add(kc.key)) << kc.name; }), 0u) << kc.name << " add";
            EXPECT_EQ(freed_holding(p, [&] { ASSERT_TRUE(a->add(kc.key, 60 * second)) << kc.name; }), 0u) << kc.name << " add for a time";
            // a task made and dropped before it ran: its request zeroed too
            EXPECT_EQ(freed_holding(p, [&] { (void)a->async_add(kc.key); }), 0u) << kc.name << " a dropped add";
        }
        auto listed = a->list();
        ASSERT_TRUE(listed);
        EXPECT_EQ(listed->size(), 3u);
        ASSERT_TRUE(a->remove_all());
        EXPECT_TRUE(a->close());
    }
}

namespace {
    constexpr std::string_view LoginPassword = "freed-watch login pw 991 Zq8#vL2!";
    constexpr std::string_view Ignored = "KNOWN-IGNORED-PAYLOAD-991-a7c3e9f1b5d2";

    // An SSH_MSG_IGNORE of `size` bytes of data, the known text at its start
    // and every 4 KiB after (RFC 4253 §11.2)
    d::Bytes ignore_message(size_t size) {
        d::Bytes b(1 + 4 + size, 0);
        b[0] = d::MsgIgnore;
        d::store32(b.data() + 1, uint32_t(size));
        for (size_t at = 0; at + Ignored.size() <= size; at += 4096) {
            std::memcpy(b.data() + 5 + at, Ignored.data(), Ignored.size());
        }
        return b;
    }
}

TEST(SshFreedSecrets, AConnectionsBuffersLeaveNoPlaintextInAFreedBlock) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    FreedPatterns p;
    p.add(LoginPassword);
    p.add(Ignored);
    {
        FreedWatch w(p);
        {
            net::ssh::server srv;
            srv.host_keys = {key("ed25519")};
            srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == LoginPassword; };
            srv.handle([](net::ssh::server_session s) -> async::task<> {
                (void)co_await s.input().async_read_all();
                co_await s.output().async_write(sgcl::string("done"));
                co_await s.async_exit(0);
            });
            LocalServer ls(srv);
            net::ssh::client::options o;
            o.user = "user";
            o.insecure_ignore_host_key = true;
            o.agent = false;
            o.password = crypto::secret_text(LoginPassword);
            o.timeout = 30 * second;
            auto c = net::ssh::client::connect(ls.address(), o);
            ASSERT_TRUE(c) << text(c.error().message());
            // the known payload in packets the server's reader drops: one
            // small, one larger than the read buffer's first 64 KiB (the
            // buffer grows while it comes); each message's own bytes zeroed
            // by the send once sealed, so that only the transports hold it
            auto conn = d::ClientAccess::conn(*c);
            ASSERT_TRUE(d::SshConn::co_send_parts(conn, ignore_message(200), nullptr, 0, true).wait());
            ASSERT_TRUE(d::SshConn::co_send_parts(conn, ignore_message(100 * 1024), nullptr, 0, true).wait());
            ASSERT_TRUE(d::SshConn::co_send_parts(conn, ignore_message(300), nullptr, 0, true).wait());
            auto r = c->run(sgcl::string("x"));
            ASSERT_TRUE(r) << text(r.error().message());
            EXPECT_EQ(text(r->out), "done");
            EXPECT_TRUE(c->close());
        }
        // the connections' states collected: their destructors' net runs
        // under the watch as well
        collector::force_collect(true);
        collector::force_collect(true);
        w.stop();
        EXPECT_GT(FreedWatch::seen(), 0u);
        EXPECT_EQ(FreedWatch::blocks(), 0u) << "freed blocks held the password or the ignored payload: " << FreedWatch::last();
    }
}

// A key exchange's values (the ephemeral private key, the shared secret K)
// are let go when its keys are installed, not kept for the connection's
// life (RULES 3.17; rules_lint K3 at SshConn::_exchange, package 1340): on
// 0100488ec the first exchange's KexExchange stayed in the connection until
// a later exchange replaced it or the connection was collected
TEST(SshFreedSecrets, AKeyExchangeLetsItsSecretsGoWhenItsKeysAreInstalled) {
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == LoginPassword; };
    srv.handle([](net::ssh::server_session s) -> async::task<> {
        (void)co_await s.input().async_read_all();
        co_await s.output().async_write(sgcl::string("done"));
        co_await s.async_exit(0);
    });
    LocalServer ls(srv);
    net::ssh::client::options o;
    o.user = "user";
    o.insecure_ignore_host_key = true;
    o.agent = false;
    o.password = crypto::secret_text(LoginPassword);
    o.timeout = 30 * second;
    auto c = net::ssh::client::connect(ls.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    auto conn = d::ClientAccess::conn(*c);
    EXPECT_EQ(conn->kex_count(), 1u);
    EXPECT_FALSE(conn->holds_exchange()) << "the first exchange's ephemeral key and K kept past its NEWKEYS";
    auto r = c->run(sgcl::string("x"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(text(r->out), "done");
    EXPECT_TRUE(c->close());
}

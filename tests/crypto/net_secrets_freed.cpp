//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net's key readers and the secrets they read (RULES 3.17, DESIGN 971): a
// TSIG key's text (read and written, DESIGN 1014) and a DKIM signer's PEM leave the secret neither in a
// plain block freed during the call nor anywhere in managed memory; the
// input buffers of smtp's and pop3's servers grow without leaving a
// password's line in the block they free (DESIGN 975); socks5's client and
// server leave RFC 1929's password neither in managed memory nor in a
// plain block freed by any thread (DESIGN 999). Here,
// in tests_crypto, because this program's operator new keeps the
// freed-block watch (secret_bytes.cpp, freed_watch.h).
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/detail/gcm_core.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/async/async.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/http/auth.h>
#include <src/net/http/auth_state.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/socks5_server.h>
#include <src/net/pop3/detail/wire.h>
#include <src/net/smtp/detail/machine.h>
#include <tests/managed_scan.h>
#include <tests/types.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/live_heap.h>

#include <gtest/gtest.h>

#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/net/tls.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/crypto/random.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/test_server.h>
#include <sgcl/net/acme/manager.h>
#include <src/net/acme/manager_state.h>
#include <sgcl/net/http/csrf.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/s3/client.h>
#include <sgcl/net/s3/server.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/detail/h2/hpack.h>
#include <sgcl/net/ssh/keys.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls_state.h>
#include <tests/expected_access.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <functional>
#include <iterator>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace sgcl;

namespace {
    // A secret of 33 bytes, its base64 44 characters: past any string kept
    // inline, so that a copy of it would sit in a block of its own
    std::vector<uint8_t> secret_bytes_33() {
        std::vector<uint8_t> b(33);
        for (size_t i = 0; i < b.size(); ++i) {
            b[i] = uint8_t(0x5A ^ (i * 37 + 11));
        }
        return b;
    }

    // The base64 written into plain memory (encode_to): the secret's text never in managed memory
    std::string base64_of(const std::vector<uint8_t>& b) {
        std::string text(encoding::base64::standard.encoded_size(b.size()), '\0');
        const size_t n = encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
        text.resize(n);
        return text;
    }

    // The blocks freed on this thread with the text in them, and the
    // patterns found in managed memory, while f runs
    struct Leaks {
        size_t freed = 0;
        size_t managed = 0;
    };

    template<class F>
    Leaks leaks_of(const std::string& text, std::vector<managed_scan::bytes_t> patterns, F&& f) {
        Leaks l;
        l.managed = managed_scan::found_after(patterns, [&] {
            crypto_test::begin_freed_watch(text.data(), text.size());
            f();
            l.freed = crypto_test::end_freed_watch();
        });
        return l;
    }
}

// tsig_key::parse split the key text into std::string words and a
// std::string secret, and base64-decoded the secret through a managed
// string, none of them zeroed: the secret's text in freed plain blocks and
// in managed memory. Both forms of the text: BIND's key clause and
// nsupdate's [alg:]name:secret
TEST(NetSecretsFreed_Tests, TsigKeyParseLeavesNoSecretBehind) {
    const std::vector<uint8_t> raw = secret_bytes_33();
    const std::string secret = base64_of(raw);
    ASSERT_EQ(secret.size(), 44u);
    const std::string clause = "key \"update.example.\" {\n  algorithm hmac-sha256;\n  secret \"" + secret + "\";\n};\n";
    const std::string short_form = "hmac-sha256:update.example.:" + secret + "\n";
    const std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(secret.begin(), secret.end()), managed_scan::bytes_t(raw.begin(), raw.end())};
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the secret in managed memory before the call";
    for (const std::string* text : {&clause, &short_form}) {
        bool parsed = false;
        const Leaks l = leaks_of(secret, patterns, [&] {
            auto k = net::dns::tsig_key::parse(*text);
            parsed = k.has_value();
        });
        EXPECT_TRUE(parsed) << *text;
        EXPECT_EQ(l.freed, 0u) << *text;
        EXPECT_EQ(l.managed, 0u) << *text;
    }
    // the key read is the key written: its secret's bytes, as to_string gives them back
    auto k = net::dns::tsig_key::parse(clause);
    ASSERT_TRUE(k.has_value());
    EXPECT_EQ(k->algorithm(), net::dns::tsig_algorithm::hmac_sha256);
    EXPECT_EQ(k->name(), "update.example.");
    auto k2 = net::dns::tsig_key::parse(short_form);
    ASSERT_TRUE(k2.has_value());
    const crypto::secret_text written = k->to_string();
    EXPECT_NE(written.as_string_view().find(secret), std::string_view::npos) << written.as_string_view();
    EXPECT_EQ(written.as_string_view(), k2->to_string().as_string_view());
    // a secret that is not base64, and an empty one, still refused
    EXPECT_FALSE(net::dns::tsig_key::parse(std::string("hmac-sha256:update.example.:not*base64")).has_value());
    EXPECT_FALSE(net::dns::tsig_key::parse(std::string("hmac-sha256:update.example.:")).has_value());
}

// tsig_key::to_string, BIND's clause with the secret's base64, is a
// secret_text written straight into its zeroing storage: on 34ecd489d it
// went through a managed string of the base64, a growing std::string and
// the returned managed string, none zeroed (the module review's C2). The
// watch spans the call and the release of its result: no freed plain
// block holds the base64, and managed memory holds neither it nor the raw
// secret (RULES 3.17)
TEST(NetSecretsFreed_Tests, TsigKeyToStringLeavesNoSecretBehind) {
    const std::vector<uint8_t> raw = secret_bytes_33();
    const std::string secret = base64_of(raw);
    const std::string short_form = "hmac-sha384:update.example.:" + secret + "\n";
    auto k = net::dns::tsig_key::parse(short_form);
    ASSERT_TRUE(k.has_value());
    const std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(secret.begin(), secret.end()), managed_scan::bytes_t(raw.begin(), raw.end())};
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the secret in managed memory before the call";
    bool found = false;
    size_t size = 0;
    const Leaks l = leaks_of(secret, patterns, [&] {
        crypto::secret_text text = k->to_string();
        found = text.as_string_view().find(secret) != std::string_view::npos;
        size = text.size();
        text = crypto::secret_text();   // let go of within the watch
    });
    EXPECT_TRUE(found);
    EXPECT_EQ(size, std::string("key \"update.example.\" {\n\talgorithm hmac-sha384;\n\tsecret \"\";\n};\n").size() + secret.size());
    EXPECT_EQ(l.freed, 0u);
    EXPECT_EQ(l.managed, 0u);
    // the clause reads back to the same key, and is BIND's form exactly
    const crypto::secret_text clause = k->to_string();
    EXPECT_EQ(clause.as_string_view(), "key \"update.example.\" {\n\talgorithm hmac-sha384;\n\tsecret \"" + secret + "\";\n};\n");
    auto back = net::dns::tsig_key::parse(clause.as_string_view());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->algorithm(), net::dns::tsig_algorithm::hmac_sha384);
    EXPECT_EQ(back->to_string().as_string_view(), clause.as_string_view());
}

// dkim::signer::from_pem: the PEM's DER goes through crypto's key reader
// into a secret_bytes and into the key; dkim's own code makes no copy of
// it. The 32 bytes of the Ed25519 seed are watched for, in plain blocks
// freed during the call and in managed memory
TEST(NetSecretsFreed_Tests, DkimSignerFromPemLeavesNoKeyBehind) {
    const auto key = crypto::ed25519::private_key::generate();
    const crypto::secret_bytes der = key.to_pkcs8_der();
    ASSERT_GE(der.size(), 32u);
    const auto d = der.as_span();
    const std::string seed(reinterpret_cast<const char*>(d.data()) + d.size() - 32, 32);
    const crypto::secret_bytes pem = key.to_pem().into_bytes();
    const std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(seed.begin(), seed.end())};
    if (managed_scan::patterns_found(patterns) != 0) {
        GTEST_SKIP() << "the seed is in managed memory before the call (the key's own storage): nothing to tell";
    }
    bool made = false;
    const Leaks l = leaks_of(seed, patterns, [&] {
        auto s = net::dkim::signer::from_pem("example.com", "sel", pem.as_span());
        made = s.has_value();
    });
    EXPECT_TRUE(made);
    EXPECT_EQ(l.freed, 0u);
    EXPECT_EQ(l.managed, 0u);
}

namespace {
    // A password's line cut by the network: its first part waits in the
    // reader's buffer while the rest comes with a long burst behind it,
    // which grows the buffer. The 44 characters of the base64 the line
    // carries, from a secret of 33 bytes; the first part its first 30
    std::string auth_answer() {
        std::vector<uint8_t> b = secret_bytes_33();
        std::string plain("\0alice\0", 7);
        plain.append(reinterpret_cast<const char*>(b.data()), b.size());
        std::vector<uint8_t> p(plain.begin(), plain.end());
        return base64_of(p);
    }

    std::string noops(size_t n) {
        std::string s;
        while (s.size() < n) {
            s += "NOOP\r\n";
        }
        return s;
    }
}

// smtp's server machine: the input's buffer grown while a part of an AUTH
// answer waits in it frees its old block with none of the answer's bytes
// in it (RULES 3.17): the growth copies the input and zeroes the block it
// leaves. The input's bytes of the answer, once taken, are zeroed in place
// as before
TEST(NetSecretsFreed_Tests, SmtpMachineInputGrowsWithoutAFreedCopy) {
    namespace sd = net::smtp::detail;
    const std::string answer = auth_answer();
    const std::string first = answer.substr(0, 30);
    sd::ServerMachine m;
    m.cfg.hostname = sgcl::string("mx.test");
    m.cfg.auth_offered = true;
    m.cfg.allow_insecure_auth = true;
    m.cfg.max_junk_commands = 1u << 20;   // the NOOPs that grow the input are no flood here
    int asked = 0;
    m.cfg.auth = [&asked](const sgcl::string&, sgcl::string_view) {
        ++asked;
        return true;
    };
    const std::string head = "EHLO c.test\r\nAUTH PLAIN\r\n";
    const std::string rest = answer.substr(30) + "\r\n" + noops(20000);
    crypto_test::begin_freed_watch(first.data(), first.size());   // before the input's first block: the one the answer's part lands in is watched
    m.feed(std::string_view(head));
    ASSERT_EQ(m.step(), sd::MachineStep::more);
    m.feed(std::string_view(first));
    EXPECT_EQ(m.step(), sd::MachineStep::more);
    m.feed(std::string_view(rest));   // the input grows past its block
    EXPECT_EQ(m.step(), sd::MachineStep::more);
    const size_t freed = crypto_test::end_freed_watch();
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(freed, 0u) << "a block with the answer's first part freed unzeroed";
    EXPECT_EQ(std::string_view(m.held_bytes()).find(first), std::string_view::npos);
}

// pop3's wire, the same: a PASS line's first part read and waiting, the
// rest read with a long burst that grows the wire's buffer, which frees
// its old block with none of the line's bytes in it. Read from a loopback
// socket on this thread (try_fill), as the server's session reads
TEST(NetSecretsFreed_Tests, Pop3WireGrowsWithoutAFreedCopy) {
    namespace pd = net::pop3::detail;
    const std::string answer = auth_answer();   // a password of 44 characters
    const std::string first = "PASS " + answer.substr(0, 30);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto client = net::tcp::connect(l->local_endpoint().to_string());
    ASSERT_TRUE(client);
    auto served = l->accept();
    ASSERT_TRUE(served);
    tracked_ptr w = make_tracked<pd::Pop3Wire>(*served);
    auto write = [&](const std::string& text) {
        ASSERT_TRUE(client->write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())));
    };
    // what one write sent, read: the bytes there now appended (a net of
    // 30 s, not a measure; a read that would wait is retried)
    auto read_all = [&](size_t n) {
        const size_t want = w->buffered() + n;
        const auto until = sgcl::clock::now() + std::chrono::seconds(30);
        while (w->buffered() < want && sgcl::clock::now() < until) {
            auto t = w->try_fill();
            ASSERT_FALSE(t.slow);
            if (t.done) {
                ASSERT_TRUE(t.result);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        ASSERT_EQ(w->buffered(), want);
    };
    write("USER alice\r\n");
    read_all(12);
    std::string line;
    bool too_long = false;
    ASSERT_TRUE(w->take_line(line, 4096, too_long));
    const std::string rest = answer.substr(30) + "\r\n" + noops(12000);
    crypto_test::begin_freed_watch(answer.data(), 30);
    write(first);
    read_all(first.size());
    write(rest);
    read_all(rest.size());   // the buffer grows past its block
    const size_t freed = crypto_test::end_freed_watch();
    EXPECT_EQ(freed, 0u) << "a block with the line's first part freed unzeroed";
    ASSERT_TRUE(w->take_line(line, 4096, too_long));
    EXPECT_EQ(line, "PASS " + answer);
    (void)client->close();
    (void)served->close();
}

// digest_auth's nonce key (32 random bytes, HMAC-SHA-256 of every nonce)
// lay in a std::array behind a std::unique_ptr, freed unzeroed when the
// state went (RULES 3.17; the module review's D1): on 00ffad52c the block
// freed with the key was seen once. Now a crypto::secret_bytes, zeroed as
// it goes. The state's key let go of on this thread, as the sweep's
// destructor lets it go on the collector's
TEST(NetSecretsFreed_Tests, DigestAuthsNonceKeyIsZeroedAsItGoes) {
    // the watch remembers the blocks allocated from its start: started
    // before the middleware makes its key, the key's text filled in after
    std::string key(32, '\0');
    crypto_test::begin_freed_watch(key.data(), key.size());
    net::http::digest_auth d("realm", [](const sgcl::string&) { return optional<crypto::secret_text>(); });
    static_assert(sizeof(net::http::digest_auth) == sizeof(tracked_ptr<net::http::detail::DigestAuthState>));
    const auto& state = *reinterpret_cast<const tracked_ptr<net::http::detail::DigestAuthState>*>(&d);   // the handle's one word
    // the key's bytes, whichever form holds them (the same source builds
    // against the old state for the old-code check)
    [&key](const auto& k) {
        if constexpr (requires { k.as_span(); }) {
            const auto b = k.as_span();
            ASSERT_EQ(b.size(), 32u);
            std::copy(b.begin(), b.end(), reinterpret_cast<std::byte*>(key.data()));
        } else {
            ASSERT_EQ(k.size(), 32u);
            std::copy(k.begin(), k.end(), reinterpret_cast<std::byte*>(key.data()));
        }
    }(*state->key);
    state->key.reset();
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "the key's block freed unzeroed";
}

namespace {
    // A password of RFC 1929's longest form (255 bytes), distinctive in
    // every 16-byte window: what the scans look for
    std::string socks5_password() {
        std::string p;
        for (size_t i = 0; p.size() < 255; ++i) {
            p += char('A' + (i * 7 + 3) % 26);
            p += char('a' + (i * 11 + 5) % 26);
            p += char('0' + (i * 3 + 1) % 10);
        }
        p.resize(255);
        return p;
    }

    // Its 16-byte windows, each a pattern of the managed scan
    std::vector<managed_scan::bytes_t> windows_of(const std::string& p) {
        std::vector<managed_scan::bytes_t> w;
        for (size_t at = 0; at + 16 <= p.size(); at += 16) {
            w.emplace_back(p.begin() + std::ptrdiff_t(at), p.begin() + std::ptrdiff_t(at + 16));
        }
        return w;
    }

    span<const byte> span_of(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }
}

// socks5's client (RULES 3.17, DESIGN 999 C2): RFC 1929's request (VER
// ULEN UNAME PLEN PASSWD) is built in a crypto::secret_bytes and written
// from there, zeroed once written. The old code built it in a std::string,
// cleared and freed unzeroed, and copied it into a managed string for the
// write, never zeroed. The proxy is the test's own on this thread, reading
// into a stack buffer zeroed after; the client runs on the runtime's
// workers, so the freed-block watch covers every thread's blocks; the
// managed pages are scanned once the exchange's frames are gone
TEST(NetSecretsFreed_Tests, Socks5ClientLeavesNoPasswordBehind) {
    const std::string password = socks5_password();
    std::vector<managed_scan::bytes_t> patterns = windows_of(password);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the exchange";
    net::socks5::options o;
    o.username = "alice";
    o.password = crypto::secret_text(std::string_view(password));
    o.timeout = std::chrono::seconds(30);   // a net (RULES, tests under load), not a measure
    auto proxy = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(proxy);
    const sgcl::string proxy_address = proxy->local_endpoint().to_string();
    bool connected = false;
    bool heard = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(password.data() + 16, 32);   // past what the CONNECT written over the request's block would cover
        {
            auto t = async::spawn(net::socks5::async_connect(proxy_address, sgcl::string("192.0.2.7:80"), o));
            auto served = proxy->accept();
            ASSERT_TRUE(served);
            served->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            uint8_t in[600];
            auto read = [&](size_t n) {
                return served->read_full(span<byte>(reinterpret_cast<byte*>(in), n)).has_value();
            };
            ASSERT_TRUE(read(4));   // VER NMETHODS: none, username/password
            ASSERT_TRUE(served->write(span_of(std::string("\x05\x02", 2))));
            ASSERT_TRUE(read(2 + 5 + 1 + 255));   // VER ULEN "alice" PLEN PASSWD
            heard = in[1] == 5 && in[7] == 255 && std::memcmp(in + 8, password.data(), 255) == 0;
            crypto::detail::secure_zero(in, sizeof in);
            ASSERT_TRUE(served->write(span_of(std::string("\x01\x00", 2))));
            ASSERT_TRUE(read(4 + 4 + 2));   // the CONNECT of 192.0.2.7:80
            ASSERT_TRUE(served->write(span_of(std::string("\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x50", 10))));
            auto c = t.wait();
            connected = c.has_value();
            if (c) {
                (void)c->close();
            }
            (void)served->close();
        }
        freed = crypto_test::end_freed_watch_all_threads();
    });
    (void)proxy->close();
    EXPECT_TRUE(heard) << "the proxy read another request";
    EXPECT_TRUE(connected);
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after the exchange";
}

// socks5's server (RULES 3.17, DESIGN 999 C2): the bytes read go from the
// frame's block into the handshake's buffer, the block zeroed once
// appended, the buffer grown by wiping_append (the block it leaves zeroed,
// as pop3's and smtp's servers, DESIGN 975). The old code left the last
// read in the frame's block and freed the buffer's old block unzeroed when
// it grew. The request comes in pieces, each written after a pause so that
// the server reads them one by one and its buffer grows with the password
// in it (the scheduling decides how the reads fall; neither scan depends
// on it)
TEST(NetSecretsFreed_Tests, Socks5ServerLeavesNoPasswordBehind) {
    const std::string password = socks5_password();
    std::vector<managed_scan::bytes_t> patterns = windows_of(password);
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u) << "the password in managed memory before the exchange";
    net::socks5::server s;
    std::atomic<int> asked{0};
    s.authenticate = [&password, &asked](const sgcl::string& u, sgcl::string_view p) {
        asked.fetch_add(1);
        return u == "alice" && p == std::string_view(password);
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto serving = async::spawn(s.async_serve(*l));
    size_t freed = 0;
    uint8_t status = 0xFF;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        crypto_test::begin_freed_watch_all_threads(password.data(), 16);   // in the buffer from the first piece on
        {
            auto raw = net::tcp::connect(l->local_endpoint().to_string());
            ASSERT_TRUE(raw);
            raw->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net, not a measure
            ASSERT_TRUE(raw->write(span_of(std::string("\x05\x01\x02", 3))));
            uint8_t two[2] = {};
            ASSERT_TRUE(raw->read_full(span<byte>(reinterpret_cast<byte*>(two), 2)));
            ASSERT_EQ(two[1], 0x02);
            std::string head("\x01\x05" "alice" "\xff", 8);
            ASSERT_TRUE(raw->write(span_of(head)));
            for (size_t at = 0; at < password.size(); at += 24) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                ASSERT_TRUE(raw->write(span<const byte>(reinterpret_cast<const byte*>(password.data() + at), std::min<size_t>(24, password.size() - at))));
            }
            ASSERT_TRUE(raw->read_full(span<byte>(reinterpret_cast<byte*>(two), 2)));
            status = two[1];
            (void)raw->close();   // the request never comes: the handshake ends
        }
        // the handshake's frame gone: waited on the server's count of clients (a net of 30 s)
        const auto until = sgcl::clock::now() + std::chrono::seconds(30);
        while (s.connections() != 0 && sgcl::clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        EXPECT_EQ(s.connections(), 0u);
        s.close();
        (void)serving.wait();
        freed = crypto_test::end_freed_watch_all_threads();
    });
    EXPECT_EQ(asked.load(), 1);
    EXPECT_EQ(status, 0x00) << "the password refused";
    EXPECT_EQ(freed, 0u) << "a plain block freed with the password in it";
    EXPECT_EQ(managed, 0u) << "the password in managed memory after the exchange";
}

#if defined(__APPLE__)
namespace {
    crypto::x509::certificate leaf_for(const crypto::p256::private_key& ca, const crypto::x509::certificate& root, const crypto::p256::private_key& key) {
        crypto::x509::certificate_template t;
        t.dns_names = {string("key.test")};
        return value_of(crypto::x509::create_certificate(t, key.public_key().to_pkix_der().as_slice(), root, ca));
    }
}

// RULES 3.17 (DESIGN 1082 B): a refused identity holds no key past the call.
// The collector is held paused for the test, so nothing is let go by a
// sweep; the key's scalar is looked for in every block of plain memory in
// use after each call (live_heap.h), and in the blocks freed during it (the
// freed-block watch, both byte orders). from_key's refusal (another
// certificate's key) let the key's clone go only with the state, at its
// sweep: on the old code the clone's block in use after the call (2, its
// two calls' clones). from_pem
// with a password holds its state by make_tracked's unique_ptr: destroyed
// at the refusal on the old code too. The control: an identity that was
// made holds the key (found while it lives), so the search sees the key
// where it lies. from_pkcs12's: Pkcs12_OpenSsl.ARefusedIdentityOfAFilesBytesHoldsNoKey
TEST(NetSecretsFreed_Tests, ARefusedIdentityHoldsNoKey) {
    const auto ca = crypto::p256::private_key::generate();
    crypto::x509::certificate_template rt;
    rt.common_name = "identity refusal root";
    rt.is_ca = true;
    const auto root = value_of(crypto::x509::create_certificate(rt, ca));
    const auto other = crypto::p256::private_key::generate();
    const crypto::x509::chain others{leaf_for(ca, root, other)};
    const auto key = crypto::p256::private_key::generate();
    const crypto::x509::chain mine{leaf_for(ca, root, key)};
    crypto_test::P256Scalar s;
    {
        const crypto::secret_bytes der = key.to_sec1_der();   // zeroed as it goes
        ASSERT_TRUE(s.read(reinterpret_cast<const unsigned char*>(der.as_span().data()), der.size()));
    }
    const crypto::secret_text password("a password");
    const auto pw = password.as_span();
    const string others_pem = encoding::pem("CERTIFICATE", vector<byte>(others[0].raw().begin(), others[0].raw().end())).to_string();
    const string key_pem = key.to_pem(pw);   // encrypted
    auto [paused, live] = collector::get_live_objects();   // no sweep until the test ends
    live.clear();
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under the address sanitizer (live_heap.h)
    if (s.live() != 0) {
        GTEST_SKIP() << "the scalar is in plain memory before the calls: nothing to tell";
    }
    struct Case {
        const char* what;
        std::function<bool()> call;
    };
    const Case cases[] = {
        {"from_key", [&] { return net::tls::identity::from_key(others, key).has_value(); }},
        {"from_pem with a password", [&] { return net::tls::identity::from_pem(others_pem, key_pem.as_span(), pw).has_value(); }},
    };
    for (const auto& c : cases) {
        const size_t before = s.live();   // what an earlier case left (none here; on the old code from_key's clones)
        size_t freed = 0;
        bool made = false;
        off_frame([&] {
            for (const unsigned char* form : {s.le, s.be}) {
                crypto_test::begin_freed_watch(reinterpret_cast<const char*>(form), 32, 16);
                made = c.call() || made;
                freed += crypto_test::end_freed_watch();
            }
        });
        EXPECT_FALSE(made) << c.what;
        EXPECT_EQ(freed, 0u) << c.what << ": a block freed with the key's scalar in it";
        EXPECT_EQ(s.live(), before) << c.what << ": the key's scalar in plain memory in use after the refusal";
    }
    EXPECT_EQ(s.live(), 0u);
    // the control: the scalar found while an identity of the key lives
    off_frame([&] {
        const size_t before = s.live();
        auto id = net::tls::identity::from_key(mine, key);
        ASSERT_TRUE(id.has_value()) << id.error().message().as_string_view();
        EXPECT_GT(s.live(), before) << "the identity's own key not found: the search does not see the key where it lies";
    });
}

// close() of the net handles that keep a key or a secret (DESIGN 1101,
// RULES 3.17): the key's bytes are gone from the process's heap once
// close() returns. Each case makes the handle, finds the key's bytes where
// the handle keeps them (the control: the search sees the key where it
// lies, in the plain blocks in use, live_heap.h, or in managed memory,
// managed_scan.h, the free slots of sweeps included), closes a copy of the
// handle and finds the bytes back at what the test itself held before the
// handle was made. The freed-block watch spans the handle's making and its
// close(), so a block of the key that close() gives back unzeroed is
// counted too. The handles stay alive to the end: what goes, goes by
// close(), never by a sweep. Checked by hand once with each close() a
// no-op: every case fails on its "after close" line (the progress file of
// fix-net-key-close). On 347bf2d48 none of the close() exists: the test
// does not compile
namespace {
    struct KeyForm {
        const unsigned char* p;
        size_t n;
    };

    // How many places hold one of the forms: plain blocks in use and places in managed memory
    size_t places_of(std::initializer_list<KeyForm> forms) {
        size_t all = 0;
        for (const KeyForm& f : forms) {
            {
                managed_scan::bytes_t pattern(f.p, f.p + f.n);   // a plain block of its own, zeroed before it goes
                all += managed_scan::occurrences(pattern);
                crypto::detail::secure_zero(pattern.data(), pattern.size());
            }
            all += crypto_test::live_blocks_holding(f.p, f.n);
        }
        return all;
    }

    struct CloseProof {
        size_t before = 0;   // what the test holds itself before the handle is made
        size_t made = 0;     // with the handle
        size_t after = 0;    // after its close()
        size_t freed = 0;    // blocks freed with the first form in them, from the making to the close
    };

    // make() makes the handle and keeps it; close() closes it (through a copy)
    template<class Make, class Close>
    CloseProof prove_close(std::initializer_list<KeyForm> forms, Make&& make, Close&& close) {
        CloseProof r;
        collector::force_collect(true);   // what earlier work let go is swept before the count
        crypto_test::LiveHeapWindow window;   // the blocks the search sees under the address sanitizer (live_heap.h)
        r.before = places_of(forms);
        crypto_test::begin_freed_watch(reinterpret_cast<const char*>(forms.begin()->p), forms.begin()->n);
        make();
        r.made = places_of(forms);
        close();
        r.after = places_of(forms);
        r.freed = crypto_test::end_freed_watch();
        return r;
    }

    void expect_closed(const char* what, const CloseProof& r) {
        EXPECT_GT(r.made, r.before) << what << ": the handle's key not found: the search does not see it where it lies";
        EXPECT_EQ(r.after, r.before) << what << ": the key's bytes still held after close()";
        EXPECT_EQ(r.freed, 0u) << what << ": a block freed with the key in it";
    }

    // An Ed25519 key and its seed, copied onto the stack
    struct Ed25519Seed {
        crypto::ed25519::private_key key = crypto::ed25519::private_key::generate();
        unsigned char seed[32] = {};

        Ed25519Seed() {
            const auto s = key.seed();
            std::memcpy(seed, s.bytes().data(), sizeof seed);
        }

        ~Ed25519Seed() {
            crypto::detail::secure_zero(seed, sizeof seed);
        }
    };
}

TEST(NetSecretsFreed_Tests, TsigKeyCloseLetsTheSecretGo) {
    unsigned char raw[33];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
    net::dns::tsig_key k;
    const CloseProof r = prove_close(
        {{raw, sizeof raw}},
        [&] {
            net::dns::tsig_key::fields f;
            f.name = "update.example.";
            f.secret = crypto::secret_bytes(sizeof raw);
            std::memcpy(f.secret.as_span().data(), raw, sizeof raw);
            k = net::dns::tsig_key(std::move(f));
        },
        [&] {
            net::dns::tsig_key copy = k;
            copy.close();
        });
    expect_closed("tsig_key", r);
    crypto::detail::secure_zero(raw, sizeof raw);
}

TEST(NetSecretsFreed_Tests, DkimSignerCloseLetsTheKeyGo) {
    Ed25519Seed e;
    net::dkim::signer sig;
    const CloseProof r = prove_close(
        {{e.seed, sizeof e.seed}}, [&] { sig = net::dkim::signer::from_key("example.com", "sel", e.key).value(); },
        [&] {
            net::dkim::signer copy = sig;
            copy.close();
        });
    expect_closed("dkim::signer", r);
}

TEST(NetSecretsFreed_Tests, SshPrivateKeyCloseLetsTheKeyGo) {
    Ed25519Seed e;
    optional<net::ssh::private_key> k;
    const CloseProof r = prove_close(
        {{e.seed, sizeof e.seed}}, [&] { k = net::ssh::private_key::from_key(e.key, "me@host"); },
        [&] {
            net::ssh::private_key copy = *k;
            copy.close();
        });
    expect_closed("ssh::private_key", r);
}

TEST(NetSecretsFreed_Tests, AcmeAccountKeyCloseLetsTheKeyGo) {
    Ed25519Seed e;
    optional<net::acme::account_key> k;
    const CloseProof r = prove_close(
        {{e.seed, sizeof e.seed}}, [&] { k = net::acme::account_key::from_key(e.key).value(); },
        [&] {
            net::acme::account_key copy = *k;
            copy.close();
        });
    expect_closed("acme::account_key", r);
}

TEST(NetSecretsFreed_Tests, TlsIdentityCloseLetsTheKeyGo) {
    const auto ca = crypto::p256::private_key::generate();
    crypto::x509::certificate_template rt;
    rt.common_name = "identity close root";
    rt.is_ca = true;
    const auto root = value_of(crypto::x509::create_certificate(rt, ca));
    const auto key = crypto::p256::private_key::generate();
    const crypto::x509::chain mine{leaf_for(ca, root, key)};
    crypto_test::P256Scalar s;
    {
        const crypto::secret_bytes der = key.to_sec1_der();   // zeroed as it goes
        ASSERT_TRUE(s.read(reinterpret_cast<const unsigned char*>(der.as_span().data()), der.size()));
    }
    optional<net::tls::identity> id;
    const CloseProof r = prove_close(
        {{s.le, sizeof s.le}, {s.be, sizeof s.be}}, [&] { id = net::tls::identity::from_key(mine, key).value(); },
        [&] {
            net::tls::identity copy = *id;
            copy.close();
        });
    expect_closed("tls::identity", r);
}

TEST(NetSecretsFreed_Tests, TlsEchKeyCloseLetsTheKeyGo) {
    optional<net::tls::ech_key> k;
    unsigned char sk[32] = {};
    size_t n = 0;
    {
        // the key made first, its bytes read once onto the stack: the
        // proof's count then starts from a handle that already holds them,
        // so the making is one from the bytes (from_bytes), as a server's
        // reload does
        auto made = net::tls::ech_key::generate("public.example");
        const crypto::secret_bytes b = made.private_key();
        ASSERT_LE(b.size(), sizeof sk);
        n = b.size();
        std::memcpy(sk, b.as_span().data(), n);
        const vector<byte> config = made.config();
        made.close();
        const CloseProof r = prove_close(
            {{sk, n}}, [&] { k = net::tls::ech_key::from_bytes(span<const byte>(config.data(), config.size()), span<const byte>(reinterpret_cast<const byte*>(sk), n)).value(); },
            [&] {
                net::tls::ech_key copy = *k;
                copy.close();
            });
        expect_closed("tls::ech_key", r);
    }
    crypto::detail::secure_zero(sk, sizeof sk);
}

// The ticket keys hold no raw key: an AES-GCM key schedule, in the form the
// process's AES path keeps it (crypto::detail::AesEncryptKey): the round
// keys as bytes on the instructions' path (the key itself first), bitsliced
// planes on the portable one (tests_crypto_portable, SGCL_CRYPTO_PORTABLE),
// where the raw key never lies in memory: the search for the key's bytes
// found nothing there, with or without close() (the stage close's full
// tests, every configuration; DESIGN 1105 F1). The pattern is the first 32
// bytes of the round keys of the same key set up on this stack by the same
// path (gcm_setup), so the search looks for what the handle's state holds
// on either path
TEST(NetSecretsFreed_Tests, TlsTicketKeysCloseLetsTheKeysGo) {
    // the handle's keys replaced by a known one (TicketKeys' constructor of
    // the tests)
    unsigned char name[net::tls::detail::TicketKeys::NameSize] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char key[net::tls::detail::TicketKeys::KeySize];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(key), sizeof key));
    unsigned char stored[32];
    {
        crypto::detail::GcmKey g;
        crypto::detail::gcm_setup(g, key, sizeof key);
        static_assert(sizeof g.aes.portable >= sizeof stored);
        std::memcpy(stored, &g.aes.portable, sizeof stored);   // every path's round keys begin where the union does
        crypto::detail::secure_zero(&g, sizeof g);
    }
    net::tls::ticket_keys keys;
    const CloseProof r = prove_close(
        {{stored, sizeof stored}}, [&] { sgcl::detail::HandleWord::word(keys)->keys = std::make_unique<net::tls::detail::TicketKeys>(name, key); },
        [&] {
            net::tls::ticket_keys copy = keys;
            copy.close();
        });
    expect_closed("tls::ticket_keys", r);
    crypto::detail::secure_zero(key, sizeof key);
    crypto::detail::secure_zero(stored, sizeof stored);
}

TEST(NetSecretsFreed_Tests, CsrfCloseLetsTheKeyGo) {
    unsigned char raw[32];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
    optional<net::http::csrf> guard;
    const CloseProof r = prove_close(
        {{raw, sizeof raw}},
        [&] {
            crypto::secret_bytes key(sizeof raw);
            std::memcpy(key.as_span().data(), raw, sizeof raw);
            guard.emplace(key, net::http::csrf::options{.kind = net::http::csrf::tokens::double_submit});
        },
        [&] {
            net::http::csrf copy = *guard;
            copy.close();
        });
    expect_closed("http::csrf", r);
    crypto::detail::secure_zero(raw, sizeof raw);
}

TEST(NetSecretsFreed_Tests, S3ClientCloseLetsTheSecretGo) {
    // a secret of 80 characters: past secret_text's inline storage, in a
    // block of its own; and a session token of 20, inline
    char secret[81] = {};
    char token[21] = {};
    {
        unsigned char r[50];
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
        static constexpr char digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        for (size_t i = 0; i < 80; ++i) {
            secret[i] = digits[(r[i % sizeof r] + i) % 62];
        }
        for (size_t i = 0; i < 20; ++i) {
            token[i] = digits[r[i] % 31 + 31];
        }
        crypto::detail::secure_zero(r, sizeof r);
    }
    optional<net::s3::client> c;
    const CloseProof r = prove_close(
        {{reinterpret_cast<const unsigned char*>(secret), 80}, {reinterpret_cast<const unsigned char*>(token), 20}},
        [&] {
            net::s3::options o;
            o.credentials.access_key = "AKIDEXAMPLE";
            o.credentials.secret_key = crypto::secret_text(std::string_view(secret, 80));
            o.credentials.session_token = crypto::secret_text(std::string_view(token, 20));
            o.retries = 0;
            c.emplace("http://127.0.0.1:9", o);
        },
        [&] {
            net::s3::client copy = *c;
            copy.close();
        });
    expect_closed("s3::client", r);
    crypto::detail::secure_zero(secret, sizeof secret);
    crypto::detail::secure_zero(token, sizeof token);
}

TEST(NetSecretsFreed_Tests, S3ServerCloseLetsTheMasterKeyGo) {
    unsigned char raw[32];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
    optional<net::s3::server> srv;
    const CloseProof r = prove_close(
        {{raw, sizeof raw}},
        [&] {
            net::s3::server_options so;
            so.master_key = crypto::secret_bytes(sizeof raw);
            std::memcpy(so.master_key->as_span().data(), raw, sizeof raw);
            srv.emplace(net::s3::storage::memory(), so);
        },
        [&] {
            net::s3::server copy = *srv;
            copy.close();
        });
    expect_closed("s3::server's master key", r);
    crypto::detail::secure_zero(raw, sizeof raw);
}

// acme::client::revoke by the certificate's key (DESIGN 1101, RULES 3.17):
// the identity's key is cloned into a jwk the revocation signs with; the
// clone is the task's alone and is closed when the revocation is answered.
// On 20219e91b nothing closed it: after revoke() returned the clone's state
// kept the scalar until a sweep, so after identity.close() one place still
// held it, gone only after force_collect (1 vs 0; review round 1, D1). The
// count after the identity's close() must equal the count after a full
// collection. The revocation's own answer does not matter here (a
// certificate the CA never issued): the clone is made and signs either way
TEST(NetSecretsFreed_Tests, AcmeRevokeByKeyLeavesNoClone) {
    net::acme::test_server ca;
    net::acme::client anyone(ca.directory_url(), net::acme::account_key());
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under the address sanitizer (live_heap.h): the identity's made in it
    crypto_test::P256Scalar s;
    optional<net::tls::identity> id;
    {
        auto key = crypto::p256::private_key::generate();
        {
            const crypto::secret_bytes der = key.to_sec1_der();   // zeroed as it goes
            ASSERT_TRUE(s.read(reinterpret_cast<const unsigned char*>(der.as_span().data()), der.size()));
        }
        crypto::x509::certificate_template t;
        t.dns_names = {string("revoke.test")};
        const auto cert = value_of(crypto::x509::create_certificate(t, key));
        id = net::tls::identity::from_key(crypto::x509::chain{cert}, key).value();
    }
    collector::force_collect(true);
    const std::initializer_list<KeyForm> forms = {{s.le, sizeof s.le}, {s.be, sizeof s.be}};
    ASSERT_GT(places_of(forms), 0u) << "the identity's key not found: the search does not see it where it lies";
    (void)anyone.revoke(*id, net::acme::revocation_reason::key_compromise);
    id->close();
    const size_t after_close = places_of(forms);
    collector::force_collect(true);
    const size_t after_collection = places_of(forms);
    EXPECT_EQ(after_close, after_collection) << "a clone of the identity's key held after revoke() returned, until a sweep";
}
// acme::manager's replaced identities (DESIGN 1145, RULES 3.17): one the
// manager alone served (config::identity_for, never certificate()) is
// closed when the count of the handshakes that chose it is 0: at once at
// its replacement where none is under way, else by the end of the last of
// them. White-box: the manager's state served as manager::tls_config()
// serves it, its identities kept by detail::keep_identity at the test's
// moments (what a renewal and an expired certificate's order do), no CA;
// renew_before of a day puts the renewal of a year's certificate past the
// test. A connection the server keeps open holds the identity it chose
// (TlsImpl::_keep): on 81e095ad4 nothing closed a replaced identity, so its
// key lived as long as the connection (then its sweep), and both tests fail
// on their last count (the scalar still found after the replacement and
// the handshake's end)
namespace {
    // A certificate of the name under the test's root, a year from now
    crypto::x509::certificate leaf_named(const crypto::p256::private_key& ca, const crypto::x509::certificate& root, const crypto::p256::private_key& key, const char* name) {
        crypto::x509::certificate_template t;
        t.dns_names = {string(name)};
        return value_of(crypto::x509::create_certificate(t, key.public_key().to_pkix_der().as_slice(), root, ca));
    }

    // The manager's state, a TLS server choosing through it (co_hello, as
    // tls_config()'s identity_for does) and answering "ok", the connections
    // it accepted kept open until the server ends
    struct ManagedSite {
        tracked_ptr<net::acme::detail::ManagerState> s = make_tracked<net::acme::detail::ManagerState>();
        optional<net::listener> tcp;
        optional<net::listener> tls;
        optional<async::task<>> serving;

        explicit ManagedSite(vector<net::tls::group> groups = {}) {
            s->names = {string("example.test")};
            s->o.renew_before = 24 * hour;
            tcp = net::tcp::listen("127.0.0.1:0").value();
            net::tls::config c;
            if (!groups.empty()) {
                c.groups = groups;
            }
            c.identity_for = [s = s](const net::tls::client_hello& h) {
                return net::acme::detail::co_hello(s, h);
            };
            tls = value_of(net::tls::detail::make_listener(*tcp, c));
            serving = async::spawn([](net::listener l) -> async::task<> {
                vector<net::connection> open;
                for (;;) {
                    auto c = co_await l.async_accept();
                    if (!c) {
                        break;
                    }
                    (void)co_await c->async_write("ok\n");
                    open.push_back(*c);
                }
                for (auto& c : open) {
                    (void)co_await c.async_close();
                }
            }(*tls));
        }

        ~ManagedSite() {
            (void)tls->close();
            serving->wait();
            s->closed.store(true);
            s->stop.request_stop();   // the renewals keep_identity scheduled end
        }

        uint16_t port() const {
            return tcp->local_endpoint().port();
        }
    };

    net::tls::config client_of(const crypto::x509::certificate& root) {
        net::tls::config c;
        c.server_name = string("example.test");
        crypto::x509::certificate_pool pool;
        pool.add(root);
        c.roots = pool;
        return c;
    }

    // One client's TCP between it and a server: the client's first TLS
    // record (its first ClientHello) passed on, what follows it held until
    // release; the server's bytes passed on all along. Plain sockets on a
    // thread of its own, nothing of the library's
    struct HoldingProxy {
        int listen_fd = -1;
        uint16_t port = 0;
        uint16_t target = 0;
        std::atomic<bool> holding = false;   // bytes of the client held after its first record
        std::atomic<bool> saw_retry = false; // the server's first record a HelloRetryRequest
        std::atomic<bool> release = false;
        std::atomic<bool> stop = false;
        std::thread thread;

        explicit HoldingProxy(uint16_t to) : target(to) {
            listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            socklen_t n = sizeof a;
            if (listen_fd < 0 || ::bind(listen_fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listen_fd, 1) != 0 ||
                ::getsockname(listen_fd, reinterpret_cast<sockaddr*>(&a), &n) != 0) {
                ADD_FAILURE() << "the proxy's socket";
                return;
            }
            port = ntohs(a.sin_port);
            thread = std::thread([this] { run(); });
        }

        ~HoldingProxy() {
            stop = true;
            if (thread.joinable()) {
                thread.join();
            }
            if (listen_fd >= 0) {
                ::close(listen_fd);
            }
        }

        static bool send_all(int fd, const unsigned char* p, size_t n) {
            while (n) {
                const ssize_t w = ::send(fd, p, n, 0);
                if (w <= 0) {
                    return false;
                }
                p += w;
                n -= size_t(w);
            }
            return true;
        }

        void run() {
            int client = -1;
            while (!stop && client < 0) {
                pollfd p = {listen_fd, POLLIN, 0};
                if (::poll(&p, 1, 50) > 0) {
                    client = ::accept(listen_fd, nullptr, nullptr);
                }
            }
            if (client < 0) {
                return;
            }
            int server = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons(target);
            if (server < 0 || ::connect(server, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                ::close(client);
                if (server >= 0) {
                    ::close(server);
                }
                return;
            }
            std::vector<unsigned char> pending;   // the client's bytes not yet passed on
            std::vector<unsigned char> server_head;   // the server's first 43 bytes: a record's head, a handshake's, the version, the random
            bool first_done = false;
            unsigned char buf[16384];
            while (!stop) {
                if (!first_done && pending.size() >= 5) {
                    const size_t need = 5 + (size_t(pending[3]) << 8 | pending[4]);
                    if (pending.size() >= need) {
                        if (!send_all(server, pending.data(), need)) {
                            break;
                        }
                        pending.erase(pending.begin(), pending.begin() + std::ptrdiff_t(need));
                        first_done = true;
                    }
                }
                if (first_done && !pending.empty()) {
                    if (release) {
                        if (!send_all(server, pending.data(), pending.size())) {
                            break;
                        }
                        pending.clear();
                    } else {
                        holding = true;
                    }
                }
                pollfd p[2] = {{client, POLLIN, 0}, {server, POLLIN, 0}};
                if (::poll(p, 2, 20) <= 0) {
                    continue;
                }
                if (p[0].revents) {
                    const ssize_t r = ::recv(client, buf, sizeof buf, 0);
                    if (r <= 0) {
                        break;
                    }
                    pending.insert(pending.end(), buf, buf + r);
                }
                if (p[1].revents) {
                    const ssize_t r = ::recv(server, buf, sizeof buf, 0);
                    if (r <= 0 || !send_all(client, buf, size_t(r))) {
                        break;
                    }
                    for (ssize_t i = 0; i < r && server_head.size() < 43; ++i) {
                        server_head.push_back(buf[i]);
                    }
                    if (server_head.size() == 43) {
                        // ServerHello.random of a HelloRetryRequest: SHA-256 of
                        // "HelloRetryRequest" (RFC 8446 §4.1.3), printed by
                        // python3's hashlib
                        static constexpr unsigned char retry[32] = {
                            0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
                            0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C,
                        };
                        saw_retry = server_head[5] == 2 && std::memcmp(server_head.data() + 11, retry, sizeof retry) == 0;
                        server_head.push_back(0);   // looked at once
                    }
                }
            }
            ::close(client);
            ::close(server);
        }
    };

    // The condition polled until it holds; the limit a net (RULES, tests
    // under load), not a measure
    template<class F>
    bool eventually_true(F f) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < end) {
            if (f()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return f();
    }

    // The test's CA, the identity the manager replaces (its key's scalar
    // looked for) and the one replacing it
    crypto::x509::certificate root_of(const crypto::p256::private_key& ca) {
        crypto::x509::certificate_template rt;
        rt.common_name = "replaced identity root";
        rt.is_ca = true;
        return value_of(crypto::x509::create_certificate(rt, ca));
    }

    crypto_test::P256Scalar scalar_of(const crypto::p256::private_key& key) {
        crypto_test::P256Scalar s;
        const crypto::secret_bytes der = key.to_sec1_der();   // zeroed as it goes
        EXPECT_TRUE(s.read(reinterpret_cast<const unsigned char*>(der.as_span().data()), der.size()));
        return s;
    }

    net::tls::identity next_of(const crypto::p256::private_key& ca, const crypto::x509::certificate& root) {
        const auto other = crypto::p256::private_key::generate();
        return value_of(net::tls::identity::from_key(crypto::x509::chain{leaf_named(ca, root, other, "example.test")}, other));
    }

    struct ReplacedIdentity {
        crypto::p256::private_key ca = crypto::p256::private_key::generate();
        crypto::x509::certificate root = root_of(ca);
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        crypto::x509::certificate leaf = leaf_named(ca, root, key, "example.test");
        crypto_test::P256Scalar scalar = scalar_of(key);
        net::tls::identity next = next_of(ca, root);

        // The places holding the replaced identity's scalar, either order
        size_t places() const {
            return places_of({{scalar.le, sizeof scalar.le}, {scalar.be, sizeof scalar.be}});
        }
    };
}

// No handshake under way at the replacement: the identity is closed at once,
// though the connection that chose it is still open
TEST(NetSecretsFreed_Tests, AcmeManagerClosesAReplacedIdentityAtOnce) {
    ReplacedIdentity r;
    ManagedSite site;
    collector::force_collect(true);   // what earlier work let go is swept before the count
    crypto_test::LiveHeapWindow window;   // the blocks the search sees under the address sanitizer (live_heap.h)
    const size_t before = r.places();   // the test's own key
    crypto_test::begin_freed_watch_all_threads(reinterpret_cast<const char*>(r.scalar.le), sizeof r.scalar.le);
    {
        auto id = value_of(net::tls::identity::from_key(crypto::x509::chain{r.leaf}, r.key));
        net::acme::detail::keep_identity(site.s, string("example.test"), id);
    }
    EXPECT_GT(r.places(), before) << "the identity's key not found: the search does not see it where it lies";
    auto conn = net::tls::connect(string("127.0.0.1:" + std::to_string(site.port())), client_of(r.root));
    ASSERT_TRUE(conn.has_value()) << conn.error().message().as_string_view();
    auto line = conn->read_line();
    ASSERT_TRUE(line && *line && **line == "ok");   // the server's handshake ended
    EXPECT_TRUE(net::tls::state_of(*conn)->peer_certificates[0] == r.leaf);
    net::acme::detail::keep_identity(site.s, string("example.test"), r.next);   // its replacement
    EXPECT_EQ(r.places(), before) << "the replaced identity's key held after its replacement, its handshake over";
    EXPECT_EQ(crypto_test::end_freed_watch_all_threads(), 0u) << "a block freed with the key in it";
    (void)conn->close();
}

// A HelloRetryRequest between the choice and the signature (the server's
// groups P-256 alone, the client's first hello sharing X25519MLKEM768 and
// X25519): the client's second hello held while the manager replaces the
// identity the first one chose. The handshake still signs with it and ends;
// the identity is closed by that end
TEST(NetSecretsFreed_Tests, AcmeManagerClosesAReplacedIdentityAfterItsHandshake) {
    ReplacedIdentity r;
    ManagedSite site({net::tls::group::secp256r1});
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = r.places();
    crypto_test::begin_freed_watch_all_threads(reinterpret_cast<const char*>(r.scalar.le), sizeof r.scalar.le);
    {
        auto id = value_of(net::tls::identity::from_key(crypto::x509::chain{r.leaf}, r.key));
        net::acme::detail::keep_identity(site.s, string("example.test"), id);
    }
    HoldingProxy proxy(site.port());
    auto connecting = async::spawn(net::tls::async_connect(string("127.0.0.1:" + std::to_string(proxy.port)), client_of(r.root)));
    ASSERT_TRUE(eventually_true([&] { return proxy.holding.load(); })) << "no second hello after the server's answer";
    ASSERT_TRUE(proxy.saw_retry.load()) << "the server's answer no HelloRetryRequest: the identity was signed with before the hold";
    net::acme::detail::keep_identity(site.s, string("example.test"), r.next);   // replaced while its handshake waits
    EXPECT_GT(r.places(), before) << "the identity closed while a handshake that chose it was under way";
    proxy.release = true;
    auto conn = connecting.wait();
    ASSERT_TRUE(conn.has_value()) << conn.error().message().as_string_view();
    auto line = conn->read_line();
    ASSERT_TRUE(line && *line && **line == "ok");
    EXPECT_TRUE(net::tls::state_of(*conn)->peer_certificates[0] == r.leaf) << "the handshake signed with another identity";
    EXPECT_TRUE(eventually_true([&] { return r.places() == before; })) << "the replaced identity's key held after its handshake ended";
    EXPECT_EQ(crypto_test::end_freed_watch_all_threads(), 0u) << "a block freed with the key in it";
    (void)conn->close();
}
#endif

#if defined(__APPLE__)
// The secret fields of a request (package 1347): an SSE-C key's base64 (s3)
// and a session token (sigv4) go as request::set_secret_header's fields,
// signed from the request's record as a view, the canonical request and a
// presigned URL's way to it built in wiping storage, the head (HTTP/1.1) or
// the HEADERS block (HTTP/2, a literal never indexed) zeroed once written.
// Each case counts the places that hold a form of the secret (plain blocks
// in use and managed memory, the free slots of sweeps included) before the
// work and after it and the client's close(), and runs the work under the
// quarantine of entry 1271 (every block freed on any thread kept and
// searched for every form: the key's bytes and their base64 at each
// alignment, the token, the HPACK Huffman code of the value, the token's
// escaped form in a query). The peer is the test's own, raw, on a thread
// of its own, its reads in a buffer made before the work and zeroed before
// it ends: an sgcl server would keep the fields in its head (DESIGN 1406)
// and sigv4::verify copies them (the sketch's 3.5). On c6dd81041 every case
// fails: the base64 and the token were plain fields, copied by sign into
// grown std::strings, indexed into the HPACK table, and presign built its
// query and canonical request in grown std::strings.
namespace {
    // n characters of letters and digits, and with `escaped` a '/' and a '+'
    // every 7 (what a query escapes), on this stack
    template<size_t N>
    struct FieldSecret {
        char text[N] = {};

        explicit FieldSecret(bool escaped) {
            unsigned char r[N];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), N));
            static constexpr char digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
            for (size_t i = 0; i < N; ++i) {
                text[i] = escaped && i % 7 == 3 ? (i % 2 ? '/' : '+') : digits[r[i] % 62];
            }
            crypto::detail::secure_zero(r, sizeof r);
        }

        ~FieldSecret() {
            crypto::detail::secure_zero(text, sizeof text);
        }

        FieldSecret(const FieldSecret&) = delete;
        FieldSecret& operator=(const FieldSecret&) = delete;

        std::string_view view() const {
            return std::string_view(text, N);
        }
    };

    struct Shape {
        const void* p;
        size_t n;
    };

    // How many places hold one of the forms: plain blocks in use and places in managed memory
    size_t places_holding(std::initializer_list<Shape> forms) {
        size_t all = 0;
        for (const Shape& f : forms) {
            const auto* b = static_cast<const unsigned char*>(f.p);
            {
                managed_scan::bytes_t pattern(b, b + f.n);   // a plain block of its own, zeroed before it goes
                all += managed_scan::occurrences(pattern);
                crypto::detail::secure_zero(pattern.data(), pattern.size());
            }
            all += crypto_test::live_blocks_holding(b, f.n);
        }
        return all;
    }

    crypto_test::quarantine_result quarantine_end(std::initializer_list<Shape> secrets) {
        crypto_test::quarantine_secret list[8];
        size_t n = 0;
        for (const Shape& s : secrets) {
            if (n < std::size(list)) {
                list[n++] = {s.p, s.n};
            }
        }
        return crypto_test::end_quarantine(list, n);
    }

    std::string huffman_code(std::string_view v) {
        std::string out;
        net::http::detail::h2::huffman_encode(out, v);
        return out;
    }

    // One answer of the raw peer, in both protocols: HTTP/1.1's text, and
    // HTTP/2's HEADERS block (:status 200 from the static table, RFC 7541
    // Appendix A, then each field a literal without indexing of a new name,
    // §6.2.2) with the body as one DATA frame
    struct RawAnswer {
        std::string h1;
        std::string block;
        std::string body;
    };

    RawAnswer raw_answer(std::initializer_list<std::pair<std::string_view, std::string_view>> fields, std::string_view body) {
        RawAnswer a;
        a.h1 = "HTTP/1.1 200 OK\r\n";
        a.block.push_back(char(0x88));
        for (const auto& [name, value] : fields) {
            a.h1 += std::string(name) + ": " + std::string(value) + "\r\n";
            std::string lower(name);
            for (char& c : lower) {
                c = char(std::tolower(static_cast<unsigned char>(c)));
            }
            a.block.push_back(char(0x00));
            a.block.push_back(char(lower.size()));
            a.block += lower;
            a.block.push_back(char(value.size()));
            a.block += value;
        }
        a.h1 += "\r\n";
        a.h1 += body;
        a.body = std::string(body);
        return a;
    }

    // A peer on a thread of its own answering the requests of one connection
    // in turn, over HTTP/1.1 (each head read to its blank line and its body to
    // its Content-Length) or HTTP/2 by prior knowledge (RFC 9113 §3.4: the
    // answer written when a client stream's HEADERS end), then reading to the
    // client's end; its reads in a buffer made before the work, zeroed before
    // the thread ends
    class RawPeer {
    public:
        RawPeer(bool h2, std::vector<RawAnswer> answers)
        : _h2(h2), _answers(std::move(answers)), _l(net::tcp::listen("127.0.0.1:0").value()) {
        }

        ~RawPeer() {
            join();
            (void)_l.close();
        }

        string url(std::string_view path) const {
            return string("http://127.0.0.1:" + std::to_string(_l.local_endpoint().port()) + std::string(path));
        }

        void start() {
            _t = std::thread([this] { _run(); });
        }

        void join() {
            if (_t.joinable()) {
                _t.join();
            }
        }

        size_t served() const {
            return _served.load();
        }

    private:
        bool _h2;
        std::vector<RawAnswer> _answers;
        net::listener _l;
        std::vector<uint8_t> _in = std::vector<uint8_t>(1 << 20);
        std::thread _t;
        std::atomic<size_t> _served{0};

        bool _more(const net::connection& c, size_t& n) {
            if (n == _in.size()) {
                return false;
            }
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(_in.data() + n), _in.size() - n));
            if (!r || *r == 0) {
                return false;
            }
            n += *r;
            return true;
        }

        bool _write(const net::connection& c, std::string_view s) {
            return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
        }

        void _run() {
            auto c = _l.accept();
            if (c) {
                c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
                if (_h2) {
                    _serve_h2(*c);
                } else {
                    _serve_h1(*c);
                }
                (void)c->close();
            }
            crypto::detail::secure_zero(_in.data(), _in.size());
        }

        void _serve_h1(const net::connection& c) {
            size_t n = 0;
            size_t at = 0;
            for (const RawAnswer& a : _answers) {
                size_t end;
                while ((end = std::string_view(reinterpret_cast<const char*>(_in.data()) + at, n - at).find("\r\n\r\n")) == std::string_view::npos) {
                    if (!_more(c, n)) {
                        return;
                    }
                }
                const std::string_view head(reinterpret_cast<const char*>(_in.data()) + at, end + 4);
                size_t length = 0;
                if (size_t p = head.find("Content-Length: "); p != std::string_view::npos) {
                    for (size_t i = p + 16; i < head.size() && head[i] >= '0' && head[i] <= '9'; ++i) {
                        length = length * 10 + size_t(head[i] - '0');
                    }
                }
                const size_t body_end = at + end + 4 + length;
                while (n < body_end) {
                    if (!_more(c, n)) {
                        return;
                    }
                }
                at = body_end;
                if (!_write(c, a.h1)) {
                    return;
                }
                _served.fetch_add(1);
            }
            while (_more(c, n)) {
            }
        }

        void _serve_h2(const net::connection& c) {
            const uint8_t settings[] = {0, 0, 0, 4, 0, 0, 0, 0, 0};
            if (!_write(c, std::string_view(reinterpret_cast<const char*>(settings), sizeof settings))) {
                return;
            }
            size_t n = 0;
            size_t at = 24;   // past the preface
            size_t next = 0;
            for (;;) {
                while (n < at + 9 || n < at + 9 + (size_t(_in[at]) << 16 | size_t(_in[at + 1]) << 8 | _in[at + 2])) {
                    if (!_more(c, n)) {
                        return;
                    }
                }
                const size_t len = size_t(_in[at]) << 16 | size_t(_in[at + 1]) << 8 | _in[at + 2];
                const uint8_t type = _in[at + 3];
                const uint8_t flags = _in[at + 4];
                const uint32_t stream = (uint32_t(_in[at + 5]) << 24 | uint32_t(_in[at + 6]) << 16 | uint32_t(_in[at + 7]) << 8 | _in[at + 8]) & 0x7FFFFFFF;
                at += 9 + len;
                if (type == 4 && !(flags & 1)) {
                    const uint8_t ack[] = {0, 0, 0, 4, 1, 0, 0, 0, 0};
                    if (!_write(c, std::string_view(reinterpret_cast<const char*>(ack), sizeof ack))) {
                        return;
                    }
                }
                if ((type == 1 || type == 9) && (flags & 4) && next < _answers.size()) {
                    const RawAnswer& a = _answers[next++];
                    std::string frames;
                    auto header = [&](size_t length, uint8_t t, uint8_t f) {
                        frames.push_back(char(length >> 16));
                        frames.push_back(char(length >> 8));
                        frames.push_back(char(length));
                        frames.push_back(char(t));
                        frames.push_back(char(f));
                        frames.push_back(char(stream >> 24));
                        frames.push_back(char(stream >> 16));
                        frames.push_back(char(stream >> 8));
                        frames.push_back(char(stream));
                    };
                    header(a.block.size(), 1, uint8_t(4 | (a.body.empty() ? 1 : 0)));   // HEADERS, END_HEADERS (END_STREAM without a body)
                    frames += a.block;
                    if (!a.body.empty()) {
                        header(a.body.size(), 0, 1);   // DATA, END_STREAM
                        frames += a.body;
                    }
                    if (!_write(c, frames)) {
                        return;
                    }
                    _served.fetch_add(1);
                }
            }
        }
    };

    // The program's own request let go of its token once sent: the page's
    // way to zero it now. The old code had no secret field, only the field
    // (whose text stays in managed memory): the form the old-code check
    // compiles (RULES §14, pitfall 15)
    template<class R>
    void forget_token(R& r) {
        if constexpr (requires { r.set_secret_header(string("X-Amz-Security-Token"), string_view()); }) {
            r.set_secret_header(string("X-Amz-Security-Token"), string_view());
        } else {
            r.set_header("X-Amz-Security-Token", "");
        }
    }
}

// A PUT with an SSE-C key and a copy under it (the source's HEAD, then the
// PUT with the destination's and the source's keys), over HTTP/1.1 and
// HTTP/2: no form of the key anywhere once the client is closed, none in a
// block freed meanwhile
TEST(NetSecretsFreed_Tests, S3CustomerKeyLeavesNoCopyBehind) {
    for (const bool h2 : {false, true}) {
        unsigned char raw[32];
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
        char b64[44];
        ASSERT_EQ(encoding::base64::standard.encode_to(span<char>(b64, sizeof b64), span<const byte>(reinterpret_cast<const byte*>(raw), sizeof raw)), sizeof b64);
        const std::string huffman = huffman_code(std::string_view(b64, sizeof b64));
        crypto::secret_bytes kb(32);
        std::memcpy(kb.as_span().data(), raw, sizeof raw);
        const net::s3::sse_customer_key key(kb);
        const std::string copied = "<CopyObjectResult><ETag>&quot;c&quot;</ETag><LastModified>2026-01-01T00:00:00.000Z</LastModified></CopyObjectResult>";
        RawPeer peer(h2, {raw_answer({{"ETag", "\"p\""}, {"Content-Length", "0"}}, ""),
                          raw_answer({{"ETag", "\"p\""}, {"Content-Length", "5"}, {"Last-Modified", "Thu, 01 Jan 2026 00:00:00 GMT"}}, ""),
                          raw_answer({{"Content-Length", std::to_string(copied.size())}}, copied)});
        const std::string data(1024, 'd');
        const std::initializer_list<Shape> forms = {{raw, sizeof raw}, {b64, sizeof b64}, {huffman.data(), huffman.size()}};
        collector::force_collect(true);
        crypto_test::LiveHeapWindow window;
        const size_t before = places_holding(forms);
        bool put = false, copy = false;
        crypto_test::begin_quarantine();
        {
            net::s3::options o;
            o.credentials.access_key = "AKIDEXAMPLE";
            o.credentials.secret_key = "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY";
            o.retries = 0;
            o.path_style = true;
            o.http.h2c = h2;
            o.http.timeout = std::chrono::seconds(30);
            peer.start();
            net::s3::client c(peer.url("").as_string_view(), o);
            net::s3::put_options po;
            po.sse_customer = key;
            put = c.put(string("bkt"), string("k"), span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()), po).has_value();
            copy = c.copy(string("bkt"), string("k"), string("bkt"), string("k2"), po).has_value();
            c.close();
            o.http.close();   // the pool the client was given (its copy shares it): its connection ended
            peer.join();
        }
        const size_t after = places_holding(forms);
        const auto q = quarantine_end(forms);
        const char* proto = h2 ? "HTTP/2" : "HTTP/1.1";
        EXPECT_TRUE(put) << proto;
        EXPECT_TRUE(copy) << proto;
        EXPECT_EQ(peer.served(), 3u) << proto;
        EXPECT_EQ(after, before) << proto << ": a form of the key held after the requests and the client's close()";
        EXPECT_EQ(q.with_secret, 0u) << proto << ": " << q.with_secret << " block(s) freed holding form " << q.secret << " as " << q.form;
        EXPECT_EQ(q.missed, 0u) << proto;
        crypto::detail::secure_zero(raw, sizeof raw);
        crypto::detail::secure_zero(b64, sizeof b64);
    }
}

// A GET signed with a session token and sent, over HTTP/1.1 and HTTP/2, the
// program's request letting go of its token once answered: no form of the
// token anywhere once the client is closed, none in a block freed meanwhile
TEST(NetSecretsFreed_Tests, SigV4SessionTokenLeavesNoCopyBehind) {
    for (const bool h2 : {false, true}) {
        const FieldSecret<40> token(true);
        const std::string huffman = huffman_code(token.view());
        RawPeer peer(h2, {raw_answer({{"Content-Length", "2"}}, "ok")});
        const std::initializer_list<Shape> forms = {{token.text, sizeof token.text}, {huffman.data(), huffman.size()}};
        collector::force_collect(true);
        crypto_test::LiveHeapWindow window;
        const size_t before = places_holding(forms);
        bool answered = false;
        crypto_test::begin_quarantine();
        {
            net::http::client c;
            c.proxy = net::http::proxy();
            c.h2c = h2;
            c.timeout = std::chrono::seconds(30);
            peer.start();
            net::http::request r("GET", peer.url("/bkt/k"));
            net::sigv4::credentials cr;
            cr.access_key = "AKIDEXAMPLE";
            cr.secret_key = "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY";
            cr.session_token = crypto::secret_text(token.view());
            net::sigv4::options so;
            so.time = time::datetime::from_unix(1369353600, time::zone::utc());
            net::sigv4::sign(r, cr, so);
            auto res = c.send(r);
            answered = res && res->status() == 200 && res->text().has_value();
            forget_token(r);
            c.close();
            peer.join();
        }
        const size_t after = places_holding(forms);
        const auto q = quarantine_end(forms);
        const char* proto = h2 ? "HTTP/2" : "HTTP/1.1";
        EXPECT_TRUE(answered) << proto;
        EXPECT_EQ(peer.served(), 1u) << proto;
        EXPECT_EQ(after, before) << proto << ": a form of the token held after the request and the client's close()";
        EXPECT_EQ(q.with_secret, 0u) << proto << ": " << q.with_secret << " block(s) freed holding form " << q.secret << " as " << q.form;
        EXPECT_EQ(q.missed, 0u) << proto;
    }
}

// A presigned URL made with a session token: the URL is the program's (its
// token escaped in the query, one place while it lives), and no block
// freed on the way to it holds a form of the token
TEST(NetSecretsFreed_Tests, SigV4PresignWithATokenLeavesNoCopyBehind) {
    const FieldSecret<40> token(true);
    std::string escaped;   // the token as the query writes it (RFC 3986 §2.1, upper-case digits as SigV4 asks)
    for (char ch : token.view()) {
        if (ch == '/' || ch == '+') {
            escaped += ch == '/' ? "%2F" : "%2B";
        } else {
            escaped += ch;
        }
    }
    const std::initializer_list<Shape> forms = {{escaped.data(), escaped.size()}};
    const std::string needle = "X-Amz-Security-Token=" + escaped;   // made before the count: a place of its own, never a block freed in the watch
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_holding(forms);
    size_t with_url = 0;
    bool in_url = false;
    crypto_test::begin_quarantine();
    {
        net::sigv4::credentials cr;
        cr.access_key = "AKIDEXAMPLE";
        cr.secret_key = "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY";
        cr.session_token = crypto::secret_text(token.view());
        net::sigv4::options so;
        so.time = time::datetime::from_unix(1369353600, time::zone::utc());
        const string url = net::sigv4::presign("GET", string("https://examplebucket.s3.amazonaws.com/test.txt?x=1"), cr, hour, so);
        in_url = url.as_string_view().find(needle) != std::string_view::npos;
        with_url = places_holding(forms);
    }
    const auto q = quarantine_end({{token.text, sizeof token.text}, {escaped.data(), escaped.size()}});
    EXPECT_TRUE(in_url);
    EXPECT_EQ(with_url, before + 1) << "the escaped token in a place besides the URL";
    EXPECT_EQ(q.with_secret, 0u) << q.with_secret << " block(s) freed holding form " << q.secret << " as " << q.form;
    EXPECT_EQ(q.missed, 0u);
}
#endif

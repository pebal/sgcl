//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The TLS connection's own paths (src/net/tls/detail/impl.h), our client
// and our server over the loopback: a close from another task ending a
// read and a write in progress (the semantics of connection.md, the
// transport's raw operations called with no lock of its own); a write begun
// without waiting (start_write, as the http server writes) whose record the
// socket takes in part, its tail sent before anything else and before the
// close_notify of async_close; the read without a frame (try_read) the http
// server's head takes, and read_line's buffer above the connection; the
// alerts of a failed handshake as each side reads them (before the server's
// hello, a chain the client refuses, a record the client cannot open); the
// records between the parts of a handshake message split after the
// handshake (a server of the test's own, at the level of records); a write
// at the address of a try whose rest never came.
#include <tests/types.h>
#include <src/net/ssh/detail/kex.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls_state.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/types.h>
#include <src/net/tls/detail/record.h>
#include <tests/source_root.h>
#include <tests/common/memory_meter.h>

#include <sgcl/net/tls.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

namespace tls = sgcl::net::tls;

namespace {
    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // Two ends of a TLS connection over the loopback, ours on both sides
    struct Pair {
        net::connection client, server;
    };

    Pair tls_pair() {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        tls::config scfg;
        scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        std::atomic<bool> ok = false;
        net::connection accepted;
        std::thread t([&] {
            auto a = l->accept();
            if (!a) {
                return;
            }
            auto s = tls::server(*a, scfg);
            if (s) {
                accepted = *s;
                ok = true;
            }
        });
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), ccfg);
        t.join();
        (void)l->close();
        EXPECT_TRUE(c.has_value());
        EXPECT_TRUE(ok.load());
        return Pair{c ? *c : net::connection(), accepted};
    }

    std::vector<byte> pattern(size_t n) {
        std::vector<byte> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = byte(uint8_t(i * 131 + 7));
        }
        return v;
    }
}

// close() from another task ends an awaited read and an awaited write in
// progress with io::errc::closed: nothing hangs, nothing is used after the
// close (the transport's descriptor goes back when the last one lets go)
TEST(TlsImpl_Tests, CloseEndsAReadAndAWriteInProgress) {
    for (int round = 0; round < 20; ++round) {
        auto p = tls_pair();
        ASSERT_TRUE(p.client && p.server);
        net::connection c = p.client;
        // the read waits (the server sends nothing); the write fills the
        // socket (the server reads nothing) and waits
        const sgcl::vector<byte> big(sgcl::from_range, pattern(8 << 20));   // its slice, with the owner, kept by the writing task's frame
        auto reading = async::spawn([](net::connection c) -> async::task<expected<size_t, io::error>> {
            sgcl::vector<byte> buf(4096);   // an async read keeps its buffer: a managed one
            co_return co_await c.async_read(buf.as_slice());
        }(c));
        auto writing = async::spawn([](net::connection c, slice<const byte> data) -> async::task<expected<size_t, io::error>> {
            co_return co_await c.async_write(data);
        }(c, big.as_slice()));
        std::this_thread::sleep_for(std::chrono::milliseconds(round % 5 * 3 + 1));
        auto closing = async::spawn([](net::connection c) -> async::task<expected<void, io::error>> {
            co_return co_await c.async_close();
        }(c));
        auto r = reading.wait();
        auto w = writing.wait();
        (void)closing.wait();
        ASSERT_FALSE(r.has_value());
        EXPECT_TRUE(r.error().is_closed()) << std::string(r.error().message().as_string_view());
        ASSERT_FALSE(w.has_value());
        EXPECT_TRUE(w.error().is_closed() || w.error().is_timeout()) << std::string(w.error().message().as_string_view());
        EXPECT_TRUE(c.is_closed());
        EXPECT_FALSE(c.write(sgcl::string("after\n")).has_value());
        (void)p.server.close();
    }
}

// A write begun without waiting (as the http server writes a response):
// the records the socket takes whole go at once, a record taken in part
// keeps its tail, and the rest of the write sends the tail first and never
// seals that plaintext again; the peer reads the data whole and in order
TEST(TlsImpl_Tests, AStartedWriteKeepsTheTailOfARecord) {
    auto p = tls_pair();
    ASSERT_TRUE(p.client && p.server);
    auto data = pattern(6 << 20);   // more than the socket's buffers
    auto& impl = net::detail::ConnectionAccess::impl(p.client);
    auto started = impl.start_lent_write(span<const byte>(data.data(), data.size()));
    ASSERT_TRUE(started.rest.has_value());   // the socket did not take it all
    std::vector<byte> got;
    std::thread reader([&] {
        byte buf[65536];
        while (got.size() < data.size()) {
            auto n = p.server.read(buf);
            if (!n || *n == 0) {
                break;
            }
            got.insert(got.end(), buf, buf + *n);
        }
    });
    auto rest = started.rest->wait();
    ASSERT_TRUE(rest.has_value()) << std::string(rest.error().message().as_string_view());
    EXPECT_EQ(*rest, data.size());
    reader.join();
    ASSERT_EQ(got.size(), data.size());
    EXPECT_TRUE(got == data);
    // and the connection goes on: a line each way
    ASSERT_TRUE(p.client.write(sgcl::string("after\n")).has_value());
    auto line = p.server.read_line();
    ASSERT_TRUE(line && *line);
    EXPECT_EQ(std::string((*line)->as_string_view()), "after");
}

// async_close with the tail of a record not yet sent: the tail first, then
// the close_notify, so the peer reads a prefix of the data in whole records
// and then the end of the stream (not a record cut, not a bad record)
TEST(TlsImpl_Tests, AsyncCloseSendsTheTailThenCloseNotify) {
    auto p = tls_pair();
    ASSERT_TRUE(p.client && p.server);
    auto data = pattern(6 << 20);
    auto& impl = net::detail::ConnectionAccess::impl(p.client);
    auto started = impl.start_lent_write(span<const byte>(data.data(), data.size()));
    ASSERT_TRUE(started.rest.has_value());
    // the rest of the write is dropped unawaited: only the tail of the last
    // record the socket took in part remains, queued
    started.rest.reset();
    std::vector<byte> got;
    optional<io::error> end;
    std::thread reader([&] {
        byte buf[65536];
        for (;;) {
            auto n = p.server.read(buf);
            if (!n) {
                end = n.error();
                break;
            }
            if (*n == 0) {
                break;   // close_notify
            }
            got.insert(got.end(), buf, buf + *n);
        }
    });
    auto closed = p.client.async_close().wait();
    EXPECT_TRUE(closed.has_value());
    reader.join();
    EXPECT_FALSE(end.has_value()) << std::string(end ? end->message().as_string_view() : std::string_view());
    ASSERT_GT(got.size(), 0u);
    ASSERT_LE(got.size(), data.size());
    EXPECT_TRUE(std::equal(got.begin(), got.end(), data.begin()));   // a prefix, in order
    EXPECT_EQ(got.size() % tls::detail::MaxPlaintext, 0u);          // whole records
}

// The read without a frame (ConnImpl::try_read, the http server's head):
// the plaintext held first, a record read ahead, nullopt with no whole
// record; and read_line's buffer above the connection, the plaintext
// straight into it
TEST(TlsImpl_Tests, TryReadAndReadLine) {
    auto p = tls_pair();
    ASSERT_TRUE(p.client && p.server);
    auto& impl = net::detail::ConnectionAccess::impl(p.server);
    byte buf[4];
    bool slow = false;
    auto none = impl.try_read(buf, slow);   // nothing sent yet
    ASSERT_TRUE(none.has_value());
    EXPECT_FALSE(slow);
    EXPECT_FALSE(none->has_value());
    ASSERT_TRUE(p.client.write(sgcl::string("abcdefgh")).has_value());
    std::string got;
    for (int i = 0; i < 30000 && got.size() < 8; ++i) {   // 30 s: a net, not a measure
        auto r = impl.try_read(buf, slow);
        ASSERT_TRUE(r.has_value());
        ASSERT_FALSE(slow);
        if (*r) {
            got.append(reinterpret_cast<const char*>(buf), **r);   // 4 of the record, then the 4 held
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    EXPECT_EQ(got, "abcdefgh");
    ASSERT_TRUE(p.client.write(sgcl::string("one\ntwo\n")).has_value());
    auto one = p.server.read_line();
    auto two = p.server.read_line();
    ASSERT_TRUE(one && *one && two && *two);
    EXPECT_EQ(std::string((*one)->as_string_view()), "one");
    EXPECT_EQ(std::string((*two)->as_string_view()), "two");
    // the line buffer above the connection: try_read now takes the slow way
    auto after = impl.try_read(buf, slow);
    EXPECT_TRUE(slow);
    (void)after;
}

// An alert in the clear before the server's hello: the error names the
// alert as the peer's, and only close_notify and protocol_version (what a
// server without TLS 1.3, an AWS load balancer among them, answers a hello
// of 1.3 alone with) add the guess that the server has no TLS 1.3
TEST(TlsImpl_Tests, AnAlertBeforeTheServersHello) {
    // close_notify, protocol_version, handshake_failure, no_application_protocol
    for (uint8_t description : {uint8_t(0), uint8_t(70), uint8_t(40), uint8_t(120)}) {
        auto l = sgcl::net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        sgcl::net::listener listener = *l;
        std::thread server([&listener, description] {   // by reference: no tracked handle in a std::thread's state
            auto c = listener.accept();
            if (!c) {
                return;
            }
            std::byte hello[512];
            (void)c->read(hello);   // the ClientHello, or its start
            const uint8_t level = description == 0 ? 1 : 2;
            const uint8_t record[] = {0x15, 0x03, 0x03, 0x00, 0x02, level, description};
            (void)c->write(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(record), sizeof(record)));
            // closed once the client, having read the alert, closed its end
            // (a close with the hello's rest unread resets the connection,
            // which could come before the client read the alert: a pause of
            // 100 ms stood for this wait); 30 s a net
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            for (;;) {
                auto n = c->read(hello);
                if (!n || *n == 0) {
                    break;
                }
            }
            (void)c->close();
        });
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(listener.local_endpoint().port())));
        server.join();
        (void)listener.close();
        ASSERT_FALSE(c) << int(description);
        const std::string m(c.error().message().as_string_view());
        const char* want = description == 0 ? "remote error: tls: close notify, before the server's hello (no TLS 1.3?)"
                         : description == 70 ? "remote error: tls: protocol version not supported, before the server's hello (no TLS 1.3?)"
                         : description == 40 ? "remote error: tls: handshake failure, before the server's hello"
                                             : "remote error: tls: no application protocol, before the server's hello";
        EXPECT_NE(m.find(want), std::string::npos) << m;
        if (description == 40 || description == 120) {
            EXPECT_EQ(m.find("TLS 1.3"), std::string::npos) << m;
        }
        EXPECT_TRUE(tls::is_remote(c.error()));
        ASSERT_TRUE(tls::alert_of(c.error()));
        EXPECT_EQ(int(*tls::alert_of(c.error())), int(description));
        EXPECT_FALSE(tls::certificate_reason(c.error()));
    }
}

namespace {
    // A handshake of our client and our server over the loopback, each
    // side's result
    struct Outcome {
        expected<net::connection, io::error> client, server;
    };

    Outcome handshake(const tls::config& ccfg, const tls::config& scfg) {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        // the server's result made in a managed object, not in this thread's stack
        auto served = make_tracked<expected<net::connection, io::error>>(unexpected(io::error(io::errc::closed, "accept", "")));
        std::thread t([&] {
            auto a = l->accept();
            if (a) {
                *served = tls::server(*a, scfg);
            }
        });
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), ccfg);
        t.join();
        (void)l->close();
        return Outcome{c, *served};
    }

    tls::config server_config() {
        tls::config c;
        c.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        return c;
    }

    tls::config client_config(const char* name) {
        tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        c.server_name = sgcl::string(name);
        return c;
    }
}

// ALPN with nothing in common: the server refuses before its hello with
// no_application_protocol, and the client's error says that, not "no TLS 1.3"
TEST(TlsImpl_Tests, AnAlpnMismatchReadsAsWhatItIs) {
    auto ccfg = client_config("localhost");
    ccfg.alpn = {sgcl::string("http/1.1")};
    auto scfg = server_config();
    scfg.alpn = {sgcl::string("h2")};
    auto o = handshake(ccfg, scfg);
    ASSERT_FALSE(o.client);
    ASSERT_FALSE(o.server);
    const std::string m(o.client.error().message().as_string_view());
    EXPECT_NE(m.find("remote error: tls: no application protocol"), std::string::npos) << m;
    EXPECT_EQ(m.find("TLS 1.3"), std::string::npos) << m;
    EXPECT_TRUE(tls::is_remote(o.client.error()));
    EXPECT_EQ(tls::alert_of(o.client.error()), tls::alert::no_application_protocol);
    EXPECT_EQ(tls::alert_of(o.server.error()), tls::alert::no_application_protocol);
    EXPECT_FALSE(tls::is_remote(o.server.error()));
}

// A client that refuses the server's chain says why to the server: its
// alert goes under the handshake keys the server reads with since its hello,
// so the server's error is the client's alert (bad_certificate for a name
// the certificate does not hold, unknown_ca for an authority the client does
// not know), never "unexpected message"
TEST(TlsImpl_Tests, TheServerSeesWhyTheClientRefusedItsChain) {
    {
        auto o = handshake(client_config("wrong.test"), server_config());
        ASSERT_FALSE(o.client);
        ASSERT_FALSE(o.server);
        EXPECT_EQ(tls::certificate_reason(o.client.error()), crypto::x509::reason::hostname_mismatch);
        const std::string m(o.server.error().message().as_string_view());
        EXPECT_NE(m.find("remote error: tls: bad certificate"), std::string::npos) << m;
        EXPECT_TRUE(tls::is_remote(o.server.error()));
        EXPECT_EQ(tls::alert_of(o.server.error()), tls::alert::bad_certificate);
    }
    {
        auto ccfg = client_config("localhost");
        ccfg.roots = crypto::x509::certificate_pool();
        auto o = handshake(ccfg, server_config());
        ASSERT_FALSE(o.client);
        ASSERT_FALSE(o.server);
        EXPECT_EQ(tls::certificate_reason(o.client.error()), crypto::x509::reason::unknown_authority);
        const std::string m(o.server.error().message().as_string_view());
        EXPECT_NE(m.find("remote error: tls: unknown certificate authority"), std::string::npos) << m;
        EXPECT_EQ(tls::alert_of(o.server.error()), tls::alert::unknown_ca);
    }
}

// A record the client cannot open after the server's hello (a failure of the
// record layer, not of the handshake machine): the client's bad_record_mac
// goes under its handshake keys, a change_cipher_spec first, as the
// machine's own alerts do, so the server reads it as the client's alert and
// not as "unexpected message". A relay between the two flips the last byte
// (the tag) of the server's first encrypted record, its EncryptedExtensions.
TEST(TlsImpl_Tests, TheServerSeesTheClientsRecordFailure) {
    auto front = net::tcp::listen("127.0.0.1:0");
    auto back = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(front);
    ASSERT_TRUE(back);
    // the server's result made in a managed object, not in this thread's stack
    auto served = make_tracked<expected<net::connection, io::error>>(unexpected(io::error(io::errc::closed, "accept", "")));
    std::thread server([&] {
        auto a = back->accept();
        if (a) {
            *served = tls::server(*a, server_config());
        }
    });
    std::atomic<bool> flipped = false;
    std::thread relay([&] {
        auto from_client = front->accept();
        if (!from_client) {
            return;
        }
        auto to_server = net::tcp::connect(back->local_endpoint());
        if (!to_server) {
            (void)from_client->close();
            return;
        }
        net::connection c = *from_client, s = *to_server;
        std::thread upstream([&c, &s] {
            std::byte b[4096];
            for (;;) {
                auto n = c.read(b);
                if (!n || *n == 0 || !s.write(sgcl::span<const std::byte>(b, *n))) {
                    break;
                }
            }
            (void)s.close_write();
        });
        // downstream, record by record: the first of type application_data
        // (23) after the hello gets its last byte flipped
        std::vector<std::byte> pending;
        std::byte b[4096];
        for (;;) {
            auto n = s.read(b);
            if (!n || *n == 0) {
                break;
            }
            pending.insert(pending.end(), b, b + *n);
            size_t whole = 0;
            while (pending.size() - whole >= 5) {
                const size_t len = size_t(uint8_t(pending[whole + 3])) << 8 | uint8_t(pending[whole + 4]);
                if (pending.size() - whole < 5 + len) {
                    break;
                }
                if (uint8_t(pending[whole]) == 23 && !flipped.exchange(true)) {
                    pending[whole + 5 + len - 1] ^= std::byte{1};
                }
                whole += 5 + len;
            }
            if (whole > 0 && !c.write(sgcl::span<const std::byte>(pending.data(), whole))) {
                break;
            }
            pending.erase(pending.begin(), pending.begin() + std::ptrdiff_t(whole));
        }
        // the server is done (it has read the client's alert): the client's
        // end closed ends the upstream read
        (void)c.close();
        upstream.join();
        (void)s.close();
    });
    auto ccfg = client_config("localhost");
    auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(front->local_endpoint().port())), ccfg);
    if (c) {
        (void)c->close();
    }
    relay.join();
    server.join();
    (void)front->close();
    (void)back->close();
    EXPECT_TRUE(flipped.load());
    ASSERT_FALSE(c);
    EXPECT_EQ(tls::alert_of(c.error()), tls::alert::bad_record_mac);
    EXPECT_FALSE(tls::is_remote(c.error()));
    ASSERT_FALSE(*served);
    const std::string m(served->error().message().as_string_view());
    EXPECT_NE(m.find("remote error: tls: bad record MAC"), std::string::npos) << m;
    EXPECT_TRUE(tls::is_remote(served->error()));
    EXPECT_EQ(tls::alert_of(served->error()), tls::alert::bad_record_mac);
}

// close() from one thread while a read runs on another (http::server::close
// over a connection its task reads): the close_notify close() writes fails
// (the peer has gone), and close() must not record that failure where the
// read side reads its state without the record's lock; the read side keeps
// reading what it reads (the end of the stream here). A data race of the
// two was TSan's finding in HttpHttps_Tests.AFileWrittenAsTheBody; under
// TSan this test shows it, elsewhere it checks that the read ends as it should
TEST(TlsImpl_Tests, CloseWhileAReadRunsOnAnotherThread) {
    for (int round = 0; round < 5; ++round) {
        auto p = tls_pair();
        ASSERT_TRUE(p.client && p.server);
        net::connection server = p.server;
        std::atomic<bool> stop = false;
        std::atomic<int> ends = 0;
        std::thread reader([&server, &stop, &ends] {
            byte buf[256];
            while (!stop.load()) {
                auto n = server.read(buf);
                if (!n || *n == 0) {
                    ends.fetch_add(1);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        });
        (void)p.client.close();                                      // close_notify, then the socket closed
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        (void)server.write(sgcl::string("into a closed socket\n"));  // the peer answers with a reset
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        (void)server.close();                                        // its close_notify fails: nothing recorded for the reader
        for (int i = 0; i < 30000 && ends.load() == 0; ++i) {        // the reader's end seen before it is stopped (a pause of 5 ms stood for it); 30 s a net
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop = true;
        reader.join();
        EXPECT_GT(ends.load(), 0);
    }
}

// close_write() from one thread while a read runs on another: the peer has
// sent its close_notify and gone, so the read side is at the end of the
// stream, and the close_notify close_write writes fails (a reset). That
// failure is the write side's: the reader keeps reading the end (never the
// write's error), and the writes after it fail. The write side's record of
// the failure and the read side's check of its state once shared a field,
// written under the record's lock and read without it (TSan's finding);
// under TSan this test shows a race of the two, elsewhere it checks that
// each direction keeps its own outcome
TEST(TlsImpl_Tests, CloseWriteFailsWhileAReadRuns) {
    for (int round = 0; round < 3; ++round) {
        auto p = tls_pair();
        ASSERT_TRUE(p.client && p.server);
        net::connection server = p.server;
        std::atomic<bool> stop = false;
        std::atomic<int> ends = 0;
        std::atomic<int> others = 0;
        std::thread reader([&server, &stop, &ends, &others] {
            byte buf[256];
            while (!stop.load()) {
                auto n = server.read(buf);
                if (n && *n == 0) {
                    ends.fetch_add(1);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                } else {
                    others.fetch_add(1);
                }
            }
        });
        (void)p.client.close();                                      // close_notify, then the socket closed
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        (void)server.write(sgcl::string("into a closed socket\n"));  // the peer answers with a reset
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        auto cw = server.close_write();                              // its close_notify fails: the write side's alone
        for (int i = 0; i < 30000 && ends.load() == 0; ++i) {        // the reader's end seen before it is stopped (a pause of 10 ms stood for it); 30 s a net
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop = true;
        reader.join();
        EXPECT_FALSE(cw.has_value());
        EXPECT_GT(ends.load(), 0);
        EXPECT_EQ(others.load(), 0);
        byte buf[16];
        auto r = server.read(buf);
        ASSERT_TRUE(r.has_value()) << std::string(r.error().message().as_string_view());
        EXPECT_EQ(*r, 0u);
        EXPECT_FALSE(server.write(sgcl::string("after\n")).has_value());
        (void)server.close();
    }
}

// A read that fails on a record (bad_record_mac) while writes run on another
// thread: the reader gets its own error, the alert goes out, and every write
// after it fails with the read's error. The read side records its failure
// first and then hands the alert over through an atomic the write side takes
// under the record's lock (where it copies the error to its own field); a
// relay between the two flips the tag of the client's records once told to
TEST(TlsImpl_Tests, ReadFailsWhileAWriteRuns) {
    auto front = net::tcp::listen("127.0.0.1:0");
    auto back = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(front);
    ASSERT_TRUE(back);
    // the server's result made in a managed object, not in this thread's stack
    auto served = make_tracked<expected<net::connection, io::error>>(unexpected(io::error(io::errc::closed, "accept", "")));
    std::thread accept_t([&] {
        auto a = back->accept();
        if (a) {
            *served = tls::server(*a, server_config());
        }
    });
    std::atomic<bool> corrupt = false;
    std::thread relay([&] {
        auto from_client = front->accept();
        if (!from_client) {
            return;
        }
        auto to_server = net::tcp::connect(back->local_endpoint());
        if (!to_server) {
            (void)from_client->close();
            return;
        }
        net::connection c = *from_client, s = *to_server;
        std::thread down([&c, &s] {
            std::byte b[16384];
            for (;;) {
                auto n = s.read(b);
                if (!n || *n == 0 || !c.write(sgcl::span<const std::byte>(b, *n))) {
                    break;
                }
            }
            (void)c.close();
        });
        std::byte b[16384];
        for (;;) {
            auto n = c.read(b);
            if (!n || *n == 0) {
                break;
            }
            if (corrupt.load()) {
                b[*n - 1] ^= std::byte{1};   // the tag of the last record
            }
            if (!s.write(sgcl::span<const std::byte>(b, *n))) {
                break;
            }
        }
        (void)s.close();
        down.join();
    });
    auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(front->local_endpoint().port())), client_config("localhost"));
    accept_t.join();
    ASSERT_TRUE(c);
    ASSERT_TRUE(*served);
    net::connection client = *c;
    net::connection server = **served;
    std::atomic<bool> stop = false;
    std::thread drain([&client, &stop] {   // the client reads what the server writes
        byte buf[16384];
        while (!stop.load()) {
            auto n = client.read(buf);
            if (!n || *n == 0) {
                break;
            }
        }
    });
    std::atomic<bool> read_failed = false;
    std::atomic<int> writes_after = 0;
    std::string after_error;   // the writer's, read after it is joined
    std::thread writer([&server, &stop, &read_failed, &writes_after, &after_error] {
        sgcl::string chunk("0123456789abcdef0123456789abcdef");
        while (!stop.load()) {
            const bool after = read_failed.load();
            auto w = server.write(chunk);
            if (after) {
                writes_after.fetch_add(1);
                if (!w && after_error.empty()) {
                    after_error = std::string(w.error().message().as_string_view());
                } else if (w) {
                    after_error = "a write succeeded after the read failed";
                }
            }
            if (!w) {
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    corrupt = true;
    (void)client.write(sgcl::string("this record arrives broken"));
    byte buf[256];
    auto r = server.read(buf);
    read_failed = true;
    for (int i = 0; i < 30000 && writes_after.load() == 0; ++i) {   // a write after the failure made (a pause of 20 ms stood for it); 30 s a net
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop = true;
    writer.join();
    ASSERT_FALSE(r.has_value());
    const std::string m(r.error().message().as_string_view());
    EXPECT_NE(m.find("bad record MAC"), std::string::npos) << m;
    EXPECT_EQ(tls::alert_of(r.error()), tls::alert::bad_record_mac);
    EXPECT_FALSE(tls::is_remote(r.error()));
    EXPECT_GT(writes_after.load(), 0);
    EXPECT_EQ(after_error, m);
    // on this thread too, and the read again: the same error
    auto w = server.write(sgcl::string("after"));
    ASSERT_FALSE(w.has_value());
    EXPECT_EQ(std::string(w.error().message().as_string_view()), m);
    auto again = server.read(buf);
    ASSERT_FALSE(again.has_value());
    EXPECT_EQ(std::string(again.error().message().as_string_view()), m);
    (void)server.close();
    (void)client.close();
    drain.join();
    (void)front->close();
    (void)back->close();
    relay.join();
}

// --- records between the parts of a message (net-tls 5 of the audit) -------------

namespace {
    namespace td = sgcl::net::tls::detail;

    // A TLS 1.3 server of the test's own at the level of records: our
    // server's handshake machine, its records sealed and opened here, so
    // that the test cuts the records after the handshake as it likes. The
    // client's handshake messages never span records here (a ClientHello
    // and a Finished of our client, each in one record)
    struct RecordServer {
        net::connection c;
        td::RecordProtection read, write;
        std::vector<uint8_t> in;
        std::string error;

        explicit RecordServer(const net::connection& t)
        : c(t) {
        }

        bool send(td::ContentType type, const uint8_t* p, size_t n) {
            std::vector<uint8_t> record(write.sealed_size(type, n));
            write.seal(type, td::bytes_of(p, n), record.data());
            return (bool)c.write(sgcl::span<const byte>(reinterpret_cast<const byte*>(record.data()), record.size()));
        }

        bool run(const td::Step& step) {
            for (auto& a : step.actions) {
                switch (a.kind) {
                case td::Action::Kind::send: {
                    auto b = step.bytes(a);
                    const uint8_t* p = reinterpret_cast<const uint8_t*>(b.data());
                    for (size_t at = 0; at < b.size(); at += td::MaxPlaintext) {
                        send(td::ContentType::handshake, p + at, std::min(td::MaxPlaintext, b.size() - at));
                    }
                    break;
                }
                case td::Action::Kind::change_cipher_spec: {
                    const uint8_t one = 1;
                    send(td::ContentType::change_cipher_spec, &one, 1);
                    break;
                }
                case td::Action::Kind::install_read:
                    read.install(a.cipher, a.secret);
                    break;
                case td::Action::Kind::install_write:
                    write.install(a.cipher, a.secret);
                    break;
                case td::Action::Kind::alert:
                    error = a.what ? a.what : "an alert";
                    return false;
                default:
                    break;
                }
            }
            return true;
        }

        // The next record of the client's, opened: false at the end of the stream or on an error
        bool next(td::ContentType& type, std::vector<uint8_t>& plain) {
            for (;;) {
                if (in.size() >= 5) {
                    const size_t length = size_t(in[3]) << 8 | in[4];
                    if (in.size() >= 5 + length) {
                        std::vector<uint8_t> record(in.begin(), in.begin() + std::ptrdiff_t(5 + length));
                        in.erase(in.begin(), in.begin() + std::ptrdiff_t(5 + length));
                        auto o = read.open(record.data(), record.size());
                        if (!o) {
                            error = o.error().what ? o.error().what : "a record that does not open";
                            return false;
                        }
                        type = o->type;
                        auto f = reinterpret_cast<const uint8_t*>(o->fragment.data());
                        plain.assign(f, f + o->fragment.size());
                        return true;
                    }
                }
                byte buf[16384];
                auto n = c.read(buf);
                if (!n || *n == 0) {
                    error = "the client's end";
                    return false;
                }
                auto b = reinterpret_cast<const uint8_t*>(buf);
                in.insert(in.end(), b, b + *n);
            }
        }

        // The handshake with the machine of the config's server
        bool handshake(const tls::config& cfg) {
            auto setup = tls::detail::server_setup(cfg);
            td::ServerHandshake hs(setup.settings);
            read.accept_ccs(true);
            while (!hs.established()) {
                td::ContentType type;
                std::vector<uint8_t> plain;
                if (!next(type, plain)) {
                    return false;
                }
                if (type != td::ContentType::handshake) {
                    continue;   // the client's compatibility change_cipher_spec
                }
                for (size_t at = 0; at + 4 <= plain.size();) {
                    const size_t n = size_t(plain[at + 1]) << 16 | size_t(plain[at + 2]) << 8 | plain[at + 3];
                    if (!run(hs.feed(td::bytes_of(plain.data() + at, 4 + n)))) {
                        return false;
                    }
                    at += 4 + n;
                }
            }
            read.accept_ccs(false);
            return true;
        }
    };

    // A connection of our client to a RecordServer, which runs `script`
    // once the handshake is done; the client's read of what it sent: the
    // bytes, or the error. The server's end stays open until the client
    // has read (at most 5 s)
    struct ScriptResult {
        std::string read;
        optional<io::error> error;
        std::string server_error;
    };

    template<class F>
    ScriptResult run_script(F&& script) {
        ScriptResult out;
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        if (!l) {
            return out;
        }
        net::listener listener = *l;
        std::atomic<bool> done = false;
        std::string server_error;
        std::thread server([&listener, &done, &server_error, &script] {
            auto a = listener.accept();
            if (!a) {
                server_error = "accept";
                return;
            }
            RecordServer rs(*a);
            tls::config cfg = server_config();
            cfg.session_tickets = false;   // nothing after the handshake but the script's records
            if (!rs.handshake(cfg)) {
                server_error = rs.error;
                (void)rs.c.close();
                return;
            }
            script(rs);
            for (int i = 0; i < 3000 && !done.load(); ++i) {   // the client done; 30 s a net
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            (void)rs.c.close();
        });
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(listener.local_endpoint().port())), client_config("localhost"));
        if (c) {
            byte buf[64];
            auto n = c->read(buf);
            if (n) {
                out.read.assign(reinterpret_cast<const char*>(buf), *n);
            } else {
                out.error = n.error();
            }
        } else {
            out.error = c.error();
        }
        done = true;
        server.join();
        (void)listener.close();
        out.server_error = server_error;
        return out;
    }

    const uint8_t KeyUpdate[5] = {24, 0, 0, 1, 0};   // update_not_requested
}

// RFC 8446 §5.1: "if a handshake message is split over two or more records,
// there MUST NOT be any other records between them". A KeyUpdate split over
// two records with an application_data record between them is
// unexpected_message, the data never handed to the reader; an alert there
// too. Without a record between, the parts make the message, and the data
// after it opens under the new keys
TEST(TlsImpl_Tests, NoRecordBetweenThePartsOfAHandshakeMessage) {
    {
        auto r = run_script([](RecordServer& s) {
            s.send(td::ContentType::handshake, KeyUpdate, 2);
            s.send(td::ContentType::application_data, reinterpret_cast<const uint8_t*>("x"), 1);
            s.send(td::ContentType::handshake, KeyUpdate + 2, 3);
        });
        ASSERT_TRUE(r.server_error.empty()) << r.server_error;
        EXPECT_TRUE(r.read.empty()) << r.read;
        ASSERT_TRUE(r.error.has_value());
        EXPECT_EQ(tls::alert_of(*r.error), tls::alert::unexpected_message) << std::string(r.error->message().as_string_view());
        EXPECT_FALSE(tls::is_remote(*r.error));
    }
    {
        auto r = run_script([](RecordServer& s) {
            s.send(td::ContentType::handshake, KeyUpdate, 4);
            const uint8_t warning[2] = {1, 90};   // user_canceled, a warning
            s.send(td::ContentType::alert, warning, 2);
            s.send(td::ContentType::handshake, KeyUpdate + 4, 1);
        });
        ASSERT_TRUE(r.server_error.empty()) << r.server_error;
        ASSERT_TRUE(r.error.has_value());
        EXPECT_EQ(tls::alert_of(*r.error), tls::alert::unexpected_message) << std::string(r.error->message().as_string_view());
    }
    {
        auto r = run_script([](RecordServer& s) {
            s.send(td::ContentType::handshake, KeyUpdate, 2);
            s.send(td::ContentType::handshake, KeyUpdate + 2, 3);
            s.write.update();   // the KeyUpdate sent: the server's write keys are the next ones
            s.send(td::ContentType::application_data, reinterpret_cast<const uint8_t*>("y"), 1);
        });
        ASSERT_TRUE(r.server_error.empty()) << r.server_error;
        EXPECT_FALSE(r.error.has_value()) << std::string(r.error ? r.error->message().as_string_view() : std::string_view());
        EXPECT_EQ(r.read, "y");
    }
}

// --- a write after a try whose rest never came (net-tls 11 of the audit) -------

// A try that the socket took in part keeps the record it sealed; only the
// rest of that write (awaited_raw_write_rest) goes on from it. A new write
// of other bytes from the very address where the try stopped (the buffer
// written again after a task of the rest was dropped) seals all of its own
// data: the peer reads the try's bytes, the record it kept whole, then the
// new bytes, none of them taken for the old record's
TEST(TlsImpl_Tests, AWriteAtTheAddressOfAnEarlierTryIsANewWrite) {
    for (int form = 0; form < 2; ++form) {
        SCOPED_TRACE(form);
        auto p = tls_pair();
        ASSERT_TRUE(p.client && p.server);
        sgcl::vector<byte> data(sgcl::from_range, pattern(6 << 20));   // managed: the async write's slice holds it, at the address of the try
        const std::vector<byte> original(data.begin(), data.end());
        auto& impl = net::detail::ConnectionAccess::impl(p.client);
        auto tried = impl.try_raw_write(span<const byte>(data.data(), data.size()));
        ASSERT_TRUE(tried.has_value());
        const size_t taken = *tried;
        ASSERT_LT(taken, data.size());   // the socket did not take it all: a record kept
        const size_t m = 100000;
        ASSERT_LE(taken + m, data.size());
        std::fill(data.begin() + std::ptrdiff_t(taken), data.begin() + std::ptrdiff_t(taken + m), byte(0xAB));
        std::vector<byte> got;
        std::thread reader([&] {
            byte buf[65536];
            for (;;) {
                auto n = p.server.read(buf);
                if (!n || *n == 0) {
                    break;
                }
                got.insert(got.end(), buf, buf + *n);
            }
        });
        const slice<const byte> again = std::as_const(data).as_slice(taken, m);
        auto w = form == 0 ? p.client.write(again) : p.client.async_write(again).wait();
        EXPECT_TRUE(w.has_value()) << std::string(w ? std::string_view() : w.error().message().as_string_view());
        EXPECT_EQ(w.value_or(0), m);
        // close_notify and the write half ended, the reader at the end, then
        // the close: nothing unread at either end when the socket closes
        (void)p.client.close_write();
        reader.join();
        (void)p.client.close();
        // the try's bytes and the whole record it kept (a prefix of the
        // original), then the new bytes, all of them
        ASSERT_GT(got.size(), taken + m);
        const size_t prefix = got.size() - m;
        EXPECT_LE(prefix - taken, tls::detail::MaxPlaintext);
        EXPECT_TRUE(std::equal(got.begin(), got.begin() + std::ptrdiff_t(prefix), original.begin()));
        EXPECT_TRUE(std::all_of(got.begin() + std::ptrdiff_t(prefix), got.end(), [](byte b) { return b == byte(0xAB); }));
    }
}

// A TLS connection over another (an https origin through an https proxy's
// CONNECT): the records of the one on top go as data to the one under it,
// through its try, which may take part of them and keep a record it sealed
// of them; the one on top writes the rest by the rest forms, so that the
// one under it never seals the kept bytes a second time (the regression a
// reviewer found in the first form of the fix of net-tls 11). Several
// megabytes to a reader that starts late: the peer reads every byte once,
// in order
TEST(TlsImpl_Tests, TlsInsideTlsSendsEachByteOnce) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    net::listener listener = *l;
    // the server's end made in a managed object, not in this thread's stack
    auto served = make_tracked<expected<net::connection, io::error>>(unexpected(io::error(io::errc::closed, "accept", "")));
    std::thread accept_t([&] {
        auto a = listener.accept();
        if (!a) {
            return;
        }
        auto outer = tls::server(*a, server_config());
        if (outer) {
            *served = tls::server(*outer, server_config());
        }
    });
    auto outer = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(listener.local_endpoint().port())), client_config("localhost"));
    expected<net::connection, io::error> inner = unexpected(io::error(io::errc::closed, "connect", ""));
    if (outer) {
        inner = tls::client(*outer, client_config("localhost"));
    }
    accept_t.join();
    (void)listener.close();
    ASSERT_TRUE(outer) << std::string(outer.error().message().as_string_view());
    ASSERT_TRUE(inner) << std::string(inner.error().message().as_string_view());
    ASSERT_TRUE(*served) << std::string(served->error().message().as_string_view());
    net::connection server = **served;
    for (int form = 0; form < 2; ++form) {
        SCOPED_TRACE(form);
        auto data = pattern(6 << 20);
        std::vector<byte> got;
        server.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a lost byte fails, never hangs
        std::thread reader([&server, &got, &data] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));   // late: the sockets fill first
            byte buf[65536];
            while (got.size() < data.size()) {
                auto n = server.read(buf);
                if (!n || *n == 0) {
                    break;
                }
                got.insert(got.end(), buf, buf + *n);
            }
        });
        if (form == 0) {
            // begun without waiting: the outer's try, then the rest of it
            auto& impl = net::detail::ConnectionAccess::impl(*inner);
            auto started = impl.start_lent_write(span<const byte>(data.data(), data.size()));
            if (started.rest) {
                auto r = started.rest->wait();
                EXPECT_TRUE(r.has_value());
                EXPECT_EQ(r.value_or(0), data.size());
            } else {
                EXPECT_EQ(started.done.value_or(0), data.size());
            }
        } else {
            auto w = inner->write(span<const byte>(data.data(), data.size()));
            EXPECT_EQ(w.value_or(0), data.size());
        }
        reader.join();
        EXPECT_EQ(got.size(), data.size());
        EXPECT_TRUE(got == data);
    }
    (void)inner->close_write();
    (void)inner->close();
    (void)server.close();
}

// --- TLS 1.2 at the server (the restricted profile; tls12_server.cpp has its machine) ----

namespace {
    // Two ends of a TLS 1.2 connection over the loopback: our client kept
    // to 1.2, our server of the default config (1.2 taken beside 1.3)
    Pair tls12_pair() {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        std::atomic<bool> ok = false;
        net::connection accepted;
        std::thread t([&] {
            auto a = l->accept();
            if (!a) {
                return;
            }
            auto s = tls::server(*a, server_config());
            if (s) {
                accepted = *s;
                ok = true;
            }
        });
        tls::config ccfg = client_config("localhost");
        ccfg.max_version = tls::version::tls12;
        auto c = tls::connect(sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), ccfg);
        t.join();
        (void)l->close();
        EXPECT_TRUE(c.has_value());
        EXPECT_TRUE(ok.load());
        return Pair{c ? *c : net::connection(), accepted};
    }

    // A TLS 1.2 client of the test's own at the level of records: our
    // client's machine (1.2 alone, tickets asked for), its records sealed
    // and opened here, every record the server sends noted in its order
    // (its type, and whether the read keys were installed when it came),
    // so that the test sees the server's flights on the wire and sends what
    // a client of ours never would (a ClientHello after the handshake)
    struct RecordClient12 {
        net::connection c;
        td::RecordProtection read, write;
        std::vector<uint8_t> in;
        std::vector<std::pair<int, bool>> seen;
        std::vector<uint8_t> hello;   // the ClientHello sent
        std::string error;

        explicit RecordClient12(const net::connection& t)
        : c(t) {
        }

        bool send(td::ContentType type, const uint8_t* p, size_t n) {
            std::vector<uint8_t> record(write.sealed_size(type, n));
            write.seal(type, td::bytes_of(p, n), record.data());
            return (bool)c.write(sgcl::span<const byte>(reinterpret_cast<const byte*>(record.data()), record.size()));
        }

        bool run(const td::Step& step) {
            for (auto& a : step.actions) {
                switch (a.kind) {
                case td::Action::Kind::send: {
                    auto b = step.bytes(a);
                    const uint8_t* p = reinterpret_cast<const uint8_t*>(b.data());
                    if (hello.empty()) {
                        hello.assign(p, p + b.size());
                    }
                    for (size_t at = 0; at < b.size(); at += td::MaxPlaintext) {
                        send(td::ContentType::handshake, p + at, std::min(td::MaxPlaintext, b.size() - at));
                    }
                    break;
                }
                case td::Action::Kind::change_cipher_spec: {
                    const uint8_t one = 1;
                    send(td::ContentType::change_cipher_spec, &one, 1);
                    break;
                }
                case td::Action::Kind::install_read:
                    read.install12(a.cipher, a.secret);
                    break;
                case td::Action::Kind::install_write:
                    write.install12(a.cipher, a.secret);
                    break;
                case td::Action::Kind::alert:
                    error = a.what ? a.what : "an alert";
                    return false;
                default:
                    break;
                }
            }
            return true;
        }

        bool next(td::ContentType& type, std::vector<uint8_t>& plain) {
            for (;;) {
                if (in.size() >= 5) {
                    const size_t length = size_t(in[3]) << 8 | in[4];
                    if (in.size() >= 5 + length) {
                        std::vector<uint8_t> record(in.begin(), in.begin() + std::ptrdiff_t(5 + length));
                        in.erase(in.begin(), in.begin() + std::ptrdiff_t(5 + length));
                        const bool keyed = read.installed();
                        auto o = read.open(record.data(), record.size());
                        if (!o) {
                            error = o.error().what ? o.error().what : "a record that does not open";
                            return false;
                        }
                        type = o->type;
                        seen.emplace_back(int(type), keyed);
                        auto f = reinterpret_cast<const uint8_t*>(o->fragment.data());
                        plain.assign(f, f + o->fragment.size());
                        return true;
                    }
                }
                byte buf[16384];
                auto n = c.read(buf);
                if (!n || *n == 0) {
                    error = "the server's end";
                    return false;
                }
                auto b = reinterpret_cast<const uint8_t*>(buf);
                in.insert(in.end(), b, b + *n);
            }
        }

        bool handshake() {
            td::ClientSettings cs;
            cs.server_name = sgcl::string("localhost");
            cs.insecure_skip_verify = true;
            cs.tls13 = false;
            cs.tls12 = true;
            cs.ciphers = {0xC02B, 0xC02F};
            cs.groups = {0x001D, 0x0017};
            cs.resumption = true;
            cs.tickets12 = true;
            td::ClientHandshake hs(cs);
            read.accept_ccs(true);
            if (!run(hs.start())) {
                return false;
            }
            while (!hs.established()) {
                td::ContentType type;
                std::vector<uint8_t> plain;
                if (!next(type, plain)) {
                    return false;
                }
                if (type == td::ContentType::change_cipher_spec) {
                    if (!run(hs.change_cipher_spec())) {
                        return false;
                    }
                    continue;
                }
                if (type != td::ContentType::handshake) {
                    error = "a record of another type in the handshake";
                    return false;
                }
                for (size_t at = 0; at + 4 <= plain.size();) {
                    const size_t n = size_t(plain[at + 1]) << 16 | size_t(plain[at + 2]) << 8 | plain[at + 3];
                    if (!run(hs.feed(td::bytes_of(plain.data() + at, 4 + n)))) {
                        return false;
                    }
                    at += 4 + n;
                }
            }
            read.accept_ccs(false);
            return true;
        }
    };

    // What the record client saw, as plain data for the test's thread
    struct Seen12 {
        std::vector<std::pair<int, bool>> records;
        std::string reply, error;
        std::vector<uint8_t> alert;   // the alert record's plaintext after the renegotiation
    };
}

// The server's flights of 1.2 on the wire (RFC 5246 §7.3, RFC 5077 §3.3):
// its first flight in the clear, then NewSessionTicket in the clear,
// change_cipher_spec, Finished under the new keys; then data both ways, and
// a ClientHello under the keys (a renegotiation, RFC 5746): the server's
// read fails with no_renegotiation, which the client reads as a warning
// alert (level 1, description 100) under the keys, and the server's writes
// fail with the same error
TEST(TlsImpl_Tests, Tls12FlightsAndARenegotiation) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    net::listener listener = *l;
    Seen12 seen;
    std::thread client([&listener, &seen] {   // by reference: no tracked handle in a std::thread's state
        auto t = net::tcp::connect(listener.local_endpoint());
        if (!t) {
            seen.error = "connect";
            return;
        }
        t->set_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net: a lost record fails, never hangs
        RecordClient12 rc(*t);
        if (!rc.handshake()) {
            seen.error = rc.error;
            seen.records = rc.seen;
            (void)rc.c.close();
            return;
        }
        const char line[] = "hello\n";
        rc.send(td::ContentType::application_data, reinterpret_cast<const uint8_t*>(line), 6);
        td::ContentType type;
        std::vector<uint8_t> plain;
        if (rc.next(type, plain) && type == td::ContentType::application_data) {
            seen.reply.assign(plain.begin(), plain.end());
        }
        rc.send(td::ContentType::handshake, rc.hello.data(), rc.hello.size());
        if (rc.next(type, plain) && type == td::ContentType::alert) {
            seen.alert = plain;
        }
        seen.records = rc.seen;
        seen.error = rc.error;
        (void)rc.c.close();
    });
    auto a = listener.accept();
    ASSERT_TRUE(a);
    auto s = tls::server(*a, server_config());
    ASSERT_TRUE(s) << std::string(s.error().message().as_string_view());
    EXPECT_EQ(tls::state_of(*s)->version, tls::version::tls12);
    auto line = s->read_line();
    ASSERT_TRUE(line && *line);
    EXPECT_EQ(std::string((*line)->as_string_view()), "hello");
    ASSERT_TRUE(s->write(sgcl::string("back\n")));
    byte buf[64];
    auto r = s->read(buf);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(tls::alert_of(r.error()), tls::alert::no_renegotiation) << std::string(r.error().message().as_string_view());
    EXPECT_FALSE(tls::is_remote(r.error()));
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("no renegotiation"), std::string::npos);
    auto w = s->write(sgcl::string("after"));
    ASSERT_FALSE(w.has_value());
    EXPECT_EQ(tls::alert_of(w.error()), tls::alert::no_renegotiation);
    client.join();
    (void)s->close();
    (void)listener.close();
    EXPECT_EQ(seen.reply, "back\n") << seen.error;
    // SH..ServerHelloDone, NewSessionTicket, change_cipher_spec (each in the
    // clear), Finished under the keys, the reply, the alert
    std::vector<std::pair<int, bool>> want = {{22, false}, {22, false}, {20, false}, {22, true}, {23, true}, {21, true}};
    EXPECT_EQ(seen.records, want) << seen.error;
    EXPECT_EQ(seen.alert, (std::vector<uint8_t>{1, 100}));
}

// The close paths of a 1.2 connection, as 1.3's: close() from another task
// ends an awaited read and write in progress; close_write sends
// close_notify, which the peer reads as the end; async_close on a 1.2
// connection ends within its bound
TEST(TlsImpl_Tests, Tls12CloseEndsAReadAndAWriteInProgress) {
    for (int round = 0; round < 10; ++round) {
        auto p = tls12_pair();
        ASSERT_TRUE(p.client && p.server);
        ASSERT_EQ(tls::state_of(p.server)->version, tls::version::tls12);
        net::connection c = p.client;
        const sgcl::vector<byte> big(sgcl::from_range, pattern(8 << 20));   // its slice, with the owner, kept by the writing task's frame
        auto reading = async::spawn([](net::connection c) -> async::task<expected<size_t, io::error>> {
            sgcl::vector<byte> buf(4096);   // an async read keeps its buffer: a managed one
            co_return co_await c.async_read(buf.as_slice());
        }(c));
        auto writing = async::spawn([](net::connection c, slice<const byte> data) -> async::task<expected<size_t, io::error>> {
            co_return co_await c.async_write(data);
        }(c, big.as_slice()));
        std::this_thread::sleep_for(std::chrono::milliseconds(round % 5 * 3 + 1));
        auto closing = async::spawn([](net::connection c) -> async::task<expected<void, io::error>> {
            co_return co_await c.async_close();
        }(c));
        auto r = reading.wait();
        auto w = writing.wait();
        (void)closing.wait();
        ASSERT_FALSE(r.has_value());
        EXPECT_TRUE(r.error().is_closed()) << std::string(r.error().message().as_string_view());
        ASSERT_FALSE(w.has_value());
        EXPECT_TRUE(w.error().is_closed() || w.error().is_timeout()) << std::string(w.error().message().as_string_view());
        (void)p.server.close();
    }
    // close_write: the peer reads the end (its close_notify), then writes back
    auto p = tls12_pair();
    ASSERT_TRUE(p.client && p.server);
    ASSERT_TRUE(p.client.write(sgcl::string("last\n")));
    ASSERT_TRUE(p.client.close_write());
    p.server.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
    auto line = p.server.read_line();
    ASSERT_TRUE(line && *line);
    EXPECT_EQ(std::string((*line)->as_string_view()), "last");
    auto end = p.server.read_line();
    ASSERT_TRUE(end.has_value()) << std::string(end.error().message().as_string_view());
    EXPECT_FALSE(end->has_value());   // close_notify: the end
    ASSERT_TRUE(p.server.write(sgcl::string("reply\n")));
    auto reply = p.client.read_line();
    ASSERT_TRUE(reply && *reply);
    EXPECT_EQ(std::string((*reply)->as_string_view()), "reply");
    EXPECT_TRUE(p.server.async_close().wait().has_value());
    (void)p.client.close();
}

// tls::listen's close ends the handshakes in progress: a client that sent
// half a hello of 1.2 and one that sent nothing see their connection end
// at the close, not at the handshake timeout (two minutes here: a test
// waiting for it would fail at its 30 s net), and nothing of the listener
// is left running
TEST(TlsImpl_Tests, ListenerCloseEndsTheHandshakesInProgress) {
    tls::config scfg = server_config();
    scfg.handshake_timeout = 120 * sgcl::second;
    // tls::listen's own steps (make_listener), the object kept to look at
    auto inner = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(inner.has_value());
    tracked_ptr<tls::detail::TlsListenerImpl> impl = make_tracked<tls::detail::TlsListenerImpl>(*inner, tls::detail::server_setup(scfg), scfg.handshake_timeout, scfg.max_handshakes, scfg.max_handshakes_per_address);
    tls::detail::TlsListenerImpl::start(impl);
    optional<net::listener> l = net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(impl));
    auto silent = net::tcp::connect(l->local_endpoint());
    auto half = net::tcp::connect(l->local_endpoint());
    ASSERT_TRUE(silent && half);
    const uint8_t start[] = {0x16, 0x03, 0x01, 0x00, 0x80, 0x01, 0x00, 0x00, 0x7C, 0x03, 0x03};   // a record of a hello, its start
    ASSERT_TRUE(half->write(sgcl::span<const byte>(reinterpret_cast<const byte*>(start), sizeof start)));
    for (int i = 0; i < 3000 && impl->running() < 2; ++i) {   // both handshakes begun; 30 s a net
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_EQ(impl->running(), 2u);
    (void)l->close();
    EXPECT_EQ(impl->running(), 0u);
    for (net::connection* c : {&*silent, &*half}) {
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
        byte buf[64];
        auto n = c->read(buf);
        EXPECT_TRUE(!n || *n == 0);   // the end, or a reset
        if (!n) {
            EXPECT_FALSE(n.error().is_timeout()) << std::string(n.error().message().as_string_view());
        }
        (void)c->close();
    }
}

// A client's handshake that fails gives back the buffers of its flights at
// its end, as one that succeeds does (rule 19 of the TLS page, DESIGN 814):
// the server answers the ClientHello with a ServerHello of no body (a
// decode_error), and the connection tls::client made on this thread (the
// meter's: tls::connect runs its handshake on a worker) is dropped. The
// meter counts this thread's unmanaged memory; what the collector frees
// later, on its own threads, stays counted, so the step's buffers kept to
// the sweep (the ClientHello's flight with the hybrid share, and its
// actions) show per connection. Printed by this code (Release): 0 B a
// connection held (the peak 41680 B at 10 connections and at 40), 46400 B
// allocated a connection and given back on this thread; the old code, the
// step kept to the sweep, 3232 B a connection held; the bound at 1024 B
// between them, the total's at 64 KB
TEST(TlsImpl_Tests, AFailedHandshakeGivesBackItsFlights) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    net::listener listener = *l;
    std::thread server([&listener] {   // by reference: no tracked handle in a std::thread's state
        for (;;) {
            auto c = listener.accept();
            if (!c) {
                return;
            }
            std::byte hello[4096];
            (void)c->read(hello);   // the ClientHello, or its start
            const uint8_t record[] = {0x16, 0x03, 0x03, 0x00, 0x04, 0x02, 0x00, 0x00, 0x00};   // a ServerHello of no body
            (void)c->write(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(record), sizeof(record)));
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // until the client closes; 30 s a net
            for (;;) {
                auto n = c->read(hello);
                if (!n || *n == 0) {
                    break;
                }
            }
            (void)c->close();
        }
    });
    std::atomic<size_t> tried = 0, failed = 0, refused = 0;
    auto gen = [](size_t n) { return n; };
    const tls::config config = client_config("localhost");
    auto run = [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            ++tried;
            auto t = net::tcp::connect(listener.local_endpoint());
            if (!t) {
                continue;   // counted below: failed falls short of the tries
            }
            auto c = tls::client(*t, config);
            if (!c) {
                ++failed;
                if (tls::alert_of(c.error())) {
                    ++refused;
                }
            }
            (void)t->close();
        }
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen, run,
                         memory_linearity::Options{.n = 10, .peak_per_unit = 1024, .allocated_per_unit = 64 << 10,
                                                   .which = memory_linearity::memory::unmanaged});
    (void)listener.close();
    server.join();
    EXPECT_EQ(failed.load(), tried.load());
    EXPECT_EQ(refused.load(), failed.load());   // each one the decode_error of its handshake, none a transport's failure
}

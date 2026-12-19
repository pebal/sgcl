//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The locals of the servers' coroutines that a peer's input sizes, before
// its authentication (DESIGN 1423): the PROXY header being read and the SMTP
// session's input are counted plain memory while their frames wait for the
// rest (tests/net/held_counted.h), and connections let go of while they are
// full leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_counted.h>

#include <sgcl/async/scheduler.h>
#include <sgcl/net/net.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/smtp/server.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

namespace pp = sgcl::net::proxy_protocol;
using namespace std::chrono_literals;

namespace {
    std::string at(const net::listener& l) {
        return "127.0.0.1:" + std::to_string(l.local_endpoint().port());
    }

    // A v2 header (RFC: the PROXY protocol, version 2) of TCP over IPv4
    // that declares 65 535 bytes after its first 16 and brings `body` of
    // them: the reader holds what came and waits for the rest
    std::string v2_cut(size_t body) {
        std::string h("\x0D\x0A\x0D\x0A\x00\x0D\x0A\x51\x55\x49\x54\x0A", 12);
        h += '\x21';   // version 2, PROXY
        h += '\x11';   // TCP over IPv4
        h += '\xFF';
        h += '\xFF';
        h.append(body, '\0');
        return h;
    }

    net::connection send_to(const std::string& address, const std::string& bytes) {
        auto c = net::tcp::connect(string(address));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        return *c;
    }
}

// The header's bytes taken so far, held while the reader waits for the
// rest: 60 000 bytes of a header that declares 65 535, against 4 bytes of
// it, a connection. Counted: the rise of the count is at least half the
// bytes that came (the count lags the truth by up to 64 KB a thread). Over the code before this package (63e36522b) they were a
// std::vector the count does not see
TEST(CountedFrames, APROXYHeaderBeingReadIsCounted) {
    pp::options o;
    o.trusted = {net::ip_network("127.0.0.0/8")};
    o.header_timeout = 60s;   // a net: the clients close
    auto l = pp::listen("127.0.0.1:0", o);
    ASSERT_TRUE(l);
    const std::string address = at(*l);
    const std::string control = v2_cut(4);
    const std::string input = v2_cut(60000);
    const double per = sgcl_test::held_counted("proxy header", 8, 60000, [&](bool in) { return send_to(address, in ? input : control); }, [] { return size_t(0); });
    EXPECT_GE(per, 30000.0);   // half the bytes held: the count lags the truth by up to 64 KB a thread (plain_bytes.h)
    (void)l->close();
}

// Connections whose header stopped at 60 000 bytes, closed by their
// clients, and the reader's end waited for (the header refused): what they
// leave the sweep, against connections that stopped at 4 bytes. The bound:
// 4 096 B a connection of the heap's whole figure (the heap's noise), at n
// and 4n
TEST(CountedFrames, PROXYHeadersCutLeaveNoPlainMemory) {
    pp::options o;
    o.trusted = {net::ip_network("127.0.0.0/8")};
    o.header_timeout = 60s;
    auto l = pp::listen("127.0.0.1:0", o);
    ASSERT_TRUE(l);
    const std::string address = at(*l);
    const std::string control = v2_cut(4);
    const std::string input = v2_cut(60000);
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("proxy header", n, [&](bool in) {
            auto c = send_to(address, in ? input : control);
            (void)c.close_write();
            std::byte b[64];
            c.set_read_deadline(sgcl::clock::now() + 60s);   // a net: the server closes a refused header's connection
            while (true) {
                auto r = c.read(b);
                if (!r || *r == 0) {
                    break;
                }
            }
            (void)c.close();
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
    (void)l->close();
}

namespace {
    struct Smtp {
        net::smtp::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Smtp() {
            srv.max_connections = 0;   // none: the control's sessions may still be ending as the input's come
            srv.max_connections_per_address = 0;
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Smtp() {
            srv.close();
            (void)serving.wait();
        }
    };

    // The greeting read, then EHLO, `pipelined` NOOPs of 2 000 bytes of
    // argument each sent at once (whose replies the client never reads; a
    // session ends at max_junk_commands, 100, so fewer) and the start of a
    // command line of `line` bytes, never ended
    net::connection smtp_cut(const Smtp& s, size_t pipelined, size_t line) {
        auto c = net::tcp::connect(string(at(s.listener)));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        c->set_read_deadline(sgcl::clock::now() + 60s);   // a net, not a measure
        std::byte b[512];
        auto greeting = c->read(b);
        EXPECT_TRUE(greeting && *greeting > 0);
        std::string bytes = "EHLO client.example\r\n";
        for (size_t i = 0; i < pipelined; ++i) {
            bytes += "NOOP " + std::string(2000, 'x') + "\r\n";
        }
        bytes += "NOOP " + std::string(line, 'x');
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        return *c;
    }
}

// The session's input, held while the session waits for the rest of a
// line: 60 pipelined NOOPs of 2 007 bytes (120 420 bytes) and a line of
// 1 000 bytes not yet ended, against a line of 1 byte alone. The machine
// takes a read block (8 KiB) at a time and answers its whole lines before
// it reads again, but drops what it read from the input's front only past
// 64 KiB (_compact), so a burst whose blocks end mid-line grows the input by
// doubling: 129 150 B a session over 64 sessions, 128 KiB of room, kept
// while the session waits (a line is pending). That room is counted; the
// bound is half of it, the count lagging the truth by up to 64 KB a thread
// (tests/common/plain_bytes.h). Over the code before this package
// (63e36522b) the input was a std::string the count does not see, and the
// rise is 0
TEST(CountedFrames, AnSmtpSessionsInputIsCounted) {
    Smtp s;
    const double per = sgcl_test::held_counted("smtp input", 64, 100000, [&](bool in) { return in ? smtp_cut(s, 60, 1000) : smtp_cut(s, 0, 1); },
                                               [] { return size_t(0); });
    EXPECT_GE(per, 65536.0);
}

// Sessions let go of with such input, their clients gone: what they leave
// the sweep. The bound: 4 096 B a session of the heap's whole figure, at n
// and 4n
TEST(CountedFrames, SmtpSessionsCutMidLineLeaveNoPlainMemory) {
    Smtp s;
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("smtp input", n, [&](bool in) {
            auto c = in ? smtp_cut(s, 60, 1000) : smtp_cut(s, 0, 1);
            (void)c.close_write();
            std::byte b[512];
            while (true) {
                auto r = c.read(b);
                if (!r || *r == 0) {
                    break;
                }
            }
            (void)c.close();
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

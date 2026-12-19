//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls: what a server's handshake outside a listener leaves to the
// collector's sweep of a large ClientHello when it is let go of while
// config::identity_for chooses (DESIGN 1413, the loop of
// tests/net/dropped_plain.h). The first ClientHello is held while the
// identities are chosen. A choice past identity_for_timeout ends the
// handshake: the transport is closed, and outside a listener the handshake
// waits for the choice's end, which holds the use it took (config.md). A
// choice that never ends leaves the handshake's frame waiting, and a
// program that lets go of the handshake's task makes the frame, and the
// connection's state its local owns, the sweep's. At f20a17078 the held
// hello (a std::vector) and the record layer's copy of it (the handshake
// assembler's buffer, the message taken and not dropped) stayed with that
// state to its sweep, uncounted; now both are given back at the bound,
// before the wait (TlsImpl::_co_choose).
//
// A handshake that ends otherwise (the choice's answer or failure, the
// bound under a listener) is owned by its frame alone, which destroys the
// connection's state as the handshake returns: nothing of it waits for a
// sweep there, at f20a17078 as now.
//
// The client is a raw TCP connection that sends a ClientHello captured once
// from our own client and reads to the end of the stream: what is measured
// is the server's alone (our client's own memory for a hello of 50 KB would
// sit in the same heap).
#include <tests/types.h>
#include <tests/source_root.h>
#include <tests/net/dropped_plain.h>

#include <sgcl/async/event.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
#include <src/net/tls/detail/record.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>

namespace tls = sgcl::net::tls;

namespace {
    std::string at(const net::endpoint& e) {
        return "127.0.0.1:" + std::to_string(e.port());
    }

    // A choice that never ends: its frame waits on an event of its own,
    // which nothing else holds, so a handshake let go of with it is
    // unreachable whole
    async::task<expected<tls::identity, io::error>> never() {
        async::event never_set;
        co_await never_set;
        co_return unexpected(io::error(io::errc::not_found, "identity_for", "never"));
    }

    // The first flight of our client under `c`: its records up to the end
    // of the ClientHello, read by a plain TCP listener, which then closes
    std::string captured_hello(const tls::config& c) {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        auto client = async::spawn(tls::async_connect(string(at(l->local_endpoint())), c));
        auto s = l->accept();
        EXPECT_TRUE(s.has_value());
        s->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        std::string out;
        size_t need = 0;   // the hello's bytes, its header included
        size_t have = 0;
        while (need == 0 || have < need) {
            std::byte head[5];
            if (!s->read_full(span<byte>(head, 5))) {
                ADD_FAILURE() << "the client's flight ended before its hello";
                break;
            }
            const size_t len = size_t(uint8_t(head[3])) << 8 | uint8_t(head[4]);
            std::string body(len, '\0');
            if (!s->read_full(span<byte>(reinterpret_cast<byte*>(body.data()), len))) {
                ADD_FAILURE() << "a record of the client's flight cut short";
                break;
            }
            EXPECT_EQ(uint8_t(head[0]), 22) << "a handshake record";
            if (need == 0) {
                EXPECT_GE(len, 4u);
                EXPECT_EQ(uint8_t(body[0]), 1) << "a ClientHello";
                need = 4 + (size_t(uint8_t(body[1])) << 16 | size_t(uint8_t(body[2])) << 8 | uint8_t(body[3]));
            }
            have += len;
            out.append(reinterpret_cast<const char*>(head), 5);
            out += body;
        }
        EXPECT_EQ(have, need) << "the hello ends with its last record";
        (void)s->close();
        (void)client.wait();
        (void)l->close();
        return out;
    }
}

namespace {
    // The hello of `flight` (its records, as captured_hello reads them)
    // with an extension of a GREASE type (RFC 8701, 0x3A3A: reserved, which
    // a server ignores; our client sends none) of `extra` zero bytes added, cut again into records of at most
    // 16 384 bytes. The padding makes the hello large without a field the
    // server reads into managed memory (a protocol name is a managed string
    // of the choice's client_hello: 200 of them brought a cycle every few
    // connections, which swept the loop's connections before its window)
    std::string padded(const std::string& flight, size_t extra) {
        std::string m;   // the handshake message, its header included
        for (size_t at = 0; at + 5 <= flight.size();) {
            const size_t len = size_t(uint8_t(flight[at + 3])) << 8 | uint8_t(flight[at + 4]);
            m.append(flight, at + 5, len);
            at += 5 + len;
        }
        // the extensions' length: after the version (2), the random (32),
        // the session id, the cipher suites and the compression methods
        size_t at = 4 + 2 + 32;
        at += 1 + uint8_t(m[at]);
        at += 2 + (size_t(uint8_t(m[at])) << 8 | uint8_t(m[at + 1]));
        at += 1 + uint8_t(m[at]);
        const size_t ext_len = size_t(uint8_t(m[at])) << 8 | uint8_t(m[at + 1]);
        EXPECT_EQ(at + 2 + ext_len, m.size()) << "the extensions end the hello";
        const size_t new_ext = ext_len + 4 + extra;
        EXPECT_LE(new_ext, 65535u);
        m[at] = char(new_ext >> 8);
        m[at + 1] = char(new_ext);
        m += std::string{'\x3a', '\x3a', char(extra >> 8), char(extra)};
        m.append(extra, '\0');
        const size_t body = m.size() - 4;
        m[1] = char(body >> 16);
        m[2] = char(body >> 8);
        m[3] = char(body);
        std::string out;
        for (size_t i = 0; i < m.size(); i += 16384) {
            const size_t len = std::min<size_t>(16384, m.size() - i);
            out += std::string{'\x16', flight[1], flight[2], char(len >> 8), char(len)};
            out.append(m, i, len);
        }
        return out;
    }
}

namespace {
    std::string testdata(const std::string& name) {
        std::ifstream in((source_root() / "tests/net/tls_testdata" / name).string(), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // An identity whose chain is the leaf and 32 copies of its CA
    // (tests/net/tls_testdata: about 11 KB of DER), which the settings of
    // the handshake and of its setup copy in plain memory beside the
    // choice: what is given back of them at the bound shows above the
    // test's bound
    tls::identity long_chain() {
        std::string chain = testdata("ecdsa.pem");
        const std::string ca = testdata("ca.pem");
        for (int i = 0; i < 32; ++i) {
            chain += ca;
        }
        return tls::identity(sgcl::string(chain), sgcl::string(testdata("ecdsa.key")).as_span());
    }

    // A server's handshake outside a listener whose choice never ends, and
    // one client of it: the captured hello sent, the stream read to its end
    // (the transport closed at identity_for_timeout), then the handshake's
    // task let go of while it waits for the choice
    struct ChoosingServer {
        net::listener l;
        std::string address;
        tracked_ptr<std::atomic<size_t>> asked = make_tracked<std::atomic<size_t>>(0);   // the hellos held for the function
        tls::config sc;

        ChoosingServer() {
            sc.identity_for = [asked = asked](const tls::client_hello&) {
                asked->fetch_add(1);
                return never();
            };
            sc.identities = {long_chain()};   // copied into the settings beside the choice, never chosen
            sc.identity_for_timeout = std::chrono::milliseconds(10);
            sc.handshake_timeout = std::chrono::seconds(60);   // a net: the choice's bound ends each handshake
            auto made = net::tcp::listen("127.0.0.1:0");
            EXPECT_TRUE(made.has_value());
            l = *made;
            address = at(l.local_endpoint());
        }

        ~ChoosingServer() {
            (void)l.close();
        }

        void one(const std::string& hello) {
            auto c = net::tcp::connect(address);
            ASSERT_TRUE(c);
            auto s = l.accept();
            ASSERT_TRUE(s);
            auto handshake = async::spawn(tls::async_server(*s, sc));
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
            ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(hello.data()), hello.size())));
            std::byte b[4096];
            for (;;) {
                auto r = c->read(b);
                if (!r || *r == 0) {
                    break;   // the transport closed at the bound: the hello given back before it
                }
            }
            (void)c->close();
        }   // the handshake's task let go of, waiting for the choice that never ends
    };
}

// The bound: 4 096 B a connection beyond the control, counted or not (the
// heap's noise over 32 connections). The control's hello is our client's
// (about 1.5 KB), the input's the same with 50 000 bytes more in an
// extension the server ignores (about 52 KB, as the test prints), each
// held for the function (the count checked). At f20a17078 this test fails:
// the held hello and the assembler's message, about twice the hello a
// connection, left to the sweep
TEST(TlsHelloDropped, AHandshakeLetGoOfDuringAChoiceLeavesNoPlainMemory) {
    tls::config small;
    small.insecure_skip_verify = true;
    small.server_name = "localhost";
    const std::string control_hello = captured_hello(small);
    const std::string input_hello = padded(control_hello, 50000);
    ASSERT_GT(input_hello.size(), 50000u);
    std::printf("tls hello: hellos control %zu B input %zu B\n", control_hello.size(), input_hello.size());
    ChoosingServer server;
    size_t made = 0;
    auto d = sgcl_test::dropped_plain("tls hello", 32, [&](bool input) {
        server.one(input ? input_hello : control_hello);
        ++made;
    }, 4);
    EXPECT_EQ(server.asked->load(), made) << "every hello, the padded ones included, held for the function";
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
}

namespace {
    // The largest record layer object a connection let go of in the window
    // (ZeroingProbe::connection_block hears of each as it is freed, with
    // its size)
    std::atomic<size_t> largest_block{0};

    void on_release(const void*, size_t n, tls::detail::ZeroingProbe::Kind k) {
        if (k == tls::detail::ZeroingProbe::connection_block) {
            size_t was = largest_block.load();
            while (n > was && !largest_block.compare_exchange_weak(was, n)) {
            }
        }
    }
}

// The rest of such a handshake (DESIGN 1423): against a control whose
// connections make no handshake, everything the let-go handshake leaves to
// its frame's sweep. At the bound the handshake gives back the record
// layer's block of bytes read, its machine's state and the chains its
// settings copied, and the setup's copy of them in the frame goes once the
// machine has its own. The record layer's object stays (the handshake's end
// reads it as the choice ends): it is counted (BlockRelease), and its size,
// heard as it is freed, bounds what is left: the heap's whole figure under
// the object's block (its size and its alignment's room, malloc's quantum
// of 512 B in that range) and the heap's noise over 128 connections. The
// counted figure is the object's bytes less what the threads' words held
// back (tests/net/dropped_plain.h), the uncounted one what they held back
// at most; both printed. The server's identity has a long chain
// (long_chain(), about 11 KB of DER), which the settings of the machine and
// of the setup copy: with either given back no more, the test fails. The
// object is 3 136 B, its block 3 584 B, and the whole figure 1 100 B a
// connection, as the final code printed. Without the machine's settings
// given back at the bound it printed 19 256 B, without the setup's 7 206 B
// (DESIGN 1423, round 1); over the code before this package (the tip
// e281c3ae1 without it) 33 122 B, nothing of it counted
TEST(TlsHelloDropped, AHandshakeLetGoOfDuringAChoiceLeavesOnlyItsCountedRecordLayer) {
    tls::config small;
    small.insecure_skip_verify = true;
    small.server_name = "localhost";
    const std::string hello = captured_hello(small);
    ChoosingServer server;
    tls::detail::ZeroingProbe::released.store(&on_release);
    auto d = sgcl_test::dropped_plain("tls choice", 128, [&](bool input) {
        if (input) {
            server.one(hello);
            return;
        }
        auto c = net::tcp::connect(server.address);
        ASSERT_TRUE(c);
        auto s = server.l.accept();
        ASSERT_TRUE(s);
        (void)c->close();
        (void)s->close();
    }, 4);
    tls::detail::ZeroingProbe::released.store(nullptr);
    const size_t object = largest_block.load();
    ASSERT_GT(object, 0u) << "the record layer's objects freed by the sweep";
    const double block = double((object + sgcl::config::cache_line_size + 511) / 512 * 512);
    std::printf("tls choice: whole %.0f B, counted %.0f B, uncounted %.0f B a connection; the record layer's object %zu B, its block %.0f B\n",
                d.heap_per_connection(), d.counted_per_connection(), d.per_connection(), object, block);
    EXPECT_LT(d.heap_per_connection(), block + 1024.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " connections";
    EXPECT_LT(d.counted_per_connection(), double(object + sgcl::config::cache_line_size) + 1024.0);
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DTLS engine's plain memory (src/net/tls/detail/dtls.h; DESIGN 1413):
// what a listener's associations leave for the collector's sweep when their
// clients go away (tests/net/dropped_plain.h). The engine keeps the peer's
// handshake messages being reassembled (_in, at most MaxBuffered, 512 KiB),
// its own flight and the records it went in, and the records to
// acknowledge. Before package 1413 (f20a17078) they were std containers
// that the association's end (wipe()) zeroed in part and did not give
// back: an association whose client sent a large message in fragments it
// never completed left them to the sweep of the engine, uncounted (probe
// 1385's rows). Since that package they are
// counted and given back by wipe(), which every end of the association runs.
//
// The client of the first loop is a UDP socket of the test's: the first
// ClientHello of our own client of DTLS 1.2, captured once, sent; the
// HelloVerifyRequest's cookie put into it (RFC 6347 §4.2.1: the second
// hello, message_seq 1) and sent again, which proves the address and makes
// the association (the listener's caps: one place of one address at a
// time); then, with input, a Certificate of 256 KiB declared (the engine's
// bound of a message of that type) in fragments of 8 000 bytes (a datagram
// within macOS's 9 216 of UDP), 200 000 bytes of it, in the clear (DTLS
// 1.2's client flight is: RFC 6347 §4.1), never completed; then a fatal
// alert in the clear, which ends the handshake (§4.1.2.7 of RFC 5246: an
// alert of level fatal ends the connection). The listener's association is
// waited for to be gone (its place given back after wipe(), every end's).
// The second loop: our own client handshakes, sends application data the
// program never reads, and closes; the program lets go of its connection.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/dtls/dtls_test.h>
#include <sgcl/async/async.h>
#include <src/net/dtls_state.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls/detail/record.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace {
    namespace dtls = sgcl::net::dtls;
    namespace dd = sgcl::net::dtls::detail;
    namespace td = sgcl::net::tls::detail;
    using namespace dtls_test;

    constexpr size_t RecordHeader = 13;      // DTLS 1.2's record header (RFC 6347 §4.1)
    constexpr size_t HandshakeHeader = 12;   // a handshake message's, with its fragment's fields (§4.2.2)
    constexpr uint32_t Declared = 262144;    // the Certificate's length: HandshakeAssembler::MaxCertificate, the engine's bound
    constexpr uint32_t Piece = 8000;         // a fragment's bytes
    constexpr size_t Pieces = 25;            // 200 000 bytes of the message, never all of it

    void put24(std::vector<uint8_t>& d, size_t at, uint32_t v) {
        d[at] = uint8_t(v >> 16);
        d[at + 1] = uint8_t(v >> 8);
        d[at + 2] = uint8_t(v);
    }

    uint32_t get24(const std::vector<uint8_t>& d, size_t at) {
        return uint32_t(d[at]) << 16 | uint32_t(d[at + 1]) << 8 | d[at + 2];
    }

    void put_seq(std::vector<uint8_t>& d, uint64_t seq) {
        for (int i = 0; i < 6; ++i) {
            d[5 + size_t(i)] = uint8_t(seq >> (8 * (5 - i)));
        }
    }

    // The first hello with the cookie put into its legacy cookie field, as
    // the second ClientHello (message_seq 1, the record's number 1)
    std::vector<uint8_t> with_cookie(std::vector<uint8_t> h, const std::vector<uint8_t>& cookie) {
        const size_t body = RecordHeader + HandshakeHeader;
        const size_t at = body + 2 + 32 + 1 + h[body + 2 + 32];   // client_version, random, legacy_session_id
        EXPECT_EQ(h[at], 0) << "the first hello has no cookie";
        h[at] = uint8_t(cookie.size());
        h.insert(h.begin() + std::ptrdiff_t(at + 1), cookie.begin(), cookie.end());
        const uint32_t length = get24(h, RecordHeader + 1) + uint32_t(cookie.size());
        put24(h, RecordHeader + 1, length);
        put24(h, RecordHeader + 9, length);
        h[RecordHeader + 4] = 0;
        h[RecordHeader + 5] = 1;   // message_seq
        const size_t record = (size_t(h[11]) << 8 | h[12]) + cookie.size();
        h[11] = uint8_t(record >> 8);
        h[12] = uint8_t(record);
        put_seq(h, 1);
        return h;
    }

    // A record of epoch 0 in the clear: its type, its number, its content
    std::vector<uint8_t> plain_record(uint8_t type, uint64_t seq, const std::vector<uint8_t>& content) {
        std::vector<uint8_t> d(RecordHeader);
        d[0] = type;
        d[1] = 0xFE;
        d[2] = 0xFD;
        put_seq(d, seq);
        d[11] = uint8_t(content.size() >> 8);
        d[12] = uint8_t(content.size());
        d.insert(d.end(), content.begin(), content.end());
        return d;
    }

    // A fragment of a Certificate (11) of Declared bytes, message_seq 2
    std::vector<uint8_t> certificate_piece(uint32_t off, uint32_t n) {
        std::vector<uint8_t> f(HandshakeHeader + n, 0);
        f[0] = 11;
        put24(f, 1, Declared);
        f[4] = 0;
        f[5] = 2;
        put24(f, 6, off);
        put24(f, 9, n);
        return f;
    }

    bool send(const sgcl::net::udp::socket& u, const std::vector<uint8_t>& d) {
        return bool(u.send(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size())));
    }

    // The listener's single association's reassembly bytes, or 0 when it has none
    size_t buffered(const tracked_ptr<dd::DtlsListenerState>& st) {
        tracked_ptr<dd::DtlsConnectionState> s;
        {
            std::lock_guard<std::mutex> g(st->lock);
            if (st->peers.empty()) {
                return 0;
            }
            s = st->peers.begin()->second;
        }
        std::lock_guard<std::mutex> g(s->lock);
        return s->engine ? td::DtlsEngineAccess::buffered_bytes(*s->engine) : 0;
    }

    bool gone(const tracked_ptr<dd::DtlsListenerState>& st) {
        std::lock_guard<std::mutex> g(st->lock);
        return st->peers.empty() && st->handshaking == 0;
    }

    struct Fragments {
        dtls::listener l;
        std::vector<uint8_t> hello;   // our client's first hello of DTLS 1.2, captured

        Fragments() {
            dtls::options o;
            o.handshake_timeout = 60 * second;   // a net: the client's alert ends each handshake
            l = dtls::listen("127.0.0.1:0", server(), o).value();
            auto capture = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            auto cc = client();
            cc.max_version = tls::version::tls12;
            dtls::options co;
            co.handshake_timeout = 1 * second;
            auto attempt = async::spawn(dtls::async_connect(capture.local_endpoint().to_string(), cc, co));
            sgcl::vector<byte> buf(2048);
            auto got = capture.receive_from(buf.as_slice());
            EXPECT_TRUE(got);
            hello.assign(reinterpret_cast<const uint8_t*>(buf.data()), reinterpret_cast<const uint8_t*>(buf.data()) + (got ? got->size : 0));
            (void)attempt.wait();
            (void)capture.close();
            EXPECT_GT(hello.size(), RecordHeader + HandshakeHeader + 40);
            EXPECT_EQ(hello[0], 22);
            EXPECT_EQ(hello[RecordHeader], 1) << "a ClientHello";
        }

        ~Fragments() {
            (void)l.close();
        }

        void one(bool input) {
            const auto& st = dd::DtlsAccess::state(l);
            auto u = sgcl::net::udp::connect(l.local_endpoint().to_string());
            ASSERT_TRUE(u);
            u->set_read_deadline(sgcl::clock::now() + 60 * second);   // a net, not a measure
            ASSERT_TRUE(send(*u, hello));
            sgcl::vector<byte> buf(65536);
            auto n = u->receive(buf.as_slice());
            ASSERT_TRUE(n);
            std::vector<uint8_t> hvr(reinterpret_cast<const uint8_t*>(buf.data()), reinterpret_cast<const uint8_t*>(buf.data()) + *n);
            ASSERT_GT(hvr.size(), RecordHeader + HandshakeHeader + 3);
            ASSERT_EQ(hvr[RecordHeader], 3) << "a HelloVerifyRequest";
            const size_t c = RecordHeader + HandshakeHeader + 2;
            ASSERT_LE(c + 1 + hvr[c], hvr.size());
            const std::vector<uint8_t> cookie(hvr.begin() + std::ptrdiff_t(c + 1), hvr.begin() + std::ptrdiff_t(c + 1 + hvr[c]));
            ASSERT_TRUE(send(*u, with_cookie(hello, cookie)));
            ASSERT_TRUE(u->receive(buf.as_slice())) << "the server's flight: the association made";
            uint64_t seq = 2;
            if (input) {
                for (size_t i = 0; i < Pieces; ++i) {
                    ASSERT_TRUE(send(*u, plain_record(22, seq++, certificate_piece(uint32_t(i) * Piece, Piece))));
                }
                // what came is reassembled (a datagram the network dropped: the most of them is enough)
                ASSERT_TRUE(test_wait::eventually([&] { return buffered(st) >= Pieces * Piece * 3 / 4; })) << "buffered " << buffered(st);
            }
            ASSERT_TRUE(send(*u, plain_record(21, seq++, {2, 40})));   // fatal handshake_failure
            ASSERT_TRUE(test_wait::eventually([&] { return gone(st); })) << "the association still held";
            (void)u->close();
        }
    };
}

// The bounds: 4 096 B an association beyond the control (the heap's noise
// over a loop of a few dozen), at n and at 4n, of the heap's whole figure
// and of the counted one: what the engine keeps is given back at the
// association's end however many came before it. The control's
// associations leave the sweep nothing of their own either since this
// package (the third form below: the handshake machines' plain memory and
// the epochs given back by wipe()); before it each left 6 to 35 KB, which
// moved the control's figure with the cycles of its loop. The helper runs
// the control again while a cycle ran during its loop and keeps its largest
// figure (tests/net/dropped_plain.h). Over the code before package 1413
// (f20a17078) this test failed on the whole figure, the reassembled
// fragments of each association, about 200 000 bytes and the runs' room,
// left to the sweep (21 724 B an association at n, 78 918 at 4n, as it
// printed then over 3adc9f9ce, the commit before that package with the
// engine test's hooks added); with wipe()'s releases taken out it fails on
// both figures (128 468 B counted, 124 082 whole, an association at n, as
// package 1413 printed). The final code prints 0 B at n and 36 B at 4n.
// The flight, its records and the acknowledgements are made by both forms
// alike and cancel here: DtlsEngine.TheEndGivesBackTheFlightAndTheAckList
// (tests/net/dtls/engine.cpp) holds them
TEST(DtlsDroppedPlain, AHandshakeInFragmentsNeverCompletedLeavesNoPlainMemory) {
    Fragments f;
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("dtls fragments", n, [&](bool input) { f.one(input); }, 2);
        EXPECT_LT(d.counted_per_connection(), 4096.0) << "n " << n << ": counted: control " << d.control_counted << " B, input " << d.input_counted << " B";
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

namespace {
    // One association of our own client: the handshake, then, with input, 64
    // messages of 1 000 bytes the program never reads; the client's close
    // (close_notify), the program's close of its connection, the
    // listener's association waited for to be gone
    void unread(const dtls::listener& l, bool input) {
        const auto& st = dd::DtlsAccess::state(l);
        auto c = dtls::connect(l.local_endpoint().to_string(), client());
        ASSERT_TRUE(c.has_value()) << c.error().message();
        auto s = l.accept();
        ASSERT_TRUE(s.has_value()) << s.error().message();
        if (input) {
            static const std::string m(1000, 'm');
            for (int i = 0; i < 64; ++i) {
                ASSERT_TRUE(c->send(span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())));
            }
        }
        (void)c->close();
        (void)s->close();
        ASSERT_TRUE(test_wait::eventually([&] { return gone(st); })) << "the association still held";
    }
}

// The second form: the data an association received and the program never
// read is the connection's managed queue's, nothing of it plain (the
// engine's opened messages are taken into that queue after every step);
// the engine's own memory goes at the association's end. The bounds as
// above: the unread data, 64 000 bytes an association, would be twice the
// whole figure's
TEST(DtlsDroppedPlain, ApplicationDataNeverReadLeavesNoPlainMemory) {
    auto l = dtls::listen("127.0.0.1:0", server());
    ASSERT_TRUE(l.has_value());
    auto d = sgcl_test::dropped_plain("dtls unread", 16, [&](bool input) { unread(*l, input); }, 2);
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n;
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n;
    (void)l->close();
}

namespace {
    // The epochs' keys zeroed (ZeroingProbe::wiped, each with its size: a
    // DTLS epoch's DtlsKeys; the client's resumption secret, smaller), so
    // that the test prints what an association's epochs come to
    std::atomic<size_t> wiped_count{0};
    std::atomic<size_t> wiped_largest{0};

    void on_wiped(const void*, size_t n, tls::detail::ZeroingProbe::Kind k) {
        if (k == tls::detail::ZeroingProbe::wiped) {
            wiped_count.fetch_add(1);
            size_t was = wiped_largest.load();
            while (n > was && !wiped_largest.compare_exchange_weak(was, n)) {
            }
        }
    }

    // An identity whose chain is the leaf and 32 copies of its CA
    // (tests/net/tls_testdata: 15 KB of PEM, about 11 KB of DER), given to
    // both ends: each handshake machine's settings copy the chain in plain
    // memory (the server's each certificate's issuer too), so that what
    // wipe() gives back of them shows above the loop's bound
    tls::identity long_chain() {
        std::string chain = slurp(testdata() + "ecdsa.pem");
        const std::string ca = slurp(testdata() + "ca.pem");
        for (int i = 0; i < 32; ++i) {
            chain += ca;
        }
        return tls::identity(sgcl::string(chain), sgcl::string(slurp(testdata() + "ecdsa.key")).as_span());
    }

    // One association of our own client under `cc`, handshaken and closed
    // by both sides, both let go of; the control makes none
    void handshaken(const dtls::listener& l, const tls::config& cc, bool input) {
        if (!input) {
            return;
        }
        const auto& st = dd::DtlsAccess::state(l);
        auto c = dtls::connect(l.local_endpoint().to_string(), cc);
        ASSERT_TRUE(c.has_value()) << c.error().message();
        auto s = l.accept();
        ASSERT_TRUE(s.has_value()) << s.error().message();
        (void)c->close();
        (void)s->close();
        ASSERT_TRUE(test_wait::eventually([&] { return gone(st); })) << "the association still held";
    }
}

// The third form: an association let go of after a completed handshake,
// against a control that makes none, so that everything both ends' engines
// leave to the sweep is inside the bound (DESIGN 1423). The handshake
// machines stay members of the engines (the connection reads their results
// for its life); wipe(), which every end of an association runs, gives back
// what they hold past the handshake (the identities' chains their settings
// copied, the ECH configs, a CertificateRequest's lists, beside the
// handshake's own state and the step), and the epochs whose keys it zeroes:
// 2 448 B a set of keys; 11 or 12 blocks zeroed at the end of an
// association of DTLS 1.3, both ends together (the epochs' keys and a
// client's resumption secret), as two runs of the test printed first. The
// client's config is made once: one made per association parses its roots
// each time, and the pool's state goes to the sweep with it (3 072 B an
// association, the test's own and not the association's). Both ends hold
// an identity with a long chain (long_chain()), which their machines'
// settings copy: with either end's settings given back no more, the test
// fails. The bounds as above, at n and 4n. The final code printed 0 and
// 56 B an association; without the client's settings given back by wipe()
// 17 712 and 10 006 B, without the server's 35 424 and 12 754 B (DESIGN
// 1423, round 1); over the code before this package (the tip e281c3ae1
// without it) 83 984 and 28 603 B (the cycles during the input's loop at
// 4n swept part of them)
TEST(DtlsDroppedPlain, AnAssociationLetGoOfAfterItsHandshakeLeavesNoPlainMemory) {
    tls::config sc = server();
    sc.identities = {long_chain()};
    auto l = dtls::listen("127.0.0.1:0", sc);
    ASSERT_TRUE(l.has_value());
    tls::config cc = client();
    cc.identities = {long_chain()};   // offered to a server that asks for none: only the settings' copy
    tls::detail::ZeroingProbe::released.store(&on_wiped);
    handshaken(*l, cc, true);
    tls::detail::ZeroingProbe::released.store(nullptr);
    std::printf("dtls handshaken: an association's keys zeroed %zu times at its end, %zu B the largest\n", wiped_count.load(), wiped_largest.load());
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("dtls handshaken", n, [&](bool input) { handshaken(*l, cc, input); }, 2);
        EXPECT_LT(d.counted_per_connection(), 4096.0) << "n " << n << ": counted: control " << d.control_counted << " B, input " << d.input_counted << " B";
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
    (void)l->close();
}

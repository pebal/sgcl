//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DTLS engine (src/net/tls/detail/dtls.h) on a network of the test's
// (engine_pair.h), the time the test's: handshakes of both versions
// through the stateless cookie; loss, duplication and reordering of 30 %
// of the datagrams (flights retransmitted, ACKs); KeyUpdate (the new write
// keys only once the KeyUpdate's own record is acknowledged — an ACK of
// any other record changes nothing — the old ones meanwhile, no stall; the
// peer's update_requested answered); a plaintext alert after the peer
// writes under keys dropped; handshake messages in the clear after the
// hellos (1.3) or the ChangeCipherSpec (1.2) dropped, never read (KeyUpdate,
// NewSessionTicket, Finished, HelloRequest), and one buffered before the
// ServerHello dropped with it; a KeyUpdate before the last one's keys were
// used refused (one read epoch ahead at most); replays dropped; a
// HelloRetryRequest that asks for a group; a stale handshake's flight buffered before a client's second
// hello dropped when that hello goes; reassembly's bounds (ranges,
// messages ahead, declared lengths, memory per byte) and its work linear in
// the message; a received record's allocation its message alone; the
// record layer's pieces (the replay window,
// sequence reconstruction, record-number masks against openssl enc, the
// "dtls13" labels against python3); max_message and EMSGSIZE; the end of the
// work (wipe(), a handshake given up) leaving the flight, its records and
// the acknowledgements no block.
#include <src/net/tls/detail/dtls_record.h>
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/net/bind_named.h>
#include <tests/net/dtls/engine_pair.h>

#include <ctime>
#include <limits>
#include <random>
#include <string>

namespace {
    using namespace dtls_test;

    std::string text(const std::vector<uint8_t>& v) {
        return std::string(v.begin(), v.end());
    }

    const char* why(const td::DtlsEngine& e) {
        return e.alert() && e.alert()->what ? e.alert()->what : "";
    }

    void round_trip(Pair& p, const std::string& tag = "") {
        const std::string m = "ping" + tag;
        ASSERT_EQ(p.client->seal(reinterpret_cast<const uint8_t*>(m.data()), m.size()), td::DtlsEngine::Seal::ok);
        p.run();
        ASSERT_FALSE(p.server->app.empty());
        EXPECT_EQ(text(p.server->app.front()), m);
        p.server->app.clear();
        const std::string r = "pong" + tag;
        ASSERT_EQ(p.server->seal(reinterpret_cast<const uint8_t*>(r.data()), r.size()), td::DtlsEngine::Seal::ok);
        p.run();
        ASSERT_FALSE(p.client->app.empty());
        EXPECT_EQ(text(p.client->app.front()), r);
        p.client->app.clear();
    }

    tls::config only(tls::config c, tls::version v) {
        c.min_version = v;
        c.max_version = v;
        return c;
    }

    std::vector<uint8_t> ack_body(const std::vector<std::pair<uint64_t, uint64_t>>& records) {
        std::vector<uint8_t> b(2 + 16 * records.size());
        b[0] = uint8_t((b.size() - 2) >> 8);
        b[1] = uint8_t(b.size() - 2);
        for (size_t i = 0; i < records.size(); ++i) {
            for (int k = 0; k < 8; ++k) {
                b[2 + 16 * i + k] = uint8_t(records[i].first >> (56 - 8 * k));
                b[2 + 16 * i + 8 + k] = uint8_t(records[i].second >> (56 - 8 * k));
            }
        }
        return b;
    }

    std::string hex(const std::vector<uint8_t>& b) {
        static const char* d = "0123456789abcdef";
        std::string s;
        for (uint8_t c : b) {
            s += d[c >> 4];
            s += d[c & 15];
        }
        return s;
    }

    // A handshake fragment (RFC 6347 §4.2.2): type, length, message_seq, fragment_offset, fragment_length, the bytes
    std::vector<uint8_t> handshake_fragment(uint8_t type, uint32_t length, uint16_t seq, uint32_t off, const std::vector<uint8_t>& bytes) {
        std::vector<uint8_t> f(12);
        f[0] = type;
        f[1] = uint8_t(length >> 16);
        f[2] = uint8_t(length >> 8);
        f[3] = uint8_t(length);
        f[4] = uint8_t(seq >> 8);
        f[5] = uint8_t(seq);
        f[6] = uint8_t(off >> 16);
        f[7] = uint8_t(off >> 8);
        f[8] = uint8_t(off);
        f[9] = uint8_t(bytes.size() >> 16);
        f[10] = uint8_t(bytes.size() >> 8);
        f[11] = uint8_t(bytes.size());
        f.insert(f.end(), bytes.begin(), bytes.end());
        return f;
    }

    // A record in the clear (epoch 0, the DTLS 1.2 header) carrying one whole handshake message: what anyone who
    // knows the peers' ports can send
    Datagram plaintext_handshake(uint8_t type, uint16_t message_seq, const std::vector<uint8_t>& body, uint64_t record_seq) {
        auto f = handshake_fragment(type, uint32_t(body.size()), message_seq, 0, body);
        Datagram d(td::DtlsHeader12 + f.size());
        td::dtls_header12(d.data(), uint8_t(td::ContentType::handshake), td::Dtls12, 0, record_seq, f.size());
        std::copy(f.begin(), f.end(), d.begin() + td::DtlsHeader12);
        return d;
    }

    // The CPU time of this thread, ns
    int64_t thread_cpu_ns() {
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
    }
}

// Both versions, through the stateless cookie: one HelloVerifyRequest (1.2) or HelloRetryRequest (1.3), then the
// association; messages both ways
TEST(DtlsEngine, HandshakesOfBothVersions) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.server) << "refused " << p.refused_hellos << " " << p.last_refusal;
        EXPECT_EQ(p.stateless_replies, 1u);
        EXPECT_EQ(p.client->status(), td::DtlsStatus::established) << why(*p.client);
        EXPECT_EQ(p.server->status(), td::DtlsStatus::established) << why(*p.server);
        EXPECT_EQ(p.client->version(), uint16_t(v));
        EXPECT_EQ(p.client->write_epoch(), v == tls::version::tls13 ? 3u : 1u);
        round_trip(p);
    }
}

// 30 % of the datagrams lost, duplicated or reordered, twenty patterns a version: every handshake ends, the messages
// go through (flights sent again on the timer, ACKs, the peer's copies answered)
TEST(DtlsEngine, LossDuplicationReordering) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            Pair p(only(client(), v), server());
            std::mt19937 rng(seed);
            p.rule = [&](bool, size_t, const Datagram&) {
                const uint32_t x = rng() % 100;
                return x < 15 ? 0 : x < 22 ? 2 : x < 30 ? 3 : 1;
            };
            p.start();
            p.run(200);
            ASSERT_FALSE(p.storm) << "seed " << seed;
            ASSERT_TRUE(p.established()) << "seed " << seed << " version " << int(v) << " client " << int(p.client->status()) << " " << why(*p.client)
                                         << (p.server ? std::string(" server ") + std::to_string(int(p.server->status())) + " " + why(*p.server) : std::string(" no server"));
            p.rule = nullptr;
            round_trip(p, std::to_string(seed));
        }
    }
}

// A silent peer: the flight sent again with a doubling wait, then the association given up
TEST(DtlsEngine, RetransmissionsDoubleThenGiveUp) {
    Pair p(client(), server());
    p.rule = [](bool, size_t, const Datagram&) {
        return 0;
    };
    p.client->start(p.now);
    std::vector<int64_t> waits;
    int64_t last = p.now;
    for (int i = 0; i < 20 && p.client->status() == td::DtlsStatus::handshaking; ++i) {
        p.deliver_all(*p.client, true);
        const int64_t d = p.client->deadline();
        if (d == 0) {
            break;
        }
        waits.push_back(d - last);
        last = p.now = d;
        p.client->timer(p.now);
    }
    ASSERT_GE(waits.size(), 6u);
    EXPECT_EQ(waits[0], 1000000000);
    EXPECT_EQ(waits[1], 2000000000);
    EXPECT_EQ(waits[2], 4000000000);
    EXPECT_EQ(waits[6], 60000000000);   // doubled up to 60 s (RFC 9147 §5.8.2)
    EXPECT_EQ(p.client->status(), td::DtlsStatus::failed);
}

// options::retransmit of duration::max() (DESIGN 1091): the first flight is never sent again (its deadline the
// start plus the wait saturated at the end of int64_t; handshake_timeout still ends the handshake). Before, now +
// the wait overflowed into the past: the flight went again at every timer call (ten calls, ten sends on acf57960c).
// A first wait past half of int64_t: sent again once at its deadline, then the doubling is held at 60 s (before,
// the wait doubled overflowed into a deadline in the past)
TEST(DtlsEngine, RetransmitOfMaxNeverSendsAgain) {
    {
        td::DtlsParams params;
        params.retransmit = sgcl::duration::max().nanoseconds();
        Pair p(client(), server(), params);
        p.rule = [](bool, size_t, const Datagram&) {
            return 0;
        };
        p.client->start(p.now);
        p.deliver_all(*p.client, true);
        const size_t first = p.sent_by_client;
        EXPECT_EQ(p.client->deadline(), std::numeric_limits<int64_t>::max());
        for (int i = 1; i <= 10; ++i) {
            p.client->timer(p.now + i * int64_t(3600) * 1000000000);   // hours later
            p.deliver_all(*p.client, true);
        }
        EXPECT_EQ(p.sent_by_client, first);
        EXPECT_EQ(p.client->status(), td::DtlsStatus::handshaking);
    }
    {
        td::DtlsParams params;
        params.retransmit = std::numeric_limits<int64_t>::max() / 2 + 1;
        Pair p(client(), server(), params);
        p.rule = [](bool, size_t, const Datagram&) {
            return 0;
        };
        p.client->start(p.now);
        p.deliver_all(*p.client, true);
        const size_t first = p.sent_by_client;
        const int64_t d = p.client->deadline();
        EXPECT_EQ(d, p.now + params.retransmit);
        p.now = d;
        p.client->timer(p.now);
        p.deliver_all(*p.client, true);
        EXPECT_GT(p.sent_by_client, first);   // sent again at its deadline
        EXPECT_EQ(p.client->deadline() - p.now, params.retransmit_max);
    }
}

// KeyUpdate (RFC 9147 §8): the new write keys only once the KeyUpdate's record is acknowledged; the old ones
// meanwhile (messages go on, no stall); an ACK of any other record switches nothing; no second KeyUpdate before
TEST(DtlsEngine, KeyUpdateSwitchesOnItsOwnAck) {
    Pair p(only(client(), tls::version::tls13), server());
    p.start();
    ASSERT_TRUE(p.established());
    ASSERT_TRUE(p.client->key_update(false));
    EXPECT_FALSE(p.client->key_update(false));   // one outstanding
    auto ku = td::DtlsEngineAccess::key_update_records(*p.client);
    ASSERT_FALSE(ku.empty());
    // an ACK naming records that are not the KeyUpdate's: nothing switches
    auto other = ack_body({{3, ku[0].second + 1000}, {2, ku[0].second}, {4, 0}});
    td::DtlsEngineAccess::ack(*p.client, other.data(), other.size());
    EXPECT_EQ(p.client->write_epoch(), 3u);
    // the KeyUpdate not yet acknowledged (its datagram lost): the messages still go under epoch 3 and are read
    p.client->out.clear();
    const std::string m = "during";
    ASSERT_EQ(p.client->seal(reinterpret_cast<const uint8_t*>(m.data()), m.size()), td::DtlsEngine::Seal::ok);
    ASSERT_EQ(p.client->out.size(), 1u);
    p.server->datagram(p.client->out[0].data(), p.client->out[0].size(), p.now);
    p.client->out.clear();
    ASSERT_EQ(p.server->app.size(), 1u);
    EXPECT_EQ(text(p.server->app.front()), m);
    EXPECT_EQ(p.client->write_epoch(), 3u);
    // its own record acknowledged: epoch 4, and a KeyUpdate may go again
    auto own = ack_body(ku);
    td::DtlsEngineAccess::ack(*p.client, own.data(), own.size());
    EXPECT_EQ(p.client->write_epoch(), 4u);
    EXPECT_TRUE(p.client->key_update(false));
}

// The whole exchange over the network: the client's KeyUpdate acknowledged by the server, the server reading
// epoch 4; update_requested answered by the server's own KeyUpdate; messages both ways after
TEST(DtlsEngine, KeyUpdateBothWays) {
    Pair p(only(client(), tls::version::tls13), server());
    p.start();
    ASSERT_TRUE(p.established());
    ASSERT_TRUE(p.client->key_update(true));
    p.run();
    EXPECT_EQ(p.client->write_epoch(), 4u);
    EXPECT_EQ(p.server->read_epoch(), 4u);
    EXPECT_EQ(p.server->write_epoch(), 4u);
    EXPECT_EQ(p.client->read_epoch(), 4u);
    round_trip(p, "-after");
    // the KeyUpdate's ACK lost: sent again on the timer until acknowledged, the data flowing meanwhile
    ASSERT_TRUE(p.client->key_update(false));
    size_t dropped = 0;
    p.rule = [&](bool from_client, size_t, const Datagram&) {
        if (!from_client && dropped < 2) {
            ++dropped;
            return 0;
        }
        return 1;
    };
    p.run();
    EXPECT_EQ(p.client->write_epoch(), 5u);
    p.rule = nullptr;
    round_trip(p, "-again");
}

// A plaintext alert once the peer writes under keys: anyone's, dropped (an off-path spoofer knows the port alone)
TEST(DtlsEngine, PlaintextAlertAfterKeysDropped) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.established());
        Datagram alert(13 + 2);
        td::dtls_header12(alert.data(), 21, td::Dtls12, 0, 5000, 2);
        alert[13] = 2;
        alert[14] = 40;   // fatal handshake_failure
        const uint64_t before = p.client->records_dropped;
        p.client->datagram(alert.data(), alert.size(), p.now);
        EXPECT_EQ(p.client->status(), td::DtlsStatus::established);
        EXPECT_EQ(p.client->records_dropped, before + 1);
        round_trip(p);
    }
}

// A handshake message in the clear once the handshake is done is anyone's (RFC 9147 §5: after the hellos every
// handshake message is protected; RFC 6347: after ChangeCipherSpec the peer's handshake is under its keys): dropped
// and counted, never read; the association goes on. 1.3: a KeyUpdate (no read epoch made of it), a NewSessionTicket
// (no session cached), a Finished; 1.2: a HelloRequest and a Finished. Each with the message_seq the engine expects
// next (the sequence an off-path sender guesses: it counts up from the handshake)
TEST(DtlsEngine, PlaintextHandshakeAfterKeysDropped) {
    struct Case {
        tls::version v;
        bool to_client;
        uint8_t type;
        std::vector<uint8_t> body;
    };
    const std::vector<uint8_t> ticket(40, 0x11);
    const std::vector<Case> cases = {
        {tls::version::tls13, true, uint8_t(td::HandshakeType::key_update), {0}},
        {tls::version::tls13, true, uint8_t(td::HandshakeType::key_update), {1}},
        {tls::version::tls13, false, uint8_t(td::HandshakeType::key_update), {0}},
        {tls::version::tls13, true, uint8_t(td::HandshakeType::new_session_ticket), ticket},
        {tls::version::tls13, true, uint8_t(td::HandshakeType::finished), std::vector<uint8_t>(32, 0x22)},
        {tls::version::tls13, false, uint8_t(td::HandshakeType::finished), std::vector<uint8_t>(32, 0x22)},
        {tls::version::tls12, true, uint8_t(td::HandshakeType::hello_request), {}},
        {tls::version::tls12, true, uint8_t(td::HandshakeType::finished), std::vector<uint8_t>(12, 0x33)},
        {tls::version::tls12, false, uint8_t(td::HandshakeType::finished), std::vector<uint8_t>(12, 0x33)},
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        const Case& c = cases[i];
        Pair p(only(client(), c.v), server());
        size_t tickets = 0;
        p.client->on_ticket = [&](const td::Step&, const td::Action&) {
            ++tickets;
        };
        p.start();
        ASSERT_TRUE(p.established()) << i;
        tickets = 0;
        td::DtlsEngine& e = c.to_client ? *p.client : *p.server;
        const uint16_t next = td::DtlsEngineAccess::next_expected(e);
        const uint64_t epoch = e.read_epoch();
        const uint64_t dropped = e.records_dropped;
        auto d = plaintext_handshake(c.type, next, c.body, 7000);
        e.datagram(d.data(), d.size(), p.now);
        EXPECT_EQ(e.status(), td::DtlsStatus::established) << i << " " << why(e);
        EXPECT_EQ(e.records_dropped, dropped + 1) << i;
        EXPECT_EQ(td::DtlsEngineAccess::next_expected(e), next) << i;   // the real peer's next message still the next
        EXPECT_EQ(e.read_epoch(), epoch) << i;
        EXPECT_EQ(tickets, 0u) << i;
        EXPECT_TRUE(e.out.empty()) << i;   // nothing answered (no KeyUpdate of ours, no ACK, no alert)
        p.client->out.clear();
        p.server->out.clear();
        round_trip(p, std::to_string(i));
    }
}

// A handshake fragment in the clear that comes before the ServerHello for a message after it: never read. Once the
// handshake keys are read (DTLS 1.3) no message is taken from a record without keys, and what such records left
// buffered is dropped: the EncryptedExtensions that follow the ServerHello (message_seq 2: the HelloRetryRequest
// is 0, the ServerHello 1) come protected or not at all. A client of 1.3 alone refuses it on arrival; one that
// offers 1.2 too (the version unknown yet) buffers it and drops it with the ServerHello
TEST(DtlsEngine, PlaintextFragmentBeforeTheServerHelloNeverRead) {
    for (bool only13 : {true, false}) {
        Pair p(only13 ? only(client(), tls::version::tls13) : client(), only(server(), tls::version::tls13));
        p.client->start(p.now);
        // record number 40: inside epoch 0's replay window, past the server's records (the hellos' numbers are
        // the client's, 0 and 1), which the mark of a far one would push out of it
        auto ee = plaintext_handshake(uint8_t(td::HandshakeType::encrypted_extensions), 2, {0, 0}, 40);
        p.client->datagram(ee.data(), ee.size(), p.now);
        p.run();
        ASSERT_TRUE(p.established()) << only13 << " " << why(*p.client) << " " << (p.server ? why(*p.server) : "no server") << " refused " << p.refused_hellos << " "
                                     << p.last_refusal;
        EXPECT_EQ(p.client->version(), uint16_t(tls::version::tls13));
        round_trip(p);
    }
}

// A client that starts again at an address where another client's handshake was left incomplete gets that stale
// handshake's flight (its ServerHello, message_seq 1) before the answer to its own first hello: it buffers it ahead,
// and once it sends its hello again (after the HelloVerifyRequest or HelloRetryRequest) an answer to that hello
// cannot have come yet, so the buffered flight is another handshake's and dropped. Before, the client took the
// stale ServerHello as the answer to its second hello: 1.2 failed on the ServerKeyExchange's signature (another
// client random), 1.3 never opened the real server's records
TEST(DtlsEngine, StaleFlightBeforeTheSecondHelloDropped) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        // the stale handshake: a client's two hellos, the server's flight to the second, never delivered
        Pair stale(only(client(), v), server());
        stale.client->start(stale.now);
        stale.deliver_all(*stale.client, true);   // the first hello: answered statelessly, the second hello made
        stale.deliver_all(*stale.client, true);   // the second hello: the server's flight
        ASSERT_TRUE(stale.server) << int(v);
        std::vector<Datagram> flight;
        flight.swap(stale.server->out);
        ASSERT_FALSE(flight.empty());
        // the new client at the same address: the stale flight comes before the answer to its first hello
        Pair p(only(client(), v), server());
        p.client->start(p.now);
        for (auto& d : flight) {
            p.client->datagram(d.data(), d.size(), p.now);
        }
        EXPECT_GT(td::DtlsEngineAccess::buffered_messages(*p.client), 0u) << int(v);   // held ahead of message_seq 0
        p.deliver_all(*p.client, true);   // its first hello: the stateless answer, its second hello made
        EXPECT_EQ(td::DtlsEngineAccess::buffered_messages(*p.client), 0u) << int(v);
        EXPECT_EQ(td::DtlsEngineAccess::buffered_bytes(*p.client), 0u) << int(v);
        p.run();
        ASSERT_TRUE(p.established()) << int(v) << " " << why(*p.client) << " " << (p.server ? why(*p.server) : "no server");
        round_trip(p);
    }
}

// A record in the clear whose content is not taken moves no replay window: an off-path sender's record with a far
// record number (5000) during the handshake leaves the peer's own records (numbered from 0) inside the window, and
// the handshake ends. The records: application data, an ACK and an unknown content type in the clear, a handshake
// message the version does not send in the clear, a ChangeCipherSpec before its time. To the client before its
// first answer (both versions); to a DTLS 1.2 server (the listener's engine) after the hello with the cookie,
// before the client's next flight
TEST(DtlsEngine, RecordNotTakenMovesNoWindow) {
    struct Kind {
        uint8_t content;
        std::vector<uint8_t> body;
    };
    const std::vector<Kind> kinds = {
        {uint8_t(td::ContentType::application_data), std::vector<uint8_t>(32, 0x44)},
        {td::DtlsAckType, {0, 0}},
        {99, {1, 2, 3}},
        {uint8_t(td::ContentType::handshake), handshake_fragment(uint8_t(td::HandshakeType::key_update), 1, 3, 0, {0})},
        {uint8_t(td::ContentType::change_cipher_spec), {1}},
    };
    auto record = [](const Kind& k, uint64_t seq) {
        Datagram d(td::DtlsHeader12 + k.body.size());
        td::dtls_header12(d.data(), k.content, td::Dtls12, 0, seq, k.body.size());
        std::copy(k.body.begin(), k.body.end(), d.begin() + td::DtlsHeader12);
        return d;
    };
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        for (size_t i = 0; i < kinds.size(); ++i) {
            Pair p(only(client(), v), server());
            p.client->start(p.now);
            auto d = record(kinds[i], 5000);
            p.client->datagram(d.data(), d.size(), p.now);
            p.run();
            EXPECT_TRUE(p.established()) << int(v) << " client, kind " << i << " " << why(*p.client);
        }
    }
    for (size_t i = 0; i < kinds.size(); ++i) {
        Pair p(only(client(), tls::version::tls12), server());
        p.client->start(p.now);
        p.deliver_all(*p.client, true);   // the first hello: the HelloVerifyRequest back, nothing kept
        p.deliver_all(*p.client, true);   // the hello with the cookie: the server's engine made
        ASSERT_TRUE(p.server);
        auto d = record(kinds[i], 5000);
        p.server->datagram(d.data(), d.size(), p.now);
        p.run();
        EXPECT_TRUE(p.established()) << "1.2 server, kind " << i << " " << why(*p.client) << " " << why(*p.server);
    }
}

// A fragment that adds no bytes changes nothing: a zero-length fragment in the clear with the right type, length
// and message_seq, numbered 2^40, before the peer's own message (1.2: the server's Certificate; 1.3: the
// HelloRetryRequest). It moved epoch 0's replay window once the message was taken, and the peer's next records
// fell behind it: never established (the review's probe: 363 s, the server gave up). Records in the clear keep no
// replay window now (message_seq de-duplicates them), and a fragment adding nothing is no fragment
TEST(DtlsEngine, FragmentAddingNothingMovesNoWindow) {
    // the (length, message_seq) of the first handshake fragment of `type` in records in the clear of `d`
    auto find = [](const Datagram& d, uint8_t type, uint32_t& length, uint16_t& seq) {
        size_t at = 0;
        while (d.size() - at >= td::DtlsHeader12) {
            const size_t n = size_t(d[at + 11]) << 8 | d[at + 12];
            const uint8_t* b = d.data() + at + td::DtlsHeader12;
            if (d[at] == uint8_t(td::ContentType::handshake) && d[at + 3] == 0 && d[at + 4] == 0 && n >= 12 && b[0] == type) {
                length = uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
                seq = uint16_t(b[4] << 8 | b[5]);
                return true;
            }
            at += td::DtlsHeader12 + n;
        }
        return false;
    };
    auto spoof = [](uint8_t type, uint32_t length, uint16_t seq) {
        auto f = handshake_fragment(type, length, seq, 0, {});
        Datagram d(td::DtlsHeader12 + f.size());
        td::dtls_header12(d.data(), uint8_t(td::ContentType::handshake), td::Dtls12, 0, uint64_t(1) << 40, f.size());
        std::copy(f.begin(), f.end(), d.begin() + td::DtlsHeader12);
        return d;
    };
    {
        // 1.2: the hellos with the cookie, then the zero-length Certificate before the server's flight
        Pair p(only(client(), tls::version::tls12), server());
        p.client->start(p.now);
        p.deliver_all(*p.client, true);   // the HelloVerifyRequest back
        std::vector<Datagram> hello;
        hello.swap(p.client->out);
        ASSERT_EQ(hello.size(), 1u);
        p.server.emplace(p.ss, p.params);
        ASSERT_TRUE(p.server->first_datagram(hello[0].data(), hello[0].size(), p.now));
        ASSERT_FALSE(p.server->stateless());
        uint32_t length = 0;
        uint16_t seq = 0;
        bool found = false;
        for (auto& d : p.server->out) {
            found = found || find(d, uint8_t(td::HandshakeType::certificate), length, seq);
        }
        ASSERT_TRUE(found);
        auto d = spoof(uint8_t(td::HandshakeType::certificate), length, seq);
        p.client->datagram(d.data(), d.size(), p.now);
        p.run();
        EXPECT_TRUE(p.established()) << "1.2 " << why(*p.client) << " " << why(*p.server);
    }
    {
        // 1.3: the zero-length HelloRetryRequest before the server's stateless one
        Pair p(only(client(), tls::version::tls13), server());
        p.client->start(p.now);
        std::vector<Datagram> hello;
        hello.swap(p.client->out);
        ASSERT_EQ(hello.size(), 1u);
        sgcl::optional<td::DtlsEngine> stateless;
        stateless.emplace(p.ss, p.params);
        ASSERT_TRUE(stateless->first_datagram(hello[0].data(), hello[0].size(), p.now));
        ASSERT_TRUE(stateless->stateless());
        uint32_t length = 0;
        uint16_t seq = 0;
        ASSERT_EQ(stateless->out.size(), 1u);
        ASSERT_TRUE(find(stateless->out[0], uint8_t(td::HandshakeType::server_hello), length, seq));
        auto d = spoof(uint8_t(td::HandshakeType::server_hello), length, seq);
        p.client->datagram(d.data(), d.size(), p.now);
        p.client->datagram(stateless->out[0].data(), stateless->out[0].size(), p.now);
        stateless.reset();
        p.run();
        EXPECT_TRUE(p.established()) << "1.3 " << why(*p.client) << " " << (p.server ? why(*p.server) : "no server");
    }
}

// Fragments in the clear that disagree on a message's type or length: the later begins the message again, so one
// spoofed fragment (message_seq 0, a declared 5000 bytes, its last byte) does not shut the peer's own first answer
// out (it was refused before, as were all the peer's copies of it, and the handshake gave up)
TEST(DtlsEngine, ContradictedFragmentInTheClearBegunAgain) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.client->start(p.now);
        auto spoof = handshake_fragment(uint8_t(td::HandshakeType::server_hello), 5000, 0, 4999, {0x77});
        Datagram d(td::DtlsHeader12 + spoof.size());
        td::dtls_header12(d.data(), uint8_t(td::ContentType::handshake), td::Dtls12, 0, 40, spoof.size());
        std::copy(spoof.begin(), spoof.end(), d.begin() + td::DtlsHeader12);
        p.client->datagram(d.data(), d.size(), p.now);
        EXPECT_EQ(td::DtlsEngineAccess::buffered_messages(*p.client), 1u);
        p.run();
        ASSERT_TRUE(p.established()) << int(v) << " " << why(*p.client);
        round_trip(p);
    }
}

// KeyUpdate (RFC 9147 §8): a peer sends a new one only after its previous one is acknowledged and then writes
// under the new keys, so a KeyUpdate that comes while the read epoch of the previous one has opened no record
// breaks the protocol: the association fails (unexpected_message) and no read epoch is made of it. A hundred
// KeyUpdates as if each came protected in epoch 3: one read epoch made (4), never more
TEST(DtlsEngine, KeyUpdateBeforeTheLastOpensRefused) {
    Pair p(only(client(), tls::version::tls13), server());
    p.start();
    ASSERT_TRUE(p.established());
    round_trip(p);   // a record of the server's epoch 3 read by the client
    ASSERT_EQ(p.client->read_epoch(), 3u);
    const uint8_t none = 0;
    for (uint64_t i = 0; i < 100 && p.client->status() == td::DtlsStatus::established; ++i) {
        auto f = handshake_fragment(uint8_t(td::HandshakeType::key_update), 1, td::DtlsEngineAccess::next_expected(*p.client), 0, {0});
        td::DtlsEngineAccess::fragments(*p.client, 3, 5000 + i, f.data(), f.size(), true);
        p.client->datagram(&none, 0, p.now);   // the messages buffered delivered
        EXPECT_LE(p.client->read_epoch(), 4u) << i;
    }
    EXPECT_EQ(p.client->read_epoch(), 4u);
    EXPECT_EQ(p.client->status(), td::DtlsStatus::failed);
    ASSERT_TRUE(p.client->alert());
    EXPECT_EQ(p.client->alert()->description, td::AlertDescription::unexpected_message);
}

// Reassembly's work follows the message's bytes: a Certificate of L bytes in 1-byte fragments from its end to
// its start (each byte a new start of the run held) costs about 4 times as much CPU for 4 times L, not 16 times
// (the run copied again for each fragment: 128 KiB took ~0.45 s before). Thread CPU time, the least of two runs
TEST(DtlsEngine, ReassemblyLinearInTheMessage) {
    td::ClientSettings cs = td::client_settings(client());
    cs.dtls = true;
    cs.compatibility_mode = false;
    auto run = [&](uint32_t length) {
        int64_t best = INT64_MAX;
        for (int k = 0; k < 2; ++k) {
            sgcl::optional<td::DtlsEngine> e;
            e.emplace(cs, td::DtlsParams());
            std::vector<uint8_t> f = handshake_fragment(uint8_t(td::HandshakeType::certificate), length, 1, 0, {0x5A});
            const int64_t t0 = thread_cpu_ns();
            for (uint32_t off = length; off-- > 0;) {
                f[6] = uint8_t(off >> 16);
                f[7] = uint8_t(off >> 8);
                f[8] = uint8_t(off);
                td::DtlsEngineAccess::fragments(*e, 0, length - off, f.data(), f.size(), false);
            }
            best = std::min(best, thread_cpu_ns() - t0);
            EXPECT_EQ(td::DtlsEngineAccess::buffered_bytes(*e), size_t(length));   // the whole message held, one run
            EXPECT_EQ(td::DtlsEngineAccess::widest_ranges(*e), 1u);
        }
        return std::max<int64_t>(best, 1);
    };
    (void)run(4096);   // warm
    const int64_t small = run(32768);
    const int64_t large = run(131072);
    RecordProperty("cpu_us_32KiB", int(small / 1000));
    RecordProperty("cpu_us_128KiB", int(large / 1000));
    EXPECT_LT(double(large) / double(small), 8.0) << "32 KiB " << small / 1000 << " us, 128 KiB " << large / 1000 << " us";
}

// A received record costs its message alone: the record opened in a buffer the engine's thread reuses, not one of
// 16 KiB allocated (and zeroed whole) per datagram. Unmanaged bytes allocated per 1 KiB record received: the
// message kept for the application (1 KiB) and the queue's share, under 2 KiB (16.6 KiB more each before)
TEST(DtlsEngine, ReceivedRecordAllocatesItsMessageOnly) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "unmanaged memory not counted in this program";
    }
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.established());
        const std::vector<uint8_t> m(1024, 0x42);
        for (int i = 0; i < 72; ++i) {
            ASSERT_EQ(p.client->seal(m.data(), m.size()), td::DtlsEngine::Seal::ok);
        }
        std::vector<Datagram> records;
        records.swap(p.client->out);
        for (size_t i = 0; i < 8; ++i) {   // warm: the thread's first record
            p.server->datagram(records[i].data(), records[i].size(), p.now);
        }
        p.server->app.clear();
        memory_meter meter;
        for (size_t i = 8; i < records.size(); ++i) {
            p.server->datagram(records[i].data(), records[i].size(), p.now);
        }
        meter.stop();
        EXPECT_EQ(p.server->app.size(), records.size() - 8);
        const size_t per_record = meter.unmanaged().allocated_bytes / (records.size() - 8);
        RecordProperty(v == tls::version::tls13 ? "bytes_per_record_13" : "bytes_per_record_12", int(per_record));
        EXPECT_LT(per_record, 2048u) << int(v) << " " << meter.unmanaged().allocated_bytes;
        p.server->app.clear();
    }
}

// A record that comes twice is read once (the replay window)
TEST(DtlsEngine, ReplayedRecordDropped) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.established());
        const std::string m = "once";
        ASSERT_EQ(p.client->seal(reinterpret_cast<const uint8_t*>(m.data()), m.size()), td::DtlsEngine::Seal::ok);
        ASSERT_EQ(p.client->out.size(), 1u);
        Datagram d = p.client->out[0];
        p.client->out.clear();
        p.server->datagram(d.data(), d.size(), p.now);
        p.server->datagram(d.data(), d.size(), p.now);
        EXPECT_EQ(p.server->app.size(), 1u);
        // a byte changed: it does not open
        d.back() ^= 1;
        p.server->datagram(d.data(), d.size(), p.now);
        EXPECT_EQ(p.server->app.size(), 1u);
        EXPECT_EQ(p.server->status(), td::DtlsStatus::established);
    }
}

// A server of P-256 alone for a client whose share is X25519: the stateless HelloRetryRequest asks for the group,
// the cookie gives the second hello its transcript back
TEST(DtlsEngine, RetryAsksForAGroup) {
    auto sc = server();
    sc.groups = {tls::group::secp256r1};
    auto cc = only(client(), tls::version::tls13);
    cc.groups = {tls::group::x25519, tls::group::secp256r1};
    Pair p(cc, sc);
    p.start();
    ASSERT_TRUE(p.established()) << p.last_refusal << " " << why(*p.client);
    EXPECT_EQ(p.server->server_result().group, td::Group::secp256r1);
    EXPECT_TRUE(p.server->server_result().retried);
    round_trip(p);
}

// A large chain through a small MTU: every flight in fragments, every datagram within the MTU
TEST(DtlsEngine, SmallMtu) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        td::DtlsParams params;
        params.mtu = 256;
        Pair p(only(client(), v), server("rsa"), params);
        size_t largest = 0;
        p.rule = [&](bool, size_t, const Datagram& d) {
            largest = std::max(largest, d.size());
            return 1;
        };
        p.start();
        ASSERT_TRUE(p.established()) << why(*p.client);
        EXPECT_LE(largest, 256u);
        const size_t max = p.client->max_message();
        std::vector<uint8_t> big(max, 'x');
        EXPECT_EQ(p.client->seal(big.data(), big.size()), td::DtlsEngine::Seal::ok);
        big.push_back('y');
        EXPECT_EQ(p.client->seal(big.data(), big.size()), td::DtlsEngine::Seal::too_big);
        EXPECT_EQ(p.client->seal(nullptr, 0), td::DtlsEngine::Seal::ok);   // an empty message
        p.run();
        ASSERT_EQ(p.server->app.size(), 2u);
        EXPECT_EQ(p.server->app[0].size(), max);
        EXPECT_TRUE(p.server->app[1].empty());
    }
}

// Reassembly's bounds: a message cut in every other byte keeps at most 64 ranges; messages far ahead and declared
// lengths past the limits buffer nothing; bytes buffered follow what came, not the declared length
TEST(DtlsEngine, ReassemblyBounded) {
    td::ClientSettings cs = td::client_settings(client());
    cs.dtls = true;
    cs.compatibility_mode = false;
    td::DtlsEngine e(cs, td::DtlsParams());
    auto fragment = [](uint8_t type, uint32_t length, uint16_t seq, uint32_t off, uint32_t flen) {
        std::vector<uint8_t> f(12 + flen, 0xAB);
        f[0] = type;
        f[1] = uint8_t(length >> 16);
        f[2] = uint8_t(length >> 8);
        f[3] = uint8_t(length);
        f[4] = uint8_t(seq >> 8);
        f[5] = uint8_t(seq);
        f[6] = uint8_t(off >> 16);
        f[7] = uint8_t(off >> 8);
        f[8] = uint8_t(off);
        f[9] = uint8_t(flen >> 16);
        f[10] = uint8_t(flen >> 8);
        f[11] = uint8_t(flen);
        return f;
    };
    // every other byte of a 4000-byte message (seq 1, past the next expected 0: buffered, not delivered)
    for (uint32_t off = 0; off < 4000; off += 2) {
        auto f = fragment(2, 4000, 1, off, 1);
        td::DtlsEngineAccess::fragments(e, 0, off, f.data(), f.size(), false);
    }
    EXPECT_LE(td::DtlsEngineAccess::widest_ranges(e), 64u);
    EXPECT_LE(td::DtlsEngineAccess::buffered_bytes(e), 4000u);
    // a message 100 ahead: not buffered; a declared 16 MB: refused
    auto far = fragment(2, 10, 101, 0, 10);
    td::DtlsEngineAccess::fragments(e, 0, 1, far.data(), far.size(), false);
    auto huge = fragment(2, 16 << 20, 2, 0, 10);
    td::DtlsEngineAccess::fragments(e, 0, 2, huge.data(), huge.size(), false);
    EXPECT_EQ(td::DtlsEngineAccess::buffered_messages(e), 1u);
    // a declared 60 000 bytes of which 10 came: the buffer follows the 10
    auto declared = fragment(2, 60000, 3, 0, 10);
    td::DtlsEngineAccess::fragments(e, 0, 3, declared.data(), declared.size(), false);
    EXPECT_LE(td::DtlsEngineAccess::buffered_bytes(e), 4000u + 20u);
    // a fragment far into a long message: its own bytes kept, not the declared length up to it (the fuzzer's
    // finding: 10 bytes at offset 50 000 of 60 000 held 50 010)
    td::DtlsEngine far_off(cs, td::DtlsParams());
    auto deep = fragment(2, 60000, 1, 50000, 10);
    td::DtlsEngineAccess::fragments(far_off, 0, 0, deep.data(), deep.size(), false);
    EXPECT_EQ(td::DtlsEngineAccess::buffered_bytes(far_off), 10u);
    // overlapping and repeated fragments complete a message once
    td::DtlsEngine g(cs, td::DtlsParams());
    for (uint32_t off = 0; off + 100 <= 1000; off += 50) {
        auto f = fragment(2, 1000, 0, off, 100);
        td::DtlsEngineAccess::fragments(g, 0, off, f.data(), f.size(), false);
        td::DtlsEngineAccess::fragments(g, 0, off, f.data(), f.size(), false);
    }
    auto done = td::DtlsEngineAccess::take_complete(g);
    ASSERT_EQ(done.size(), 1u);
    EXPECT_EQ(done[0].size(), 1004u);
    EXPECT_EQ(td::DtlsEngineAccess::next_expected(g), 1u);
}

// The memory of a message reassembled from n bytes of 64-byte fragments in order: bytes per byte bounded (the
// buffer doubles, capped at the declared length), and work too
TEST(DtlsEngine, ReassemblyMemoryLinear) {
    td::ClientSettings cs = td::client_settings(client());
    cs.dtls = true;
    cs.compatibility_mode = false;
    auto gen = [](size_t n) {
        return n;
    };
    auto feed = [&](size_t n) {
        td::DtlsEngine e(cs, td::DtlsParams());
        const uint32_t length = uint32_t(n);
        std::vector<uint8_t> f(12 + 64, 0x5A);
        for (uint32_t off = 0; off < length; off += 64) {
            const uint32_t flen = std::min<uint32_t>(64, length - off);
            f.resize(12 + flen);
            f[0] = 2;
            f[1] = uint8_t(length >> 16);
            f[2] = uint8_t(length >> 8);
            f[3] = uint8_t(length);
            f[4] = 0;
            f[5] = 1;   // seq 1: buffered whole, never delivered
            f[6] = uint8_t(off >> 16);
            f[7] = uint8_t(off >> 8);
            f[8] = uint8_t(off);
            f[9] = 0;
            f[10] = 0;
            f[11] = uint8_t(flen);
            td::DtlsEngineAccess::fragments(e, 0, off / 64, f.data(), f.size(), false);
        }
        return td::DtlsEngineAccess::buffered_bytes(e);
    };
    // the pieces: the bytes that came, joined in vectors that double: at most 3 bytes a byte at the peak
    EXPECT_MEMORY_LINEAR(gen, feed, memory_linearity::Options{.n = 16000, .peak_per_unit = 4, .allocated_per_unit = 6, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // A protected record of a peer in its handshake that only repeats bytes held already: the first 10 bytes of a
    // Certificate (type 11) of 1000 bytes, message_seq 0, offset 0 (the module review's probe, DESIGN 999 D1)
    std::vector<uint8_t> repeated_fragment() {
        std::vector<uint8_t> f(12 + 10, 0x41);
        f[0] = 11;
        f[1] = 0;
        f[2] = 0x03;
        f[3] = 0xE8;   // length 1000
        f[4] = 0;
        f[5] = 0;   // message_seq 0
        f[6] = f[7] = f[8] = 0;   // offset 0
        f[9] = 0;
        f[10] = 0;
        f[11] = 10;   // fragment length 10
        return f;
    }
}

// The record numbers a DTLS 1.3 engine keeps to acknowledge (RFC 9147 §7) during its handshake: every protected
// record that carried handshake bytes, a copy of held bytes included, was listed until the handshake's end or the
// next flight, 16 bytes a record (1M records of one 10-byte fragment: 16.8 MB, reassembly holding 10 bytes). Now
// at most twice what one ACK carries (2 * (mtu / 16), 150 at the default mtu of 1200), each record once, the
// newest kept
TEST(DtlsEngine, AckListBounded) {
    td::ServerSettings ss;
    ss.dtls = true;
    td::DtlsParams p;
    td::DtlsEngine e(ss, p);
    const std::vector<uint8_t> f = repeated_fragment();
    const size_t bound = 2 * (p.mtu / 16);
    for (uint64_t seq = 0; seq < 20000; ++seq) {
        td::DtlsEngineAccess::fragments(e, 2, seq, f.data(), f.size(), true);
        ASSERT_LE(td::DtlsEngineAccess::acks_pending(e), bound) << seq;
    }
    EXPECT_GE(td::DtlsEngineAccess::acks_pending(e), bound / 2);   // the newest, at least what one ACK carries
    EXPECT_EQ(td::DtlsEngineAccess::buffered_bytes(e), 10u);
    EXPECT_EQ(e.status(), td::DtlsStatus::handshaking);
    // a record seen again is listed once
    td::DtlsEngine once(ss, p);
    for (int i = 0; i < 100; ++i) {
        td::DtlsEngineAccess::fragments(once, 2, 7, f.data(), f.size(), true);
    }
    EXPECT_EQ(td::DtlsEngineAccess::acks_pending(once), 1u);
}

// The same as memory per record: the list's bytes do not grow with the records (n against 4n). On the old code
// about 16 bytes a record at the peak and 32 allocated (the vector doubling)
TEST(DtlsEngine, AckListMemoryPerRecord) {
    td::ServerSettings ss;
    ss.dtls = true;
    const std::vector<uint8_t> f = repeated_fragment();
    auto gen = [](size_t n) {
        return n;
    };
    auto feed = [&](size_t n) {
        td::DtlsEngine e(ss, td::DtlsParams());
        for (uint64_t seq = 0; seq < n; ++seq) {
            td::DtlsEngineAccess::fragments(e, 2, seq, f.data(), f.size(), true);
        }
        return td::DtlsEngineAccess::buffered_bytes(e);
    };
    // the list's room (at most 2 * 75 entries of 16 bytes) and the 10 bytes held are the same at n and 4n
    EXPECT_MEMORY_LINEAR(gen, feed, memory_linearity::Options{.n = 20000, .peak_per_unit = 0.5, .allocated_per_unit = 0.5, .which = memory_linearity::memory::unmanaged});
}

// The replay window (RFC 6347 §4.1.2.6): 64 records, the highest moved, older than 64 refused
TEST(DtlsRecord, ReplayWindow) {
    td::ReplayWindow w;
    EXPECT_TRUE(w.fresh(0));
    w.mark(100);
    EXPECT_FALSE(w.fresh(100));
    EXPECT_TRUE(w.fresh(99));
    EXPECT_TRUE(w.fresh(37));
    EXPECT_FALSE(w.fresh(36));   // 64 behind
    w.mark(99);
    EXPECT_FALSE(w.fresh(99));
    w.mark(300);
    EXPECT_FALSE(w.fresh(100));
    EXPECT_TRUE(w.fresh(299));
    EXPECT_TRUE(w.fresh(237));
    EXPECT_FALSE(w.fresh(236));
    w.mark(td::DtlsMaxSequence);
    EXPECT_FALSE(w.fresh(td::DtlsMaxSequence));
}

// The sequence number of 8 or 16 bits made whole: the closest to the one expected (RFC 9147 §4.2.2)
TEST(DtlsRecord, SequenceReconstruction) {
    EXPECT_EQ(td::dtls_sequence_of(0x0005, 16, 0x10003), 0x10005u);
    EXPECT_EQ(td::dtls_sequence_of(0xFFFE, 16, 0x10003), 0xFFFEu);    // just before: the previous span
    EXPECT_EQ(td::dtls_sequence_of(0x0002, 16, 0x1FFF0), 0x20002u);   // just after the wrap: the next span
    EXPECT_EQ(td::dtls_sequence_of(0x05, 8, 0), 5u);
    EXPECT_EQ(td::dtls_sequence_of(0xF0, 8, 0x105), 0xF0u);
    EXPECT_EQ(td::dtls_sequence_of(0x01, 8, 0xFE), 0x101u);
}

// The record-number mask (RFC 9147 §4.2.3) against openssl enc: AES-ECB of the ciphertext's first 16 bytes; the
// ChaCha20 block of counter ciphertext[0..3] and nonce ciphertext[4..15]
TEST(DtlsRecord, RecordNumberMaskAgainstOpenssl) {
    if (!bind_test::have("openssl")) {
        GTEST_SKIP() << "openssl not found";
    }
    for (auto cipher : {td::Cipher::aes_128_gcm_sha256, td::Cipher::aes_256_gcm_sha384, td::Cipher::chacha20_poly1305_sha256}) {
        td::Secret secret;
        secret.size = uint8_t(td::hash_size(td::hash_of(cipher)));
        for (size_t i = 0; i < secret.size; ++i) {
            secret.bytes[i] = uint8_t(i * 3 + 1);
        }
        td::DtlsKeys k;
        {
            td::DtlsLabels labels;
            k.install13(cipher, secret);
        }
        std::vector<uint8_t> sample(16);
        for (size_t i = 0; i < 16; ++i) {
            sample[i] = uint8_t(0x90 + i);
        }
        uint8_t mask[16];
        k.sn_mask(sample.data(), mask);
        // the sn key, HKDF-Expand-Label(secret, "sn", "", key length) with the "dtls13" prefix, by python3's hmac
        const size_t key_size = td::key_size(cipher);
        const std::string hash = td::hash_of(cipher) == td::Hash::sha384 ? "sha384" : "sha256";
        std::vector<uint8_t> sec(secret.bytes, secret.bytes + secret.size);
        const std::string script = "import hmac,sys;s=bytes.fromhex(sys.argv[1]);n=int(sys.argv[2]);l=b\\\"dtls13sn\\\";"
                                   "info=n.to_bytes(2,\\\"big\\\")+bytes([len(l)])+l+bytes([0])+bytes([1]);"
                                   "print(hmac.new(s,info,sys.argv[3]).hexdigest()[:2*n])";
        const std::string sn = bind_test::run("python3 -I -c \"" + script + "\" " + hex(sec) + " " + std::to_string(key_size) + " " + hash);
        std::string key = sn.substr(0, 2 * key_size);
        std::string expected;
        if (td::chacha(cipher)) {
            // openssl's chacha20 IV: the counter (4 bytes, little-endian as the state's words) then the nonce
            expected = bind_test::run("printf '%s' 00000000000000000000000000000000 | xxd -r -p | openssl enc -chacha20 -K " + key + " -iv " + hex(sample) + " | xxd -p | tr -d '\\n'");
        } else {
            expected = bind_test::run("printf '%s' " + hex(sample) + " | xxd -r -p | openssl enc -aes-" + std::to_string(key_size * 8) + "-ecb -nopad -K " + key + " | xxd -p | tr -d '\\n'");
        }
        EXPECT_EQ(hex(std::vector<uint8_t>(mask, mask + 16)), expected.substr(0, 32)) << int(cipher);
    }
}

// The "dtls13" labels (RFC 9147 §5.9) of HKDF-Expand-Label against python3; "tls13 " outside DtlsLabels
TEST(DtlsRecord, Dtls13LabelsAgainstPython) {
    if (!bind_test::have("python3")) {
        GTEST_SKIP() << "python3 not found";
    }
    std::vector<uint8_t> secret(32);
    for (size_t i = 0; i < 32; ++i) {
        secret[i] = uint8_t(i);
    }
    for (bool dtls : {true, false}) {
        uint8_t out[16];
        {
            td::DtlsLabels labels(dtls);
            td::expand_label(td::Hash::sha256, sgcl::span<byte>(reinterpret_cast<byte*>(out), 16),
                             sgcl::span<const byte>(reinterpret_cast<const byte*>(secret.data()), 32), "key", sgcl::slice<const byte>());
        }
        const std::string prefix = dtls ? "dtls13" : "tls13 ";
        const std::string script = "import hmac,sys;s=bytes.fromhex(sys.argv[1]);l=sys.argv[2].encode()+b\\\"key\\\";"
                                   "info=(16).to_bytes(2,\\\"big\\\")+bytes([len(l)])+l+bytes([0])+bytes([1]);"
                                   "print(hmac.new(s,info,\\\"sha256\\\").hexdigest()[:32])";
        const std::string py = bind_test::run("python3 -I -c \"" + script + "\" " + hex(secret) + " '" + prefix + "'");
        EXPECT_EQ(hex(std::vector<uint8_t>(out, out + 16)), py.substr(0, 32)) << prefix;
    }
}

// The exporter (RFC 5705; RFC 8446 §7.5 with "dtls13" labels): both sides the same keys
TEST(DtlsEngine, ExporterAgrees) {
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.established());
        uint8_t a[60], b[60];
        const byte context[3] = {byte(1), byte(2), byte(3)};
        ASSERT_EQ(p.client->export_keying_material("EXTRACTOR-dtls_srtp", {}, sgcl::span<byte>(reinterpret_cast<byte*>(a), 60)), td::ExportAnswer::done);
        ASSERT_EQ(p.server->export_keying_material("EXTRACTOR-dtls_srtp", {}, sgcl::span<byte>(reinterpret_cast<byte*>(b), 60)), td::ExportAnswer::done);
        EXPECT_EQ(std::memcmp(a, b, 60), 0);
        ASSERT_EQ(p.client->export_keying_material("other", sgcl::span<const byte>(context, 3), sgcl::span<byte>(reinterpret_cast<byte*>(a), 60)), td::ExportAnswer::done);
        EXPECT_NE(std::memcmp(a, b, 60), 0);
    }
}

// The end of an association gives back the flight, its records and the records to acknowledge (DESIGN 1413):
// wipe(), which the association runs at every end of its work (src/net/dtls.cpp), and a handshake given up on its
// timer (_settle), leave the three lists no block. A loop of associations let go of cannot show these: both of its
// forms make the association and its flight, so they cancel between the control and the input
// (DtlsDroppedPlain); hence this white-box test. Each list is first seen holding room on some engine, so that a
// release taken out fails here (the review's mutant of round 0: wipe() without the three swaps)
TEST(DtlsEngine, TheEndGivesBackTheFlightAndTheAckList) {
    size_t flight = 0, sent = 0, acks = 0;
    for (auto v : {tls::version::tls13, tls::version::tls12}) {
        Pair p(only(client(), v), server());
        p.start();
        ASSERT_TRUE(p.established()) << int(v);
        round_trip(p);
        for (td::DtlsEngine* e : {&*p.client, &*p.server}) {
            flight += td::DtlsEngineAccess::flight_capacity(*e);
            sent += td::DtlsEngineAccess::sent_capacity(*e);
            acks += td::DtlsEngineAccess::acks_capacity(*e);
            e->wipe();
            EXPECT_EQ(td::DtlsEngineAccess::flight_capacity(*e), 0u) << int(v);
            EXPECT_EQ(td::DtlsEngineAccess::sent_capacity(*e), 0u) << int(v);
            EXPECT_EQ(td::DtlsEngineAccess::acks_capacity(*e), 0u) << int(v);
            EXPECT_EQ(td::DtlsEngineAccess::buffered_bytes(*e), 0u) << int(v);
        }
    }
    EXPECT_GT(flight, 0u);   // a 1.2 server's last flight, a 1.3 client's Finished: kept for a retransmission
    EXPECT_GT(sent, 0u);
    EXPECT_GT(acks, 0u);     // a 1.3 server's acknowledgement of the client's Finished: cleared, its room kept

    // a silent peer: the client's flight sent again until the association is given up
    Pair p(client(), server());
    p.rule = [](bool, size_t, const Datagram&) {
        return 0;
    };
    p.client->start(p.now);
    p.deliver_all(*p.client, true);
    EXPECT_GT(td::DtlsEngineAccess::flight_capacity(*p.client), 0u);
    EXPECT_GT(td::DtlsEngineAccess::sent_capacity(*p.client), 0u);
    for (int i = 0; i < 20 && p.client->status() == td::DtlsStatus::handshaking && p.client->deadline() != 0; ++i) {
        p.now = p.client->deadline();
        p.client->timer(p.now);
        p.deliver_all(*p.client, true);
    }
    ASSERT_EQ(p.client->status(), td::DtlsStatus::failed);
    EXPECT_EQ(td::DtlsEngineAccess::flight_capacity(*p.client), 0u);
    EXPECT_EQ(td::DtlsEngineAccess::sent_capacity(*p.client), 0u);
    EXPECT_EQ(td::DtlsEngineAccess::acks_capacity(*p.client), 0u);
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The seeds of resumption and mTLS for the TLS fuzzing harnesses
// (tests/net/fuzz/tls_*_fuzz.cpp), made by our two machines against each
// other on the harnesses' settings (tests/net/fuzz/tls_fuzz_settings.h), so
// that each takes its harness's machine through a whole handshake:
//
//   seeds/tls_server: the client's messages of a resumed handshake (mode 2),
//     of one after a HelloRetryRequest (3), of one with a client
//     certificate (4), and of a session refused where a certificate is
//     required (6);
//   seeds/tls_client: the server's messages of the resumed handshake with
//     its NewSessionTicket, and of a full one with a CertificateRequest
//     (mode 2); a TLS 1.2 server's (tls12_server.h) to the clients of 1.2
//     (modes 4 and 5: a full handshake, one with a CertificateRequest, one
//     of each kind of key), its change_cipher_spec the pseudo-message 0xFF;
//     its abbreviated handshakes to the client of 1.2's resumption (modes 8
//     and 9: by ticket, renewed, by session id) and a session it declines;
//   seeds/tls_ticket: the fixed session's ticket and its content;
//   seeds/tls_messages: a ClientHello with pre_shared_key, a
//     CertificateRequest with certificate_authorities, a NewSessionTicket;
//     TLS 1.2's ServerKeyExchange, CertificateRequest, Certificate,
//     ServerHelloDone and NewSessionTicket.
//
// Disabled: it writes into the tree. Run it after a change of the
// harnesses' settings or of the messages:
//
//   tests_net --gtest_also_run_disabled_tests --gtest_filter=TlsFuzzSeeds.*
#include <tests/types.h>
#include <tests/source_root.h>

#include <tests/net/fuzz/tls_fuzz_settings.h>
#include <tests/net/tls12_server.h>

#include <fstream>
#include <string>
#include <vector>

namespace {
    namespace tls = sgcl::net::tls::detail;
    using bytes_t = std::vector<uint8_t>;

    bytes_t of(sgcl::span<const sgcl::byte> s) {
        auto p = reinterpret_cast<const uint8_t*>(s.data());
        return bytes_t(p, p + s.size());
    }

    std::vector<bytes_t> split(const bytes_t& flight) {
        std::vector<bytes_t> out;
        size_t at = 0;
        while (at + 4 <= flight.size()) {
            size_t n = size_t(flight[at + 1]) << 16 | size_t(flight[at + 2]) << 8 | flight[at + 3];
            out.emplace_back(flight.begin() + long(at), flight.begin() + long(at + 4 + n));
            at += 4 + n;
        }
        return out;
    }

    std::vector<bytes_t> sends(const tls::Step& step) {
        std::vector<bytes_t> out;
        for (auto& a : step.actions) {
            if (a.kind == tls::Action::Kind::send) {
                for (auto& m : split(of(step.bytes(a)))) {
                    out.push_back(m);
                }
            }
        }
        return out;
    }

    // The messages each side sent, in order, the two machines run to the end
    struct Transcript {
        std::vector<bytes_t> client, server;
        bool client_ok = false, server_ok = false;
    };

    Transcript run(tls::ClientHandshake& client, tls::ServerHandshake& server) {
        Transcript t;
        std::vector<bytes_t> to_server = sends(client.start()), to_client;
        for (int round = 0; round < 10 && (!to_server.empty() || !to_client.empty()); ++round) {
            for (auto& m : to_server) {
                t.client.push_back(m);
                for (auto& r : sends(server.feed(tls::bytes_of(m.data(), m.size())))) {
                    to_client.push_back(r);
                }
            }
            to_server.clear();
            for (auto& m : to_client) {
                t.server.push_back(m);
                for (auto& r : sends(client.feed(tls::bytes_of(m.data(), m.size())))) {
                    to_server.push_back(r);
                }
            }
            to_client.clear();
        }
        t.client_ok = client.established();
        t.server_ok = server.established();
        return t;
    }

    // A harness's input: the mode, then each message as its type, a 16-bit
    // length and its body
    bytes_t input(uint8_t mode, const std::vector<bytes_t>& messages) {
        bytes_t out = {mode};
        for (auto& m : messages) {
            out.push_back(m[0]);
            size_t n = m.size() - 4;
            out.push_back(uint8_t(n >> 8));
            out.push_back(uint8_t(n));
            out.insert(out.end(), m.begin() + 4, m.end());
        }
        return out;
    }

    void write(const std::string& dir, const std::string& name, const bytes_t& bytes) {
        std::ofstream f((source_root() / "tests/net/fuzz/seeds" / dir / name).string(), std::ios::binary);
        f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        ASSERT_TRUE(f.good()) << dir << "/" << name;
    }

    bytes_t first_of(const std::vector<bytes_t>& ms, tls::HandshakeType type) {
        for (auto& m : ms) {
            if (m[0] == uint8_t(type)) {
                return m;
            }
        }
        return {};
    }
}

TEST(TlsFuzzSeeds, DISABLED_Write) {
    // the server harness: the client's messages
    struct Case {
        uint8_t mode;
        const char* name;
        bool session, identity;
    };
    for (Case c : {Case{2, "resumed", true, false}, Case{3, "resumed_retry", true, false}, Case{4, "client_certificate", false, true}, Case{6, "session_refused_certificate_required", true, true}}) {
        SCOPED_TRACE(c.name);
        tls::ClientSettings cs = tls_fuzz::auth_client_settings();
        if (!c.session) {
            cs.session = nullptr;
        }
        if (!c.identity) {
            cs.identities.clear();
        }
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(cs, ce.entropy(), tls_fuzz::clock());
        tls_fuzz::ServerEntropy se;
        tls::ServerHandshake server(tls_fuzz::server_settings(c.mode), se.entropy(), tls_fuzz::clock());
        Transcript t = run(client, server);
        ASSERT_TRUE(t.client_ok && t.server_ok);
        EXPECT_EQ(server.result().resumed, c.mode == 2 || c.mode == 3);
        write("tls_server", c.name, input(c.mode, t.client));
        if (c.mode == 2) {
            // the messages harness: a ClientHello with pre_shared_key
            write("tls_messages", "auth-ClientHello-psk", first_of(t.client, tls::HandshakeType::client_hello));
            write("tls_messages", "auth-NewSessionTicket", first_of(t.server, tls::HandshakeType::new_session_ticket));
        }
        if (c.mode == 4) {
            write("tls_messages", "auth-CertificateRequest", first_of(t.server, tls::HandshakeType::certificate_request));
            write("tls_messages", "auth-client-Certificate", first_of(t.client, tls::HandshakeType::certificate));
        }
    }
    // the client harness (mode 2): the server's messages
    for (uint8_t server_mode : {uint8_t(2), uint8_t(4)}) {
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(tls_fuzz::auth_client_settings(), ce.entropy(), tls_fuzz::clock());
        tls_fuzz::ServerEntropy se;
        tls::ServerHandshake server(tls_fuzz::server_settings(server_mode), se.entropy(), tls_fuzz::clock());
        Transcript t = run(client, server);
        ASSERT_TRUE(t.client_ok && t.server_ok);
        EXPECT_EQ(client.result().resumed, server_mode == 2);
        write("tls_client", server_mode == 2 ? "resumed_with_ticket" : "certificate_request", input(2, t.server));
    }
    // the client harness, TLS 1.2 (modes 4 and 5): a 1.2 server's messages,
    // its change_cipher_spec before its Finished
    struct Case12 {
        uint8_t mode;
        const char* name;
        const char* leaf;
        uint16_t cipher, group, scheme;
        bool request;
    };
    for (Case12 c : {Case12{4, "tls12_ecdsa", "p256", 0xC02B, 0x001D, 0x0403, false}, Case12{5, "tls12_alone_rsa", "rsa", 0xC030, 0x0017, 0x0401, false},
                     Case12{4, "tls12_ed25519_chacha", "ed25519", 0xCCA9, 0x0018, 0x0807, false}, Case12{4, "tls12_certificate_request", "p256", 0xC02C, 0x001D, 0x0403, true}}) {
        SCOPED_TRACE(c.name);
        tls12_server::Server12 server;
        server.leaf = c.leaf;
        server.cipher = c.cipher;
        server.group = c.group;
        server.scheme = c.scheme;
        server.request_certificate = c.request;
        server.alpn = "h2";
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(tls_fuzz::tls12_client_settings(c.mode == 4), ce.entropy(), tls_fuzz::clock());
        std::vector<bytes_t> hello = sends(client.start());
        ASSERT_EQ(hello.size(), 1u);
        std::vector<bytes_t> from_server = server.hello(hello[0]), flight;
        for (auto& m : from_server) {
            for (auto& r : sends(client.feed(tls::bytes_of(m.data(), m.size())))) {
                flight.push_back(r);
            }
        }
        bytes_t fin = server.flight(flight);
        ASSERT_FALSE(fin.empty()) << server.error;
        (void)client.change_cipher_spec();
        (void)client.feed(tls::bytes_of(fin.data(), fin.size()));
        ASSERT_TRUE(client.established());
        from_server.push_back(bytes_t{tls_fuzz::ChangeCipherSpec, 0, 0, 0});
        from_server.push_back(fin);
        from_server.push_back(bytes_t{0, 0, 0, 0});   // a HelloRequest after: passed over
        write("tls_client", c.name, input(c.mode, from_server));
        if (c.request) {
            write("tls_messages", "tls12-ServerKeyExchange", from_server[2]);
            write("tls_messages", "tls12-CertificateRequest", from_server[3]);
            write("tls_messages", "tls12-Certificate", from_server[1]);
            write("tls_messages", "tls12-ServerHelloDone", from_server[4]);
        }
    }
    // the client harness, TLS 1.2's resumption (modes 8 and 9): the
    // abbreviated handshake by ticket, renewed, by session id, and a
    // session declined (a full handshake with a NewSessionTicket)
    struct Resume12 {
        uint8_t mode;
        const char* name;
        bool renew, decline;
    };
    for (Resume12 c : {Resume12{8, "tls12_resumed_ticket", false, false}, Resume12{8, "tls12_resumed_renewed", true, false}, Resume12{9, "tls12_resumed_session_id", false, false},
                       Resume12{8, "tls12_declined_new_ticket", false, true}}) {
        SCOPED_TRACE(c.name);
        tls12_server::Store store;
        tls12_server::Saved saved{bytes_t(48, 0x42), tls_fuzz::Session12Cipher};
        store.tickets[tls_fuzz::session12_ticket()] = saved;
        store.ids[tls_fuzz::session12_id()] = saved;
        tls12_server::Server12 server;
        server.store = &store;
        server.tickets = true;
        server.renew = c.renew;
        server.decline = c.decline;
        server.alpn = "h2";
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(tls_fuzz::tls12_resume_settings(c.mode == 8), ce.entropy(), tls_fuzz::clock());
        std::vector<bytes_t> hello = sends(client.start());
        ASSERT_EQ(hello.size(), 1u);
        std::vector<bytes_t> from_server = server.hello(hello[0]), flight;
        for (auto& m : from_server) {
            for (auto& r : sends(client.feed(tls::bytes_of(m.data(), m.size())))) {
                flight.push_back(r);
            }
        }
        ASSERT_EQ(server.resumed, !c.decline);
        bytes_t fin;
        if (server.resumed) {
            (void)client.change_cipher_spec();
            fin = server.server_finished();
            auto mine = sends(client.feed(tls::bytes_of(fin.data(), fin.size())));
            ASSERT_EQ(mine.size(), 1u);
            ASSERT_TRUE(server.client_finished(mine[0])) << server.error;
        } else {
            fin = server.flight(flight);
            ASSERT_FALSE(fin.empty()) << server.error;
            for (auto& m : server.before_ccs) {
                (void)client.feed(tls::bytes_of(m.data(), m.size()));
                from_server.push_back(m);
            }
            (void)client.change_cipher_spec();
            (void)client.feed(tls::bytes_of(fin.data(), fin.size()));
        }
        ASSERT_TRUE(client.established());
        EXPECT_EQ(client.result().resumed, !c.decline);
        from_server.push_back(bytes_t{tls_fuzz::ChangeCipherSpec, 0, 0, 0});
        from_server.push_back(fin);
        write("tls_client", c.name, input(c.mode, from_server));
        if (c.renew) {
            write("tls_messages", "tls12-NewSessionTicket", from_server[1]);
        }
    }
    // the ticket harness: the ticket (mode 0) and its content (mode 1)
    auto s = tls_fuzz::session();
    bytes_t ticket = {0};
    ticket.insert(ticket.end(), reinterpret_cast<const uint8_t*>(s->ticket.data()), reinterpret_cast<const uint8_t*>(s->ticket.data()) + s->ticket.size());
    write("tls_ticket", "session_ticket", ticket);
    std::vector<sgcl::byte> content;
    tls::Builder w(content);
    const uint8_t trust[tls::TicketTrustSize] = {};   // the fuzz server's settings: no trust set
    tls::write_ticket_content(w, s->cipher, s->received_ms, s->lifetime, s->age_add, *s->psk, sgcl::crypto::x509::chain(), trust);
    bytes_t c = {1};
    c.insert(c.end(), reinterpret_cast<const uint8_t*>(content.data()), reinterpret_cast<const uint8_t*>(content.data()) + content.size());
    write("tls_ticket", "session_content", c);
    // a content with a client's chain
    sgcl::crypto::x509::chain chain;
    auto der = tls_fuzz::unhex(tls_client_identities::client_certificate);
    chain.push_back(sgcl::crypto::x509::certificate::parse(tls::bytes_of(der.data(), der.size())).value());
    std::vector<sgcl::byte> with_chain;
    tls::Builder w2(with_chain);
    tls::write_ticket_content(w2, 0x1302, tls_fuzz::Now, 3600, 7, *s->psk, chain, trust);
    bytes_t c2 = {1};
    c2.insert(c2.end(), reinterpret_cast<const uint8_t*>(with_chain.data()), reinterpret_cast<const uint8_t*>(with_chain.data()) + with_chain.size());
    write("tls_ticket", "content_with_chain", c2);
}

// The seeds of the ECH harness (tests/net/fuzz/tls_ech_fuzz.cpp,
// seeds/tls_ech): its config list (kind 0), an outer hello with an encoded
// inner hello that names two of its extensions (1), and our client's
// messages sealed to the fixed key: accepted (2, the server's mode 0), through
// a HelloRetryRequest (the server's mode 1), and sealed to another key,
// rejected. The client's ephemeral keys are the process's, so the seeds
// differ from run to run; any of them opens under the fixed key.
TEST(TlsFuzzSeeds, DISABLED_WriteEch) {
    bytes_t list = {0};
    auto l = tls_fuzz::ech_config_list();
    list.insert(list.end(), reinterpret_cast<const uint8_t*>(l.data()), reinterpret_cast<const uint8_t*>(l.data()) + l.size());
    write("tls_ech", "config_list", list);
    // kind 1
    std::vector<sgcl::byte> outer_msg;
    {
        tls::Builder w(outer_msg);
        uint8_t random[32] = {1};
        uint8_t sid[32] = {2};
        std::vector<uint16_t> suites = {0x1301};
        tls::write_client_hello(w, tls::bytes_of(random, 32), tls::bytes_of(sid, 32), suites, [&](tls::Builder& w) noexcept {
            {
                auto e = w.extension(uint16_t(10));
                w.u16(2);
                w.u16(0x1d);
            }
            {
                auto e = w.extension(uint16_t(51));
                w.u16(4);
                w.u16(0x1d);
                w.u16(0);
            }
            {
                auto e = w.extension(uint16_t(43));
                w.u8(2);
                w.u16(0x0304);
            }
        });
    }
    std::vector<sgcl::byte> encoded;
    {
        tls::Builder w(encoded);
        w.u16(0x0303);
        for (int i = 0; i < 32; ++i) {
            w.u8(9);
        }
        w.u8(0);
        w.u16(2);
        w.u16(0x1301);
        w.u8(1);
        w.u8(0);
        auto exts = w.block16();
        {
            auto x = w.extension(uint16_t(0));
            w.u16(14);
            w.u8(0);
            w.u16(11);
            w.bytes("secret.test", 11);
        }
        {
            auto x = w.extension(tls::EchOuterExtensions);
            w.u8(4);
            w.u16(10);
            w.u16(51);
        }
        {
            auto x = w.extension(tls::EchExtension);
            w.u8(1);
        }
    }
    encoded.resize(encoded.size() + 16, sgcl::byte(0));
    bytes_t inner = {1, uint8_t((outer_msg.size() - 4) >> 8), uint8_t(outer_msg.size() - 4)};
    inner.insert(inner.end(), reinterpret_cast<const uint8_t*>(outer_msg.data()) + 4, reinterpret_cast<const uint8_t*>(outer_msg.data()) + outer_msg.size());
    inner.insert(inner.end(), reinterpret_cast<const uint8_t*>(encoded.data()), reinterpret_cast<const uint8_t*>(encoded.data()) + encoded.size());
    write("tls_ech", "outer_extensions", inner);
    // kind 2
    auto other = sgcl::crypto::hpke::private_key::generate(sgcl::crypto::hpke::kem::dhkem_x25519);
    auto other_pub = other.public_key().bytes();
    auto other_config = tls::write_ech_config(7, 0x0020, tls::bytes_of(other_pub.data(), other_pub.size()), {0x00010001}, 0, "public.test");
    std::vector<sgcl::byte> other_list = {sgcl::byte(other_config.size() >> 8), sgcl::byte(other_config.size())};
    other_list.insert(other_list.end(), other_config.begin(), other_config.end());
    struct Case {
        uint8_t server_mode;
        const char* name;
        bool rejected;
    };
    for (Case c : {Case{0, "accepted", false}, Case{1, "accepted_retry", false}, Case{0, "rejected", true}}) {
        SCOPED_TRACE(c.name);
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(tls_fuzz::ech_client_settings(c.rejected ? other_list : tls_fuzz::ech_config_list()), ce.entropy(), tls_fuzz::clock());
        tls_fuzz::ServerEntropy se;
        tls::ServerHandshake server(tls_fuzz::ech_server_settings(c.server_mode), se.entropy(), tls_fuzz::clock());
        Transcript t = run(client, server);
        EXPECT_EQ(server.result().ech_accepted, !c.rejected);
        if (!c.rejected) {
            ASSERT_TRUE(t.client_ok && t.server_ok);
        }
        write("tls_ech", c.name, input(uint8_t(2 | c.server_mode << 2), t.client));
    }
}

namespace {
    // The messages of a step's sends and its change_cipher_spec records
    // (the pseudo-message 0xFF, tls_fuzz::ChangeCipherSpec), in order
    std::vector<bytes_t> events(const tls::Step& step) {
        std::vector<bytes_t> out;
        for (auto& a : step.actions) {
            if (a.kind == tls::Action::Kind::send) {
                for (auto& m : split(of(step.bytes(a)))) {
                    out.push_back(m);
                }
            } else if (a.kind == tls::Action::Kind::change_cipher_spec) {
                out.push_back(bytes_t{tls_fuzz::ChangeCipherSpec, 0, 0, 0});
            }
        }
        return out;
    }

    const tls::Step& deliver(tls::ClientHandshake& c, const bytes_t& m) {
        return m[0] == tls_fuzz::ChangeCipherSpec ? c.change_cipher_spec() : c.feed(tls::bytes_of(m.data(), m.size()));
    }

    const tls::Step& deliver(tls::ServerHandshake& s, const bytes_t& m) {
        return m[0] == tls_fuzz::ChangeCipherSpec ? s.change_cipher_spec() : s.feed(tls::bytes_of(m.data(), m.size()));
    }
}

// The server harness's TLS 1.2 (modes 8 to 15): the client's messages and
// change_cipher_spec records of a full handshake (8), one resumed by the
// fixed 1.2 session's ticket (10), one with a client certificate (12), and
// a renegotiation after a full one (its ClientHello again); the messages
// harness: 1.2's ClientHello, ClientKeyExchange and CertificateStatus; the
// ticket harness: the fixed 1.2 session's ticket and its content
TEST(TlsFuzzSeeds, DISABLED_WriteServer12) {
    struct Case {
        uint8_t mode;
        const char* name;
        bool session, renegotiate;
    };
    for (Case c : {Case{8, "tls12_full", false, false}, Case{10, "tls12_resumed", true, false}, Case{12, "tls12_client_certificate", false, false},
                   Case{8, "tls12_renegotiation", false, true}}) {
        SCOPED_TRACE(c.name);
        tls_fuzz::ClientEntropy ce;
        tls::ClientHandshake client(tls_fuzz::tls12_server_client_settings(c.session), ce.entropy(), tls_fuzz::clock());
        tls_fuzz::ServerEntropy se;
        tls::ServerHandshake server(tls_fuzz::server_settings(c.mode), se.entropy(), tls_fuzz::clock());
        std::vector<bytes_t> sent, to_server = events(client.start()), to_client;
        std::vector<bytes_t> from_server;
        for (int round = 0; round < 10 && (!to_server.empty() || !to_client.empty()); ++round) {
            for (auto& m : to_server) {
                sent.push_back(m);
                for (auto& r : events(deliver(server, m))) {
                    to_client.push_back(r);
                }
            }
            to_server.clear();
            for (auto& m : to_client) {
                from_server.push_back(m);
                for (auto& r : events(deliver(client, m))) {
                    to_server.push_back(r);
                }
            }
            to_client.clear();
        }
        ASSERT_TRUE(client.established() && server.established());
        EXPECT_EQ(server.result().version, tls::Tls12);
        EXPECT_EQ(server.result().resumed, c.session);
        EXPECT_EQ(client.result().certificate_sent, c.mode == 12);
        if (c.renegotiate) {
            sent.push_back(sent.front());
        }
        write("tls_server", c.name, input(c.mode, sent));
        if (c.mode == 8 && !c.renegotiate) {
            write("tls_messages", "tls12-ClientHello", sent.front());
            write("tls_messages", "tls12-ClientKeyExchange", first_of(sent, tls::HandshakeType::client_key_exchange));
        }
    }
    // CertificateStatus (RFC 6066 §8) of the length of a short response
    write("tls_messages", "tls12-CertificateStatus", bytes_t{22, 0, 0, 9, 1, 0, 0, 5, 0x30, 0x03, 0x02, 0x01, 0x00});
    // the ticket harness: the 1.2 ticket as a client offers it (even mode),
    // and its content to be sealed (odd)
    auto session = tls_fuzz::server_session12();
    bytes_t ticket = {0};
    auto t = reinterpret_cast<const uint8_t*>(session->ticket.data());
    ticket.insert(ticket.end(), t, t + session->ticket.size());
    write("tls_ticket", "tls12_ticket", ticket);
    std::vector<sgcl::byte> content;
    tls::Builder w(content);
    const uint8_t trust[tls::TicketTrustSize] = {};
    const char name[] = "example.test";
    tls::write_ticket_content12(w, session->cipher, session->received_ms, session->lifetime, *session->psk, sgcl::crypto::x509::chain(), trust, session->group,
                                tls::bytes_of(name, 12));
    bytes_t sealed = {1};
    auto c = reinterpret_cast<const uint8_t*>(content.data());
    sealed.insert(sealed.end(), c, c + content.size());
    write("tls_ticket", "tls12_content", sealed);
}

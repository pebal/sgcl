//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server's TLS 1.2 (src/net/tls/detail/server_handshake.h; RFC 5246,
// RFC 7627, RFC 8422, RFC 5746, RFC 5077, RFC 7507, the restricted profile of
// NIST SP 800-52r2), at the level of handshake messages: our client of 1.2
// alone against the server's machine, and ClientHellos made by hand.
//
//   - every 1.2 suite × every curve × the leaves of each kind (Ed25519, P-256,
//     P-384, RSA 2048), the state, the exporters of both ends, the key log;
//     RSA's PKCS #1 v1.5 to a client that offers only it;
//   - the ServerHello as the RFCs spell it (the downgrade sentinel of RFC 8446
//     §4.1.3, renegotiation_info, extended_master_secret, ec_point_formats),
//     the order of the first flight;
//   - the choices: the identity by SNI across suites, an ECDSA leaf of a curve
//     the client lacks passed over for another (taken when it is the only
//     one), the server's order of suites and curves,
//     ALPN;
//   - the refusals of the profile, one each (alert and why), and the oddities
//     taken; the client's second flight refused (a point, a Finished, a
//     change_cipher_spec out of order);
//   - resumption by ticket and the cases that fall back to a full handshake;
//   - client certificates; the connection after the handshake (a
//     renegotiation refused); the memory a client's chain costs.
// Expected bytes come from the RFCs (the sentinel's eight bytes, the
// extensions' code points and bodies); the interoperability with Go and
// OpenSSL is tls_interop.cpp's.
#include <tests/types.h>

#include <src/net/tls/detail/server_handshake.h>
#include <tests/common/memory_meter.h>
#include <tests/net/fuzz/tls_fuzz_settings.h>
#include <tests/net/tls_client_identities.h>
#include <tests/net/tls_server_identities.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace tls = sgcl::net::tls::detail;

namespace {
    using bytes_t = std::vector<uint8_t>;
    using tls::Action;
    using tls::AlertDescription;

    sgcl::span<const sgcl::byte> view(const bytes_t& v) {
        return sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(v.data()), v.size());
    }

    bytes_t of(sgcl::span<const sgcl::byte> s) {
        auto p = reinterpret_cast<const uint8_t*>(s.data());
        return bytes_t(p, p + s.size());
    }

    bytes_t of(const std::vector<sgcl::byte>& v) {
        auto p = reinterpret_cast<const uint8_t*>(v.data());
        return bytes_t(p, p + v.size());
    }

    bytes_t unhex(const char* s) {
        bytes_t v;
        for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
            char b[3] = {s[i], s[i + 1], 0};
            v.push_back(uint8_t(std::strtoul(b, nullptr, 16)));
        }
        return v;
    }

    std::vector<sgcl::byte> bytes(const bytes_t& v) {
        auto p = reinterpret_cast<const sgcl::byte*>(v.data());
        return std::vector<sgcl::byte>(p, p + v.size());
    }

    // RFC 8446 §4.1.3: "44 4F 57 4E 47 52 44 01" in the last 8 bytes of the
    // random of a server of 1.3 that negotiates 1.2
    const bytes_t Sentinel = {0x44, 0x4F, 0x57, 0x4E, 0x47, 0x52, 0x44, 0x01};

    // A message, or a change_cipher_spec record, as one side sends them
    struct Event {
        bool ccs = false;
        bytes_t message;
    };

    // A TLS 1.2 session the client's step made (a new_ticket action), as plain data
    struct Ticket12 {
        bool seen = false;
        uint16_t cipher = 0, group = 0;
        bytes_t ticket, secret, session_id;
        uint32_t lifetime = 0;
        int64_t issued_ms = 0;
        bool tls12 = false;
    };

    // Everything a machine asked for, in order
    struct Log {
        std::vector<Event> sent;
        std::vector<std::string> kinds;
        std::vector<AlertDescription> alerts;
        std::vector<std::string> whats;
        Ticket12 ticket;
        bool established = false;

        void take(const tls::Step& step) {
            for (auto& a : step.actions) {
                switch (a.kind) {
                case Action::Kind::send: {
                    auto b = of(step.bytes(a));
                    for (size_t at = 0; at + 4 <= b.size();) {
                        size_t n = size_t(b[at + 1]) << 16 | size_t(b[at + 2]) << 8 | b[at + 3];
                        sent.push_back(Event{false, bytes_t(b.begin() + long(at), b.begin() + long(at + 4 + n))});
                        at += 4 + n;
                    }
                    kinds.push_back("send");
                    break;
                }
                case Action::Kind::change_cipher_spec:
                    sent.push_back(Event{true, {}});
                    kinds.push_back("ccs");
                    break;
                case Action::Kind::install_read:
                case Action::Kind::install_write:
                    kinds.push_back(std::string(a.kind == Action::Kind::install_read ? "read" : "write") + (a.tls12 ? " 12" : ""));
                    break;
                case Action::Kind::established:
                    kinds.push_back("established");
                    established = true;
                    break;
                case Action::Kind::alert:
                    alerts.push_back(a.alert);
                    whats.push_back(a.what ? a.what : "");
                    kinds.push_back("alert");
                    break;
                case Action::Kind::new_ticket:
                    ticket.seen = true;
                    ticket.tls12 = a.tls12;
                    ticket.cipher = uint16_t(a.cipher);
                    ticket.group = a.group;
                    ticket.ticket = of(step.bytes(a));
                    ticket.secret.assign(a.secret.bytes, a.secret.bytes + a.secret.size);
                    ticket.session_id.assign(a.session_id, a.session_id + a.session_id_size);
                    ticket.lifetime = a.lifetime;
                    ticket.issued_ms = a.issued_ms;
                    kinds.push_back("new ticket");
                    break;
                default:
                    kinds.push_back("other");
                    break;
                }
            }
        }

        // The types of the messages sent, a change_cipher_spec as 20 + 256
        std::vector<int> types() const {
            std::vector<int> t;
            for (auto& e : sent) {
                t.push_back(e.ccs ? 276 : e.message[0]);
            }
            return t;
        }

        const bytes_t* first(int type) const {
            for (auto& e : sent) {
                if (!e.ccs && e.message[0] == type) {
                    return &e.message;
                }
            }
            return nullptr;
        }
    };

    struct Keys {
        sgcl::crypto::ed25519::private_key ed25519;
        sgcl::crypto::p256::private_key p256, other;
        sgcl::crypto::p384::private_key p384;
        sgcl::crypto::rsa::private_key rsa;
        std::map<std::string, std::vector<std::vector<sgcl::byte>>> chains;

        static bytes_t key(const char* name) {
            for (auto& i : tls_identities::all) {
                if (std::string(i.name) == name) {
                    return unhex(i.key);
                }
            }
            throw std::logic_error("no such identity");
        }

        Keys()
        : ed25519(sgcl::crypto::ed25519::private_key::from_pkcs8_der(view(key("ed25519"))).value())
        , p256(sgcl::crypto::p256::private_key::from_pkcs8_der(view(key("p256"))).value())
        , other(sgcl::crypto::p256::private_key::from_pkcs8_der(view(key("other"))).value())
        , p384(sgcl::crypto::p384::private_key::from_pkcs8_der(view(key("p384"))).value())
        , rsa(sgcl::crypto::rsa::private_key::from_pkcs8_der(view(key("rsa"))).value()) {
            for (auto& i : tls_identities::all) {
                chains[i.name] = {bytes(unhex(i.certificate))};
            }
        }

        tls::ServerIdentity identity(const std::string& name) const {
            auto& c = chains.at(name);
            if (name == "ed25519") return tls::identity_of(c, ed25519);
            if (name == "p256") return tls::identity_of(c, p256);
            if (name == "other") return tls::identity_of(c, other);
            if (name == "p384") return tls::identity_of(c, p384);
            return tls::identity_of(c, rsa);
        }
    };

    const Keys& keys() {
        static const Keys k;
        return k;
    }

    // A client of TLS 1.2 alone (no supported_versions): every 1.2 suite and curve
    tls::ClientSettings client12() {
        tls::ClientSettings c;
        c.server_name = "example.test";
        c.insecure_skip_verify = true;   // self-signed leaves: the ServerKeyExchange is still checked under the leaf's key
        c.tls13 = false;
        c.tls12 = true;
        c.ciphers = {0xC02B, 0xC02F, 0xCCA9, 0xCCA8, 0xC02C, 0xC030};
        c.groups = {0x001D, 0x0017, 0x0018, 0x0019};
        return c;
    }

    // A server that takes 1.2: tls::config's default lists
    tls::ServerSettings server12(std::initializer_list<const char*> names = {"ed25519"}) {
        tls::ServerSettings s;
        for (const char* n : names) {
            s.identities.push_back(keys().identity(n));
        }
        s.ciphers = {0x1301, 0x1303, 0x1302, 0xC02B, 0xC02F, 0xCCA9, 0xCCA8, 0xC02C, 0xC030};
        s.groups = {0x11EC, 0x001D, 0x0017, 0x0018};
        s.tls12 = true;
        return s;
    }

    // Our client and our server, the messages and the change_cipher_spec
    // records of each step delivered to the other in their order, until
    // neither has any; `tamper` sees the client's events before the server does
    struct Pair {
        tls::ClientHandshake client;
        tls::ServerHandshake server;
        Log client_log, server_log;
        std::function<void(std::vector<Event>&)> tamper;

        Pair(const tls::ClientSettings& c, const tls::ServerSettings& s, const tls::Clock& server_clock = tls::Clock(), const tls::Clock& client_clock = tls::Clock())
        : client(c, tls::Entropy(), client_clock), server(s, tls::Entropy(), server_clock) {
        }

        static void deliver(const tls::Step& step, Log& log, std::vector<Event>& to) {
            size_t before = log.sent.size();
            log.take(step);
            to.insert(to.end(), log.sent.begin() + long(before), log.sent.end());
        }

        void run() {
            std::vector<Event> to_server, to_client;
            deliver(client.start(), client_log, to_server);
            for (int round = 0; round < 10 && (!to_server.empty() || !to_client.empty()); ++round) {
                auto s = std::move(to_server);
                to_server.clear();
                if (tamper) {
                    tamper(s);
                }
                for (auto& e : s) {
                    deliver(e.ccs ? server.change_cipher_spec() : server.feed(view(e.message)), server_log, to_client);
                }
                auto c = std::move(to_client);
                to_client.clear();
                for (auto& e : c) {
                    deliver(e.ccs ? client.change_cipher_spec() : client.feed(view(e.message)), client_log, to_server);
                }
            }
        }

        // The first round trip and the client's answer: the events of its
        // second flight, not yet given to the server
        std::vector<Event> second_flight() {
            std::vector<Event> to_server, to_client, flight;
            deliver(client.start(), client_log, to_server);
            for (auto& e : to_server) {
                deliver(server.feed(view(e.message)), server_log, to_client);
            }
            for (auto& e : to_client) {
                deliver(e.ccs ? client.change_cipher_spec() : client.feed(view(e.message)), client_log, flight);
            }
            return flight;
        }
    };

    AlertDescription last_alert(const Log& log) {
        return log.alerts.empty() ? AlertDescription::close_notify : log.alerts.back();
    }

    std::string alerts_of(const Log& log) {
        std::string s;
        for (size_t i = 0; i < log.alerts.size(); ++i) {
            s += std::to_string(int(log.alerts[i])) + " " + log.whats[i] + "; ";
        }
        return s;
    }

    // --- ClientHellos made by hand ------------------------------------------------

    template<class F>
    bytes_t hello(F&& ext, std::vector<uint16_t> suites = {0xC02B}, uint16_t legacy = 0x0303, bytes_t compression = {0}, bytes_t session_id = {},
                  bool extensions = true) {
        std::vector<sgcl::byte> out;
        tls::Builder w(out);
        {
            auto m = w.message(tls::HandshakeType::client_hello);
            w.u16(legacy);
            for (int i = 0; i < 32; ++i) {
                w.u8(uint8_t(0x10 + i));
            }
            {
                auto s = w.block8(32);
                w.bytes(session_id.data(), session_id.size());
            }
            tls::write_u16_list(w, 2, suites);
            {
                auto c = w.block8();
                w.bytes(compression.data(), compression.size());
            }
            if (extensions) {
                tls::write_extensions(w, std::forward<F>(ext));
            }
        }
        return of(out);
    }

    void groups(tls::Builder& w, std::vector<uint16_t> g = {0x001D}) {
        auto e = w.extension(tls::ExtensionType::supported_groups);
        tls::write_groups(w, g);
    }

    void schemes(tls::Builder& w, std::vector<uint16_t> s = {0x0807}) {
        auto e = w.extension(tls::ExtensionType::signature_algorithms);
        tls::write_signature_schemes(w, s);
    }

    void ems(tls::Builder& w) {
        auto e = w.extension(tls::ExtensionType::extended_master_secret);
    }

    void points(tls::Builder& w, bytes_t f = {0}) {
        auto e = w.extension(tls::ExtensionType::ec_point_formats);
        auto l = w.block8();
        w.bytes(f.data(), f.size());
    }

    void reneg(tls::Builder& w, bytes_t v = {}) {
        auto e = w.extension(tls::RenegotiationInfo);
        auto l = w.block8();
        w.bytes(v.data(), v.size());
    }

    void versions(tls::Builder& w, std::vector<uint16_t> v) {
        auto e = w.extension(tls::ExtensionType::supported_versions);
        tls::write_versions_offered(w, v);
    }

    void ticket_extension(tls::Builder& w, const bytes_t& t) {
        auto e = w.extension(tls::SessionTicket);
        w.bytes(t.data(), t.size());
    }

    // The extensions of a client of 1.2 the profile takes
    void base(tls::Builder& w) {
        reneg(w);
        groups(w);
        schemes(w);
        ems(w);
        points(w);
    }

    void sni(tls::Builder& w, const char* name = "example.test") {
        auto e = w.extension(tls::ExtensionType::server_name);
        tls::write_server_name(w, tls::bytes_of(name, std::strlen(name)));
    }

    // The server's answer to a hand-made hello
    Log answer(const tls::ServerSettings& s, const bytes_t& ch, const tls::Clock& clock = tls::Clock()) {
        tls::ServerHandshake server(s, tls::Entropy(), clock);
        Log log;
        log.take(server.feed(view(ch)));
        return log;
    }

    // A 1.2 session of the client's from what its step made
    sgcl::tracked_ptr<tls::Session> session_of(const Ticket12& t, const sgcl::crypto::x509::chain& peer) {
        auto s = sgcl::make_tracked<tls::Session>();
        s->version = t.tls12 ? tls::Tls12 : tls::Tls13;
        s->cipher = t.cipher;
        auto p = reinterpret_cast<const sgcl::byte*>(t.ticket.data());
        s->ticket.assign(p, p + t.ticket.size());
        s->psk = std::make_unique<tls::Secret>();
        std::memcpy(s->psk->bytes, t.secret.data(), t.secret.size());
        s->psk->size = uint8_t(t.secret.size());
        s->received_ms = t.issued_ms;
        s->lifetime = t.lifetime;
        std::memcpy(s->session_id, t.session_id.data(), t.session_id.size());
        s->session_id_size = uint8_t(t.session_id.size());
        s->group = t.group;
        s->peer_certificates = peer;
        s->verified = true;
        return s;
    }

    // A clock the test moves (Unix milliseconds)
    sgcl::time::datetime moving_now(void* context) noexcept {
        return sgcl::time::datetime::from_unix_milli(*static_cast<int64_t*>(context), sgcl::time::zone::utc());
    }

    const uint8_t TicketName[8] = {'t', 'l', 's', '1', '2', 'k', 'e', 'y'};
    const uint8_t TicketKey[32] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8};

    tls::ServerIdentity client_identity() {
        return tls::identity_of({bytes(unhex(tls_client_identities::client_certificate))}, tls_fuzz::client_key());
    }
}

// --- every suite, curve and leaf ------------------------------------------------------

TEST(Tls12Server, EverySuiteCurveAndLeaf) {
    struct Leaf {
        const char* name;
        bool rsa;
    };
    size_t n = 0;
    for (Leaf leaf : {Leaf{"ed25519", false}, Leaf{"p256", false}, Leaf{"p384", false}, Leaf{"rsa", true}}) {
        for (uint16_t suite : {uint16_t(0xC02B), uint16_t(0xC02C), uint16_t(0xCCA9), uint16_t(0xC02F), uint16_t(0xC030), uint16_t(0xCCA8)}) {
            if (tls::rsa_suite(tls::Cipher(suite)) != leaf.rsa) {
                continue;
            }
            for (uint16_t curve : {uint16_t(0x001D), uint16_t(0x0017), uint16_t(0x0018), uint16_t(0x0019)}) {
                SCOPED_TRACE(std::string(leaf.name) + " " + std::to_string(suite) + " " + std::to_string(curve));
                auto s = server12({leaf.name});
                s.ciphers = {0x1301, suite};
                s.groups = {curve};
                std::string server_line, client_line;
                s.key_log = [&server_line](sgcl::span<const sgcl::byte> line) { server_line.assign(reinterpret_cast<const char*>(line.data()), line.size()); };
                auto c = client12();
                c.key_log = [&client_line](sgcl::span<const sgcl::byte> line) { client_line.assign(reinterpret_cast<const char*>(line.data()), line.size()); };
                Pair p(c, s);
                p.run();
                ASSERT_TRUE(p.server.established()) << alerts_of(p.server_log) << alerts_of(p.client_log);
                ASSERT_TRUE(p.client.established());
                const auto& r = p.server.result();
                EXPECT_EQ(r.version, tls::Tls12);
                EXPECT_EQ(uint16_t(r.cipher), suite);
                EXPECT_EQ(uint16_t(r.group), curve);
                EXPECT_FALSE(r.resumed);
                EXPECT_EQ(p.client.result().version, tls::Tls12);
                EXPECT_EQ(p.client.result().cipher, r.cipher);
                EXPECT_EQ(p.client.result().group, r.group);
                // RFC 5705 at both ends, without a context and with one
                for (bool context : {false, true}) {
                    const uint8_t ctx[3] = {1, 2, 3};
                    uint8_t a[40] = {}, b[40] = {};
                    auto cv = context ? tls::bytes_of(ctx, 3) : sgcl::span<const sgcl::byte>();
                    EXPECT_EQ(p.server.export_keying_material("EXPERIMENTAL sgcl", cv, tls::room_of(a, 40)), tls::ExportAnswer::done);
                    EXPECT_EQ(p.client.export_keying_material("EXPERIMENTAL sgcl", cv, tls::room_of(b, 40)), tls::ExportAnswer::done);
                    EXPECT_EQ(bytes_t(a, a + 40), bytes_t(b, b + 40));
                }
                // NSS's key log of 1.2: one CLIENT_RANDOM line, the same at both ends
                EXPECT_EQ(server_line.rfind("CLIENT_RANDOM ", 0), 0u) << server_line;
                EXPECT_EQ(server_line, client_line);
                // the full handshake's order of actions (RFC 5246 §7.3)
                std::vector<std::string> expected = {"send", "read 12", "ccs", "write 12", "send", "established"};
                EXPECT_EQ(p.server_log.kinds, expected);
                ++n;
            }
        }
    }
    EXPECT_EQ(n, 48u);
}

// An RSA leaf to a client that offers PKCS #1 v1.5 alone (1.2 allows it,
// RFC 5246 §7.4.1.4.1); SHA-1's never (RFC 9155)
TEST(Tls12Server, RsaPkcs1ToAClientOfItAlone) {
    for (uint16_t scheme : {uint16_t(0x0401), uint16_t(0x0501), uint16_t(0x0601)}) {
        auto c = client12();
        c.schemes = {scheme};
        Pair p(c, server12({"rsa"}));
        p.run();
        ASSERT_TRUE(p.client.established()) << alerts_of(p.server_log);
        EXPECT_EQ(p.server.result().scheme, scheme);
        EXPECT_EQ(uint16_t(p.server.result().cipher), 0xC02F);
    }
    // PSS first when the client offers both
    auto c = client12();
    c.schemes = {0x0401, 0x0804};
    Pair p(c, server12({"rsa"}));
    p.run();
    ASSERT_TRUE(p.client.established());
    EXPECT_EQ(p.server.result().scheme, 0x0804);
    // SHA-1 alone: no scheme of the key
    auto log = answer(server12({"rsa"}), hello([](tls::Builder& w) { reneg(w); groups(w); schemes(w, {0x0201, 0x0203}); ems(w); }, {0xC02F}));
    EXPECT_EQ(last_alert(log), AlertDescription::handshake_failure);
}

// --- the ServerHello and the first flight ------------------------------------------

// RFC 5246 §7.4.1.3, RFC 8446 §4.1.3, RFC 5746 §3.6, RFC 7627 §5.1, RFC 8422
// §5.2: version 0x0303, the sentinel, an empty session id (tickets alone), the
// suite, the null compression, then renegotiation_info empty, the extended
// master secret, ec_point_formats {uncompressed}, in that order; the flight
// ServerHello, Certificate, ServerKeyExchange, ServerHelloDone, its
// ServerKeyExchange a named curve, the server's point and its signature
// under the leaf over the randoms and the parameters
TEST(Tls12Server, TheServerHelloAsTheRfcsSpellIt) {
    const auto ch = hello(base);
    auto log = answer(server12(), ch);
    ASSERT_TRUE(log.alerts.empty()) << alerts_of(log);
    EXPECT_EQ(log.types(), (std::vector<int>{2, 11, 12, 14}));
    const bytes_t& sh = *log.first(2);
    auto h = tls::read_handshake(view(sh));
    auto m = tls::read_server_hello(h->body);
    ASSERT_TRUE(m);
    EXPECT_EQ(m->legacy_version, 0x0303);
    const bytes_t random = of(m->random);
    EXPECT_EQ(bytes_t(random.begin() + 24, random.end()), Sentinel);
    EXPECT_TRUE(m->session_id.empty());
    EXPECT_EQ(m->cipher_suite, 0xC02B);
    EXPECT_FALSE(m->extensions.find(tls::ExtensionType::supported_versions));
    EXPECT_EQ(of(m->extensions.raw), unhex("ff01000100" "00170000" "000b00020100"));
    // the ServerKeyExchange: 03 001d 20 <point>, scheme 0807, a signature of 64
    const bytes_t& ske = *log.first(12);
    ASSERT_EQ(ske.size(), size_t(4 + 1 + 2 + 1 + 32 + 2 + 2 + 64));
    EXPECT_EQ(bytes_t(ske.begin() + 4, ske.begin() + 8), unhex("03001d20"));
    EXPECT_EQ(bytes_t(ske.begin() + 40, ske.begin() + 44), unhex("08070040"));
    bytes_t content = bytes_t(ch.begin() + 6, ch.begin() + 38);           // client_random
    auto server_random = of(m->random);
    content.insert(content.end(), server_random.begin(), server_random.end());
    content.insert(content.end(), ske.begin() + 4, ske.begin() + 40);     // the parameters
    auto leaf = sgcl::crypto::x509::certificate::parse(view(unhex(tls_identities::all[0].certificate))).value();
    EXPECT_TRUE(tls::verify12(0x0807, leaf.public_key(), view(content), view(bytes_t(ske.begin() + 44, ske.end()))));
    // ServerHelloDone is empty
    EXPECT_EQ(*log.first(14), unhex("0e000000"));
}

// The SCSV of RFC 5746 alone is answered with renegotiation_info; a client
// with neither gets none (an extension it did not offer); ec_point_formats
// only when sent; the server_name extension empty when SNI was used
TEST(Tls12Server, TheExtensionsAnswered) {
    auto extensions_of = [](const Log& log) {
        auto m = tls::read_server_hello(tls::read_handshake(view(*log.first(2)))->body);
        return of(m->extensions.raw);
    };
    auto scsv = answer(server12(), hello([](tls::Builder& w) { groups(w); schemes(w); ems(w); }, {0xC02B, 0x00FF}));
    ASSERT_TRUE(scsv.alerts.empty()) << alerts_of(scsv);
    EXPECT_EQ(extensions_of(scsv), unhex("ff01000100" "00170000"));
    auto neither = answer(server12(), hello([](tls::Builder& w) { groups(w); schemes(w); ems(w); }));
    ASSERT_TRUE(neither.alerts.empty());
    EXPECT_EQ(extensions_of(neither), unhex("00170000"));
    auto named = answer(server12(), hello([](tls::Builder& w) {
        sni(w);
        groups(w);
        schemes(w);
        ems(w);
    }));
    ASSERT_TRUE(named.alerts.empty());
    EXPECT_EQ(extensions_of(named), unhex("00170000" "00000000"));
}

// OCSP stapling in 1.2 (RFC 6066 §8): status_request answered empty in the
// ServerHello and the CertificateStatus message after the Certificate,
// status_type ocsp (1) and the response; none for a client that did not ask
TEST(Tls12Server, TheStapleInCertificateStatus) {
    tls::StapleHolder holder;
    const bytes_t response = unhex("3003020100");   // the bytes the identity holds (the server staples them as they are)
    holder.set(bytes(response), 0, 0);
    auto s = server12();
    s.identities[0].staple = &holder;
    auto c = client12();
    c.status_request = true;
    Pair p(c, s);
    p.run();
    ASSERT_TRUE(p.client.established()) << alerts_of(p.server_log);
    EXPECT_TRUE(p.server.result().staple_sent);
    EXPECT_EQ(p.server_log.types(), (std::vector<int>{2, 11, 22, 12, 14, 276, 20}));
    EXPECT_EQ(*p.server_log.first(22), unhex("16000009" "01" "000005" "3003020100"));
    EXPECT_EQ(of(p.client.result().ocsp_staple), response);
    auto sh = tls::read_server_hello(tls::read_handshake(view(*p.server_log.first(2)))->body);
    auto st = sh->extensions.find(tls::ExtensionType::status_request);
    ASSERT_TRUE(st);
    EXPECT_TRUE(st->empty());
    Pair unasked(client12(), s);
    unasked.run();
    ASSERT_TRUE(unasked.client.established());
    EXPECT_FALSE(unasked.server.result().staple_sent);
    EXPECT_EQ(unasked.server_log.types(), (std::vector<int>{2, 11, 12, 14, 276, 20}));
}

// --- the choices ---------------------------------------------------------------------

TEST(Tls12Server, TheChoices) {
    // the identity by SNI across suites: the server prefers ECDHE_RSA, but
    // only the P-256 leaf is for other.test
    {
        auto s = server12({"rsa", "other"});
        s.ciphers = {0x1301, 0xC02F, 0xC02B};
        auto c = client12();
        c.server_name = "other.test";
        Pair p(c, s);
        p.run();
        ASSERT_TRUE(p.client.established()) << alerts_of(p.server_log);
        EXPECT_EQ(uint16_t(p.server.result().cipher), 0xC02B);
        EXPECT_EQ(p.server.result().identity, 1u);
        EXPECT_EQ(p.server.result().server_name, "other.test");
        c.server_name = "example.test";
        Pair q(c, s);
        q.run();
        ASSERT_TRUE(q.client.established());
        EXPECT_EQ(uint16_t(q.server.result().cipher), 0xC02F);
        EXPECT_EQ(q.server.result().identity, 0u);
        c.server_name = "unknown.test";   // no leaf for it: the first suite with any
        Pair r(c, s);
        r.run();
        ASSERT_TRUE(r.client.established());
        EXPECT_EQ(uint16_t(r.server.result().cipher), 0xC02F);
    }
    // an ECDSA leaf of a curve the client does not list is passed over (RFC 8422 §5.1)
    {
        auto s = server12({"p384", "rsa"});
        s.ciphers = {0x1301, 0xC02B, 0xC02F};
        auto c = client12();
        c.groups = {0x001D, 0x0017};
        Pair p(c, s);
        p.run();
        ASSERT_TRUE(p.client.established());
        EXPECT_EQ(uint16_t(p.server.result().cipher), 0xC02F);
        EXPECT_EQ(p.server.result().identity, 1u);
        c.groups = {0x001D, 0x0018};
        Pair q(c, s);
        q.run();
        ASSERT_TRUE(q.client.established());
        EXPECT_EQ(uint16_t(q.server.result().cipher), 0xC02B);
        EXPECT_EQ(q.server.result().identity, 0u);
        // the SNI's identity before another name's, the curve rule or not
        // (review F1): a.test is the P-384 leaf's name here, the other a
        // P-256 leaf of other.test; the client lists no P-384
        auto named = server12({"p384", "other"});
        named.ciphers = {0x1301, 0xC02B};
        auto sn = client12();
        sn.server_name = "example.test";
        sn.groups = {0x001D, 0x0017};
        Pair n(sn, named);
        n.run();
        ASSERT_TRUE(n.client.established()) << alerts_of(n.server_log);
        EXPECT_EQ(n.server.result().identity, 0u);   // example.test's P-384 leaf, not other.test's
        EXPECT_EQ(n.server.result().scheme, 0x0503);
        // the ECDSA leaf alone: taken all the same (as Go's server), its curve not the client's
        auto alone = server12({"p384"});
        alone.ciphers = {0x1301, 0xC02B};
        c.groups = {0x001D};
        Pair r(c, alone);
        r.run();
        ASSERT_TRUE(r.client.established()) << alerts_of(r.server_log);
        EXPECT_EQ(uint16_t(r.server.result().group), 0x001D);
    }
    // the server's order of suites and of curves, not the client's
    {
        auto s = server12({"rsa"});
        s.ciphers = {0x1301, 0xC030, 0xC02F};
        s.groups = {0x0018, 0x001D};
        auto c = client12();
        c.ciphers = {0xC02F, 0xC030};
        c.groups = {0x001D, 0x0018};
        Pair p(c, s);
        p.run();
        ASSERT_TRUE(p.client.established());
        EXPECT_EQ(uint16_t(p.server.result().cipher), 0xC030);
        EXPECT_EQ(uint16_t(p.server.result().group), 0x0018);
    }
}

TEST(Tls12Server, Alpn) {
    auto s = server12();
    s.alpn = {sgcl::string("http/1.1"), sgcl::string("h2")};
    auto c = client12();
    c.alpn = {sgcl::string("h2"), sgcl::string("http/1.1")};
    {
        Pair p(c, s);
        p.run();
        ASSERT_TRUE(p.client.established());
        EXPECT_EQ(p.server.result().alpn, "http/1.1");
        EXPECT_EQ(p.client.result().alpn, "http/1.1");
    }
    c.alpn = {sgcl::string("spdy/3")};
    {
        Pair p(c, s);
        p.run();
        EXPECT_FALSE(p.client.established());
        EXPECT_EQ(last_alert(p.server_log), AlertDescription::no_application_protocol);
    }
    c.alpn = {};
    {
        Pair p(c, s);
        p.run();
        ASSERT_TRUE(p.client.established());
        EXPECT_EQ(p.server.result().alpn, "");
    }
}

// --- the refusals of the profile ------------------------------------------------------

TEST(Tls12Server, TheRefusals) {
    auto s = server12();
    struct Case {
        bytes_t ch;
        AlertDescription want;
        const char* why;
    };
    std::vector<Case> cases = {
        {hello([](tls::Builder& w) { reneg(w); groups(w); schemes(w); points(w); }), AlertDescription::handshake_failure, "no extended_master_secret"},
        {hello(base, {0x002F}), AlertDescription::handshake_failure, "RSA key transport with CBC"},
        {hello(base, {0x009C}), AlertDescription::handshake_failure, "RSA key transport with GCM"},
        {hello(base, {0xC013}), AlertDescription::handshake_failure, "ECDHE with CBC"},
        {hello(base, {0x009E}), AlertDescription::handshake_failure, "finite-field DHE"},
        {hello([](tls::Builder& w) { reneg(w); schemes(w); ems(w); points(w); }), AlertDescription::handshake_failure, "no supported_groups"},
        {hello([](tls::Builder& w) { reneg(w); groups(w, {0x001E}); schemes(w); ems(w); }), AlertDescription::handshake_failure, "X448 alone"},
        {hello([](tls::Builder& w) { reneg(w); groups(w, {0x11EC}); schemes(w); ems(w); }), AlertDescription::handshake_failure, "the hybrid alone (1.3's)"},
        {hello([](tls::Builder& w) { reneg(w); groups(w); schemes(w); ems(w); points(w, {1, 2}); }), AlertDescription::illegal_parameter, "points without uncompressed"},
        {hello(base, {0xC02B}, 0x0303, {1}), AlertDescription::illegal_parameter, "compression without null"},
        {hello([](tls::Builder& w) { reneg(w, {1, 2, 3}); groups(w); schemes(w); ems(w); }), AlertDescription::handshake_failure, "renegotiation_info not empty"},
        {hello([](tls::Builder& w) { reneg(w); groups(w); ems(w); }), AlertDescription::handshake_failure, "no signature_algorithms"},
        {hello([](tls::Builder& w) { reneg(w); groups(w); schemes(w, {0x0201, 0x0203}); ems(w); }), AlertDescription::handshake_failure, "SHA-1 schemes alone"},
        {hello(base, {0xC02B}, 0x0302), AlertDescription::protocol_version, "legacy_version 1.1 without supported_versions"},
        {hello([](tls::Builder& w) { base(w); versions(w, {0x0302}); }), AlertDescription::protocol_version, "supported_versions {1.1}"},
        {hello(base, {0xC02B, 0x5600}), AlertDescription::inappropriate_fallback, "TLS_FALLBACK_SCSV"},
        {hello(base, {0xC02B}, 0x0303, {0}, {}, false), AlertDescription::handshake_failure, "no extensions at all (no extended master secret)"},
        {hello(base, {}), AlertDescription::decode_error, "no cipher suites"},
        {hello([](tls::Builder& w) { reneg(w); groups(w); schemes(w); auto e = w.extension(tls::ExtensionType::extended_master_secret); w.u8(0); }),
         AlertDescription::decode_error, "extended_master_secret with a body"},
        {hello([](tls::Builder& w) { reneg(w); { auto e = w.extension(tls::ExtensionType::supported_groups); } schemes(w); ems(w); }), AlertDescription::decode_error,
         "an empty supported_groups"},
        {hello([](tls::Builder& w) { reneg(w); groups(w); { auto e = w.extension(tls::ExtensionType::signature_algorithms); } ems(w); }), AlertDescription::decode_error,
         "an empty signature_algorithms"},
        {hello([](tls::Builder& w) { { auto e = w.extension(tls::RenegotiationInfo); } groups(w); schemes(w); ems(w); }), AlertDescription::decode_error,
         "an empty renegotiation_info body"},
    };
    for (auto& c : cases) {
        auto log = answer(s, c.ch);
        ASSERT_EQ(log.alerts.size(), 1u) << c.why;
        EXPECT_EQ(log.alerts[0], c.want) << c.why << ": " << log.whats[0];
        EXPECT_TRUE(log.sent.empty()) << c.why;
    }
    // a server that does not take 1.2 (min_version 1.3): protocol_version for the hello that serves above
    auto thirteen = server12();
    thirteen.tls12 = false;
    EXPECT_EQ(last_alert(answer(thirteen, hello(base))), AlertDescription::protocol_version);
}

// RFC 8446 Appendix D.5: a ClientHello.legacy_version of 0x0300 "MUST abort
// the handshake with a "protocol_version" alert", and none is sent below it:
// also where supported_versions offers 1.2 alone, which the server would
// otherwise negotiate (section 4.2.1: the extension decides, legacy_version
// is not read for the version)
TEST(Tls12Server, LegacyVersionOfSsl3OrBelow) {
    auto s = server12();
    for (uint16_t v : {0x0300, 0x0200, 0x0002, 0x0000}) {
        auto offered = answer(s, hello([](tls::Builder& w) { base(w); versions(w, {0x0303}); }, {0xC02B}, v));
        ASSERT_EQ(offered.alerts.size(), 1u) << std::hex << v;
        EXPECT_EQ(offered.alerts[0], AlertDescription::protocol_version) << std::hex << v;
        EXPECT_TRUE(offered.sent.empty()) << std::hex << v;
        auto bare = answer(s, hello(base, {0xC02B}, v));
        ASSERT_EQ(bare.alerts.size(), 1u) << std::hex << v;
        EXPECT_EQ(bare.alerts[0], AlertDescription::protocol_version) << std::hex << v;
    }
    // 0x0301 with supported_versions {1.2}: the extension decides, 1.2 answered
    auto tls10 = answer(s, hello([](tls::Builder& w) { base(w); versions(w, {0x0303}); }, {0xC02B}, 0x0301));
    EXPECT_TRUE(tls10.alerts.empty()) << alerts_of(tls10);
    EXPECT_FALSE(tls10.sent.empty());
}

TEST(Tls12Server, TheOdditiesTaken) {
    auto s = server12();
    auto served = [&](const bytes_t& ch) {
        auto log = answer(s, ch);
        return log.alerts.empty() && log.types() == std::vector<int>{2, 11, 12, 14};
    };
    EXPECT_TRUE(served(hello([](tls::Builder& w) { base(w); versions(w, {0x0303}); })));            // supported_versions {1.2}
    EXPECT_TRUE(served(hello([](tls::Builder& w) { base(w); versions(w, {0x0303, 0x0302}); })));
    EXPECT_TRUE(served(hello(base, {0xC02B}, 0x0304)));                                               // legacy 1.3 without supported_versions: 1.2
    EXPECT_TRUE(served(hello(base, {0xC02B}, 0x0303, {1, 0})));                                       // null among the methods
    EXPECT_TRUE(served(hello(base, {0x00FF, 0xC02B})));                                               // the SCSV beside the extension
    // a hello of 2^16 - 2 bytes of suites, the one the server takes last
    std::vector<uint16_t> many(32766, 0x0A0A);
    many.push_back(0xC02B);
    EXPECT_TRUE(served(hello(base, many)));
    // a server of 1.2 alone (no 1.3 suite in its list): no sentinel, and a fallback is no downgrade
    auto only12 = server12();
    only12.ciphers = {0xC02B};
    auto log = answer(only12, hello(base, {0xC02B, 0x5600}));
    ASSERT_TRUE(log.alerts.empty()) << alerts_of(log);
    auto m = tls::read_server_hello(tls::read_handshake(view(*log.first(2)))->body);
    const bytes_t random = of(m->random);
    EXPECT_NE(bytes_t(random.begin() + 24, random.end()), Sentinel);
    // a client of both versions is answered in 1.3 (supported_versions)
    tls::ClientSettings both = client12();
    both.tls13 = true;
    both.ciphers = {0x1301, 0xC02B};
    both.key_shares = {0x001D};
    Pair p(both, s);
    p.run();
    ASSERT_TRUE(p.client.established());
    EXPECT_EQ(p.server.result().version, tls::Tls13);
}

// An ECH ClientHelloInner that opens and offers 1.2 alone: illegal_parameter
// (RFC 9849 §7.1); the outer hello offers 1.3, so the server took ECH
TEST(Tls12Server, AnEchInnerHelloOf12) {
    auto s = server12();
    tls::EchServerKey k;
    k.config = tls_fuzz::ech_config();
    k.id = 7;
    k.kem = 0x0020;
    k.suites = {0x00010001};
    k.key = &tls_fuzz::ech_private_key();
    s.ech_keys.push_back(std::move(k));
    // the inner hello encoded (no session id), its extensions: the inner mark and 1.2's
    std::vector<sgcl::byte> encoded;
    {
        tls::Builder w(encoded);
        w.u16(0x0303);
        for (int i = 0; i < 32; ++i) {
            w.u8(9);
        }
        w.u8(0);
        tls::write_u16_list(w, 2, std::vector<uint16_t>{0xC02B});
        w.u8(1);
        w.u8(0);
        tls::write_extensions(w, [](tls::Builder& w) {
            base(w);
            auto e = w.extension(tls::EchExtension);
            w.u8(1);
        });
    }
    auto pk = tls_fuzz::ech_private_key().public_key();
    const auto info = tls::ech_info(tls_fuzz::ech_config());
    auto sender = sgcl::crypto::hpke::sender::setup(pk, sgcl::crypto::hpke::suite{sgcl::crypto::hpke::kdf(1), sgcl::crypto::hpke::aead(1)}, tls::bytes_of(info.data(), info.size()));
    ASSERT_TRUE(sender);
    const bytes_t enc = of(sender->enc());
    const size_t payload = encoded.size() + 16;
    bytes_t outer = hello([&](tls::Builder& w) {
        base(w);
        versions(w, {0x0304, 0x0303});
        auto e = w.extension(tls::EchExtension);
        w.u8(0);
        w.u16(1);
        w.u16(1);
        w.u8(7);
        {
            auto b = w.block16();
            w.bytes(enc.data(), enc.size());
        }
        auto p = w.block16();
        for (size_t i = 0; i < payload; ++i) {
            w.u8(0);
        }
    });
    auto sealed = sender->seal(tls::bytes_of(encoded.data(), encoded.size()), view(bytes_t(outer.begin() + 4, outer.end())));
    ASSERT_EQ(sealed.size(), payload);
    std::memcpy(outer.data() + outer.size() - payload, sealed.data(), payload);
    tls::ServerHandshake server(s);
    Log log;
    log.take(server.feed(view(outer)));
    ASSERT_EQ(log.alerts.size(), 1u);
    EXPECT_EQ(log.alerts[0], AlertDescription::illegal_parameter) << log.whats[0];
    EXPECT_TRUE(server.result().ech_accepted);
}

// --- the client's second flight ----------------------------------------------------

TEST(Tls12Server, TheClientsSecondFlightRefused) {
    auto cke = [](const bytes_t& point) {
        std::vector<sgcl::byte> out;
        tls::Builder w(out);
        tls::write_client_key_exchange12(w, view(point));
        return of(out);
    };
    auto feed = [](tls::ServerHandshake& s, const bytes_t& m) {
        Log log;
        log.take(s.feed(view(m)));
        return log;
    };
    // a point of the wrong size, form, or not on the curve; X25519's of small order
    struct Point {
        uint16_t curve;
        bytes_t point;
        const char* why;
    };
    bytes_t compressed(33, 0x11);
    compressed[0] = 0x02;
    bytes_t off(65, 0x01);
    off[0] = 0x04;
    for (auto& pt : {Point{0x001D, bytes_t(31, 9), "X25519 of 31 bytes"}, Point{0x001D, bytes_t(32, 0), "X25519 of small order"},
                     Point{0x0017, compressed, "P-256 compressed"}, Point{0x0017, off, "P-256 off the curve"}, Point{0x0018, bytes_t(65, 4), "P-384 of P-256's size"}}) {
        auto s = server12();
        s.groups = {pt.curve};
        Pair p(client12(), s);
        auto flight = p.second_flight();
        ASSERT_FALSE(flight.empty()) << pt.why;
        auto log = feed(p.server, cke(pt.point));
        EXPECT_EQ(last_alert(log), AlertDescription::illegal_parameter) << pt.why;
    }
    // a Finished that does not verify: decrypt_error
    {
        Pair p(client12(), server12());
        auto flight = p.second_flight();
        ASSERT_EQ(flight.size(), 3u);   // ClientKeyExchange, change_cipher_spec, Finished
        Log log;
        log.take(p.server.feed(view(flight[0].message)));
        log.take(p.server.change_cipher_spec());
        bytes_t finished = flight[2].message;
        finished.back() ^= 1;
        log.take(p.server.feed(view(finished)));
        EXPECT_EQ(last_alert(log), AlertDescription::decrypt_error);
        EXPECT_TRUE(p.server.failed());
        Log after;
        after.take(p.server.feed(view(flight[2].message)));
        EXPECT_TRUE(after.kinds.empty());
    }
    // change_cipher_spec before the ClientKeyExchange, twice, a Finished before it
    {
        Pair p(client12(), server12());
        p.second_flight();
        Log log;
        log.take(p.server.change_cipher_spec());
        EXPECT_EQ(last_alert(log), AlertDescription::unexpected_message);
    }
    {
        Pair p(client12(), server12());
        auto flight = p.second_flight();
        Log log;
        log.take(p.server.feed(view(flight[0].message)));
        log.take(p.server.change_cipher_spec());
        ASSERT_TRUE(log.alerts.empty());
        log.take(p.server.change_cipher_spec());
        EXPECT_EQ(last_alert(log), AlertDescription::unexpected_message);
    }
    {
        Pair p(client12(), server12());
        auto flight = p.second_flight();
        Log log;
        log.take(p.server.feed(view(flight[0].message)));
        log.take(p.server.feed(view(flight[2].message)));
        EXPECT_EQ(last_alert(log), AlertDescription::unexpected_message);
    }
    // a message out of order: a Certificate where none was asked for, a second ClientHello
    {
        Pair p(client12(), server12());
        p.second_flight();
        std::vector<sgcl::byte> out;
        tls::Builder w(out);
        tls::write_certificate12(w, sgcl::vector<tls::Bytes>{});
        EXPECT_EQ(last_alert(feed(p.server, of(out))), AlertDescription::unexpected_message);
    }
    {
        Pair p(client12(), server12());
        p.second_flight();
        EXPECT_EQ(last_alert(feed(p.server, hello(base))), AlertDescription::unexpected_message);
    }
}

// --- resumption ----------------------------------------------------------------------

TEST(Tls12Server, Resumption) {
    tls::TicketKeys keys(TicketName, TicketKey);
    auto s = server12();
    s.tickets = &keys;
    s.ticket_lifetime = 3600;
    auto c = client12();
    c.resumption = true;
    c.tickets12 = true;
    Pair first(c, s);
    first.run();
    ASSERT_TRUE(first.client.established()) << alerts_of(first.server_log);
    // asked for: the empty SessionTicket in the ServerHello, the NewSessionTicket before the change_cipher_spec
    auto sh = tls::read_server_hello(tls::read_handshake(view(*first.server_log.first(2)))->body);
    EXPECT_TRUE(sh->extensions.find(tls::SessionTicket));
    EXPECT_EQ(first.server_log.types(), (std::vector<int>{2, 11, 12, 14, 4, 276, 20}));
    const bytes_t& nst = *first.server_log.first(4);
    EXPECT_EQ(bytes_t(nst.begin() + 4, nst.begin() + 8), unhex("00000e10"));   // the lifetime hint: 3600
    ASSERT_TRUE(first.client_log.ticket.seen);
    ASSERT_TRUE(first.client_log.ticket.tls12);
    const Ticket12 t = first.client_log.ticket;
    // resumed: the abbreviated handshake, the full one's curve
    auto again = c;
    again.session = session_of(t, first.client.result().peer_certificates);
    Pair second(again, s);
    second.run();
    ASSERT_TRUE(second.client.established()) << alerts_of(second.server_log);
    EXPECT_TRUE(second.server.result().resumed);
    EXPECT_TRUE(second.client.result().resumed);
    EXPECT_EQ(second.server.result().group, first.server.result().group);
    EXPECT_EQ(second.server_log.types(), (std::vector<int>{2, 276, 20}));
    std::vector<std::string> kinds = {"send", "ccs", "write 12", "send", "read 12", "established"};
    EXPECT_EQ(second.server_log.kinds, kinds);
    auto sh2 = tls::read_server_hello(tls::read_handshake(view(*second.server_log.first(2)))->body);
    auto ch2 = tls::read_client_hello(tls::read_handshake(view(second.client_log.sent[0].message))->body);
    EXPECT_EQ(of(sh2->session_id), of(ch2->session_id));   // RFC 5077 §3.4: the echo says so
    EXPECT_EQ(of(sh2->session_id).size(), 32u);
    EXPECT_FALSE(sh2->extensions.find(tls::SessionTicket));   // no new ticket
    for (bool context : {false, true}) {
        const uint8_t ctx[1] = {7};
        uint8_t a[32] = {}, b[32] = {};
        auto cv = context ? tls::bytes_of(ctx, 1) : sgcl::span<const sgcl::byte>();
        EXPECT_EQ(second.server.export_keying_material("EXPERIMENTAL resumed", cv, tls::room_of(a, 32)), tls::ExportAnswer::done);
        EXPECT_EQ(second.client.export_keying_material("EXPERIMENTAL resumed", cv, tls::room_of(b, 32)), tls::ExportAnswer::done);
        EXPECT_EQ(bytes_t(a, a + 32), bytes_t(b, b + 32));
    }
    // not asked for: no extension, no NewSessionTicket
    auto plain = client12();
    Pair unasked(plain, s);
    unasked.run();
    ASSERT_TRUE(unasked.client.established());
    EXPECT_FALSE(tls::read_server_hello(tls::read_handshake(view(*unasked.server_log.first(2)))->body)->extensions.find(tls::SessionTicket));
    EXPECT_EQ(unasked.server_log.types(), (std::vector<int>{2, 11, 12, 14, 276, 20}));
    // a server without tickets (session_tickets = false): none answered
    auto off = server12();
    Pair none(c, off);
    none.run();
    ASSERT_TRUE(none.client.established());
    EXPECT_FALSE(tls::read_server_hello(tls::read_handshake(view(*none.server_log.first(2)))->body)->extensions.find(tls::SessionTicket));
}

// What falls back to a full handshake, no error: a 1.3 ticket offered in
// 1.2 and a 1.2 ticket as a 1.3 PSK, one past its lifetime, one of a key
// rotated out, another name, a suite the server no longer takes, a session
// without the client chain now required, a ticket with no session id
TEST(Tls12Server, ResumptionFallsBackToAFullHandshake) {
    tls::TicketKeys keys(TicketName, TicketKey);
    int64_t now = 1'800'000'000'000;
    tls::Clock clock{&moving_now, &now};
    auto s = server12();
    s.tickets = &keys;
    s.ticket_lifetime = 3600;
    auto c = client12();
    c.resumption = true;
    c.tickets12 = true;
    Pair first(c, s, clock);
    first.run();
    ASSERT_TRUE(first.client_log.ticket.seen);
    const Ticket12 t12 = first.client_log.ticket;
    const auto peer = first.client.result().peer_certificates;
    auto full = [&](const tls::ClientSettings& cs, const tls::ServerSettings& ss, const char* why) {
        Pair p(cs, ss, clock);
        p.run();
        EXPECT_TRUE(p.client.established()) << why << ": " << alerts_of(p.server_log) << alerts_of(p.client_log);
        EXPECT_FALSE(p.server.result().resumed) << why;
        EXPECT_FALSE(p.client.result().resumed) << why;
    };
    // the control: it resumes
    {
        auto again = c;
        again.session = session_of(t12, peer);
        Pair p(again, s, clock);
        p.run();
        EXPECT_TRUE(p.server.result().resumed);
    }
    // a ticket of 1.3 offered as 1.2's
    {
        tls::ClientSettings c13;
        c13.server_name = "example.test";
        c13.insecure_skip_verify = true;
        c13.resumption = true;
        Pair p13(c13, s, clock);
        p13.run();
        ASSERT_TRUE(p13.client.established());
        // the 1.3 ticket, which came after the handshake
        const Ticket12& after = p13.client_log.ticket;
        ASSERT_TRUE(after.seen);
        ASSERT_FALSE(after.tls12);
        Ticket12 forged = t12;
        forged.ticket = after.ticket;
        auto again = c;
        again.session = session_of(forged, peer);
        full(again, s, "a 1.3 ticket in 1.2");
        // and a 1.2 ticket as 1.3's PSK
        Ticket12 as13 = after;
        as13.ticket = t12.ticket;
        auto c13again = c13;
        c13again.session = session_of(as13, p13.client.result().peer_certificates);
        Pair p(c13again, s, clock);
        p.run();
        EXPECT_TRUE(p.client.established());
        EXPECT_FALSE(p.server.result().resumed);
        EXPECT_EQ(p.server.result().version, tls::Tls13);
    }
    // another name (RFC 6066 §3)
    {
        auto again = c;
        again.server_name = "other.test";
        again.session = session_of(t12, peer);
        full(again, s, "another name");
    }
    // a suite the server no longer takes
    {
        auto again = c;
        again.session = session_of(t12, peer);
        auto narrower = s;
        narrower.ciphers = {0x1301, 0xCCA9};
        full(again, narrower, "a suite no longer taken");
    }
    // a session without a client chain, which the server now requires
    {
        auto again = c;
        again.session = session_of(t12, peer);
        again.identities = {client_identity()};
        auto strict = s;
        strict.client_auth = 2;
        strict.client_roots = tls_fuzz::ca();
        full(again, strict, "a chain now required");
    }
    // a ticket with an empty session id: nothing to echo, a full handshake
    {
        auto log = answer(s, hello([&](tls::Builder& w) {
            sni(w);
            base(w);
            ticket_extension(w, t12.ticket);
        }), clock);
        ASSERT_TRUE(log.alerts.empty()) << alerts_of(log);
        EXPECT_EQ(log.types(), (std::vector<int>{2, 11, 12, 14}));
        bytes_t id(32, 0x33);
        auto resumed = answer(s, hello(
                                     [&](tls::Builder& w) {
                                         sni(w);
                                         base(w);
                                         ticket_extension(w, t12.ticket);
                                     },
                                     {0xC02B}, 0x0303, {0}, id), clock);
        ASSERT_TRUE(resumed.alerts.empty()) << alerts_of(resumed);
        EXPECT_EQ(resumed.types(), (std::vector<int>{2, 276, 20}));   // the same ticket with an id: resumed
    }
    // past its lifetime (the server's clock), the client's still fresh (late:
    // its new ticket, sealed at the later time, replaces the current key)
    {
        auto again = c;
        again.session = session_of(t12, peer);
        auto later = s;
        int64_t past = now + 3601 * 1000;
        tls::Clock late{&moving_now, &past};
        Pair p(again, later, late);
        p.run();
        EXPECT_TRUE(p.client.established());
        EXPECT_FALSE(p.server.result().resumed);
    }
    // the keys rotated twice: the ticket's key is gone (last: it changes the keys)
    {
        keys.rotate();
        keys.rotate();
        auto again = c;
        again.session = session_of(t12, peer);
        full(again, s, "a rotated-out key");
    }
}

// --- client certificates -----------------------------------------------------------

TEST(Tls12Server, ClientCertificates) {
    auto s = server12();
    s.client_roots = tls_fuzz::ca();
    auto c = client12();
    // asked for, none sent
    s.client_auth = 1;
    {
        Pair p(c, s, tls_fuzz::clock());
        p.run();
        ASSERT_TRUE(p.client.established()) << alerts_of(p.server_log);
        EXPECT_TRUE(p.server.result().peer_certificates.empty());
        EXPECT_EQ(p.server_log.types(), (std::vector<int>{2, 11, 12, 13, 14, 276, 20}));
        // the request (RFC 5246 §7.4.4): rsa_sign and ecdsa_sign, the schemes, the CA's subject
        const bytes_t& cr = *p.server_log.first(13);
        EXPECT_EQ(bytes_t(cr.begin() + 4, cr.begin() + 7), unhex("020140"));
    }
    // asked for, one sent: verified against the roots, its CertificateVerify checked
    c.identities = {client_identity()};
    {
        Pair p(c, s, tls_fuzz::clock());
        p.run();
        ASSERT_TRUE(p.client.established()) << alerts_of(p.server_log);
        ASSERT_EQ(p.server.result().peer_certificates.size(), 1u);
        EXPECT_FALSE(p.server.result().verified_chain.empty());
        EXPECT_TRUE(p.client.result().certificate_sent);
    }
    // required, none sent: handshake_failure (1.2 has no certificate_required)
    s.client_auth = 2;
    {
        auto none = client12();
        Pair p(none, s, tls_fuzz::clock());
        p.run();
        EXPECT_FALSE(p.server.established());
        EXPECT_EQ(last_alert(p.server_log), AlertDescription::handshake_failure);
    }
    // a chain of an authority the server does not know: unknown_ca, and why
    // (our client sends none the request's authorities did not issue: the
    // Certificate made here, a self-signed leaf)
    {
        Pair p(client12(), s, tls_fuzz::clock());
        p.second_flight();
        std::vector<sgcl::byte> out;
        tls::Builder w(out);
        const bytes_t leaf = unhex(tls_identities::all[1].certificate);
        tls::write_certificate12(w, sgcl::vector<tls::Bytes>{view(leaf)});
        Log log;
        log.take(p.server.feed(tls::bytes_of(out.data(), out.size())));
        EXPECT_EQ(last_alert(log), AlertDescription::unknown_ca);
        EXPECT_EQ(p.server.verify_reason(), sgcl::crypto::x509::reason::unknown_authority);
    }
    // a CertificateVerify of a scheme not asked for, and one that does not verify
    for (int k = 0; k < 2; ++k) {
        Pair p(c, s, tls_fuzz::clock());
        p.tamper = [k](std::vector<Event>& events) {
            for (auto& e : events) {
                if (!e.ccs && e.message[0] == 15) {
                    if (k == 0) {
                        e.message[4] = 0x02;   // ecdsa_sha1 (0x0203)
                        e.message[5] = 0x03;
                    } else {
                        e.message.back() ^= 1;
                    }
                }
            }
        };
        p.run();
        EXPECT_FALSE(p.server.established());
        EXPECT_EQ(last_alert(p.server_log), k == 0 ? AlertDescription::illegal_parameter : AlertDescription::decrypt_error) << k;
    }
}

// --- after the handshake -------------------------------------------------------------

TEST(Tls12Server, AfterTheHandshake) {
    // a ClientHello: a renegotiation, refused with no_renegotiation (a
    // warning, RFC 5246 §7.2.2) and the end of the connection
    {
        Pair p(client12(), server12());
        p.run();
        ASSERT_TRUE(p.server.established());
        Log log;
        log.take(p.server.feed(view(p.client_log.sent[0].message)));
        ASSERT_EQ(log.alerts.size(), 1u);
        EXPECT_EQ(log.alerts[0], AlertDescription::no_renegotiation);
        EXPECT_FALSE(tls::Alert{AlertDescription::no_renegotiation}.fatal());
        std::vector<sgcl::byte> a;
        tls::Builder w(a);
        tls::write_alert(w, AlertDescription::no_renegotiation);
        EXPECT_EQ(of(a), unhex("0164"));   // level warning (1), description 100
        EXPECT_TRUE(p.server.failed());
        Log after;
        after.take(p.server.feed(view(p.client_log.sent[0].message)));
        EXPECT_TRUE(after.kinds.empty());
    }
    // a HelloRequest and a KeyUpdate from the client: unexpected_message
    for (const char* m : {"00000000", "1800000100"}) {
        Pair p(client12(), server12());
        p.run();
        ASSERT_TRUE(p.server.established());
        Log log;
        log.take(p.server.feed(view(unhex(m))));
        EXPECT_EQ(last_alert(log), AlertDescription::unexpected_message) << m;
    }
    // a change_cipher_spec after the handshake: unexpected_message (the
    // record layer refuses it first in a connection)
    {
        Pair p(client12(), server12());
        p.run();
        Log log;
        log.take(p.server.change_cipher_spec());
        EXPECT_EQ(last_alert(log), AlertDescription::unexpected_message);
    }
}

// --- memory -------------------------------------------------------------------------

// The client's chain is what grows with a client's input once a
// certificate is asked for: the messages kept for its CertificateVerify (a
// copy of each), the chain parsed (the certificates, their DER), the
// intermediates' pool. A Certificate of n copies of the CA's certificate
// after the leaf costs a bounded number of bytes per certificate, and the
// kept messages go once the chain is refused (or the CertificateVerify read)
TEST(Tls12Server, TheMemoryOfAClientsChain) {
    const bytes_t leaf = unhex(tls_client_identities::client_certificate);
    const bytes_t ca = unhex(tls_client_identities::ca);
    auto gen = [&](size_t n) {
        sgcl::vector<tls::Bytes> ders = {view(leaf)};
        for (size_t i = 0; i < n; ++i) {
            ders.push_back(view(ca));
        }
        std::vector<sgcl::byte> out;
        tls::Builder w(out);
        tls::write_certificate12(w, ders);
        return of(out);
    };
    auto settings = server12();
    settings.client_auth = 1;
    settings.client_roots = tls_fuzz::ca();
    auto run = [&settings](const bytes_t& certificate) {
        tls::ServerHandshake server(settings, tls::Entropy(), tls_fuzz::clock());
        auto ch = hello(base);
        (void)server.feed(view(ch));
        auto& step = server.feed(view(certificate));
        memory_linearity::keep(&step);
        return step.actions.size();
    };
    // unmanaged, the machine's own: the copy of the message kept for the
    // CertificateVerify, grown by doubling (at most 2 bytes a byte, the old
    // block and the new one at once at its peak: 3)
    EXPECT_MEMORY_LINEAR(gen, run,
                         memory_linearity::Options{.n = 50, .peak_per_unit = 3 * double(ca.size()), .allocated_per_unit = 3 * double(ca.size()),
                                                   .which = memory_linearity::memory::unmanaged});
    // all of it (Debug: the managed heap counted): the parsed certificate of
    // crypto::x509 (its DER, its names and extensions, its key) and its entry
    // in the verification's pool of intermediates besides; the same as a 1.3
    // client's chain costs, plus the copy above. Printed by this code
    // (Debug, a CA certificate of 410 bytes): 491 B a certificate unmanaged,
    // 3411 B in all
    EXPECT_MEMORY_LINEAR(gen, run, memory_linearity::Options{.n = 50, .peak_per_unit = 10 * double(ca.size()), .allocated_per_unit = 10 * double(ca.size())});
}

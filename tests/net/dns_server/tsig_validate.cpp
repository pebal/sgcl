//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The name server's TSIG (RFC 8945) and DNSSEC validation, against BIND's
// tools: nsupdate signs UPDATEs with every algorithm, which the server
// verifies (update_keys) and answers signed, nsupdate verifying the answer;
// a key the server does not know answered NOTAUTH (BADKEY, unsigned), an
// unsigned UPDATE or one signed by a transfer key REFUSED; dig -y transfers
// a zone of several messages signed in turn (§5.3.1), which dig verifies;
// the module's own client both ways, BADTIME included; and `validate` on a
// forwarder to named serving the signed hierarchy of
// tests/net/dnssec_hierarchy.h: secure answers through, bogus ones SERVFAIL.
// Skipped where BIND's tools are not installed.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/net/dnssec_hierarchy.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/crypto.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/transfer.h>

#include <ctime>
#include <fstream>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace {
    using namespace ns_test;

    dns::zone dyn_zone(size_t extra = 0) {
        std::string text = "$ORIGIN dyn.test.\n@ 60 SOA ns h 10 1 1 600 60\n@ 60 NS ns\nns 60 A 192.0.2.1\nold 60 A 192.0.2.5\n";
        for (size_t i = 0; i < extra; ++i) {
            text += "r" + std::to_string(i) + " 60 TXT \"" + std::string(100, char('a' + i % 26)) + "\"\n";
        }
        return dns::zone::parse(sgcl::string(text)).value();
    }

    std::string key_file(const sgcl_test::TempDir& dir, const dns::tsig_key& k, const std::string& name) {
        const auto path = dir.path() / name;
        std::ofstream(path) << k.to_string().as_string_view();
        return path.string();
    }

    // nsupdate's output (its exit status after "rc=")
    std::string nsupdate(const sgcl_test::TempDir& dir, uint16_t port, const std::string& key, const std::string& line) {
        const auto script = dir.path() / "commands";
        std::ofstream(script) << "server 127.0.0.1 " << port << "\nzone dyn.test\n" << line << "\nsend\n";
        return bind_test::run("nsupdate -t 10 " + (key.empty() ? std::string() : "-k '" + key + "' ") + "'" + script.string() + "' 2>&1; echo rc=$?");
    }
}

TEST(DnsServerTsig, NsupdateEveryAlgorithm) {
    if (!bind_test::have("nsupdate")) {
        GTEST_SKIP() << "no nsupdate";
    }
    sgcl_test::TempDir dir("ns-tsig");
    dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    vector<dns::tsig_key> keys;
    for (auto a : {dns::tsig_algorithm::hmac_sha256, dns::tsig_algorithm::hmac_sha384, dns::tsig_algorithm::hmac_sha512, dns::tsig_algorithm::hmac_sha224,
                   dns::tsig_algorithm::hmac_sha1}) {
        keys.push_back(dns::tsig_key::generate(sgcl::string("k" + std::to_string(int(a)) + ".example."), a));
    }
    ns.update_keys = keys;
    ns.put_zone(dyn_zone());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    for (size_t i = 0; i < keys.size(); ++i) {
        const std::string out = nsupdate(dir, s.port, key_file(dir, keys[i], "k" + std::to_string(i)), "update add n" + std::to_string(i) + ".dyn.test. 60 A 192.0.2." + std::to_string(i + 1));
        EXPECT_NE(out.find("rc=0"), std::string::npos) << i << ": " << out;
        EXPECT_EQ(out.find("tsig"), std::string::npos) << out;   // nsupdate verified the answer's TSIG
        EXPECT_EQ(ask_udp(s.port, {.name = "n" + std::to_string(i) + ".dyn.test.", .type = 1}).data(dns::type::a),
                  (std::vector<std::string>{"192.0.2." + std::to_string(i + 1)}));
    }
    // a key the server does not have: NOTAUTH, BADKEY; nothing changed
    const std::string stranger = nsupdate(dir, s.port, key_file(dir, dns::tsig_key::generate("stranger.example."), "stranger"), "update add bad.dyn.test. 60 A 192.0.2.99");
    EXPECT_EQ(stranger.find("rc=0"), std::string::npos) << stranger;
    EXPECT_EQ(ask_udp(s.port, {.name = "bad.dyn.test.", .type = 1}).rcode, int(dns::nxdomain));
    // unsigned: REFUSED
    const std::string plain = nsupdate(dir, s.port, "", "update add plain.dyn.test. 60 A 192.0.2.98");
    EXPECT_NE(plain.find("REFUSED"), std::string::npos) << plain;
    EXPECT_EQ(ask_udp(s.port, {.name = "plain.dyn.test.", .type = 1}).rcode, int(dns::nxdomain));
}

TEST(DnsServerTsig, KeysOfTheirOperationAndOurClient) {
    dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    auto upd = dns::tsig_key::generate("upd.example.");
    auto xfr = dns::tsig_key::generate("xfr.example.");
    ns.update_keys = {upd};
    ns.transfer_keys = {xfr};
    ns.put_zone(dyn_zone());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    dns::update u;
    u.zone = "dyn.test.";
    u.add = {dns::record{"ours.dyn.test.", dns::type::a, 60, "192.0.2.50"}};
    dns::update_options o;
    o.server = sgcl::string(s.address());
    o.key = upd;
    auto r = dns::send_update(u, o);
    ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
    // signed by the transfer key: REFUSED, signed back (verified by the client, so the rcode is believed)
    o.key = xfr;
    auto refused = dns::send_update(u, o);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), sgcl::net::errc::dns_refused);
    // this clock an hour ahead: BADTIME, signed with the client's time, which the client verifies
    {
        async::manual_clock clock;
        clock.install();
        clock.advance(std::chrono::hours(1));
        o.key = upd;
        o.timeout = std::chrono::hours(2);
        auto late = dns::send_update(u, o);
        clock.uninstall();
        ASSERT_FALSE(late);
        EXPECT_EQ(late.error().code(), sgcl::net::errc::tsig_failed);
        EXPECT_NE(str(late.error().path()).find("BADTIME"), std::string::npos) << str(late.error().path());
    }
}

// A zone of several messages transferred to dig -y: each message signed, the
// later ones over the MAC before them (RFC 8945 §5.3.1), which dig checks
TEST(DnsServerTsig, SignedTransferToDig) {
    if (!bind_test::have("dig")) {
        GTEST_SKIP() << "no dig";
    }
    dns::name_server ns;
    auto xfr = dns::tsig_key::generate("xfr.example.", dns::tsig_algorithm::hmac_sha256);
    ns.transfer_keys = {xfr};
    ns.transfer_clients = net::ip_set("127.0.0.1");
    ns.put_zone(dyn_zone(2000));   // about 230 KB: many messages
    Served s(ns);
    ASSERT_TRUE(s.ok());
    const std::string text(xfr.to_string().as_string_view());
    const size_t q = text.find("secret \"") + 8;
    const std::string secret = text.substr(q, text.find('"', q) - q);
    const std::string out = bind_test::run("dig -p " + std::to_string(s.port) + " @127.0.0.1 -y hmac-sha256:xfr.example.:" + secret + " dyn.test AXFR");
    EXPECT_EQ(out.find("tsig verify failure"), std::string::npos) << out.substr(0, 400);
    EXPECT_EQ(out.find("Transfer failed"), std::string::npos) << out.substr(0, 400);
    EXPECT_NE(out.find("r1999.dyn.test."), std::string::npos);
    // SOA, NS, two A, 2000 TXT and the closing SOA, in four messages
    EXPECT_NE(out.find("XFR size: 2005 records (messages 4"), std::string::npos) << out.substr(out.size() > 400 ? out.size() - 400 : 0);
    // without the key: refused
    const std::string unsigned_out = bind_test::run("dig -p " + std::to_string(s.port) + " @127.0.0.1 dyn.test AXFR");
    EXPECT_NE(unsigned_out.find("Transfer failed"), std::string::npos) << unsigned_out.substr(0, 400);
}

// `validate`: a forwarder to named serving the signed hierarchy; secure and
// insecure answers through, bogus ones SERVFAIL (EDE 6, 7)
TEST(DnsServerValidate, Forwarder) {
    auto dir = sgcl_test::scratch_dir("ns-validate");
    if (!dnssec_test::build(dir)) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir);
    ASSERT_TRUE(*named) << named->log();
    dns::validator::options vo;
    vo.trust_anchors = {dns::record::parse(sgcl::string(dnssec_test::root_ds(dir))).value()};
    dns::name_server ns;
    dns::options up;
    up.servers = {sgcl::string(named->address())};
    forward_all(ns, up);
    ns.recursion_clients = net::ip_set("127.0.0.1");
    ns.validate = true;
    ns.validator = dns::validator(vo);
    Served s(ns);
    ASSERT_TRUE(s.ok());
    dns::options through;
    through.servers = {sgcl::string(s.address())};
    through.timeout = 10 * second;
    auto ok = dns::ask("www.a.test.", dns::type::a, through);
    ASSERT_TRUE(ok) << str(ok.error().message());
    ASSERT_EQ(ok->answers.size(), 1u);
    auto insecure = dns::ask("www.b.test.", dns::type::a, through);
    ASSERT_TRUE(insecure) << str(insecure.error().message());
    auto bogus = dns::ask("www.t.test.", dns::type::a, through);
    ASSERT_FALSE(bogus);
    EXPECT_EQ(bogus.error().code(), sgcl::net::errc::server_failure);
    auto expired = dns::ask("www.f.test.", dns::type::a, through);
    ASSERT_FALSE(expired);
    // the answer's own validation through this server agrees (it passes the DNSSEC records)
    dns::options validating = through;
    validating.dnssec = true;
    validating.validator = dns::validator(vo);
    auto again = dns::ask("www.a.test.", dns::type::a, validating);
    ASSERT_TRUE(again) << str(again.error().message());
    EXPECT_EQ(again->security, dns::security::secure);
}

// A secondary with a key: its transfers in signed and every message of the
// answers verified — from named (allow-transfer by that key) and from a
// primary of the module's own; another key: no transfer
TEST(DnsServerTsig, SecondaryWithKey) {
    auto k = dns::tsig_key::generate("sec.example.");
    // the module's own primary
    dns::name_server primary;
    primary.transfer_keys = {k};
    primary.transfer_clients = net::ip_set("127.0.0.1");
    primary.put_zone(dyn_zone(500));
    Served p(primary);
    ASSERT_TRUE(p.ok());
    dns::name_server secondary;
    auto r = secondary.put_secondary("dyn.test.", {.primaries = {sgcl::string(p.address())}, .key = k});
    ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
    ASSERT_TRUE(secondary.find_zone("dyn.test."));
    EXPECT_EQ(secondary.find_zone("dyn.test.")->records().size(), primary.find_zone("dyn.test.")->records().size());
    dns::name_server wrong;
    auto w = wrong.put_secondary("dyn.test.", {.primaries = {sgcl::string(p.address())}, .key = dns::tsig_key::generate("sec.example.")});
    EXPECT_FALSE(w);
    wrong.close();
    secondary.close();
    if (!bind_test::have("named")) {
        return;
    }
    // named as the primary
    std::string conf(k.to_string().as_string_view());
    conf += "zone \"dyn.test\" { type primary; file \"db.dyn\"; allow-transfer { key \"sec.example.\"; }; };\n";
    std::string zone = "$TTL 60\n@ SOA ns h 10 1 1 600 60\n@ NS ns\nns A 192.0.2.1\n";
    for (int i = 0; i < 300; ++i) {
        zone += "r" + std::to_string(i) + " TXT \"" + std::string(120, 'z') + "\"\n";
    }
    bind_test::named named(conf, {{"db.dyn", zone}});
    ASSERT_TRUE(named) << named.log();
    dns::name_server from_bind;
    auto b = from_bind.put_secondary("dyn.test.", {.primaries = {sgcl::string("tcp://" + named.address())}, .key = k});
    ASSERT_TRUE(b) << str(b.error().message()) << " " << str(b.error().path()) << "\n" << named.log();
    EXPECT_EQ(from_bind.find_zone("dyn.test.")->records().size(), 303u);
    from_bind.close();
    dns::name_server unkeyed;
    EXPECT_FALSE(unkeyed.put_secondary("dyn.test.", {.primaries = {sgcl::string("tcp://" + named.address())}}));   // named refuses an unsigned transfer
    unkeyed.close();
}

namespace {
    using Wire = std::vector<uint8_t>;

    void put16(Wire& w, uint16_t v) {
        w.push_back(uint8_t(v >> 8));
        w.push_back(uint8_t(v));
    }

    void put32(Wire& w, uint32_t v) {
        put16(w, uint16_t(v >> 16));
        put16(w, uint16_t(v));
    }

    void put_name(Wire& w, const std::string& text) {
        size_t at = 0;
        while (at < text.size()) {
            const size_t dot = text.find('.', at);
            w.push_back(uint8_t(dot - at));
            w.insert(w.end(), text.begin() + long(at), text.begin() + long(dot));
            at = dot + 1;
        }
        w.push_back(0);
    }

    void put_record(Wire& w, const std::string& owner, uint16_t type, const Wire& rdata) {
        put_name(w, owner);
        put16(w, type);
        put16(w, 1);
        put32(w, 60);
        put16(w, uint16_t(rdata.size()));
        w.insert(w.end(), rdata.begin(), rdata.end());
    }

    Wire soa_rdata() {
        Wire r;
        put_name(r, "ns.dyn.test.");
        put_name(r, "h.dyn.test.");
        for (uint32_t v : {10u, 1u, 1u, 600u, 60u}) {
            put32(r, v);
        }
        return r;
    }

    // A primary of the test's own (TCP) for dyn.test. under the key sec.example. (HMAC-SHA256 of `secret`): an
    // SOA question answered signed; an AXFR answered in `count` messages (the SOA and NS first, one TXT each in
    // between, the SOA last), the TSIG on those whose index `signs` gives. The MACs made here from RFC 8945,
    // apart from the library's: the first over the request's MAC (its length before it), the message and the
    // full TSIG variables (§4.3); each later signed one over the prior MAC (its length before it, as BIND and
    // dig take it: DnsServerTsig.SignedTransferToDig, SecondaryWithKey), every unsigned message since, whole,
    // the message and the timers (§5.3.1). `tamper`: one byte of the second message changed after it went into
    // the MACs
    class TestPrimary {
    public:
        using families = sgcl::families<io::family::writer>;

    public:
        // before_answer: called on the primary's thread with the request's type once the signed request is
        // read, before any answer is made (a test closes the secondary's key there)
        TestPrimary(const Wire& secret, size_t count, std::function<bool(size_t)> signs, bool tamper = false,
                    std::function<void(uint16_t)> before_answer = {})
        : _secret(secret), _count(count), _signs(std::move(signs)), _tamper(tamper), _before_answer(std::move(before_answer)) {
            _l = *net::tcp::listen("127.0.0.1:0");
            _port = _l.local_endpoint().port();
            _t = std::thread([this] {
                for (;;) {
                    auto c = _l.accept();
                    if (!c) {
                        return;
                    }
                    serve(*c);
                    (void)c->close();
                }
            });
        }

        ~TestPrimary() {
            (void)_l.close();
            _t.join();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

    private:
        Wire mac(const Wire& data) {
            auto h = crypto::hmac<crypto::sha256>(span<const byte>(reinterpret_cast<const byte*>(_secret.data()), _secret.size()));
            h.update(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
            auto v = h.value();
            return Wire(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
        }

        // the message's TSIG appended: MAC over `prefix` (the prior MAC and the unsigned messages), the message,
        // and the full variables (first) or the timers
        void sign(Wire& m, const Wire& prefix, bool first, uint16_t id, Wire& mac_out) {
            const uint64_t now = uint64_t(std::time(nullptr));
            Wire timers;
            put16(timers, uint16_t(now >> 32));
            put32(timers, uint32_t(now));
            put16(timers, 300);
            Wire data = prefix;
            data.insert(data.end(), m.begin(), m.end());
            if (first) {
                put_name(data, "sec.example.");
                put16(data, 255);
                put32(data, 0);
                put_name(data, "hmac-sha256.");
                data.insert(data.end(), timers.begin(), timers.end());
                put16(data, 0);
                put16(data, 0);
            } else {
                data.insert(data.end(), timers.begin(), timers.end());
            }
            mac_out = mac(data);
            Wire rd;
            put_name(rd, "hmac-sha256.");
            rd.insert(rd.end(), timers.begin(), timers.end());
            put16(rd, uint16_t(mac_out.size()));
            rd.insert(rd.end(), mac_out.begin(), mac_out.end());
            put16(rd, id);
            put16(rd, 0);
            put16(rd, 0);
            put_name(m, "sec.example.");
            put16(m, 250);
            put16(m, 255);
            put32(m, 0);
            put16(m, uint16_t(rd.size()));
            m.insert(m.end(), rd.begin(), rd.end());
            m[11] = uint8_t(m[11] + 1);   // ARCOUNT
        }

        Wire header(uint16_t id, uint16_t qtype, uint16_t answers) {
            Wire m;
            put16(m, id);
            put16(m, 0x8400);
            put16(m, 1);
            put16(m, answers);
            put16(m, 0);
            put16(m, 0);
            put_name(m, "dyn.test.");
            put16(m, qtype);
            put16(m, 1);
            return m;
        }

        void send(net::connection& c, const Wire& m) {
            Wire framed;
            put16(framed, uint16_t(m.size()));
            framed.insert(framed.end(), m.begin(), m.end());
            (void)c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
        }

        void serve(net::connection& c) {
            sgcl::vector<byte> head(2);
            auto r = c.read_full(head.as_slice());
            if (!r || *r != 2) {
                return;
            }
            sgcl::vector<byte> q(size_t(uint8_t(head[0])) << 8 | uint8_t(head[1]));
            if (!c.read_full(q.as_slice())) {
                return;
            }
            const uint8_t* qb = reinterpret_cast<const uint8_t*>(q.data());
            nd::TsigRecord t;
            if (nd::tsig_find(qb, q.size(), t) != nd::TsigFind::found) {
                return;
            }
            const uint16_t id = uint16_t(qb[0] << 8 | qb[1]);
            size_t at = 12;
            while (qb[at]) {
                at += size_t(qb[at]) + 1;
            }
            const uint16_t qtype = uint16_t(qb[at + 1] << 8 | qb[at + 2]);
            if (_before_answer) {
                _before_answer(qtype);
            }
            Wire prefix;
            put16(prefix, t.mac_size);
            prefix.insert(prefix.end(), t.mac, t.mac + t.mac_size);
            Wire prior;
            if (qtype == 6) {
                Wire m = header(id, 6, 1);
                put_record(m, "dyn.test.", 6, soa_rdata());
                sign(m, prefix, true, id, prior);
                send(c, m);
                return;
            }
            std::vector<Wire> sent;
            for (size_t i = 0; i < _count; ++i) {
                Wire m = header(id, 252, i == 0 ? 2 : 1);
                if (i == 0) {
                    put_record(m, "dyn.test.", 6, soa_rdata());
                    Wire ns;
                    put_name(ns, "ns.dyn.test.");
                    put_record(m, "dyn.test.", 2, ns);
                } else if (i + 1 == _count) {
                    put_record(m, "dyn.test.", 6, soa_rdata());
                } else {
                    Wire txt = {5, 'h', 'e', 'l', 'l', 'o'};
                    put_record(m, "r" + std::to_string(i) + ".dyn.test.", 16, txt);
                }
                if (_signs(i)) {
                    sign(m, prefix, i == 0, id, prior);
                    prefix.clear();
                    put16(prefix, uint16_t(prior.size()));
                    prefix.insert(prefix.end(), prior.begin(), prior.end());
                } else {
                    prefix.insert(prefix.end(), m.begin(), m.end());
                    if (_tamper && i == 1) {
                        m.back() ^= 1;
                    }
                }
                send(c, m);
            }
        }

        Wire _secret;
        size_t _count;
        std::function<bool(size_t)> _signs;
        bool _tamper;
        std::function<void(uint16_t)> _before_answer;
        net::listener _l;
        uint16_t _port = 0;
        std::thread _t;
    };
}

// RFC 8945 §5.3.1: a transfer client MUST accept up to 99 messages without a
// TSIG between signed ones, the first and the last signed, the unsigned ones
// in the next signed one's MAC (review c1-g18-b M3; before: any message
// without its TSIG refused). A primary of the test's own: three unsigned
// messages between two signed ones, and unsigned ones in two runs, are taken;
// 100 unsigned ones in a row, an unsigned last message, and a changed
// unsigned message (its bytes are in the next MAC) are refused
TEST(DnsServerTsig, TransferWithUnsignedMessages) {
    Wire secret(32);
    for (size_t i = 0; i < secret.size(); ++i) {
        secret[i] = uint8_t(i * 7 + 1);
    }
    crypto::secret_bytes bytes(secret.size());
    std::copy(secret.begin(), secret.end(), reinterpret_cast<uint8_t*>(bytes.as_span().data()));
    const dns::tsig_key k(dns::tsig_key::fields{.name = "sec.example.", .algorithm = dns::tsig_algorithm::hmac_sha256, .secret = std::move(bytes)});
    auto transfer = [&](size_t count, std::function<bool(size_t)> signs, bool tamper = false) -> size_t {
        TestPrimary p(secret, count, std::move(signs), tamper);
        dns::name_server secondary;
        auto r = secondary.put_secondary("dyn.test.", {.primaries = {sgcl::string(p.address())}, .key = k});
        const size_t records = r && secondary.find_zone("dyn.test.") ? secondary.find_zone("dyn.test.")->records().size() : 0;
        secondary.close();
        return records;
    };
    // SOA, NS and a TXT of each message between the first and the last
    EXPECT_EQ(transfer(5, [](size_t i) { return i == 0 || i == 4; }), 5u);
    EXPECT_EQ(transfer(7, [](size_t i) { return i == 0 || i == 3 || i == 6; }), 7u);
    EXPECT_EQ(transfer(101, [](size_t i) { return i == 0 || i == 100; }), 101u);   // 99 unsigned: the most
    EXPECT_EQ(transfer(102, [](size_t i) { return i == 0 || i == 101; }), 0u);     // 100 unsigned
    EXPECT_EQ(transfer(5, [](size_t i) { return i == 0; }), 0u);                   // the last unsigned
    EXPECT_EQ(transfer(5, [](size_t i) { return i == 0 || i == 4; }, true), 0u);   // an unsigned one changed
    EXPECT_EQ(transfer(5, [](size_t) { return true; }), 5u);                       // every one signed, as before
}

// tsig_key::close() (DESIGN 1101) between a secondary's signed request and
// the primary's answer: the answer's check cannot be made, and the exchange
// answers io::errc::closed ("zone transfer"), not server_misbehaving, which
// would blame the primary. Both checks: the AXFR's first message (the
// first transfer of put_secondary, the key closed when the AXFR request
// arrives) and the SOA query's answer (ns_primary_serial, the refresh's
// question, the key closed when the SOA request arrives). On 20219e91b
// both answered server_misbehaving "the TSIG key is closed" (review round
// 1, D3)
TEST(DnsServerTsig, AKeyClosedBeforeTheAnswerIsTheTransfersClose) {
    Wire secret(32);
    for (size_t i = 0; i < secret.size(); ++i) {
        secret[i] = uint8_t(i * 5 + 3);
    }
    auto key_of = [&] {
        crypto::secret_bytes bytes(secret.size());
        std::copy(secret.begin(), secret.end(), reinterpret_cast<uint8_t*>(bytes.as_span().data()));
        return dns::tsig_key(dns::tsig_key::fields{.name = "sec.example.", .algorithm = dns::tsig_algorithm::hmac_sha256, .secret = std::move(bytes)});
    };
    auto expect_closed = [](const io::error& e) {
        EXPECT_EQ(e.code(), sgcl::io::errc::closed) << str(e.message());
        EXPECT_NE(str(e.message()).find("the TSIG key is closed"), std::string::npos) << str(e.message());
    };
    {
        dns::tsig_key k = key_of();
        std::atomic<int> closed{0};
        TestPrimary p(secret, 3, [](size_t) { return true; }, false, [&](uint16_t qtype) {
            if (qtype == 252) {
                k.close();
                ++closed;
            }
        });
        dns::name_server secondary;
        secondary.on_error = [](const sgcl::string&) {};
        auto r = secondary.put_secondary("dyn.test.", {.primaries = {sgcl::string(p.address())}, .key = k});
        EXPECT_EQ(closed.load(), 1);
        ASSERT_FALSE(r);
        expect_closed(r.error());
        secondary.close();
    }
    {
        dns::tsig_key k = key_of();
        std::atomic<int> closed{0};
        TestPrimary p(secret, 3, [](size_t) { return true; }, false, [&](uint16_t qtype) {
            if (qtype == 6) {
                k.close();
                ++closed;
            }
        });
        nd::DnsServerSpec spec;
        spec.transport = nd::DnsTransport::tcp;
        spec.address = net::endpoint::parse(sgcl::string(p.address())).value();
        nd::DnsName origin;
        ASSERT_TRUE(nd::dns_name_from_text("dyn.test.", origin));
        tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
        auto serial = nd::ns_primary_serial(spec, origin, st, nd::DnsAccess::key_state(k)).wait();
        EXPECT_EQ(closed.load(), 1);
        ASSERT_FALSE(serial);
        expect_closed(serial.error());
    }
}

// tsig_key::close() (DESIGN 1101) on either side of an update. The
// client's key closed: its next update answers io::errc::closed, before
// any packet (the server sees nothing, the record is not added). The
// server's copy of the key closed (a state of its own, read from the
// same clause): the key is one it no longer knows, so a request signed by
// it is answered NOTAUTH with an unsigned BADKEY (§5.3.2), which the
// client waits past (§5.4) to its timeout; nothing changes in the zone.
// On 347bf2d48 there was no close() (a compile failure)
TEST(DnsServerTsig, AClosedKeyOnEitherSide) {
    dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    auto served_key = dns::tsig_key::generate("upd.example.");
    ns.update_keys = {served_key};
    ns.put_zone(dyn_zone());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    const crypto::secret_text clause = served_key.to_string();
    auto mine = dns::tsig_key::parse(clause.as_string_view()).value();   // the client's own state of the same key
    dns::update u;
    u.zone = "dyn.test.";
    u.add = {dns::record{"before.dyn.test.", dns::type::a, 60, "192.0.2.60"}};
    dns::update_options o;
    o.server = sgcl::string(s.address());
    o.key = mine;
    o.timeout = std::chrono::seconds(2);
    auto r = dns::send_update(u, o);
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(ask_udp(s.port, {.name = "before.dyn.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.60"}));
    // the client's key closed
    mine.close();
    u.add = {dns::record{"client.dyn.test.", dns::type::a, 60, "192.0.2.61"}};
    auto closed = dns::send_update(u, o);
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code(), sgcl::io::errc::closed);
    EXPECT_EQ(ask_udp(s.port, {.name = "client.dyn.test.", .type = 1}).rcode, int(dns::nxdomain));
    // the server's key closed: BADKEY, unsigned, waited past
    served_key.close();
    o.key = dns::tsig_key::parse(clause.as_string_view()).value();   // the right secret, in a client's state that is open
    u.add = {dns::record{"server.dyn.test.", dns::type::a, 60, "192.0.2.62"}};
    auto refused = dns::send_update(u, o);
    ASSERT_FALSE(refused);
    EXPECT_NE(refused.error().code(), sgcl::io::errc::closed);   // the server's answer, not the client's key
    EXPECT_EQ(ask_udp(s.port, {.name = "server.dyn.test.", .type = 1}).rcode, int(dns::nxdomain));
}

namespace {
    // The key the test hook closes, and before which signing (the index
    // ns_tsig_sign_test_hook gives: a transfer's message, or 0 for a
    // single answer); -1: none. The key is a local of the test, which
    // outlives every serve it makes
    std::atomic<int> close_before{-1};
    std::atomic<dns::tsig_key*> key_to_close{nullptr};

    void close_key_before(size_t i) {
        int at = int(i);
        if (close_before.compare_exchange_strong(at, -1)) {
            key_to_close.load()->close();
        }
    }

    struct HookedClose {
        HookedClose(dns::tsig_key& k, int at) {
            key_to_close.store(&k);
            close_before.store(at);
            nd::ns_tsig_sign_test_hook.store(&close_key_before);
        }

        ~HookedClose() {
            nd::ns_tsig_sign_test_hook.store(nullptr);
            close_before.store(-1);
            key_to_close.store(nullptr);
        }
    };

    // An AXFR of dyn.test. over TCP, signed by the key (a client's own
    // state of it): the server's messages until the closing SOA, an rcode
    // other than NOERROR, or the end (a read of 30 s a net, RULES, tests
    // under load)
    sgcl::vector<Reply> signed_axfr(uint16_t port, const dns::tsig_key& k) {
        sgcl::vector<Reply> got;
        auto q = query_bytes({.name = "dyn.test.", .type = 252, .rd = false, .edns = false});
        size_t size = q.size();
        q.resize(size + 512);
        nd::TsigVariables v;
        v.time_signed = uint64_t(std::time(nullptr));
        if (!nd::tsig_sign(q.data(), size, q.size(), *nd::DnsAccess::key_state(k), uint16_t(q[0] << 8 | q[1]), v, nullptr, 0, false, nullptr)) {
            ADD_FAILURE() << "the request not signed";
            return got;
        }
        q.resize(size);
        auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
        if (!c) {
            ADD_FAILURE() << str(c.error().message());
            return got;
        }
        std::vector<uint8_t> framed(size + 2);
        framed[0] = uint8_t(size >> 8);
        framed[1] = uint8_t(size);
        std::copy(q.begin(), q.end(), framed.begin() + 2);
        (void)c->write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
        size_t soas = 0;
        for (;;) {
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            uint8_t head[2];
            auto r = c->read_full(span<byte>(reinterpret_cast<byte*>(head), 2));
            if (!r || *r != 2) {
                break;
            }
            const size_t len = size_t(head[0]) << 8 | head[1];
            std::vector<uint8_t> in(len);
            r = c->read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len));
            if (!r || *r != len) {
                break;
            }
            got.push_back(read_reply(in.data(), len));
            soas += got.back().data(dns::type::soa).size();
            if (got.back().rcode != 0 || soas >= 2) {
                break;
            }
        }
        (void)c->close();
        return got;
    }

    // A message's TSIG: found, its MAC's size and its error
    struct Tsig {
        bool found = false;
        size_t mac_size = 0;
        uint16_t error = 0;
    };

    Tsig tsig_of(const Reply& r) {
        nd::TsigRecord t;
        Tsig out;
        if (nd::tsig_find(r.bytes.data(), r.bytes.size(), t) == nd::TsigFind::found) {
            out.found = true;
            out.mac_size = t.mac_size;
            out.error = t.error;
        }
        return out;
    }
}

// tsig_key::close() on the server's key while a signed transfer is being
// answered (DESIGN 1144): a message that cannot be signed is never sent
// unsigned as if it were. Closed before the third of four messages: the two
// signed ones go, then one NOTAUTH with an unsigned TSIG of error BADKEY
// (RFC 8945 §5.2.1, §5.3.2) ends the transfer, and on_error reports the
// close; closed before the first: the BADKEY alone. Before, the messages
// from the third on went out with no TSIG and NOERROR, the transfer
// completing unsigned (the result of the signing dropped)
TEST(DnsServerTsig, AKeyClosedMidTransferEndsItWithBadkey) {
    for (const int at : {2, 0}) {
        SCOPED_TRACE(at);
        dns::name_server ns;
        auto xfr = dns::tsig_key::generate("xfr.example.", dns::tsig_algorithm::hmac_sha256);
        auto client = dns::tsig_key::parse(xfr.to_string().as_string_view()).value();   // the client's own state of the key
        ns.transfer_keys = {xfr};
        ns.transfer_clients = net::ip_set("127.0.0.1");
        ns.put_zone(dyn_zone(2000));   // about 230 KB: four messages (SignedTransferToDig)
        std::atomic<int> reported{0};
        ns.on_error = [&](const sgcl::string& line) {
            if (str(line).find("BADKEY") != std::string::npos) {
                ++reported;
            }
        };
        Served s(ns);
        ASSERT_TRUE(s.ok());
        {
            // the control: the whole transfer, every message signed
            auto all = signed_axfr(s.port, client);
            ASSERT_EQ(all.size(), 4u);
            for (const auto& m : all) {
                EXPECT_EQ(m.rcode, 0);
                EXPECT_TRUE(tsig_of(m).found && tsig_of(m).mac_size == 32);
            }
        }
        HookedClose hook(xfr, at);
        auto got = signed_axfr(s.port, client);
        ASSERT_EQ(got.size(), size_t(at) + 1);
        for (int i = 0; i < at; ++i) {
            EXPECT_EQ(got[size_t(i)].rcode, 0);
            EXPECT_EQ(tsig_of(got[size_t(i)]).mac_size, 32u);   // HMAC-SHA256
        }
        const Reply& last = got.back();
        EXPECT_EQ(last.rcode, 9);   // NOTAUTH
        const Tsig t = tsig_of(last);
        EXPECT_TRUE(t.found);
        EXPECT_EQ(t.mac_size, 0u);
        EXPECT_EQ(t.error, 17);     // BADKEY
        EXPECT_TRUE(last.data(dns::type::soa).empty());
        EXPECT_EQ(reported.load(), 1);
    }
}

// The same for a single answer (ns_tsig_answer): a transfer signed by an
// update key is REFUSED, signed back; its key closed before that answer is
// signed, it is NOTAUTH with an unsigned BADKEY instead. Before: the REFUSED
// went out without a TSIG
TEST(DnsServerTsig, AKeyClosedBeforeASingleAnswerIsBadkey) {
    dns::name_server ns;
    auto upd = dns::tsig_key::generate("upd.example.");
    auto client = dns::tsig_key::parse(upd.to_string().as_string_view()).value();
    ns.update_keys = {upd};
    ns.transfer_keys = {dns::tsig_key::generate("xfr.example.")};
    ns.transfer_clients = net::ip_set("127.0.0.1");
    ns.put_zone(dyn_zone());
    ns.on_error = [](const sgcl::string&) {};
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto refused = signed_axfr(s.port, client);
    ASSERT_EQ(refused.size(), 1u);
    EXPECT_EQ(refused[0].rcode, 5);   // REFUSED, signed
    EXPECT_TRUE(tsig_of(refused[0]).mac_size > 0);
    HookedClose hook(upd, 0);
    auto got = signed_axfr(s.port, client);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].rcode, 9);
    EXPECT_TRUE(tsig_of(got[0]).found);
    EXPECT_EQ(tsig_of(got[0]).mac_size, 0u);
    EXPECT_EQ(tsig_of(got[0]).error, 17);
}

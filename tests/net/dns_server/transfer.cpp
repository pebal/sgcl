//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Zone transfers out (AXFR, RFC 5936; IXFR from the journal, RFC 1995) read
// by dig and by a secondary of ours; who may transfer; NOTIFY (RFC 1996)
// sent and taken; secondaries following their primary through serials,
// kept in a file across a restart, expired; catalog zones (RFC 9432); DNS
// UPDATE (RFC 2136) on a primary zone.
#include <src/net/dns_server/detail/transfer.h>
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/memory_meter.h>

#include <fstream>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    dns::zone big_zone(int n, uint32_t serial = 1) {
        std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h " + std::to_string(serial) + " 1 1 600 60\n@ 300 NS ns\nns 300 A 127.0.0.1\n";
        for (int i = 0; i < n; ++i) {
            text += "h" + std::to_string(i) + " 300 A 192.0.2." + std::to_string(i % 250 + 1) + "\n";
        }
        return dns::zone::parse(sgcl::string(text)).value();
    }

    template<class F>
    bool eventually(F f, std::chrono::milliseconds limit = 5000ms) {
        for (auto waited = 0ms; waited < limit; waited += 10ms) {
            if (f()) {
                return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return f();
    }

    std::vector<uint8_t> soa_authority(const char* origin, uint32_t serial) {
        std::vector<uint8_t> buf(600);
        nd::DnsWriter w(buf.data(), buf.size());
        nd::DnsName o;
        nd::dns_name_from_text(origin, o);
        w.record_begin(o, 6, 1, 0, false);
        w.name(o);
        w.name(o);
        w.u32(serial);
        for (int i = 0; i < 4; ++i) {
            w.u32(0);
        }
        w.record_end();
        buf.resize(w.size());
        return buf;
    }
}

TEST(DnsTransfer_Tests, AxfrReadByDig) {
    if (dig_path().empty()) {
        GTEST_SKIP() << "no dig";
    }
    dns::name_server ns;
    ns.transfer_clients = net::ip_set("127.0.0.1");
    dns::zone z = big_zone(10000);
    ns.put_zone(z);
    Served s(ns);
    ASSERT_TRUE(s.ok());
    std::string out = dig(s.port, {"+noall", "+answer", "+onesoa", "big.test.", "AXFR"});
    auto read = dns::zone::parse(sgcl::string(out), "big.test.");
    ASSERT_TRUE(read) << str(read.error().message());
    EXPECT_EQ(read->size(), z.size());
    EXPECT_EQ(str(read->to_string()), str(z.to_string()));
    EXPECT_EQ(s.ns.stats().transfers, 1u);
}

TEST(DnsTransfer_Tests, WhoMayTransfer) {
    dns::name_server ns;
    ns.put_zone(big_zone(3));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto refused = ask_tcp(s.port, {.name = "big.test.", .type = 252});
    EXPECT_EQ(refused.rcode, int(dns::refused));
    EXPECT_EQ(ask_udp(s.port, {.name = "big.test.", .type = 252}).rcode, int(dns::formerr));   // never over UDP
    EXPECT_EQ(ask_tcp(s.port, {.name = "other.test.", .type = 252}).rcode, int(dns::notauth));
    // a zone's notify list may
    dns::name_server listed;
    listed.put_zone(big_zone(3), {.notify = {"127.0.0.1:1"}});
    Served l(listed);
    auto ok = ask_tcp(l.port, {.name = "big.test.", .type = 252});
    EXPECT_EQ(ok.rcode, 0);
    EXPECT_EQ(ok.answer.answers.front().type, dns::type::soa);
    EXPECT_EQ(ok.answer.answers.back().type, dns::type::soa);
}

TEST(DnsTransfer_Tests, IxfrFromTheJournal) {
    dns::name_server ns;
    ns.transfer_clients = net::ip_set("127.0.0.1");
    dns::zone v1 = big_zone(5, 1);
    ns.put_zone(v1);
    dns::zone v2 = v1.apply({.remove = {rr("h0.big.test. A 192.0.2.1")}, .add = {rr("h9.big.test. 300 A 192.0.2.9")}}).value();
    ns.put_zone(v2);
    dns::zone v3 = v2.apply({.add = {rr("h10.big.test. 300 A 192.0.2.10")}}).value();
    ns.put_zone(v3);
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto soa = soa_authority("big.test.", 1);
    auto r = ask_tcp(s.port, {.name = "big.test.", .type = 251, .authority = soa, .authorities = 1});
    ASSERT_TRUE(r.ok);
    // RFC 1995 §4: SOA 3, then (SOA 1, removed, SOA 2, added), (SOA 2, SOA 3, added), SOA 3
    std::vector<std::string> seq;
    for (auto& x : r.answer.answers) {
        seq.push_back(str(to_string(x.type)) + (x.type == dns::type::soa ? " " + std::to_string(std::stoul(str(x.data).substr(str(x.data).find(' ', str(x.data).find(' ') + 1) + 1))) : ""));
    }
    EXPECT_EQ(seq, (std::vector<std::string>{"SOA 3", "SOA 1", "A", "SOA 2", "A", "SOA 2", "SOA 3", "A", "SOA 3"}));
    // up to date: the SOA alone; over UDP too
    auto now = soa_authority("big.test.", 3);
    EXPECT_EQ(ask_tcp(s.port, {.name = "big.test.", .type = 251, .authority = now, .authorities = 1}).answer.answers.size(), 1u);
    EXPECT_EQ(ask_udp(s.port, {.name = "big.test.", .type = 251, .authority = now, .authorities = 1}).answer.answers.size(), 1u);
    // behind, over UDP: TC; a serial not in the journal: the full zone
    EXPECT_TRUE(ask_udp(s.port, {.name = "big.test.", .type = 251, .authority = soa, .authorities = 1}).tc());
    // serial 0: older than 3 (RFC 1982), and the journal starts at 1 (a
    // serial 2^31 away, 0x80000000, would be newer than 3: the SOA alone)
    auto old = soa_authority("big.test.", 0);
    auto full = ask_tcp(s.port, {.name = "big.test.", .type = 251, .authority = old, .authorities = 1});
    EXPECT_EQ(full.answer.answers.size(), v3.size() + 1);
    if (!dig_path().empty()) {
        auto out = dig(s.port, {"+noall", "+answer", "big.test.", "IXFR=2"});
        EXPECT_EQ(lines(out).size(), 5u);   // SOA 3, SOA 2, SOA 3, A, SOA 3
    }
}

TEST(DnsTransfer_Tests, ASecondaryFollowsItsPrimary) {
    dns::name_server primary;
    primary.transfer_clients = net::ip_set("127.0.0.1");
    primary.put_zone(big_zone(20, 7));
    Served p(primary);
    ASSERT_TRUE(p.ok());
    dns::name_server secondary;
    Served s(secondary);
    ASSERT_TRUE(s.ok());
    auto r = secondary.put_secondary("big.test.", {.primaries = {sgcl::string(p.address())}});
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(secondary.find_zone("big.test.")->serial(), 7u);
    EXPECT_EQ(ask_udp(s.port, {.name = "h3.big.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.4"}));
    // the primary changes and notifies: the secondary transfers by IXFR
    dns::zone next = primary.find_zone("big.test.")->apply({.add = {rr("new.big.test. 300 A 192.0.2.200")}}).value();
    primary.put_zone(next, {.notify = {sgcl::string(s.address())}});
    EXPECT_TRUE(eventually([&] { return secondary.find_zone("big.test.")->serial() == 8; }));
    EXPECT_EQ(ask_udp(s.port, {.name = "new.big.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.200"}));
    // a NOTIFY from a stranger: REFUSED (its address is no primary: the test's is, so a zone the secondary does not have)
    auto stranger = ask_udp(s.port, {.name = "other.test.", .type = 6, .opcode = 4});
    EXPECT_EQ(stranger.rcode, int(dns::notauth));
    // a secondary with no primary that answers: the error, the zone SERVFAIL
    dns::name_server lonely;
    Served l(lonely);
    auto bad = lonely.put_secondary("gone.test.", {.primaries = {"127.0.0.1:1"}});
    EXPECT_FALSE(bad);
    EXPECT_EQ(ask_udp(l.port, {.name = "www.gone.test.", .type = 1}).rcode, int(dns::servfail));
    EXPECT_FALSE(lonely.find_zone("gone.test."));
    EXPECT_TRUE(lonely.erase_zone("gone.test."));
    // bad arguments
    EXPECT_FALSE(lonely.put_secondary("x.test.", {}));
    EXPECT_FALSE(lonely.put_secondary("x.test.", {.primaries = {"tls://"}}));
}

TEST(DnsTransfer_Tests, TheFileKeepsTheZoneAcrossARestart) {
    auto d = std::filesystem::temp_directory_path() / ("sgcl_secondary_" + std::to_string(::getpid()));
    std::filesystem::create_directories(d);
    std::string file = (d / "big.zone").string();
    {
        dns::name_server primary;
        primary.transfer_clients = net::ip_set("127.0.0.1");
        primary.put_zone(big_zone(5, 42));
        Served p(primary);
        dns::name_server secondary;
        ASSERT_TRUE(secondary.put_secondary("big.test.", {.primaries = {sgcl::string(p.address())}, .file = sgcl::string(file)}));
        secondary.close();
    }
    ASSERT_TRUE(std::filesystem::exists(file));
    // the primary gone: the file's version answers
    dns::name_server again;
    Served s(again);
    auto r = again.put_secondary("big.test.", {.primaries = {"127.0.0.1:1"}, .file = sgcl::string(file)});
    EXPECT_FALSE(r);   // the check of the primary failed...
    ASSERT_TRUE(again.find_zone("big.test."));   // ...but the zone is there
    EXPECT_EQ(again.find_zone("big.test.")->serial(), 42u);
    EXPECT_EQ(ask_udp(s.port, {.name = "h1.big.test.", .type = 1}).data(dns::type::a).size(), 1u);
    std::filesystem::remove_all(d);
}

TEST(DnsTransfer_Tests, CatalogZones) {
    dns::name_server primary;
    primary.transfer_clients = net::ip_set("127.0.0.1");
    primary.put_zone(dns::zone::parse(R"($ORIGIN catalog.invalid.
@ 0 SOA invalid. invalid. 1 3600 600 2147483646 0
@ 0 NS invalid.
version 0 TXT "2"
a1.zones 0 PTR one.test.
b2.zones 0 PTR two.test.
)").value());
    primary.put_zone(dns::zone("one.test.", {rr("www.one.test. 60 A 192.0.2.1")}));
    primary.put_zone(dns::zone("two.test.", {rr("www.two.test. 60 A 192.0.2.2")}));
    Served p(primary);
    ASSERT_TRUE(p.ok());
    dns::name_server secondary;
    Served s(secondary);
    ASSERT_TRUE(secondary.put_secondary("catalog.invalid.", {.primaries = {sgcl::string(p.address())}, .catalog = true}));
    EXPECT_TRUE(eventually([&] { return secondary.find_zone("one.test.") && secondary.find_zone("two.test."); }));
    EXPECT_EQ(ask_udp(s.port, {.name = "www.two.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.2"}));
    // a member taken out of the catalog: erased
    dns::zone next = primary.find_zone("catalog.invalid.")->apply({.remove = {rr("b2.zones.catalog.invalid. PTR two.test.")}}).value();
    primary.put_zone(next, {.notify = {sgcl::string(s.address())}});
    EXPECT_TRUE(eventually([&] { return !secondary.find_zone("two.test."); }));
    EXPECT_TRUE(secondary.find_zone("one.test."));
}

TEST(DnsTransfer_Tests, DnsUpdate) {
    dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    ns.put_zone(dns::zone::parse("$ORIGIN dyn.test.\n@ 60 SOA ns h 10 1 1 600 60\n@ 60 NS ns\nns 60 A 192.0.2.1\nold 60 A 192.0.2.5\n").value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // an update: the prerequisite "old exists", the A of new added, old's deleted
    std::vector<uint8_t> updates(1024);
    nd::DnsWriter w(updates.data(), updates.size());
    nd::DnsName zone, old_name, new_name;
    nd::dns_name_from_text("dyn.test.", zone);
    nd::dns_name_from_text("old.dyn.test.", old_name);
    nd::dns_name_from_text("new.dyn.test.", new_name);
    nd::DnsHeader h;
    h.id = 9;
    h.flags = 5 << 11;
    h.questions = 1;
    h.answers = 1;       // prerequisites
    h.authorities = 2;   // updates
    w.header(h);
    w.question(zone, 6, 1);
    w.record_begin(old_name, 255, 255, 0, false);   // class ANY, type ANY: the name is in use
    w.record_end();
    w.record_begin(new_name, 1, 1, 120, false);
    uint8_t a[4] = {192, 0, 2, 77};
    w.bytes(a, 4);
    w.record_end();
    w.record_begin(old_name, 255, 255, 0, false);   // class ANY, type ANY: delete every RRset of old
    w.record_end();
    updates.resize(w.size());
    auto u = net::udp::connect(sgcl::string(s.address())).value();
    (void)u.send(span<const byte>(reinterpret_cast<const byte*>(updates.data()), updates.size()));
    u.set_read_deadline(sgcl::clock::now() + 3s);
    std::vector<uint8_t> in(512);
    auto n = u.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
    ASSERT_TRUE(n);
    auto r = read_reply(in.data(), *n);
    EXPECT_EQ(r.rcode, 0);
    EXPECT_EQ(r.header.opcode(), 5);
    EXPECT_EQ(ns.find_zone("dyn.test.")->serial(), 11u);
    EXPECT_EQ(ask_udp(s.port, {.name = "new.dyn.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.77"}));
    EXPECT_EQ(ask_udp(s.port, {.name = "old.dyn.test.", .type = 1}).rcode, int(dns::nxdomain));
    // the same prerequisite again: old is gone, NXDOMAIN; nothing changed
    (void)u.send(span<const byte>(reinterpret_cast<const byte*>(updates.data()), updates.size()));
    n = u.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
    ASSERT_TRUE(n);
    EXPECT_EQ(read_reply(in.data(), *n).rcode, int(dns::nxdomain));
    EXPECT_EQ(ns.find_zone("dyn.test.")->serial(), 11u);
    (void)u.close();
    // a client not in update_clients: REFUSED
    dns::name_server closed;
    closed.put_zone(dns::zone("dyn.test.", {}));
    Served c(closed);
    auto cu = net::udp::connect(sgcl::string(c.address())).value();
    (void)cu.send(span<const byte>(reinterpret_cast<const byte*>(updates.data()), updates.size()));
    cu.set_read_deadline(sgcl::clock::now() + 3s);
    n = cu.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
    ASSERT_TRUE(n);
    EXPECT_EQ(read_reply(in.data(), *n).rcode, int(dns::refused));
    (void)cu.close();
}

TEST(DnsTransfer_Tests, TheTransferReader) {
    // AXFR: SOA, records, SOA; a record outside the zone, a second SOA of another serial: failures
    nd::NsTransferReader r;
    nd::dns_name_from_text("z.test.", r.origin);
    auto rec = [](const char* line) {
        auto x = dns::record::parse(sgcl::string(line)).value();
        nd::DnsParsedRecord p;
        std::string why;
        nd::dns_record_wire(x, nd::DnsName(), p.owner, p.rdata, why);
        p.type = uint16_t(x.type);
        p.ttl = x.ttl;
        return p;
    };
    EXPECT_EQ(r.record(rec("z.test. 60 SOA ns. h. 5 1 1 1 1")), nd::NsTransferReader::State::more);
    EXPECT_EQ(r.record(rec("a.z.test. 60 A 192.0.2.1")), nd::NsTransferReader::State::more);
    EXPECT_EQ(r.record(rec("z.test. 60 SOA ns. h. 5 1 1 1 1")), nd::NsTransferReader::State::done);
    EXPECT_EQ(r.records.size(), 2u);
    nd::NsTransferReader out;
    nd::dns_name_from_text("z.test.", out.origin);
    out.record(rec("z.test. 60 SOA ns. h. 5 1 1 1 1"));
    EXPECT_EQ(out.record(rec("a.other.test. 60 A 192.0.2.1")), nd::NsTransferReader::State::failed);
    nd::NsTransferReader first;
    nd::dns_name_from_text("z.test.", first.origin);
    EXPECT_EQ(first.record(rec("a.z.test. 60 A 192.0.2.1")), nd::NsTransferReader::State::failed);
    // IXFR: SOA 7, (SOA 5, -, SOA 6, +), (SOA 6, -, SOA 7, +), SOA 7
    nd::NsTransferReader ix;
    nd::dns_name_from_text("z.test.", ix.origin);
    ix.ixfr = true;
    ix.current_serial = 5;
    for (const char* l : {"z.test. 60 SOA ns. h. 7 1 1 1 1", "z.test. 60 SOA ns. h. 5 1 1 1 1", "a.z.test. 60 A 192.0.2.1", "z.test. 60 SOA ns. h. 6 1 1 1 1",
                          "b.z.test. 60 A 192.0.2.2", "z.test. 60 SOA ns. h. 6 1 1 1 1", "z.test. 60 SOA ns. h. 7 1 1 1 1", "c.z.test. 60 A 192.0.2.3"}) {
        EXPECT_EQ(ix.record(rec(l)), nd::NsTransferReader::State::more) << l;
    }
    EXPECT_EQ(ix.record(rec("z.test. 60 SOA ns. h. 7 1 1 1 1")), nd::NsTransferReader::State::done);
    EXPECT_FALSE(ix.full);
    ASSERT_EQ(ix.diffs.size(), 2u);
    EXPECT_EQ(ix.diffs[0].first.size(), 2u);    // SOA 5, a
    EXPECT_EQ(ix.diffs[0].second.size(), 2u);   // SOA 6, b
    EXPECT_EQ(ix.diffs[1].first.size(), 1u);    // SOA 6
    EXPECT_EQ(ix.diffs[1].second.size(), 2u);   // SOA 7, c
    // the records read are capped in all, IXFR's differences as AXFR's records
    // (NsTransferMaxRecords, a million; ten here): the eleventh refused. Before
    // (06acf9297) only AXFR's records were counted, past 50 million
    EXPECT_EQ(nd::NsTransferMaxRecords, 1000000u);
    nd::NsTransferReader capped;
    nd::dns_name_from_text("z.test.", capped.origin);
    capped.ixfr = true;
    capped.current_serial = 5;
    capped.max_records = 10;
    EXPECT_EQ(capped.record(rec("z.test. 60 SOA ns. h. 7 1 1 1 1")), nd::NsTransferReader::State::more);
    EXPECT_EQ(capped.record(rec("z.test. 60 SOA ns. h. 5 1 1 1 1")), nd::NsTransferReader::State::more);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(capped.record(rec("a.z.test. 60 A 192.0.2.1")), nd::NsTransferReader::State::more) << i;
    }
    EXPECT_EQ(capped.record(rec("a.z.test. 60 A 192.0.2.1")), nd::NsTransferReader::State::failed);
    EXPECT_NE(capped.error.find("past 10 records"), std::string::npos) << capped.error;
    // release gives back what was read (DESIGN 920): the records and the differences, their room too
    ix.release();
    EXPECT_TRUE(ix.diffs.empty());
    EXPECT_EQ(ix.diffs.capacity(), 0u);
    r.release();
    EXPECT_TRUE(r.records.empty());
    EXPECT_EQ(r.records.capacity(), 0u);
    r.release();   // twice, and on a reader that read nothing
    nd::NsTransferReader none;
    none.release();
    EXPECT_TRUE(none.records.empty());
}

namespace {
    // A primary that breaks off: to every request the first message of an
    // AXFR of the zone (up to 64 KB of the transfer, made once, its id the
    // request's), then the connection closed, before the transfer's end
    class BreakingPrimary {
    public:
        explicit BreakingPrimary(const dns::zone& z) {
            nd::DnsRequest q;
            q.qname = nd::ZoneAccess::data(z)->origin;
            q.qtype = 252;   // AXFR
            q.qclass = 1;
            nd::NsTransferWriter t(q);
            EXPECT_TRUE(nd::ns_write_full(t, *nd::ZoneAccess::data(z)));
            t.end();
            EXPECT_GT(t.messages.size(), 2u);
            const auto& m = t.messages[0];
            _first.assign(reinterpret_cast<const uint8_t*>(m.data()), reinterpret_cast<const uint8_t*>(m.data()) + m.size());
            _l = *net::tcp::listen("127.0.0.1:0");
            _port = _l.local_endpoint().port();
            _t = std::thread([this] {
                for (;;) {
                    auto c = _l.accept();
                    if (!c) {
                        return;
                    }
                    answer_first(*c);
                    (void)c->close();
                }
            });
        }

        ~BreakingPrimary() {
            (void)_l.close();
            _t.join();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

    private:
        void answer_first(net::connection& c) {
            sgcl::vector<byte> head(2);
            auto r = c.read_full(head.as_slice());
            if (!r || *r != 2) {
                return;
            }
            sgcl::vector<byte> q(size_t(uint8_t(head[0])) << 8 | uint8_t(head[1]));
            auto b = c.read_full(q.as_slice());
            if (!b || *b != q.size() || q.size() < 2) {
                return;
            }
            std::vector<uint8_t> m = _first;
            m[2] = uint8_t(q[0]);   // the request's id
            m[3] = uint8_t(q[1]);
            (void)c.write(span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size()));
        }

        std::vector<uint8_t> _first;   // framed: two bytes of length, the message
        net::listener _l;
        uint16_t _port = 0;
        std::thread _t;
    };
}

// A transfer that breaks off leaves nothing of what it read (DESIGN 920): the
// reader's records (about 300 B each, plain, and their vector's doublings)
// are given back by the refresh when the transfer fails, not when the reader
// is swept. Ten secondaries whose primary sends the first message of an AXFR
// of 20 000 records (some 1 800 records) and closes: the heap in use after
// them, against before, three attempts made first (the runtime's and the
// heap's own tables). Measured (Release, arm64): 0.4-1.0 MB kept, which a
// collection does not lower (the heap's, not a reader's); on the base
// (89c774d75) 13.0-13.3 MB, each failed reader's records kept until a
// collection found it, about 1.2 MB a transfer
TEST(DnsTransfer_Tests, ABrokenTransferGivesBackWhatItRead) {
    BreakingPrimary breaking(big_zone(20000, 7));
    dns::name_server secondary;
    Served s(secondary);
    ASSERT_TRUE(s.ok());
    auto attempt = [&] {
        auto r = secondary.put_secondary("big.test.", {.primaries = {sgcl::string(breaking.address())}});
        EXPECT_FALSE(r);
        EXPECT_TRUE(secondary.erase_zone("big.test."));
    };
    for (int i = 0; i < 3; ++i) {
        attempt();   // the runtime's and the server's own tables made once, the heap's caches warm
    }
    collector::force_collect(true);
    const size_t before = memory_meter::process_heap_in_use();
    for (int i = 0; i < 10; ++i) {
        attempt();
    }
    const size_t after = memory_meter::process_heap_in_use();
    const double kept = after > before ? double(after - before) : 0.0;
    std::printf("ten broken transfers: %.0f B of plain memory kept\n", kept);

    EXPECT_LT(kept, 3.0 * 1024 * 1024);   // ten readers' records are about 12 MB
}

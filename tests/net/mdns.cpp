//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Multicast DNS (RFC 6762) and DNS-SD (RFC 6763): net::mdns and
// net::dns_sd on the loopback interface alone, so that nothing leaves the
// machine. The messages read and written (canonical rdata, the QU and
// cache-flush bits, malformed input), the TXT record's rules (§6.4); our
// querier against our responder (a host's addresses, a service resolved,
// browsed, its subtypes, the types, withdrawn); two responders probing for
// one name, one after the other and at once (§8.2's tie-break), a peer of
// the test's that answers a probe with another address (§9); goodbye and
// a record left to expire (§10); the responder's known-answer suppression
// and legacy unicast answers (§7.1, §6.7), the querier's queries backing
// off with their known answers (§5.2, §7.1), a QU first query (§5.4);
// names under .local through net::dns; the boundaries; the cache keeping
// what a question wants (the shared engine also what passes, within
// MdnsUnwantedLimit and never at a question's cost), at most
// MdnsGroupLimit of a name and type and MdnsCacheLimit in all, in time
// linear in the records (the audit's net-dns 3), a record multicast at
// most once a second (§6, net-dns 4), a response that did not come with a
// TTL of 255 dropped and a probe so come not counted (§11, net-dns 5);
// and the system's mDNSResponder through dns-sd(1), both ways, where it is
// installed.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/common/refused_start.h>
#include <src/net/detail/mdns_engine.h>
#include <src/net/detail/mdns_message.h>
#include <src/net/detail/dns_message.h>
#include <src/net/mdns_state.h>
#include <tests/common/linearity.h>
#include <tests/common/sanitizer_slowdown.h>
#include <sgcl/io/exec.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/net.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace nd = sgcl::net::detail;
    using sgcl::net::mdns;
    namespace dns_sd = sgcl::net::dns_sd;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    net::network_interface loopback() {
        auto all = net::interfaces();
        EXPECT_TRUE(all.has_value());
        for (auto& i : *all) {
            if (i.loopback && i.up && i.multicast) {
                return i;
            }
        }
        ADD_FAILURE() << "no loopback interface able to multicast";
        return {};
    }

    // A lookup ends at its first answer: the default timeout is a net for an
    // answer that never comes (RULES, tests under load), not a
    // measure; a test of "nobody answered" passes its own
    mdns::options on_loopback(std::chrono::milliseconds timeout = 30000ms) {
        mdns::options o;
        o.interfaces.push_back(loopback());
        o.timeout = timeout;
        return o;
    }

    // A name of this run's own, so that two runs at once and the system's
    // responder never share one
    std::string unique(const std::string& base) {
        static std::atomic<int> n{0};
        return base + "-" + std::to_string(::getpid()) + "-" + std::to_string(n++);
    }

    nd::DnsName wire(const std::string& text) {
        nd::DnsName n;
        EXPECT_TRUE(nd::dns_name_from_text(text, n)) << text;
        return n;
    }

    // A peer of the test's on the loopback's group at 5353: raw messages
    // sent and read, as another host's responder or querier would
    struct Peer {
        net::udp::socket s;
        net::endpoint group;

        Peer() {
            auto lo = loopback();
            auto made = net::udp::listen_multicast("224.0.0.251:5353", lo);
            EXPECT_TRUE(made.has_value()) << (made ? "" : str(made.error().message()));
            s = *made;
            (void)s.set_multicast_ttl(255);
            group = net::endpoint(net::ip_address::v4(224, 0, 0, 251), 5353);
        }

        ~Peer() {
            (void)s.close();
        }

        void send(const std::vector<uint8_t>& m, const net::endpoint& to = {}) {
            auto r = s.send_to(std::as_bytes(std::span(m)), to.is_valid() ? to : group);
            EXPECT_TRUE(r.has_value());
        }

        // The next message that reads and satisfies `pick`, within `wait`
        // (a net where the message must come; an absence window passes its own)
        template<class F>
        std::optional<nd::MdnsMessage> next(F pick, std::chrono::milliseconds wait = 30000ms, net::endpoint* from = nullptr) {
            auto until = std::chrono::steady_clock::now() + wait;
            sgcl::vector<byte> buf(9000);
            for (;;) {
                auto left = until - std::chrono::steady_clock::now();
                if (left <= 0ms) {
                    return std::nullopt;
                }
                s.set_read_deadline(clock::now() + duration(std::chrono::duration_cast<std::chrono::nanoseconds>(left)));
                auto d = s.receive_from(buf);
                if (!d) {
                    return std::nullopt;
                }
                nd::MdnsMessage m;
                if (nd::mdns_read(reinterpret_cast<const uint8_t*>(buf.data()), d->size, m) && pick(m)) {
                    if (from) {
                        *from = d->from;
                    }
                    return m;
                }
            }
        }
    };

    std::vector<uint8_t> message(uint16_t id, uint16_t flags, const std::vector<nd::MdnsQuestion>& qs, const std::vector<nd::MdnsRecord>& answers,
                                 const std::vector<nd::MdnsRecord>& authorities = {}) {
        std::vector<uint8_t> buf(9000);
        nd::MdnsWriter w(buf.data(), buf.size(), id, flags);
        for (auto& q : qs) {
            EXPECT_TRUE(w.question(q.name, q.type, q.unicast));
        }
        for (auto& r : answers) {
            EXPECT_TRUE(w.record(0, r, r.ttl, r.unique && (flags & nd::DnsFlagResponse)));
        }
        for (auto& r : authorities) {
            EXPECT_TRUE(w.record(1, r, r.ttl, false));
        }
        buf.resize(w.finish());
        return buf;
    }

    nd::MdnsQuestion question(const std::string& name, uint16_t type, bool unicast = false) {
        nd::MdnsQuestion q;
        q.name = wire(name);
        q.type = type;
        q.unicast = unicast;
        return q;
    }

    nd::MdnsRecord a_record(const std::string& name, uint8_t last, uint32_t ttl = 120) {
        nd::MdnsRecord r;
        r.name = wire(name);
        r.type = nd::dns_type::a;
        r.unique = true;
        r.ttl = ttl;
        r.rdata = std::string{char(10), char(99), char(0), char(last)};
        return r;
    }

    nd::MdnsRecord ptr_record(const std::string& owner, const std::string& target, uint32_t ttl = 4500) {
        nd::MdnsRecord r;
        r.name = wire(owner);
        r.type = nd::dns_type::ptr;
        r.ttl = ttl;
        nd::mdns_append_name(r.rdata, wire(target));
        return r;
    }

    bool has_question(const nd::MdnsMessage& m, const std::string& name, uint16_t type) {
        auto n = wire(name);
        for (auto& qa : m.questions) {
            if (qa.type == type && m.question(qa).name == n) {
                return true;
            }
        }
        return false;
    }

    dns_sd::service web(const std::string& name, uint16_t port, const std::string& type = "_sgcl-test._tcp") {
        dns_sd::service s;
        s.name = sgcl::string(name);
        s.type = sgcl::string(type);
        s.port = port;
        s.txt = {{"path", "/api"}, {"v", "1"}};
        return s;
    }

    // The next event of a browser within `wait` (a net where the event must
    // come; an absence window passes its own)
    std::optional<dns_sd::event> next_event(const dns_sd::browser& b, std::chrono::milliseconds wait = 30000ms) {
        async::stop_source stop;
        stop.stop_after(wait);
        auto e = b.async_next(stop.token()).wait();
        if (!e) {
            return std::nullopt;
        }
        return *e;
    }
}

// --- the messages -------------------------------------------------------------

TEST(NetMdnsMessage_Tests, ReadAndWriteRoundTrip) {
    auto inst = ptr_record("_http._tcp.local.", "My Box._http._tcp.local.");
    nd::MdnsRecord srv;
    srv.name = wire("My Box._http._tcp.local.");
    srv.type = nd::dns_type::srv;
    srv.unique = true;
    srv.ttl = 120;
    nd::mdns_append_u16(srv.rdata, 0);
    nd::mdns_append_u16(srv.rdata, 0);
    nd::mdns_append_u16(srv.rdata, 8080);
    nd::mdns_append_name(srv.rdata, wire("box.local."));
    nd::MdnsRecord txt;
    txt.name = srv.name;
    txt.type = nd::dns_type::txt;
    txt.unique = true;
    txt.ttl = 4500;
    txt.rdata = nd::mdns_txt_rdata({"a=1", "flag"});
    auto bytes = message(7, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {question("box.local.", nd::dns_type::any, true)},
                         {inst, srv, txt, a_record("box.local.", 5)});
    nd::MdnsMessage m;
    ASSERT_TRUE(nd::mdns_read(bytes.data(), bytes.size(), m));
    EXPECT_EQ(m.header.id, 7);
    EXPECT_TRUE(m.is_response());
    ASSERT_EQ(m.questions.size(), 1u);
    EXPECT_TRUE(m.questions[0].unicast);
    EXPECT_EQ(m.questions[0].klass, nd::DnsClassIn);
    ASSERT_EQ(m.answers.size(), 4u);
    EXPECT_TRUE(m.same(m.answers[0], inst));
    EXPECT_FALSE(m.answers[0].unique);   // a PTR is shared: no cache-flush bit
    EXPECT_TRUE(m.same(m.answers[1], srv)); // the names compressed on the wire, canonical once read
    EXPECT_TRUE(m.answers[1].unique);
    EXPECT_TRUE(m.same(m.answers[2], txt));
    EXPECT_EQ(m.rdata(m.answers[3]).size(), 4u);
    EXPECT_TRUE(m.record(m.answers[1]).same(srv));   // made whole, the same
    EXPECT_LT(bytes.size(), 200u);       // compressed
    // the records read compare by their bytes whatever the case of a name's letters
    auto upper = ptr_record("_HTTP._tcp.LOCAL.", "My Box._http._tcp.local.");
    EXPECT_TRUE(upper.same(inst));
    // a record too big for the rest of the buffer: left out, the message cut there
    std::vector<uint8_t> small(60);
    nd::MdnsWriter w(small.data(), small.size(), 0, nd::DnsFlagResponse);
    EXPECT_TRUE(w.record(0, a_record("x.local.", 1), 120, true));
    EXPECT_FALSE(w.record(0, srv, 120, true));
    EXPECT_TRUE(w.record(0, a_record("x.local.", 2), 120, true));
    size_t n = w.finish();
    ASSERT_TRUE(nd::mdns_read(small.data(), n, m));
    EXPECT_EQ(m.answers.size(), 2u);
    // a question after a record is refused, a record of an earlier section too
    EXPECT_FALSE(w.question(wire("y.local."), 1, false));
}

TEST(NetMdnsMessage_Tests, MalformedInputIsRefused) {
    nd::MdnsMessage m;
    EXPECT_FALSE(nd::mdns_read(nullptr, 0, m));
    uint8_t header[12] = {0, 0, 0x84, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    EXPECT_FALSE(nd::mdns_read(header, 12, m));   // a question counted, none there
    header[5] = 0;
    EXPECT_TRUE(nd::mdns_read(header, 12, m));    // an empty response
    header[7] = 200;                              // 200 answers in no bytes
    EXPECT_FALSE(nd::mdns_read(header, 12, m));
    header[7] = 0;
    header[2] = 0x84 | 0x28;                      // opcode 5
    EXPECT_FALSE(nd::mdns_read(header, 12, m));
    // an A record of five bytes, a PTR whose name does not read
    auto good = message(0, nd::DnsFlagResponse, {}, {a_record("x.local.", 1)});
    auto bad = good;
    bad[bad.size() - 5] = 5;                      // rdlength 4 -> 5, past the end
    EXPECT_FALSE(nd::mdns_read(bad.data(), bad.size(), m));
    auto ptr = message(0, nd::DnsFlagResponse, {}, {ptr_record("a.local.", "b.local.")});
    ptr[ptr.size() - 2] = 0xFF;                   // the target's pointer made one pointing forward
    ptr[ptr.size() - 1] = 0xFF;
    EXPECT_FALSE(nd::mdns_read(ptr.data(), ptr.size(), m));
    auto cut = message(0, nd::DnsFlagResponse, {}, {ptr_record("a.local.", "b.local.")});
    cut.pop_back();                               // a message cut inside its last record
    EXPECT_FALSE(nd::mdns_read(cut.data(), cut.size(), m));
    // past 9000 bytes
    std::vector<uint8_t> big(9001, 0);
    EXPECT_FALSE(nd::mdns_read(big.data(), big.size(), m));
}

// --- the TXT record ------------------------------------------------------------

TEST(NetMdnsTxt_Tests, TheRecordAtItsBoundaries) {
    dns_sd::txt_record t;
    EXPECT_TRUE(t.empty());
    EXPECT_FALSE(t.contains("a"));
    EXPECT_FALSE(t.get("a").has_value());
    EXPECT_FALSE(t.remove("a"));
    t.set("Path", "/x");
    t.set("flag");
    t.set("empty", "");
    EXPECT_EQ(t.size(), 3u);
    EXPECT_EQ(str(*t.get("path")), "/x");           // keys without regard to case
    EXPECT_TRUE(t.contains("FLAG"));
    EXPECT_FALSE(t.get("flag").has_value());         // a key alone has no value
    ASSERT_TRUE(t.get("empty").has_value());
    EXPECT_EQ(str(*t.get("empty")), "");
    t.set("PATH", "/y");                             // set again: its place kept
    ASSERT_EQ(t.entries().size(), 3u);
    EXPECT_EQ(str(t.entries()[0]), "PATH=/y");
    auto keys = t.keys();
    ASSERT_EQ(keys.size(), 3u);
    EXPECT_EQ(str(keys[1]), "flag");
    t.set("bin", sgcl::string(std::string("a=b\0c", 5)));   // a value of any bytes, '=' among them
    EXPECT_EQ(t.get("bin")->size(), 5u);
    EXPECT_TRUE(t.remove("Flag"));
    EXPECT_EQ(t.size(), 3u);
    for (const char* bad : {"", "a=b", "tab\there", "\x7f"}) {
        SCOPED_TRACE(bad);
        EXPECT_THROW(t.set(bad, "v"), std::invalid_argument);
        EXPECT_THROW(t.set(bad), std::invalid_argument);
    }
    EXPECT_THROW(t.set("k", sgcl::string(std::string(254, 'v'))), std::invalid_argument);   // "k=" + 254: 256 bytes
    t.set("k", sgcl::string(std::string(253, 'v')));                                       // 255: the most
    EXPECT_EQ(t.get("k")->size(), 253u);
    dns_sd::txt_record u = {{"a", "1"}, {"b", "2"}};
    dns_sd::txt_record same = {{"a", "1"}, {"b", "2"}};
    EXPECT_TRUE(u == same);
    EXPECT_THROW((dns_sd::txt_record{{"", "1"}}), std::invalid_argument);
    dns_sd::txt_record moved = std::move(u);
    EXPECT_EQ(moved.size(), 2u);
}

TEST(NetMdnsTxt_Tests, TheWireRules) {
    std::vector<std::string> strings;
    ASSERT_TRUE(nd::mdns_txt_strings(std::string("\x03" "a=1" "\x00" "\x04" "=bad" "\x03" "A=2" "\x04" "flag", 19), strings));
    EXPECT_EQ(strings.size(), 5u);
    auto entries = nd::mdns_txt_entries(strings);
    // §6.4: the empty string and one starting with '=' dropped, the second "a" ignored
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0], "a=1");
    EXPECT_EQ(entries[1], "flag");
    EXPECT_FALSE(nd::mdns_txt_strings(std::string("\x05" "ab", 3), strings));   // a length past the end
    EXPECT_TRUE(nd::mdns_txt_strings(std::string(), strings));
    EXPECT_TRUE(strings.empty());
    EXPECT_EQ(nd::mdns_txt_rdata({}), std::string(1, '\0'));                  // §6.1: one empty string
    EXPECT_EQ(nd::mdns_txt_rdata({"k=v"}), std::string("\x03k=v"));
}

// --- querier and responder ---------------------------------------------------------

TEST(NetMdns_Tests, LookupTheRespondersHost) {
    auto o = on_loopback();
    std::string host = unique("sgcl-host");
    o.host = sgcl::string(host);
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value()) << str(r.error().message());
    EXPECT_EQ(str(r->host_name()), host + ".local.");
    auto found = mdns::lookup(sgcl::string(host), o);
    ASSERT_TRUE(found.has_value()) << str(found.error().message());
    std::set<std::string> got;
    for (auto& a : *found) {
        got.insert(str(a.to_string()));
    }
    EXPECT_TRUE(got.count("127.0.0.1")) << got.size();
    EXPECT_TRUE(got.count("::1"));
    EXPECT_TRUE((*found)[0].is_v4());             // IPv4's first
    // ".local" written or not, the task form, a trailing dot
    EXPECT_TRUE(mdns::lookup(sgcl::string(host + ".local"), o).has_value());
    EXPECT_TRUE(mdns::async_lookup(sgcl::string(host + ".local."), o).wait().has_value());
    // nobody of that name: not found after the timeout
    auto quick = on_loopback(300ms);
    auto t0 = std::chrono::steady_clock::now();
    auto none = mdns::lookup(sgcl::string(unique("nobody")), quick);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), net::errc::host_not_found);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 250ms);
    r->close();
    r->close();   // a second close: nothing
}

TEST(NetMdns_Tests, PublishResolveBrowseRemove) {
    auto o = on_loopback();
    o.host = sgcl::string(unique("sgcl-pub"));
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value());
    std::string type = "_" + std::to_string(::getpid() % 100000) + "a._tcp";
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value()) << str(b.error().message());
    auto s = web("Kitchen Display", 8080, type);
    s.subtypes = {sgcl::string("_kiosk")};
    auto name = r->publish(s);
    ASSERT_TRUE(name.has_value()) << str(name.error().message());
    EXPECT_EQ(str(*name), "Kitchen Display");
    auto e = next_event(*b);
    ASSERT_TRUE(e.has_value());
    EXPECT_TRUE(e->added);
    EXPECT_EQ(str(e->name), "Kitchen Display");
    EXPECT_EQ(str(e->type), type);
    EXPECT_EQ(str(e->domain), "local.");
    EXPECT_EQ(e->interface_index, loopback().index);
    auto found = dns_sd::resolve(e->name, e->type, o);
    ASSERT_TRUE(found.has_value()) << str(found.error().message());
    EXPECT_EQ(found->port, 8080);
    EXPECT_EQ(str(found->host), str(r->host_name()));
    EXPECT_EQ(str(*found->txt.get("path")), "/api");
    EXPECT_EQ(str(*found->txt.get("v")), "1");
    EXPECT_FALSE(found->addresses.empty());
    // the task form, the type with its domain
    auto again = dns_sd::async_resolve("Kitchen Display", sgcl::string(type + ".local."), o).wait();
    ASSERT_TRUE(again.has_value()) << str(again.error().message());
    EXPECT_EQ(again->port, 8080);
    auto services = r->services();
    ASSERT_EQ(services.size(), 1u);
    EXPECT_EQ(str(services[0].name), "Kitchen Display");
    // the subtype browsed
    auto sub = dns_sd::browse(sgcl::string("_kiosk._sub." + type), o);
    ASSERT_TRUE(sub.has_value()) << str(sub.error().message());
    auto se = next_event(*sub);
    ASSERT_TRUE(se.has_value());
    EXPECT_EQ(str(se->name), "Kitchen Display");
    EXPECT_EQ(str(se->type), type);
    sub->close();
    // the types of the link hold it: types() waits its whole timeout,
    // gathering, so the window stays short (the answer's delay is 20-120 ms,
    // §6), stretched under a sanitizer
    auto types = dns_sd::types(on_loopback(std::chrono::milliseconds(int64_t(1500 * sanitizer::slowdown))));
    ASSERT_TRUE(types.has_value());
    EXPECT_NE(std::find(types->begin(), types->end(), sgcl::string(type)), types->end());
    // withdrawn: the browser sees it go (its goodbye, a second later,
    // §10.1); without the goodbye the record's TTL of 75 minutes would keep
    // it past the event's net of 30 s, which tells the two apart (it was a
    // bound of 2.5 s: RULES, tests under load)
    EXPECT_TRUE(r->remove("Kitchen Display", sgcl::string(type)));
    EXPECT_FALSE(r->remove("Kitchen Display", sgcl::string(type)));
    auto gone = next_event(*b);
    ASSERT_TRUE(gone.has_value());
    EXPECT_FALSE(gone->added);
    EXPECT_EQ(str(gone->name), "Kitchen Display");
    EXPECT_TRUE(r->services().empty());
    b->close();
    auto closed = b->next();
    ASSERT_FALSE(closed.has_value());
    EXPECT_EQ(closed.error().code(), io::errc::closed);
    r->close();
}

// A first browse of its settings where the workers cannot start (DESIGN
// 1130): browse is noexcept, and the engine it starts (mdns_start's
// async::go of the links' readers and the timer) threw std::system_error
// through it before its QuietWakes scope, which ended the program (rule 5
// of async). Now the engine's tasks are queued for the workers' next start:
// the browse returns its browser, which finds the service once they run
TEST(NetMdns_Tests, AFirstBrowseWhereTheWorkersCannotStartQueuesItsEngine) {
    auto o = on_loopback();
    o.ipv6 = false;   // settings of this test alone: its browse starts the hub's engine for them
    std::string type = "_" + std::to_string(::getpid() % 100000) + "q._tcp";
    expected<dns_sd::browser, io::error> b = unexpected(io::error(io::errc::closed, "browse", sgcl::string()));
    {
        sgcl_test::RefusedStart refused;
        b = dns_sd::browse(sgcl::string(type), o);   // on eac2f8653 the program ended here
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the browse started nothing: the case was not reached";
    }
    ASSERT_TRUE(b.has_value()) << str(b.error().message());
    (void)async::scheduler::workers();
    o.host = sgcl::string(unique("sgcl-refused"));
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value());
    ASSERT_TRUE(r->publish(web("Refused Start", 8081, type)).has_value());
    auto e = next_event(*b);
    ASSERT_TRUE(e.has_value()) << "the browser's engine never ran";
    EXPECT_TRUE(e->added);
    EXPECT_EQ(str(e->name), "Refused Start");
    b->close();
}

// The locks of mDNS a destructor of the sweep takes (DESIGN 1145): a browser
// dropped unclosed dies in a sweep, and ~BrowserState takes its engine's
// lock (mdns_unsubscribe) and the hub's (mdns_release). An allocation of
// managed memory at the memory ceiling forces a full collection and waits
// for it; made under one of those locks, it waited for a sweep that waited
// for the lock: a deadlock. The hook (nd::mdns_alloc_test_hook) runs where
// the engine, a vector's room and a message are made, and there runs the
// collection such an allocation would force, on a thread of its own with a
// net of 30 s; held up by a lock, the child ends with 3. Each runs in a
// child of its own (EXPECT_EXIT), whose hub is empty
namespace {
    std::atomic<int> hook_collections{0};

    // The process's open descriptors (/dev/fd, the directory's own included)
    int open_fds() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }

    // A browser made on a thread of its own and held by a root alone until
    // the hook lets go of it: then reachable from nothing, and the
    // collection the hook runs is the one that finds it (the collector's
    // own cycles, which may run any time, cannot take it before)
    struct HeldBrowser {
        dns_sd::browser b;
    };

    sgcl::root_ptr<HeldBrowser>* held_browser = nullptr;

    void collect_or_end() {
        if (held_browser) {
            held_browser->reset();   // the browser dropped unclosed: its state waits for this collection's sweep
        }
        std::atomic<bool> done{false};
        std::thread t([&done] {
            sgcl::collector::force_collect(true);
            done = true;
        });
        for (int i = 0; i < 3000 && !done.load(); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (!done.load()) {
            std::fprintf(stderr, "a collection held up by a lock of mDNS\n");
            std::_Exit(3);   // the collector's thread waits for the lock for good: no way back
        }
        t.join();
        hook_collections.fetch_add(1);
    }

    // A browse made on a thread of its own, held until the hook drops it
    void browse_and_hold(const mdns::options& o, const std::string& type) {
        held_browser = new sgcl::root_ptr<HeldBrowser>();   // a child's: it ends with _Exit
        std::thread([&o, &type] {
            auto b = dns_sd::browse(sgcl::string(type), o);
            if (!b) {
                std::_Exit(5);
            }
            auto h = make_tracked<HeldBrowser>();
            h->b = *b;
            *held_browser = std::move(h);
        }).join();
    }

    // The hub's engine of the settings: its users and its inboxes (size and
    // room), read through an acquire of its own, which the count leaves out
    struct EngineCount {
        int users = -1;
        size_t inboxes = 0;
        size_t room = 0;
    };

    EngineCount engine_count(const mdns::options& o) {
        EngineCount out;
        auto e = nd::mdns_acquire(nd::mdns_settings(o.interfaces, o.ipv4, o.ipv6));   // the hub's, one user more for the count
        if (!e) {
            return out;
        }
        {
            std::lock_guard lock(nd::mdns_hub().m);
            out.users = (*e)->users - 1;
        }
        {
            std::lock_guard engine((*e)->m);
            out.inboxes = (*e)->inboxes.size();
            out.room = (*e)->inboxes.capacity();
        }
        nd::mdns_release(*e);
        return out;
    }
}

// An engine made for new settings while a dropped browser of other
// settings waits for the sweep: on 81e095ad4 mdns_acquire made it (mdns_start)
// under the hub's lock, and the child ended with 3
TEST(NetMdns_Tests, AnEngineIsMadeOutsideTheHubsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            auto x = on_loopback();
            x.ipv6 = false;   // the dropped browser's settings
            auto y = on_loopback();   // the new engine's: IPv4 and IPv6
            std::string type = "_" + std::to_string(::getpid() % 100000) + "h._tcp";
            auto kept = dns_sd::browse(sgcl::string(type), x);
            browse_and_hold(x, type);
            auto before = engine_count(x);
            if (!kept || before.users != 2) {
                std::fprintf(stderr, "browse %s users %d\n", kept ? "made" : str(kept.error().message()).c_str(), before.users);
                std::_Exit(4);
            }
            nd::mdns_alloc_test_hook.store(&collect_or_end);
            auto b = dns_sd::browse(sgcl::string(type), y);
            nd::mdns_alloc_test_hook.store(nullptr);
            // the collection ran, and in it the dropped browser let go of
            // its engine: the case was reached
            if (!b || hook_collections.load() < 1 || engine_count(x).users != 1) {
                std::_Exit(6);
            }
            kept->close();
            b->close();
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}

// A browse whose inbox needs a larger vector of the engine while a dropped
// browser of the same engine waits for the sweep: on 81e095ad4
// mdns_subscribe grew it under the engine's lock, and the child ended with 3
TEST(NetMdns_Tests, AnEnginesInboxesGrowOutsideItsLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            auto x = on_loopback();
            x.ipv6 = false;
            std::string type = "_" + std::to_string(::getpid() % 100000) + "g._tcp";
            auto b1 = dns_sd::browse(sgcl::string(type), x);
            browse_and_hold(x, type);
            auto b3 = dns_sd::browse(sgcl::string(type), x);
            auto b4 = dns_sd::browse(sgcl::string(type), x);
            auto before = engine_count(x);
            if (!b1 || !b3 || !b4 || before.users != 4 || before.inboxes != before.room) {
                std::fprintf(stderr, "users %d inboxes %zu room %zu\n", before.users, before.inboxes, before.room);
                std::_Exit(4);   // the vector not full: the case not reached
            }
            nd::mdns_alloc_test_hook.store(&collect_or_end);
            auto b5 = dns_sd::browse(sgcl::string(type), x);
            nd::mdns_alloc_test_hook.store(nullptr);
            auto after = engine_count(x);
            if (!b5 || hook_collections.load() < 1 || after.users != 4 || after.inboxes != 4) {
                std::fprintf(stderr, "collections %d users %d inboxes %zu\n", hook_collections.load(), after.users, after.inboxes);
                std::_Exit(6);
            }
            b1->close();
            b3->close();
            b4->close();
            b5->close();
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}

// An engine whose tasks cannot start (the workers' start refused, rule 5 of
// async): on 81e095ad4 mdns_start's first async::go threw std::system_error
// out of it, the engine's sockets left open and the later tasks never
// started. Now every task is queued, the engine stopped whole (its sockets
// closed at once, its tasks ending at the workers' next start) and the
// refusal is mdns_start's error
TEST(NetMdns_Tests, AnEngineWhoseTasksCannotStartIsStoppedWhole) {
    auto o = on_loopback();
    o.ipv6 = false;
    expected<tracked_ptr<nd::MdnsEngine>, io::error> e = unexpected(io::error(io::errc::closed, "mdns", sgcl::string()));
    {
        sgcl_test::RefusedStart refused;
        const int before = open_fds();
        e = nd::mdns_start(nd::mdns_settings(o.interfaces, o.ipv4, o.ipv6));   // on 81e095ad4 it threw here
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the engine started nothing: the case was not reached";
        EXPECT_EQ(open_fds(), before) << "a socket of the engine left open";
    }
    ASSERT_FALSE(e.has_value());
    EXPECT_EQ(e.error().code(), std::errc::resource_unavailable_try_again);
    (void)async::scheduler::workers();
    // the tasks queued meanwhile ran at that start and ended: a browse
    // of the same settings starts its own engine and works
    std::string type = "_" + std::to_string(::getpid() % 100000) + "w._tcp";
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value()) << str(b.error().message());
    b->close();
}

TEST(NetMdns_Tests, ASecondResponderOfTheSameServiceIsRenamed) {
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "b._tcp";
    auto first = dns_sd::publish(web("Printer", 631, type), o);
    ASSERT_TRUE(first.has_value()) << str(first.error().message());
    auto second = dns_sd::publish(web("Printer", 632, type), o);   // another port: a conflicting SRV
    ASSERT_TRUE(second.has_value());
    auto s1 = first->services(), s2 = second->services();
    ASSERT_EQ(s1.size(), 1u);
    ASSERT_EQ(s2.size(), 1u);
    EXPECT_EQ(str(s1[0].name), "Printer");
    EXPECT_EQ(str(s2[0].name), "Printer (2)");
    auto r1 = dns_sd::resolve("Printer", sgcl::string(type), o);
    auto r2 = dns_sd::resolve("Printer (2)", sgcl::string(type), o);
    ASSERT_TRUE(r1.has_value());
    ASSERT_TRUE(r2.has_value());
    EXPECT_EQ(r1->port, 631);
    EXPECT_EQ(r2->port, 632);
    // the same service again on a third: identical records are no conflict? another
    // port again: "(3)"
    auto third = dns_sd::publish(web("Printer", 633, type), o);
    ASSERT_TRUE(third.has_value());
    EXPECT_EQ(str(third->services()[0].name), "Printer (3)");
    first->close();
    second->close();
    third->close();
}

TEST(NetMdns_Tests, SimultaneousProbesAreTieBroken) {
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "c._tcp";
    auto x = async::spawn(dns_sd::async_publish(web("Speaker", 7000, type), o));
    auto y = async::spawn(dns_sd::async_publish(web("Speaker", 7001, type), o));
    auto rx = x.wait();
    auto ry = y.wait();
    ASSERT_TRUE(rx.has_value());
    ASSERT_TRUE(ry.has_value());
    std::set<std::string> names = {str(rx->services()[0].name), str(ry->services()[0].name)};
    EXPECT_EQ(names, (std::set<std::string>{"Speaker", "Speaker (2)"}));
    // §8.2: the lexicographically later records win: the port 7001's SRV
    auto& winner = ry->services()[0].name == "Speaker" ? *ry : *rx;
    EXPECT_EQ(winner.services()[0].port, 7001);
    rx->close();
    ry->close();
}

TEST(NetMdns_Tests, APeerHoldingTheHostNameRenamesIt) {
    Peer peer;
    std::string host = unique("sgcl-taken");
    std::string fqdn = host + ".local.";
    // the peer answers every probe of the name with an address of its own
    std::atomic<bool> done{false};
    sgcl::thread answering([&] {
        while (!done) {
            auto m = peer.next([&](const nd::MdnsMessage& m) { return !m.is_response() && has_question(m, fqdn, nd::dns_type::any); }, 200ms);
            if (m) {
                peer.send(message(0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {}, {a_record(fqdn, 77)}));
            }
        }
    });
    auto o = on_loopback();
    o.host = sgcl::string(host);
    auto r = mdns::responder::start(o);
    done = true;
    answering.join();
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(str(r->host_name()), host + "-2.local.");
    r->close();
}

TEST(NetMdns_Tests, GoodbyeAndCacheExpiry) {
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "d._tcp";
    std::string owner = type + ".local.";
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value());
    Peer peer;
    // a record of two seconds, never refreshed: gone not before its two
    // seconds, counted from before it was sent (from the event of its
    // coming, a slow machine's late event left less than that)
    auto t0 = std::chrono::steady_clock::now();
    peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Short Lived." + owner, 2)}));
    auto added = next_event(*b);
    ASSERT_TRUE(added.has_value());
    EXPECT_TRUE(added->added);
    EXPECT_EQ(str(added->name), "Short Lived");
    auto expired = next_event(*b);
    ASSERT_TRUE(expired.has_value());
    EXPECT_FALSE(expired->added);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 1500ms);
    // the querier asked for it again before it ended (80% of its TTL: refresh)
    // a goodbye: gone a second later (§10.1)
    peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Bye." + owner, 4500)}));
    auto bye_added = next_event(*b);
    ASSERT_TRUE(bye_added.has_value());
    EXPECT_EQ(str(bye_added->name), "Bye");
    t0 = std::chrono::steady_clock::now();
    peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Bye." + owner, 0)}));
    // a goodbye ignored is no event at all (its TTL 4500 s): 30 s a net,
    // not a bound of 2.5 s (RULES, tests under load)
    auto bye = next_event(*b, 30000ms);
    ASSERT_TRUE(bye.has_value());
    EXPECT_FALSE(bye->added);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 800ms);   // a second later, not at once
    // a response from a port other than 5353 is ignored (§6)
    auto other = net::udp::bind("127.0.0.1:0");
    ASSERT_TRUE(other.has_value());
    ASSERT_TRUE(other->set_multicast_interface(loopback()).has_value());
    auto m = message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Spoof." + owner, 4500)});
    (void)other->send_to(std::as_bytes(std::span(m)), peer.group);
    EXPECT_FALSE(next_event(*b, 700ms).has_value());
    b->close();
}

TEST(NetMdns_Tests, KnownAnswersAndLegacyUnicast) {
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "e._tcp";
    auto r = dns_sd::publish(web("Camera", 554, type), o);
    ASSERT_TRUE(r.has_value());
    std::string owner = type + ".local.";
    std::string instance = "Camera." + owner;
    // a one-shot query from a port of its own: a unicast answer to it, its id
    // and question echoed, no TTL past 10 s, no cache-flush bit (§6.7)
    auto q = net::udp::bind("127.0.0.1:0");
    ASSERT_TRUE(q.has_value());
    ASSERT_TRUE(q->set_multicast_interface(loopback()).has_value());
    auto ask = message(0x1234, 0, {question(owner, nd::dns_type::ptr)}, {});
    auto group = net::endpoint(net::ip_address::v4(224, 0, 0, 251), 5353);
    ASSERT_TRUE(q->send_to(std::as_bytes(std::span(ask)), group).has_value());
    sgcl::vector<byte> buf(9000);
    q->set_read_deadline(clock::now() + 30 * second);   // a net, not a measure
    nd::MdnsMessage m;
    bool answered = false;
    for (int i = 0; i < 10 && !answered; ++i) {
        auto d = q->receive_from(buf);
        ASSERT_TRUE(d.has_value()) << str(d.error().message());
        if (!nd::mdns_read(reinterpret_cast<const uint8_t*>(buf.data()), d->size, m) || m.header.id != 0x1234) {
            continue;
        }
        answered = true;
        EXPECT_EQ(d->from.port(), 5353);
        ASSERT_EQ(m.questions.size(), 1u);
        EXPECT_TRUE(m.question(m.questions[0]).name == wire(owner));
        ASSERT_FALSE(m.answers.empty());
        for (auto& a : m.answers) {
            EXPECT_LE(a.ttl, 10u);
            EXPECT_FALSE(a.unique);
        }
        bool srv_additional = false;
        for (auto& a : m.additionals) {
            EXPECT_LE(a.ttl, 10u);
            srv_additional = srv_additional || a.type == nd::dns_type::srv;
        }
        EXPECT_TRUE(srv_additional);   // DNS-SD §12: the PTR's SRV beside it
    }
    EXPECT_TRUE(answered);
    // the same with the answer known: no answer (§7.1)
    auto known = message(0x2345, 0, {question(owner, nd::dns_type::ptr)}, {ptr_record(owner, instance, 4500)});
    ASSERT_TRUE(q->send_to(std::as_bytes(std::span(known)), group).has_value());
    q->set_read_deadline(clock::now() + 800 * millisecond);
    bool any = false;
    for (;;) {
        auto d = q->receive_from(buf);
        if (!d) {
            break;
        }
        any = any || (nd::mdns_read(reinterpret_cast<const uint8_t*>(buf.data()), d->size, m) && m.header.id == 0x2345);
    }
    EXPECT_FALSE(any);
    // a known answer of less than half the TTL does not count
    auto stale = message(0x3456, 0, {question(owner, nd::dns_type::ptr)}, {ptr_record(owner, instance, 100)});
    ASSERT_TRUE(q->send_to(std::as_bytes(std::span(stale)), group).has_value());
    q->set_read_deadline(clock::now() + 30 * second);   // a net, not a measure
    bool fresh = false;
    for (int i = 0; i < 10 && !fresh; ++i) {
        auto d = q->receive_from(buf);
        if (!d) {
            break;
        }
        fresh = nd::mdns_read(reinterpret_cast<const uint8_t*>(buf.data()), d->size, m) && m.header.id == 0x3456;
    }
    EXPECT_TRUE(fresh);
    r->close();
}

TEST(NetMdns_Tests, ContinuousQueriesBackOffWithKnownAnswers) {
    Peer peer;
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "f._tcp";
    std::string owner = type + ".local.";
    auto t0 = std::chrono::steady_clock::now();
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value());
    auto is_ours = [&](const nd::MdnsMessage& m) { return !m.is_response() && has_question(m, owner, nd::dns_type::ptr); };
    // Each query is read not before its time, counted from t0, taken before
    // the browse began: the first 20-120 ms in (§5.2), the second a second
    // after it, the third two seconds after that. Only "not before" is
    // asserted, from t0: a slow machine reads a query late, never early
    // (gaps between two reads, or an upper bound on the first, could fail
    // there: RULES, tests under load); the waits are nets of 30 s
    auto first = peer.next(is_ours);
    ASSERT_TRUE(first.has_value());
    auto at1 = std::chrono::steady_clock::now() - t0;
    EXPECT_GE(at1, 15ms);    // §5.2: 20-120 ms first
    EXPECT_TRUE(first->answers.empty());
    // an answer comes: the next query lists it as known
    peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Lamp." + owner, 4500)}));
    auto e = next_event(*b);
    ASSERT_TRUE(e.has_value());
    auto second = peer.next(is_ours);
    ASSERT_TRUE(second.has_value());
    auto at2 = std::chrono::steady_clock::now() - t0;
    ASSERT_EQ(second->answers.size(), 1u);
    EXPECT_TRUE(second->same(second->answers[0], ptr_record(owner, "Lamp." + owner)));
    auto third = peer.next(is_ours);
    ASSERT_TRUE(third.has_value());
    auto at3 = std::chrono::steady_clock::now() - t0;
    // a second, then two: at least 20 ms + 1 s, and 20 ms + 3 s, from t0
    EXPECT_GE(at2, 815ms);
    EXPECT_GE(at3, 2515ms);
    b->close();
}

TEST(NetMdns_Tests, AFirstQueryAsksForUnicast) {
    Peer peer;
    auto o = on_loopback();
    std::string host = unique("sgcl-qu");
    o.host = sgcl::string(host);
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value());
    auto ask = on_loopback();
    ask.unicast_response = true;
    std::string fqdn = host + ".local.";
    auto looked = async::spawn(mdns::async_lookup(sgcl::string(host), ask));
    auto q = peer.next([&](const nd::MdnsMessage& m) { return !m.is_response() && has_question(m, fqdn, nd::dns_type::a); });
    ASSERT_TRUE(q.has_value());
    EXPECT_TRUE(q->questions[0].unicast);
    auto found = looked.wait();
    EXPECT_TRUE(found.has_value()) << str(found.error().message());
    r->close();
}

TEST(NetMdns_Tests, LocalNamesThroughDns) {
    auto o = on_loopback();
    std::string host = unique("sgcl-dns");
    o.host = sgcl::string(host);
    std::string type = "_" + std::to_string(::getpid() % 100000) + "g._tcp";
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value());
    ASSERT_TRUE(r->publish(web("Via Dns", 9000, type)).has_value());
    // net::dns's own resolver sends a name under .local to multicast DNS
    // (every interface by default; the loopback alone here, so that nothing
    // leaves the machine)
    nd::mdns_default_interfaces().push_back(loopback());
    struct Restore {
        ~Restore() {
            nd::mdns_default_interfaces().clear();
        }
    } restore;
    net::dns::options d;
    d.timeout = 30s;   // ends at the answer: a net, not a measure
    auto ips = net::dns::lookup(sgcl::string(host + ".local"), d);
    ASSERT_TRUE(ips.has_value()) << str(ips.error().message());
    bool loop = false;
    for (auto& a : *ips) {
        loop = loop || a.is_loopback();
    }
    EXPECT_TRUE(loop);
    auto srv = net::dns::lookup_srv("", "", sgcl::string("Via Dns." + type + ".local"), d);
    ASSERT_TRUE(srv.has_value()) << str(srv.error().message());
    EXPECT_EQ((*srv)[0].port, 9000);
    auto txt = net::dns::lookup_txt(sgcl::string("Via Dns." + type + ".local"), d);
    ASSERT_TRUE(txt.has_value());
    EXPECT_EQ(str((*txt)[0]), "path=/apiv=1");
    net::dns::options quick;
    quick.timeout = 300ms;
    auto none = net::dns::lookup_mx(sgcl::string(unique("nobody") + ".local"), quick);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), net::errc::host_not_found);
    r->close();
}

TEST(NetMdns_Tests, TheOneLineFormOfPublish) {
    // every interface by default: the loopback alone here
    nd::mdns_default_interfaces().push_back(loopback());
    struct Restore {
        ~Restore() {
            nd::mdns_default_interfaces().clear();
        }
    } restore;
    std::string type = "_" + std::to_string(::getpid() % 100000) + "k._tcp";
    auto r = dns_sd::publish("One Line", sgcl::string(type), 4242, {{"k", "v"}});
    ASSERT_TRUE(r.has_value()) << str(r.error().message());
    auto found = dns_sd::resolve("One Line", sgcl::string(type));
    ASSERT_TRUE(found.has_value()) << str(found.error().message());
    EXPECT_EQ(found->port, 4242);
    EXPECT_EQ(str(*found->txt.get("k")), "v");
    auto plain = dns_sd::publish("Plain", sgcl::string(type), 1);   // no TXT: one empty string (§6.1)
    ASSERT_TRUE(plain.has_value());
    auto p = dns_sd::resolve("Plain", sgcl::string(type));
    ASSERT_TRUE(p.has_value());
    EXPECT_TRUE(p->txt.empty());
    EXPECT_EQ(dns_sd::publish("", sgcl::string(type), 1).error().code(), std::errc::invalid_argument);
    r->close();
    plain->close();
}

TEST(NetMdns_Tests, Boundaries) {
    auto o = on_loopback(300ms);
    // a browse of a type that is no type
    for (const char* bad : {"", "_http", "http._tcp", "_http._sctp", "_x._sub", "_toolongservicename16._tcp", "_a b._tcp"}) {
        SCOPED_TRACE(bad);
        auto b = dns_sd::browse(bad, o);
        ASSERT_FALSE(b.has_value());
        EXPECT_EQ(b.error().code(), std::errc::invalid_argument);
    }
    // resolve: nobody, a bad name, a stop
    auto none = dns_sd::resolve("Nobody", "_http._tcp", o);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), net::errc::host_not_found);
    EXPECT_EQ(dns_sd::resolve("", "_http._tcp", o).error().code(), std::errc::invalid_argument);
    EXPECT_EQ(dns_sd::resolve(sgcl::string(std::string(64, 'x')), "_http._tcp", o).error().code(), std::errc::invalid_argument);
    async::stop_source stop;
    stop.request_stop();
    auto stopped = dns_sd::async_resolve("Nobody", "_http._tcp", on_loopback(5000ms), stop.token()).wait();
    ASSERT_FALSE(stopped.has_value());
    EXPECT_EQ(stopped.error().code(), std::errc::operation_canceled);
    auto lstop = mdns::async_lookup("nobody-at-all", on_loopback(5000ms), stop.token()).wait();
    ASSERT_FALSE(lstop.has_value());
    EXPECT_EQ(lstop.error().code(), std::errc::operation_canceled);
    EXPECT_EQ(mdns::lookup("", o).error().code(), net::errc::host_not_found);
    // a browser's next with a stop
    auto b = dns_sd::browse(sgcl::string("_" + std::to_string(::getpid() % 100000) + "h._tcp"), o);
    ASSERT_TRUE(b.has_value());
    async::stop_source soon;
    soon.stop_after(100ms);
    auto n = b->async_next(soon.token()).wait();
    ASSERT_FALSE(n.has_value());
    EXPECT_EQ(n.error().code(), std::errc::operation_canceled);
    dns_sd::browser copy = *b;   // a copy is the same browse
    EXPECT_TRUE(copy == *b);
    copy.close();
    EXPECT_EQ(b->next().error().code(), io::errc::closed);
    b->close();   // twice: nothing
    // empty handles
    EXPECT_FALSE(dns_sd::browser());
    EXPECT_FALSE(mdns::responder());
    // a responder: a bad host name, a bad service
    auto bad_host = on_loopback();
    bad_host.host = "a.b";
    EXPECT_EQ(mdns::responder::start(bad_host).error().code(), std::errc::invalid_argument);
    auto ro = on_loopback();
    ro.host = sgcl::string(unique("sgcl-bounds"));
    auto r = mdns::responder::start(ro);
    ASSERT_TRUE(r.has_value());
    for (auto s : {web("", 1), web("x", 1, "_http"), web(std::string(64, 'n'), 1)}) {
        auto p = r->publish(s);
        ASSERT_FALSE(p.has_value());
        EXPECT_EQ(p.error().code(), std::errc::invalid_argument);
    }
    auto sub = web("Sub", 1, "_http._tcp");
    sub.subtypes = {sgcl::string("nounderscore")};
    EXPECT_EQ(r->publish(sub).error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(r->remove("never", "_http._tcp"));
    mdns::responder same = *r;
    EXPECT_TRUE(same == *r);
    r->close();
    auto after = same.publish(web("Late", 1, "_http._tcp"));
    ASSERT_FALSE(after.has_value());
    EXPECT_EQ(after.error().code(), io::errc::closed);
    // an interface that cannot multicast: none joined
    net::network_interface fake;
    fake.name = "nonexistent0";
    fake.index = 9999;
    mdns::options nowhere;
    nowhere.interfaces.push_back(fake);
    EXPECT_FALSE(mdns::responder::start(nowhere).has_value());
}

// --- the system's responder ------------------------------------------------------

namespace {
    bool have_dns_sd() {
        return ::access("/usr/bin/dns-sd", X_OK) == 0 && ::access(sgcl_test::capped_perl(), X_OK) == 0;
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    struct DnsSd {
        io::command cmd;
        std::string log;
        bool started = false;
        std::chrono::steady_clock::time_point born = std::chrono::steady_clock::now();

        // Whether its cap of 60 s can have ended it: only once it has run that long
        // (a dropped query, counted by the test that asks)
        bool past_cap() const {
            return std::chrono::steady_clock::now() - born >= std::chrono::seconds(60);
        }

        // dns-sd runs until it is stopped: started under a time cap of 60 s
        // (tests/common/capped_run.h), whose wrapper also ends it within a
        // second when the test process dies first; stopped by SIGTERM to
        // the wrapper, which kills dns-sd's group
        static sgcl::vector<sgcl::string> capped(sgcl::vector<sgcl::string> args) {
            sgcl::vector<sgcl::string> all;
            for (const std::string& w : sgcl_test::capped_arguments(60)) {
                all.push_back(sgcl::string(w));
            }
            all.push_back("/usr/bin/dns-sd");
            for (auto& a : args) {
                all.push_back(a);
            }
            return all;
        }

        explicit DnsSd(sgcl::vector<sgcl::string> args)
        : cmd(sgcl::string(sgcl_test::capped_perl()), capped(std::move(args))) {
            static std::atomic<int> n{0};
            log = (sgcl_test::temp_root() / ("sgcl_dnssd_" + std::to_string(::getpid()) + "_" + std::to_string(n++) + ".log")).string();
            auto f = io::create(sgcl::string(log));
            if (f) {
                cmd.out = *f;
                cmd.err = *f;
                started = (bool)cmd.start();
                (void)f->close();
            }
        }

        // The line awaited, or "" after wait: a net for a dns-sd that never
        // writes it (RULES, tests under load), not a measure
        std::string wait_for(const std::string& what, std::chrono::milliseconds wait = 30000ms) {
            for (auto until = std::chrono::steady_clock::now() + wait; std::chrono::steady_clock::now() < until;) {
                std::string s = slurp(log);
                if (s.find(what) != std::string::npos) {
                    return s;
                }
                std::this_thread::sleep_for(20ms);
            }
            return "";
        }

        ~DnsSd() {
            if (started) {
                (void)cmd.process.signal(SIGTERM);   // the wrapper kills dns-sd's group and ends
                (void)cmd.wait();
            }
            std::error_code e;
            std::filesystem::remove(log, e);
        }
    };
}

// The service registered with dns-sd -R (mDNSResponder, which answers on
// the loopback too): browsed and resolved by ours on the loopback
TEST(NetMdnsInterop_Tests, OursFindWhatDnsSdRegisters) {
    if (!have_dns_sd()) {
        GTEST_SKIP() << "no dns-sd (macOS's mDNSResponder is the peer)";
    }
    std::string type = "_" + std::to_string(::getpid() % 100000) + "i._tcp";
    std::string name = "SGCL Interop " + std::to_string(::getpid());
    DnsSd reg({"-R", sgcl::string(name), sgcl::string(type), "local", "4321", "path=/x", "flag"});
    ASSERT_TRUE(reg.started);
    ASSERT_FALSE(reg.wait_for("registered").empty()) << slurp(reg.log);
    auto o = on_loopback();
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value());
    auto e = next_event(*b);
    ASSERT_TRUE(e.has_value());
    EXPECT_TRUE(e->added);
    EXPECT_EQ(str(e->name), name);
    auto s = dns_sd::resolve(e->name, e->type, o);
    ASSERT_TRUE(s.has_value()) << str(s.error().message());
    EXPECT_EQ(s->port, 4321);
    EXPECT_EQ(str(*s->txt.get("path")), "/x");
    EXPECT_TRUE(s->txt.contains("flag"));
    EXPECT_FALSE(s->addresses.empty());
    b->close();
}

// Ours published on the loopback: browsed and resolved by dns-sd -B and -L
TEST(NetMdnsInterop_Tests, DnsSdFindsWhatOursPublish) {
    if (!have_dns_sd()) {
        GTEST_SKIP() << "no dns-sd (macOS's mDNSResponder is the peer)";
    }
    std::string type = "_" + std::to_string(::getpid() % 100000) + "j._tcp";
    std::string name = "Ours " + std::to_string(::getpid());
    auto o = on_loopback();
    o.host = sgcl::string(unique("sgcl-interop"));
    auto s = web(name, 5555, type);
    s.txt = {{"k", "v"}};
    auto r = dns_sd::publish(s, o);
    ASSERT_TRUE(r.has_value());
    {
        DnsSd browse({"-B", sgcl::string(type), "local"});
        auto out = browse.wait_for(name);
        EXPECT_FALSE(out.empty()) << slurp(browse.log);
        EXPECT_NE(out.find("Add"), std::string::npos);
    }
    {
        DnsSd lookup({"-L", sgcl::string(name), sgcl::string(type), "local"});
        auto out = lookup.wait_for("k=v");
        EXPECT_FALSE(out.empty()) << slurp(lookup.log);
        EXPECT_NE(out.find(str(r->host_name()) + ":5555"), std::string::npos) << out;
    }
    r->close();
}

// The forms of a publication dns-sd(1) reads as written (RFC 6763): an
// instance name of spaces and text past ASCII (§4.1.1: UTF-8, any byte but
// a control); a TXT record of several keys, a value of binary bytes, an
// empty value and a key alone (§6.4, §6.5), read by `dns-sd -Q` as the
// record's bytes, which are each entry with its length before it (§6.1) in
// the order set; a subtype (§7.1) browsed by `dns-sd -B type,_sub`; the
// goodbye of close() (RFC 6762 §10.1) seen by a browse as the instance gone
TEST(NetMdnsInterop_Tests, DnsSdReadsTheFormsOursWrite) {
    if (!have_dns_sd()) {
        GTEST_SKIP() << "no dns-sd (macOS's mDNSResponder is the peer)";
    }
    std::string type = "_" + std::to_string(::getpid() % 100000) + "f._tcp";
    std::string name = "Zażółć Ünïcode Name " + std::to_string(::getpid());
    auto o = on_loopback();
    o.host = sgcl::string(unique("sgcl-forms"));
    auto s = web(name, 5557, type);
    s.txt = dns_sd::txt_record();
    s.txt.set("path", "/a b");
    s.txt.set("bin", std::string_view("\x00\x01\x7F\x80\xFF", 5));
    s.txt.set("empty", "");
    s.txt.set(sgcl::string("flag"));
    s.subtypes = {sgcl::string("_sub1")};
    // the record's bytes (§6.1), as dns-sd prints them: "N bytes: XX XX ..."
    const std::string entries[] = {"path=/a b", std::string("bin=\x00\x01\x7F\x80\xFF", 9), "empty=", "flag"};
    std::string rdata;
    for (const std::string& e : entries) {
        rdata += char(e.size());
        rdata += e;
    }
    std::string printed = std::to_string(rdata.size()) + " bytes:";
    for (unsigned char c : rdata) {
        char hex[4];
        std::snprintf(hex, sizeof hex, " %02X", c);
        printed += hex;
    }
    auto r = dns_sd::publish(s, o);
    ASSERT_TRUE(r.has_value()) << str(r.error().message());
    int dropped = 0;
    const char* const capped = "a dropped query: dns-sd past its cap of 60 s";
    {
        DnsSd q({"-Q", sgcl::string(name + "." + type + ".local"), "TXT"});
        auto out = q.wait_for(printed);
        dropped += q.past_cap() ? 1 : 0;
        EXPECT_FALSE(out.empty()) << printed << "\n" << slurp(q.log) << (q.past_cap() ? capped : "");
    }
    {
        DnsSd sub({"-B", sgcl::string(type + ",_sub1"), "local"});
        auto out = sub.wait_for(name);
        dropped += sub.past_cap() ? 1 : 0;
        EXPECT_FALSE(out.empty()) << slurp(sub.log) << (sub.past_cap() ? capped : "");
        EXPECT_NE(out.find("Add"), std::string::npos) << out;
    }
    {
        DnsSd b({"-B", sgcl::string(type), "local"});
        if (b.wait_for(name).empty()) {
            r->close();
            FAIL() << slurp(b.log) << (b.past_cap() ? capped : "");
        }
        r->close();   // the goodbye: TTL 0 for every record (RFC 6762 §10.1)
        auto out = b.wait_for("Rmv");
        dropped += b.past_cap() ? 1 : 0;
        EXPECT_FALSE(out.empty()) << slurp(b.log) << (b.past_cap() ? capped : "");
        EXPECT_NE(out.find(name, out.find("Rmv")), std::string::npos) << out;
    }
    std::printf("[ mdns dns-sd forms ] dropped queries: %d\n", dropped);
    EXPECT_EQ(dropped, 0) << capped;
}

// --- the engine's bounds (the audit's net-dns 3, 4, 5) --------------------------

namespace {
    // An engine without sockets, of one link (the loopback's addresses),
    // as the fuzzer makes one: a responder's own, not the shared engine
    // of lookups (passive)
    tracked_ptr<nd::MdnsEngine> bare_engine() {
        tracked_ptr<nd::MdnsEngine> e = make_tracked<nd::MdnsEngine>();
        nd::MdnsLink link;
        link.ifi.name = "lo0";
        link.ifi.index = 1;
        link.ifi.addresses.push_back(net::ip_network(net::ip_address::loopback_v4(), 8));
        e->links.push_back(link);
        e->own.push_back(net::ip_address::loopback_v4());
        return e;
    }

    // A response of the records as answers, written and read as the
    // engine reads one
    nd::MdnsMessage written(uint16_t flags, const std::vector<nd::MdnsRecord>& records) {
        std::vector<uint8_t> buf(nd::MdnsMaxMessage);
        nd::MdnsWriter w(buf.data(), buf.size(), 0, flags);
        for (auto& r : records) {
            EXPECT_TRUE(w.record(0, r, r.ttl, r.unique));
        }
        nd::MdnsMessage m;
        EXPECT_TRUE(nd::mdns_read(buf.data(), w.finish(), m));
        return m;
    }

    // A response of `count` A records of a name, each its own address
    nd::MdnsMessage flood(const std::string& name, size_t count, size_t first = 0, uint32_t ttl = 0xFFFFFFFFu) {
        std::vector<nd::MdnsRecord> records;
        for (size_t i = 0; i < count; ++i) {
            nd::MdnsRecord r;
            r.name = wire(name);
            r.type = nd::dns_type::a;
            r.ttl = ttl;
            size_t k = first + i;
            r.rdata = std::string{char(10), char(k >> 16), char(k >> 8), char(k)};
            records.push_back(std::move(r));
        }
        return written(nd::DnsFlagResponse | nd::DnsFlagAuthoritative, records);
    }

    void take(nd::MdnsEngine& e, const nd::MdnsMessage& m) {
        nd::MdnsPokes pokes;
        {
            std::lock_guard lock(e.m);
            nd::mdns_take(e, m, 1, pokes);
        }
        pokes.fire();
    }

    // The cache's index as the cache stands: every record under its key
    // once, nothing else; the records no question wants, each once, by
    // when it came
    bool index_holds(const nd::MdnsEngine& e) {
        size_t indexed = 0;
        for (auto& [key, positions] : e.cache_index) {
            for (uint32_t pos : positions) {
                if (pos >= e.cache.size() || e.cache[pos].key != key || e.cache[pos].key != nd::mdns_key(e.cache[pos].r)) {
                    return false;
                }
                ++indexed;
            }
        }
        size_t unwanted = 0;
        for (size_t i = 0; i < e.cache.size(); ++i) {
            if (!e.cache[i].wanted) {
                ++unwanted;
                if (!e.cache_unwanted.count(nd::MdnsAge{e.cache[i].received, uint32_t(i)})) {
                    return false;
                }
            }
        }
        return indexed == e.cache.size() && unwanted == e.cache_unwanted.size();
    }
}

// A responder's own engine caches no record no question wants: it keeps
// none of the link's traffic; a wanted one is, its TTL believed for 75
// minutes at most
TEST(NetMdnsEngine_Tests, TheCacheKeepsOnlyWhatIsAsked) {
    auto e = bare_engine();
    take(*e, flood("printer.local.", 50));
    EXPECT_TRUE(e->cache.empty());
    auto in = nd::mdns_subscribe(*e, {nd::MdnsAsk{wire("printer.local."), nd::dns_type::a}}, false);
    take(*e, flood("printer.local.", 50));
    take(*e, flood("other.local.", 50));
    ASSERT_EQ(e->cache.size(), 50u);
    auto now = sgcl::clock::now();
    for (auto& c : e->cache) {
        EXPECT_TRUE(c.r.name == wire("printer.local."));
        EXPECT_LE(c.r.ttl, nd::MdnsOtherTtl);
        EXPECT_LE(c.expires, now + std::chrono::seconds(nd::MdnsOtherTtl) + 1s);
    }
    size_t told = 0;
    while (in->pop()) {
        ++told;
    }
    EXPECT_EQ(told, 50u);
    // a type ANY question wants every type of its name; a goodbye of a
    // cached record still ends it, a goodbye of another is not cached
    nd::mdns_unsubscribe(*e, in, false);
    take(*e, flood("printer.local.", 1, 0, 0));
    take(*e, flood("printer.local.", 1, 1000, 0));
    EXPECT_EQ(e->cache.size(), 50u);
    EXPECT_LE(e->cache[0].expires, sgcl::clock::now() + 1s);
    auto any = nd::mdns_subscribe(*e, {nd::MdnsAsk{wire("printer.local."), nd::dns_type::any}}, false);
    take(*e, flood("printer.local.", 10, 5000));
    EXPECT_EQ(e->cache.size(), 60u);
    nd::mdns_unsubscribe(*e, any, false);
    // a browse's question asked again and again wants its records too
    {
        std::lock_guard lock(e->m);
        nd::MdnsAsking a;
        a.name = wire("asked.local.");
        a.type = nd::dns_type::a;
        a.users = 1;
        e->asking.push_back(a);
    }
    take(*e, flood("asked.local.", 3));
    EXPECT_EQ(e->cache.size(), 63u);
}

// A host on the link answering with thousands of records: at most
// MdnsGroupLimit of a name and type, MdnsCacheLimit in all, and an inbox
// holds at most MdnsInboxLimit changes its reader did not take
TEST(NetMdnsEngine_Tests, TheCacheAndTheInboxesAreBounded) {
    auto e = bare_engine();
    std::vector<nd::MdnsAsk> asks;
    for (int i : range(20)) {
        asks.push_back(nd::MdnsAsk{wire("h" + std::to_string(i) + ".local."), nd::dns_type::a});
    }
    auto in = nd::mdns_subscribe(*e, asks, false);
    for (int k : range(4)) {
        take(*e, flood("h0.local.", 500, size_t(k) * 500));
    }
    EXPECT_EQ(e->cache.size(), nd::MdnsGroupLimit);
    for (int i : range(20)) {
        take(*e, flood("h" + std::to_string(i) + ".local.", 300, 100000));
    }
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit);
    // a record already cached is still refreshed when the cache is full
    auto first = e->cache.front();
    nd::MdnsRecord refreshed = first.r;
    refreshed.ttl = 60;
    take(*e, written(nd::DnsFlagResponse, {refreshed}));
    EXPECT_EQ(e->cache.front().r.ttl, 60u);
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit);
    EXPECT_TRUE(index_holds(*e));
    // what the inbox was told: as much as was cached, up to its limit
    size_t told = 0;
    while (in->pop()) {
        ++told;
    }
    EXPECT_EQ(told, nd::MdnsInboxLimit);
    // an inbox not read: the changes past its limit dropped, the first kept
    auto lonely = make_tracked<nd::MdnsInbox>();
    for (size_t i = 0; i < nd::MdnsInboxLimit + 100; ++i) {
        nd::MdnsChange c;
        c.added = true;
        c.interface_index = uint32_t(i);
        lonely->push(c);
    }
    size_t kept = 0;
    while (auto c = lonely->pop()) {
        EXPECT_EQ(c->interface_index, kept);
        ++kept;
    }
    EXPECT_EQ(kept, nd::MdnsInboxLimit);
    nd::mdns_unsubscribe(*e, in, false);
}

// n responses of 50 distinct records of a name a lookup wants: time linear
// in n (each record was a pass over a cache that grew without end, O(n^2))
TEST(NetMdnsEngine_Tests, TakingRecordsIsLinear) {
    auto gen = [](size_t n) {
        std::vector<nd::MdnsMessage> all;
        all.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            all.push_back(flood("busy.local.", 50, i * 50));
        }
        return all;
    };
    EXPECT_LINEAR(gen, [](const std::vector<nd::MdnsMessage>& all) {
        auto e = bare_engine();
        auto in = nd::mdns_subscribe(*e, {nd::MdnsAsk{wire("busy.local."), nd::dns_type::a}}, false);
        for (auto& m : all) {
            take(*e, m);
        }
        nd::mdns_unsubscribe(*e, in, false);
        return e->cache.size();
    }, linearity::Options{.n = 200});
}

// Review net-io M1: a query of n questions naming our host (each a 6-byte
// pointer) and n known answers of its name and type that are not ours
// (16 bytes each, a TTL past any half): the reply weighed every question
// against every known answer, each pair reading a name and an rdata out of
// the message, O(n^2) (about 147 000 pairs in a 9000-byte query); now each
// of our records once, each known answer read once. n = 96 and 384, the
// most of both a 9000-byte message holds. The known-answer suppression
// itself still holds at that size: one of the answers ours, nothing sent
TEST(NetMdnsEngine_Tests, KnownAnswersAreWeighedLinearly) {
    auto e = bare_engine();
    tracked_ptr<nd::MdnsEntry> host = make_tracked<nd::MdnsEntry>();
    host->host = true;
    host->base = host->label = "linear";
    host->domain = wire("local.");
    host->state = nd::MdnsEntry::State::announced;
    e->entries.push_back(host);
    auto query = [](size_t n, bool ours_known) {
        std::vector<uint8_t> buf(nd::MdnsMaxMessage);
        nd::MdnsWriter w(buf.data(), buf.size(), 0, 0);
        for (size_t i = 0; i < n; ++i) {
            EXPECT_TRUE(w.question(wire("linear.local."), i % 2 ? nd::dns_type::a : nd::dns_type::any, false));
        }
        for (size_t i = 0; i < n; ++i) {
            nd::MdnsRecord r;
            r.name = wire("linear.local.");
            r.type = nd::dns_type::a;
            r.ttl = 0xFFFFFFFFu;
            r.rdata = std::string{char(10), char(0), char(i >> 8), char(i)};
            if (ours_known && i + 1 == n) {
                r.rdata = std::string{char(127), char(0), char(0), char(1)};   // the loopback's: our A record
            }
            EXPECT_TRUE(w.record(0, r, r.ttl, false));
        }
        nd::MdnsMessage m;
        EXPECT_TRUE(nd::mdns_read(buf.data(), w.finish(), m));
        EXPECT_EQ(m.questions.size(), n);
        EXPECT_EQ(m.answers.size(), n);
        return m;
    };
    std::lock_guard lock(e->m);
    auto open = nd::mdns_reply(*e, 0, query(384, false), false);
    ASSERT_EQ(open.answers.size(), 1u);
    EXPECT_EQ(open.answers[0].rdata, (std::string{char(127), char(0), char(0), char(1)}));
    EXPECT_FALSE(open.unicast);
    EXPECT_TRUE(nd::mdns_reply(*e, 0, query(384, true), false).answers.empty());
    EXPECT_LINEAR([&](size_t n) { return query(n, false); }, [&](const nd::MdnsMessage& m) {
        size_t answered = 0;
        for (int i = 0; i < 20; ++i) {
            answered += nd::mdns_reply(*e, 0, m, false).answers.size();
        }
        return answered;
    }, linearity::Options{.n = 96, .max_n = 384});
}

// §11: a response that did not come with an IP TTL of 255 passed a router,
// whatever its source address says: dropped; one whose TTL is not known
// (a simulated network's socket) is taken
TEST(NetMdnsEngine_Tests, AResponseThatPassedARouterIsDropped) {
    auto e = bare_engine();
    auto in = nd::mdns_subscribe(*e, {nd::MdnsAsk{wire("far.local."), nd::dns_type::a}}, false);
    auto bytes = message(0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {}, {a_record("far.local.", 7)});
    net::endpoint from(net::ip_address::v4(127, 0, 0, 1), 5353);
    nd::mdns_handle(e, 0, bytes.data(), bytes.size(), from, 64).wait();
    nd::mdns_handle(e, 0, bytes.data(), bytes.size(), from, 254).wait();
    EXPECT_TRUE(e->cache.empty());
    nd::mdns_handle(e, 0, bytes.data(), bytes.size(), from, 255).wait();
    EXPECT_EQ(e->cache.size(), 1u);
    auto other = message(0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {}, {a_record("far.local.", 8)});
    nd::mdns_handle(e, 0, other.data(), other.size(), from, -1).wait();
    EXPECT_EQ(e->cache.size(), 2u);
    nd::mdns_unsubscribe(*e, in, false);
}

// The same over the loopback: a peer answering a lookup by multicast with a
// TTL of 64 is not believed; with 255 it is
TEST(NetMdns_Tests, AnAnswerWithATtlOtherThan255IsNotBelieved) {
    Peer peer;
    for (int ttl : {64, 255}) {
        SCOPED_TRACE(ttl);
        ASSERT_TRUE(peer.s.set_multicast_ttl(ttl).has_value());
        std::string host = unique("sgcl-far");
        std::string fqdn = host + ".local.";
        // 1.5 s for the lookup that must find nothing; the one that must
        // find the answer ends at it, its 30 s a net (RULES, tests
        // under load)
        auto looked = async::spawn(mdns::async_lookup(sgcl::string(host), on_loopback(ttl == 64 ? 1500ms : 30000ms)));
        auto q = peer.next([&](const nd::MdnsMessage& m) { return !m.is_response() && has_question(m, fqdn, nd::dns_type::a); });
        ASSERT_TRUE(q.has_value());
        peer.send(message(0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {}, {a_record(fqdn, 7)}));
        auto found = looked.wait();
        if (ttl == 64) {
            ASSERT_FALSE(found.has_value());
            EXPECT_EQ(found.error().code(), net::errc::host_not_found);
        } else {
            ASSERT_TRUE(found.has_value()) << str(found.error().message());
            ASSERT_EQ(found->size(), 1u);
            EXPECT_EQ(str((*found)[0].to_string()), "10.99.0.7");
        }
    }
}

// §6: a record multicast on a link at most once a second. Two queries 100
// ms apart are answered once; a second later the record goes out again; an
// answer to a probe waits 250 ms only.
// The waits for what must come are nets of 30 s (RULES, tests under
// load); the second answer that must not come is looked for in a window of
// 700 ms after the first was read, which a slow machine cannot fill with a
// lawful one (it would come a second after the first went out, and the
// first was read after that); the pauses that put a second between two
// answers only grow on a slow machine, and the answer they allow comes then
// all the same
TEST(NetMdns_Tests, ARecordIsMulticastAtMostOnceASecond) {
    Peer peer;
    auto o = on_loopback();
    std::string host = unique("sgcl-once");
    o.host = sgcl::string(host);
    auto r = mdns::responder::start(o);
    ASSERT_TRUE(r.has_value()) << str(r.error().message());
    std::string fqdn = host + ".local.";
    auto announced = [&](const nd::MdnsMessage& m) {
        for (auto& a : m.answers) {
            if (m.owned_by(a, wire(fqdn))) {
                return m.is_response();
            }
        }
        return false;
    };
    // the two announcements, a second apart, read as they come (not by a
    // sleep: a late one would be counted below as an answer), then a
    // second past the last
    int heard = 0;
    while (heard < 2 && peer.next(announced)) {
        ++heard;
    }
    ASSERT_EQ(heard, 2);
    std::this_thread::sleep_for(1100ms);
    auto is_answer = [&](const nd::MdnsMessage& x) {
        if (!x.is_response()) {
            return false;
        }
        for (auto& a : x.answers) {
            if (a.type == nd::dns_type::a && x.owned_by(a, wire(fqdn))) {
                return true;
            }
        }
        return false;
    };
    auto ask = message(0, 0, {question(fqdn, nd::dns_type::a)}, {});
    peer.send(ask);
    std::this_thread::sleep_for(100ms);
    peer.send(ask);
    EXPECT_TRUE(peer.next(is_answer).has_value());           // the first query's answer
    EXPECT_FALSE(peer.next(is_answer, 700ms).has_value());   // and none for the second, within the second
    std::this_thread::sleep_for(400ms);   // past the second since the answer
    peer.send(ask);
    EXPECT_TRUE(peer.next(is_answer).has_value());
    EXPECT_FALSE(peer.next(is_answer, 700ms).has_value());   // one answer to one query
    // a probe for the name 0.9 s after the last answer: answered, a probe's
    // limit being 250 ms
    std::this_thread::sleep_for(200ms);
    nd::MdnsRecord theirs = a_record(fqdn, 9);
    peer.send(message(0, 0, {question(fqdn, nd::dns_type::any)}, {}, {theirs}));
    EXPECT_TRUE(peer.next(is_answer).has_value());
    r->close();
}

// The shared engine of lookups and browses (passive) caches what passes on
// the link too, as RFC 6762 §10 has a querier do: a responder answers a
// record at most once a second (§6), and a resolve right after a browse
// finds the SRV, TXT and addresses it heard announced. At most
// MdnsUnwantedLimit records no question wants, the oldest giving way; past
// MdnsCacheLimit a record a question wants takes the place of one no
// question wants, never the other way; a question asked later keeps what
// the cache heard before, and a question let go leaves its records to give
// way again
TEST(NetMdnsEngine_Tests, TheSharedEngineKeepsWhatPassesWithinItsShare) {
    auto e = bare_engine();
    e->passive = true;
    for (int k : range(6)) {
        take(*e, flood("n" + std::to_string(k) + ".local.", 200));
    }
    EXPECT_EQ(e->cache.size(), nd::MdnsUnwantedLimit);   // 1200 heard, the oldest gave way
    for (auto& c : e->cache) {
        EXPECT_FALSE(c.wanted);
    }
    // a question asked now keeps what was heard of it
    auto heard = nd::mdns_subscribe(*e, {nd::MdnsAsk{wire("n5.local."), nd::dns_type::a}}, false);
    size_t kept = 0;
    for (auto& c : e->cache) {
        kept += c.wanted;
    }
    EXPECT_EQ(kept, 200u);
    // the records of questions: told to their inboxes, never given way to
    // what no question wants, up to the cache's limit
    std::vector<nd::MdnsAsk> asks;
    for (int i : range(16)) {
        asks.push_back(nd::MdnsAsk{wire("w" + std::to_string(i) + ".local."), nd::dns_type::a});
    }
    auto in = nd::mdns_subscribe(*e, asks, false);
    for (int i : range(16)) {
        take(*e, flood("w" + std::to_string(i) + ".local.", nd::MdnsGroupLimit));
    }
    // 1024 held (824 no question wants, n5's 200 kept): 3072 more fit, the
    // 824 gave way, n5's stayed, and the last 200 of the 4096 were left out
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit);
    size_t wanted = 0;
    for (auto& c : e->cache) {
        wanted += c.wanted;
    }
    EXPECT_EQ(wanted, nd::MdnsCacheLimit);
    size_t told = 0;
    while (in->pop()) {
        ++told;
    }
    EXPECT_EQ(told, nd::MdnsCacheLimit - 200);
    EXPECT_TRUE(index_holds(*e));
    // full of wanted records: what no question wants is left out
    take(*e, flood("late.local.", 10));
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit);
    for (auto& c : e->cache) {
        EXPECT_TRUE(c.wanted);
    }
    // the questions let go: what they wanted gives way again, the oldest
    // first, to what no question wants
    nd::mdns_unsubscribe(*e, heard, false);
    wanted = 0;
    for (auto& c : e->cache) {
        wanted += c.wanted;
    }
    EXPECT_EQ(wanted, nd::MdnsCacheLimit - 200);
    nd::mdns_unsubscribe(*e, in, false);
    take(*e, flood("later.local.", 10));
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit);
    size_t later = 0;
    for (auto& c : e->cache) {
        EXPECT_FALSE(c.wanted);
        later += c.r.name == wire("later.local.");
    }
    EXPECT_EQ(later, 10u);
    EXPECT_TRUE(index_holds(*e));
    // every other record past its time: out, the index kept with the
    // records moved into their places
    nd::MdnsPokes pokes;   // the inboxes told, woken after the lock
    {
        std::lock_guard lock(e->m);
        for (size_t i = 0; i < e->cache.size(); i += 2) {
            e->cache[i].expires = sgcl::clock::now() - std::chrono::seconds(1);
        }
        std::vector<nd::MdnsQuestion> refresh;
        nd::mdns_expire(*e, refresh, pokes);
    }
    pokes.fire();
    EXPECT_EQ(e->cache.size(), nd::MdnsCacheLimit / 2);
    EXPECT_TRUE(index_holds(*e));
}

// §6: the additional records past what fits in a message are left out, and
// the count of those placed says which: a reply notes only them as
// multicast, so that one left out goes out when it is asked for, not a
// second later
TEST(NetMdnsEngine_Tests, TheAdditionalsThatFitAreCounted) {
    std::vector<nd::MdnsRecord> answers = {a_record("fit.local.", 1)};
    std::vector<nd::MdnsRecord> extra;
    for (int i : range(200)) {
        extra.push_back(a_record("extra-" + std::to_string(i) + ".local.", uint8_t(i)));
    }
    size_t put = ~size_t(0);
    auto messages = nd::mdns_pack(0, nd::DnsFlagResponse, {}, answers, 0, extra, false, &put);
    ASSERT_EQ(messages.size(), 1u);
    EXPECT_GT(put, 0u);
    EXPECT_LT(put, extra.size());
    nd::MdnsMessage m;
    ASSERT_TRUE(nd::mdns_read(reinterpret_cast<const uint8_t*>(messages[0].data()), messages[0].size(), m));
    EXPECT_EQ(m.answers.size(), 1u);
    EXPECT_EQ(m.additionals.size(), put);
    put = ~size_t(0);
    nd::mdns_pack(0, nd::DnsFlagResponse, {}, answers, 0, {extra[0]}, false, &put);
    EXPECT_EQ(put, 1u);
}

// §5.5: a query sent to this host's unicast address with a TTL other than
// 255 (-2 among them: asked and not given) came from off the link and is
// ignored; one with 255, of a socket that never asked (-1), or sent to the
// group is answered (by multicast here: a question of port 5353 without
// QU). Where the destination is not known, a doubtful query's unicast
// answer goes to an address at most once a second; one with 255 is not
// doubtful
TEST(NetMdnsEngine_Tests, AUnicastQueryFromOffTheLinkIsIgnored) {
    auto make = [] {
        auto e = bare_engine();
        e->links[0].s = net::udp::bind("127.0.0.1:0").value();
        e->links[0].group = e->links[0].s.local_endpoint();   // its multicast answers to itself, never read
        tracked_ptr<nd::MdnsEntry> host = make_tracked<nd::MdnsEntry>();
        host->host = true;
        host->base = host->label = "sgcl-offlink";
        host->domain = wire("local.");
        host->state = nd::MdnsEntry::State::announced;
        e->entries.push_back(host);
        return e;
    };
    const net::endpoint from(net::ip_address::v4(169, 254, 1, 9), 5353);
    const net::ip_address unicast = net::ip_address::v4(169, 254, 1, 1);
    const net::ip_address group = net::ip_address::v4(224, 0, 0, 251);
    struct Case {
        int ttl;
        net::ip_address to;
        bool answered;
    };
    const Case cases[] = {
        {64, unicast, false}, {-2, unicast, false}, {1, unicast, false},
        {255, unicast, true}, {-1, unicast, true}, {64, group, true}, {-2, group, true},
    };
    auto query = message(0, 0, {question("sgcl-offlink.local.", nd::dns_type::a)}, {});
    for (const Case& c : cases) {
        SCOPED_TRACE(std::to_string(c.ttl) + " " + str(c.to.to_string()));
        auto e = make();
        nd::mdns_handle(e, 0, query.data(), query.size(), from, c.ttl, c.to).wait();
        EXPECT_EQ(!e->multicast.empty(), c.answered);
        (void)e->links[0].s.close();
    }
    // the destination not known: a QU question's unicast answer once a
    // second to an address. The engine's second is the module's clock, a
    // manual one here that stands: the four queries are within it however
    // slow the machine (twenty runs on the real clock before, one of them
    // under a second asserted)
    sgcl::async::manual_clock clock;
    clock.install();
    auto qu = message(0, 0, {question("sgcl-offlink.local.", nd::dns_type::a, true)}, {});
    const net::endpoint other(net::ip_address::v4(169, 254, 1, 10), 5353);
    auto e = make();
    nd::mdns_handle(e, 0, qu.data(), qu.size(), from, 64).wait();
    EXPECT_EQ(e->unicast_replies.size(), 1u);
    nd::mdns_handle(e, 0, qu.data(), qu.size(), from, -2).wait();
    EXPECT_EQ(e->unicast_replies.size(), 1u);   // the same address within the second: not answered again
    nd::mdns_handle(e, 0, qu.data(), qu.size(), other, 64).wait();
    EXPECT_EQ(e->unicast_replies.size(), 2u);
    nd::mdns_handle(e, 0, qu.data(), qu.size(), other, 255).wait();
    EXPECT_EQ(e->unicast_replies.size(), 2u);   // with 255: not doubtful, not counted
    (void)e->links[0].s.close();
    clock.uninstall();
}

// §11: a probe (a query with records in its authority section) that came
// with an IP TTL other than 255 passed a router: its records do not make a
// probing entry lose the tie-break of §8.2, whatever its source address
// says; with 255, or a TTL not known, they do
TEST(NetMdnsEngine_Tests, AProbeThatPassedARouterDoesNotCount) {
    for (int ttl : {64, 1, 255, -1}) {
        SCOPED_TRACE(ttl);
        auto e = bare_engine();
        tracked_ptr<nd::MdnsEntry> host = make_tracked<nd::MdnsEntry>();
        host->host = true;
        host->base = host->label = "sgcl-probing";
        host->domain = wire("local.");
        host->state = nd::MdnsEntry::State::probing;
        e->entries.push_back(host);
        nd::MdnsRecord theirs;   // 200.0.0.1 sorts after the entry's 127.0.0.1: theirs win
        theirs.name = wire("sgcl-probing.local.");
        theirs.type = nd::dns_type::a;
        theirs.ttl = 120;
        theirs.rdata = std::string{char(200), char(0), char(0), char(1)};
        auto probe = message(0, 0, {question("sgcl-probing.local.", nd::dns_type::any, true)}, {}, {theirs});
        net::endpoint from(net::ip_address::v4(127, 0, 0, 1), 5353);
        nd::mdns_handle(e, 0, probe.data(), probe.size(), from, ttl).wait();
        EXPECT_EQ(host->lost, ttl == 255 || ttl == -1);
    }
}

// --- a browse resumed elsewhere (DESIGN 819) -------------------------------------

namespace {
    // The browse's first run to its wait, by hand on this thread, a deep
    // frame below the test's: whatever that run left in the frame about
    // its stack is an address there
    SGCL_NOINLINE void first_run_deep(async::task<sgcl::expected<dns_sd::event, sgcl::io::error>>& t) {
        volatile char pad[32 * 1024];
        pad[0] = 0;
        t.resume();
        pad[sizeof(pad) - 1] = 0;
    }

    // That region of the stack written over with a byte no name holds
    SGCL_NOINLINE void scribble_stack() {
        volatile char pad[64 * 1024];
        for (size_t i = 0; i < sizeof(pad); ++i) {
            pad[i] = char(0xA5);
        }
    }
}

// A browse waits on one thread and is resumed on another (here: its first
// run deep on the test's stack, the event delivered once that stack is
// written over). The event's type and domain are made where it resumes:
// built with Homebrew clang 23.1.2, a helper inlined into the coroutine
// (dns_name_string's buffer on the stack) had its buffer's address kept
// in the frame from the first run, and the type came out as bytes of the
// first thread's stack (the interop test's "SGCL Interop n.\0\0\0...":
// zeros of a worker's cleared dead stack); a resolve of it was EINVAL.
// Deterministic without dns-sd: the PTR record is fed to the shared engine
TEST(NetMdns_Tests, ABrowseResumedOnAnotherStackNamesItsType) {
    auto o = on_loopback();
    std::string type = "_" + std::to_string(::getpid() % 100000) + "r._tcp";
    std::string name = "Resumed " + std::to_string(::getpid());
    auto b = dns_sd::browse(sgcl::string(type), o);
    ASSERT_TRUE(b.has_value()) << str(b.error().message());
    async::stop_source stop;
    stop.stop_after(30000ms);   // a net: the event is fed below
    auto t = b->async_next(stop.token());
    first_run_deep(t);
    ASSERT_FALSE(t.done());   // waiting: nothing of the type came yet
    scribble_stack();
    {
        auto e = nd::mdns_acquire(nd::mdns_settings(o.interfaces, o.ipv4, o.ipv6));   // the browse's engine, shared
        ASSERT_TRUE(e.has_value());
        uint32_t ifi = (*e)->links.empty() ? 1 : (*e)->links[0].ifi.index;
        auto m = written(nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {ptr_record(type + ".local.", name + "." + type + ".local.")});
        nd::MdnsPokes pokes;
        {
            std::lock_guard lock((*e)->m);
            nd::mdns_take(**e, m, ifi, pokes);
        }
        pokes.fire();
        nd::mdns_release(*e);
    }
    auto& ev = t.wait();
    ASSERT_TRUE(ev.has_value()) << str(ev.error().message());
    EXPECT_TRUE(ev->added);
    EXPECT_EQ(str(ev->name), name);
    EXPECT_EQ(str(ev->type), type);
    EXPECT_EQ(str(ev->domain), "local.");
    b->close();
}

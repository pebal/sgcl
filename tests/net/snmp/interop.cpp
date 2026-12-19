//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp against net-snmp (5.6.2.1 of macOS: SHA-1 and AES-128; SHA-2
// and AES-192/256 have no oracle on this machine): the client against
// snmpd (v2c and v3, authNoPriv and authPriv; GET, GETNEXT, GETBULK, walk,
// SET; the reports of a wrong password, an unknown user, a level the user
// lacks); the agent against snmpget, snmpgetnext, snmpbulkget,
// snmpbulkwalk, snmpwalk and snmpset (v2c dropped: the tool times out);
// snmptrap and snmpinform (v2c and v3) into the receiver; notify's traps
// and informs into snmptrapd.
#include <tests/types.h>
#include <tests/net/snmp/net_snmp.h>
#include <sgcl/net/net.h>
#include <sgcl/net/snmp.h>

#include <atomic>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace snmp = sgcl::net::snmp;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // "name = TYPE: value" lines of a tool's -On output, by name (the leading dot taken off)
    std::map<std::string, std::string> lines(const std::string& out) {
        std::map<std::string, std::string> m;
        std::istringstream in(out);
        std::string line;
        while (std::getline(in, line)) {
            const size_t eq = line.find(" = ");
            if (eq == std::string::npos || line.empty() || line[0] != '.') {
                continue;
            }
            m[line.substr(1, eq - 1)] = line.substr(eq + 3);
        }
        return m;
    }

    const std::string SnmpdConfig = "rocommunity public 127.0.0.1\n"
                                    "createUser privuser SHA \"authpass123\" AES \"privpass123\"\n"
                                    "createUser authuser SHA \"authpass123\"\n"
                                    "rwuser privuser priv\n"
                                    "rouser authuser auth\n"
                                    "sysLocation testlab\n";

    snmp::user priv_user() {
        return snmp::user{.name = "privuser", .auth = snmp::auth::sha1, .auth_password = "authpass123", .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"};
    }

    snmp::user auth_user() {
        return snmp::user{.name = "authuser", .auth = snmp::auth::sha1, .auth_password = "authpass123"};
    }

    snmp::options quick(snmp::user u = {}) {
        snmp::options o;
        o.user = std::move(u);
        o.timeout = 500 * millisecond;
        o.retries = 1;
        return o;
    }
}

// The client's v2c against snmpd: what snmpget and snmpwalk read, read the same
TEST(SnmpInterop, ClientV2cAgainstSnmpd) {
    if (!net_snmp::have_tools()) {
        GTEST_SKIP() << "net-snmp not found";
    }
    net_snmp::snmpd d(SnmpdConfig);
    ASSERT_TRUE(d);
    auto c = snmp::client::connect(sgcl::string(d.address()), quick());
    ASSERT_TRUE(c) << str(c.error().message());
    // GET of one name and of several
    auto loc = c->get(snmp::oid("1.3.6.1.2.1.1.6.0"));
    ASSERT_TRUE(loc) << str(loc.error().message());
    EXPECT_EQ(str(loc->to_string()), "STRING: \"testlab\"");
    auto tool = lines(net_snmp::tool("snmpget -v2c -c public -M /dev/null -On " + d.address() + " 1.3.6.1.2.1.1.5.0 1.3.6.1.2.1.1.1.0"));
    auto two = c->get(sgcl::vector<snmp::oid>{snmp::oid("1.3.6.1.2.1.1.5.0"), snmp::oid("1.3.6.1.2.1.1.1.0")});
    ASSERT_TRUE(two);
    ASSERT_EQ(two->size(), 2u);
    EXPECT_EQ(str((*two)[0].value.to_string()), tool["1.3.6.1.2.1.1.5.0"]);
    EXPECT_EQ(str((*two)[1].value.to_string()), tool["1.3.6.1.2.1.1.1.0"]);
    // a name of no object: a value, not an error
    auto none = c->get(snmp::oid("1.3.6.1.2.1.1.99.0"));
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->is_exception());
    // GETNEXT, GETBULK
    auto next = c->get_next(sgcl::vector<snmp::oid>{snmp::oid("1.3.6.1.2.1.1.4")});
    ASSERT_TRUE(next);
    EXPECT_EQ((*next)[0].name, snmp::oid("1.3.6.1.2.1.1.4.0"));
    auto bulk = c->get_bulk(sgcl::vector<snmp::oid>{snmp::oid("1.3.6.1.2.1.1.1"), snmp::oid("1.3.6.1.2.1.1")}, 1, 3);
    ASSERT_TRUE(bulk);
    ASSERT_EQ(bulk->size(), 4u);
    EXPECT_EQ((*bulk)[0].name, snmp::oid("1.3.6.1.2.1.1.1.0"));
    EXPECT_EQ((*bulk)[1].name, snmp::oid("1.3.6.1.2.1.1.1.0"));
    EXPECT_EQ((*bulk)[3].name, snmp::oid("1.3.6.1.2.1.1.3.0"));
    // walk: the names snmpwalk lists, and their values but the times
    auto walk = c->walk(snmp::oid("1.3.6.1.2.1.1"));
    ASSERT_TRUE(walk) << str(walk.error().message());
    auto expected = lines(net_snmp::tool("snmpwalk -v2c -c public -M /dev/null -On " + d.address() + " 1.3.6.1.2.1.1"));
    ASSERT_EQ(walk->size(), expected.size());
    for (const auto& v : *walk) {
        const std::string name = str(v.name.to_string());
        ASSERT_TRUE(expected.count(name)) << name;
        const std::string ours = str(v.value.to_string());
        if (ours.rfind("STRING", 0) == 0 || ours.rfind("INTEGER", 0) == 0) {
            EXPECT_EQ(ours, expected[name]) << name;
        }
    }
    // the callback form stops when asked
    int seen = 0;
    ASSERT_TRUE(c->walk(snmp::oid("1.3.6.1.2.1.1"), [&](const snmp::variable&) { return ++seen < 3; }));
    EXPECT_EQ(seen, 3);
    // SET over v2c: refused here, never sent
    auto set = c->set(sgcl::vector<snmp::variable>{{snmp::oid("1.3.6.1.2.1.1.4.0"), snmp::value::text("x")}});
    ASSERT_FALSE(set);
    EXPECT_EQ(set.error().code(), snmp::errc::v2c_read_only);
    // a port nobody answers on: a timeout after the retries
    auto o = quick();
    o.timeout = 200 * millisecond;
    o.retries = 1;
    auto silent = snmp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(net_snmp::free_udp_port())), o);
    ASSERT_TRUE(silent);
    auto t = silent->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(t);
    EXPECT_TRUE(t.error().is_timeout()) << str(t.error().message());
}

// The client's v3 against snmpd: discovery, authNoPriv and authPriv reads, a SET, and USM's reports
TEST(SnmpInterop, ClientV3AgainstSnmpd) {
    if (!net_snmp::have_tools()) {
        GTEST_SKIP() << "net-snmp not found";
    }
    net_snmp::snmpd d(SnmpdConfig);
    ASSERT_TRUE(d);
    auto c = snmp::client::connect(sgcl::string(d.address()), quick(priv_user()));
    ASSERT_TRUE(c) << str(c.error().message());
    // the engine id discovered is snmpEngineID's value
    auto engine = c->get(snmp::oid("1.3.6.1.6.3.10.2.1.1.0"));
    ASSERT_TRUE(engine) << str(engine.error().message());
    auto id = c->engine_id();
    EXPECT_GE(id.size(), 5u);
    EXPECT_TRUE(*engine == snmp::value::octets(id.as_slice()));
    auto name = c->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_TRUE(name);
    auto tool = lines(net_snmp::tool("snmpget -v3 -l authPriv -u privuser -a SHA -A authpass123 -x AES -X privpass123 -M /dev/null -On " + d.address() + " 1.3.6.1.2.1.1.5.0"));
    EXPECT_EQ(str(name->to_string()), tool["1.3.6.1.2.1.1.5.0"]);
    auto walk = c->walk(snmp::oid("1.3.6.1.2.1.1"));
    ASSERT_TRUE(walk);
    EXPECT_EQ(walk->size(), lines(net_snmp::tool("snmpwalk -v2c -c public -M /dev/null -On " + d.address() + " 1.3.6.1.2.1.1")).size());
    // SET of sysContact by the read-write user, read back by the tool
    auto set = c->set(sgcl::vector<snmp::variable>{{snmp::oid("1.3.6.1.2.1.1.4.0"), snmp::value::text("ops@example.com")}});
    ASSERT_TRUE(set) << str(set.error().message());
    EXPECT_EQ(lines(net_snmp::tool("snmpget -v2c -c public -M /dev/null -On " + d.address() + " 1.3.6.1.2.1.1.4.0"))["1.3.6.1.2.1.1.4.0"], "STRING: \"ops@example.com\"");
    // authNoPriv: reads
    auto a = snmp::client::connect(sgcl::string(d.address()), quick(auth_user()));
    ASSERT_TRUE(a);
    EXPECT_TRUE(a->get(snmp::oid("1.3.6.1.2.1.1.5.0")));
    // USM's reports: a wrong password, an unknown user, a level the user lacks, a wrong privacy password
    auto u = priv_user();
    u.auth_password = "wrongpass123";
    auto w = snmp::client::connect(sgcl::string(d.address()), quick(u));
    ASSERT_TRUE(w);   // discovery needs no key
    auto r = w->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), snmp::errc::wrong_digest) << str(r.error().message());
    u = priv_user();
    u.name = "nobody";
    w = snmp::client::connect(sgcl::string(d.address()), quick(u));
    ASSERT_TRUE(w);
    r = w->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), snmp::errc::unknown_user);
    u = auth_user();
    u.privacy = snmp::privacy::aes128;
    u.privacy_password = "privpass123";
    w = snmp::client::connect(sgcl::string(d.address()), quick(u));
    ASSERT_TRUE(w);
    r = w->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), snmp::errc::unsupported_security_level);
    u = priv_user();
    u.privacy_password = "otherpriv123";
    w = snmp::client::connect(sgcl::string(d.address()), quick(u));
    ASSERT_TRUE(w);
    r = w->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(r);
    // snmpd 5.6 drops a scoped PDU that decrypts to what does not read, without the report: a timeout
    EXPECT_TRUE(r.error().code() == snmp::errc::decryption_error || r.error().is_timeout()) << str(r.error().message());
}

// The agent against net-snmp's tools: noAuthNoPriv, authNoPriv, authPriv; walks, GETBULK, SET; v2c dropped
TEST(SnmpInterop, AgentAgainstTools) {
    if (!net_snmp::have_tools()) {
        GTEST_SKIP() << "net-snmp not found";
    }
    snmp::agent a;
    a.users = {snmp::user{.name = "nouser"}, auth_user(), priv_user()};
    a.authorize = [](const sgcl::string& user, const snmp::oid&, snmp::access x) {
        return x == snmp::access::read || user.as_string_view() == "privuser";
    };
    // a table of 300 rows (ifDescr-like) by a handler, writable
    tracked_ptr<std::atomic<int>> rows = make_tracked<std::atomic<int>>(0);
    sgcl::vector<sgcl::string> names;
    for (int i = 1; i <= 300; ++i) {
        names.push_back(sgcl::string("port" + std::to_string(i)));
    }
    tracked_ptr<sgcl::vector<sgcl::string>> table = make_tracked<sgcl::vector<sgcl::string>>(names);
    const snmp::oid column("1.3.6.1.4.1.99999.1.2");
    snmp::handler h;
    h.get = [table, column](const snmp::oid& n) -> optional<snmp::value> {
        if (n.size() != column.size() + 1 || !n.starts_with(column)) {
            return nullopt;
        }
        const uint64_t i = n.arc(column.size()).value_or(0);
        if (i < 1 || i > table->size()) {
            return nullopt;
        }
        return snmp::value::text((*table)[size_t(i - 1)]);
    };
    h.next = [table, column](const snmp::oid& after) -> optional<snmp::variable> {
        uint64_t i = 1;
        if (after.starts_with(column) && after.size() > column.size()) {
            i = after.arc(column.size()).value_or(0) + 1;
        } else if (after > column) {
            return nullopt;
        }
        if (i > table->size()) {
            return nullopt;
        }
        const snmp::oid name(sgcl::string(std::string(column.to_string().as_string_view()) + "." + std::to_string(i)));
        return snmp::variable{name, snmp::value::text((*table)[size_t(i - 1)])};
    };
    h.check = [](const snmp::oid&, const snmp::value& v) -> optional<snmp::errc> {
        return v.type() == snmp::type::octet_string ? nullopt : optional<snmp::errc>(snmp::errc::wrong_type);
    };
    h.set = [table, column, rows](const snmp::oid& n, const snmp::value& v) -> optional<snmp::errc> {
        (*table)[size_t(n.arc(column.size()).value_or(1) - 1)] = *v.as_text();
        rows->fetch_add(1);
        return nullopt;
    };
    a.handle(snmp::oid("1.3.6.1.4.1.99999.1"), h);
    a.set(snmp::oid("1.3.6.1.4.1.99999.2.0"), snmp::value::counter64(12345678901ull));
    const int port = net_snmp::free_udp_port();
    const std::string at = "127.0.0.1:" + std::to_string(port);
    auto served = async::spawn(a.async_serve(sgcl::string(at)));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const std::string v3no = "-v3 -l noAuthNoPriv -u nouser";
    const std::string v3auth = "-v3 -l authNoPriv -u authuser -a SHA -A authpass123";
    const std::string v3priv = "-v3 -l authPriv -u privuser -a SHA -A authpass123 -x AES -X privpass123";
    for (const std::string& level : {v3no, v3auth, v3priv}) {
        auto got = lines(net_snmp::tool("snmpget " + level + " -t 1 -r 1 -M /dev/null -On " + at + " 1.3.6.1.2.1.1.1.0 1.3.6.1.4.1.99999.2.0 1.3.6.1.4.1.99999.1.2.7"));
        EXPECT_EQ(got["1.3.6.1.2.1.1.1.0"], "STRING: \"SGCL\"") << level;
        EXPECT_EQ(got["1.3.6.1.4.1.99999.2.0"], "Counter64: 12345678901") << level;
        EXPECT_EQ(got["1.3.6.1.4.1.99999.1.2.7"], "STRING: \"port7\"") << level;
    }
    // snmpwalk of the system group: the six names
    auto sys = lines(net_snmp::tool("snmpwalk " + v3priv + " -M /dev/null -On " + at + " 1.3.6.1.2.1.1"));
    EXPECT_EQ(sys.size(), 6u);
    EXPECT_EQ(sys["1.3.6.1.2.1.1.2.0"], "OID: .0.0");
    // snmpbulkwalk of the table: every row, in order
    auto all = lines(net_snmp::tool("snmpbulkwalk " + v3auth + " -Cr50 -M /dev/null -On " + at + " 1.3.6.1.4.1.99999.1"));
    EXPECT_EQ(all.size(), 300u);
    EXPECT_EQ(all["1.3.6.1.4.1.99999.1.2.300"], "STRING: \"port300\"");
    // snmpbulkget: a non-repeater and five repetitions
    auto bulk = net_snmp::tool("snmpbulkget " + v3no + " -Cn1 -Cr5 -M /dev/null -On " + at + " 1.3.6.1.2.1.1.1 1.3.6.1.4.1.99999.1.2.10");
    EXPECT_EQ(lines(bulk).size(), 6u) << bulk;
    // snmpgetnext past the last name: endOfMibView
    auto end = net_snmp::tool("snmpgetnext " + v3no + " -M /dev/null -On " + at + " 1.3.6.1.6.3.15.1.1.6.0");
    EXPECT_NE(end.find("No more variables"), std::string::npos) << end;
    // SET: the read-write user's goes in; the others' are refused (noAccess); a fixed name is not writable
    auto set = net_snmp::tool("snmpset " + v3priv + " -M /dev/null -On " + at + " 1.3.6.1.4.1.99999.1.2.3 s renamed");
    EXPECT_NE(set.find("STRING: \"renamed\""), std::string::npos) << set;
    EXPECT_EQ(rows->load(), 1);
    EXPECT_EQ(str((*table)[2]), "renamed");
    auto no = net_snmp::tool("snmpset " + v3auth + " -M /dev/null -On " + at + " 1.3.6.1.4.1.99999.1.2.3 s x");
    EXPECT_NE(no.find("noAccess"), std::string::npos) << no;
    auto fixed = net_snmp::tool("snmpset " + v3priv + " -M /dev/null -On " + at + " 1.3.6.1.4.1.99999.2.0 u 1");
    EXPECT_NE(fixed.find("notWritable"), std::string::npos) << fixed;
    auto wrong_type = net_snmp::tool("snmpset " + v3priv + " -M /dev/null -On " + at + " 1.3.6.1.4.1.99999.1.2.3 i 5");
    EXPECT_NE(wrong_type.find("wrongType"), std::string::npos) << wrong_type;
    // a wrong password: the tool reports the authentication failure
    auto bad = net_snmp::tool("snmpget -v3 -l authNoPriv -u authuser -a SHA -A wrongpass99 -t 1 -r 0 -M /dev/null -On " + at + " 1.3.6.1.2.1.1.1.0");
    EXPECT_NE(bad.find("uthentication"), std::string::npos) << bad;
    // SNMPv2c: dropped (the tool times out)
    auto v2 = net_snmp::tool("snmpget -v2c -c public -t 0.3 -r 0 -M /dev/null -On " + at + " 1.3.6.1.2.1.1.1.0");
    EXPECT_NE(v2.find("Timeout"), std::string::npos) << v2;
    // our client against our agent at each level
    for (const snmp::user& u : {snmp::user{.name = "nouser"}, auth_user(), priv_user()}) {
        auto c = snmp::client::connect(sgcl::string(at), quick(u));
        ASSERT_TRUE(c);
        auto w = c->walk(snmp::oid("1.3.6.1.4.1.99999.1"));
        ASSERT_TRUE(w) << str(w.error().message());
        EXPECT_EQ(w->size(), 300u);
    }
    EXPECT_GT(a.answered(), 0u);
    a.close();
    auto end_of_serve = served.wait();
    ASSERT_FALSE(end_of_serve);
    EXPECT_EQ(end_of_serve.error().code(), sgcl::net::errc::server_closed);
}

// snmptrap and snmpinform, v2c and v3, into the receiver
TEST(SnmpInterop, ToolsIntoReceiver) {
    if (!net_snmp::have_tools() || !bind_test::have("snmptrap")) {
        GTEST_SKIP() << "net-snmp not found";
    }
    snmp::receiver_options o;
    o.users = {priv_user()};
    auto r = snmp::trap_receiver::listen("127.0.0.1:0", o);
    ASSERT_TRUE(r) << str(r.error().message());
    const std::string at = "127.0.0.1:" + std::to_string(r->local_endpoint().port());
    // v2c trap
    net_snmp::tool("snmptrap -v2c -c public -M /dev/null " + at + " 4711 1.3.6.1.4.1.99999.0.1 1.3.6.1.4.1.99999.3.1 s hello");
    auto n = r->receive();
    ASSERT_TRUE(n);
    EXPECT_FALSE(n->inform);
    EXPECT_EQ(str(n->community), "public");
    EXPECT_EQ(n->uptime, 4711u);
    EXPECT_EQ(n->trap, snmp::oid("1.3.6.1.4.1.99999.0.1"));
    ASSERT_EQ(n->variables.size(), 1u);
    EXPECT_EQ(str(n->variables[0].value.to_string()), "STRING: \"hello\"");
    // v2c inform: acknowledged (the tool ends well)
    auto informed = net_snmp::tool("snmpinform -v2c -c public -t 1 -r 1 -M /dev/null " + at + " 0 1.3.6.1.4.1.99999.0.2 && echo INFORM-OK");
    EXPECT_NE(informed.find("INFORM-OK"), std::string::npos) << informed;
    n = r->receive();
    ASSERT_TRUE(n);
    EXPECT_TRUE(n->inform);
    EXPECT_EQ(n->trap, snmp::oid("1.3.6.1.4.1.99999.0.2"));
    // v3 authPriv trap from an engine of the tool's
    net_snmp::tool("snmptrap -v3 -e 0x8000000005AABBCCDD -l authPriv -u privuser -a SHA -A authpass123 -x AES -X privpass123 -M /dev/null " + at +
                   " 99 1.3.6.1.4.1.99999.0.3 1.3.6.1.4.1.99999.3.2 i 42");
    n = r->receive();
    ASSERT_TRUE(n);
    EXPECT_EQ(str(n->user), "privuser");
    EXPECT_EQ(n->engine_id.size(), 9u);
    EXPECT_EQ(n->trap, snmp::oid("1.3.6.1.4.1.99999.0.3"));
    ASSERT_EQ(n->variables.size(), 1u);
    EXPECT_EQ(*n->variables[0].value.as_int(), 42);
    // v3 inform: the tool discovers the receiver's engine, then is acknowledged
    informed = net_snmp::tool("snmpinform -v3 -l authPriv -u privuser -a SHA -A authpass123 -x AES -X privpass123 -t 1 -r 1 -M /dev/null " + at + " 0 1.3.6.1.4.1.99999.0.4 && echo INFORM-OK");
    EXPECT_NE(informed.find("INFORM-OK"), std::string::npos) << informed;
    n = r->receive();
    ASSERT_TRUE(n);
    EXPECT_TRUE(n->inform);
    EXPECT_EQ(n->trap, snmp::oid("1.3.6.1.4.1.99999.0.4"));
    // a trap of a wrong password: dropped and counted, never received
    const uint64_t before = r->dropped();
    net_snmp::tool("snmptrap -v3 -e 0x8000000005AABBCCDD -l authPriv -u privuser -a SHA -A wrongpass99 -x AES -X privpass123 -M /dev/null " + at + " 99 1.3.6.1.4.1.99999.0.5");
    net_snmp::tool("snmptrap -v2c -c private -M /dev/null " + at + " 1 1.3.6.1.4.1.99999.0.6");
    for (int i = 0; i < 50 && r->dropped() < before + 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(r->dropped(), before + 2);
    r->close();   // a receiver's close() reports nothing (DESIGN 1017 (a))
    auto closed = r->receive();
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code(), sgcl::net::errc::server_closed);
}

// notify's v3 traps and informs into snmptrapd
TEST(SnmpInterop, NotifyIntoSnmptrapd) {
    if (!net_snmp::have_tools() || net_snmp::trapd_path().empty()) {
        GTEST_SKIP() << "net-snmp's snmptrapd not found";
    }
    net_snmp::snmptrapd t("createUser -e 0x80000000050102030405060708 privuser SHA authpass123 AES privpass123\n"
                          "createUser privuser SHA authpass123 AES privpass123\n"
                          "disableAuthorization yes\n");
    ASSERT_TRUE(t) << t.log();
    snmp::notify_options o;
    o.user = priv_user();
    o.engine_id = sgcl::vector<byte>{byte(0x80), byte(0), byte(0), byte(0), byte(5), byte(1), byte(2), byte(3), byte(4), byte(5), byte(6), byte(7), byte(8)};
    auto sent = snmp::notify(sgcl::string(t.address()), snmp::oid("1.3.6.1.4.1.99999.0.7"), sgcl::vector<snmp::variable>{{snmp::oid("1.3.6.1.4.1.99999.3.3"), snmp::value::text("trap-one")}}, o);
    ASSERT_TRUE(sent) << str(sent.error().message());
    EXPECT_TRUE(t.logged("trap-one")) << t.log();
    EXPECT_TRUE(t.logged(".1.3.6.1.4.1.99999.0.7")) << t.log();
    o.inform = true;
    o.engine_id = {};
    o.timeout = 1 * second;
    sent = snmp::notify(sgcl::string(t.address()), snmp::oid("1.3.6.1.4.1.99999.0.8"), sgcl::vector<snmp::variable>{{snmp::oid("1.3.6.1.4.1.99999.3.4"), snmp::value::text("inform-two")}}, o);
    ASSERT_TRUE(sent) << str(sent.error().message()) << t.log();
    EXPECT_TRUE(t.logged("inform-two")) << t.log();
}

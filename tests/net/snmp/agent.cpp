//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp::agent's answers on their own (src/net/snmp/detail/agent.h):
// GET's exceptions, GETNEXT across fixed values, getters and handlers in
// name order, GETBULK's non-repeaters and repetitions, authorize (names a
// user may not read skipped, a write refused), SET's check before any
// commit and commitFailed, tooBig and GETBULK cut to the message size,
// USM's reports as the authoritative engine (unknown engine id with the
// engine's id, unknown user, wrong digest, the time window authenticated),
// SNMPv2c and messages that do not read dropped and counted, the work of
// one request bounded, the MIB changed while it serves, the API's
// boundaries; the receiver's queue dropping its oldest.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/eventually.h>
#include <tests/net/hook_throw.h>
#include <sgcl/async/async.h>
#include <sgcl/net/net.h>
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/agent.h>
#include <src/net/snmp/detail/notification.h>

#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace snmp = sgcl::net::snmp;
    namespace sd = sgcl::net::snmp::detail;
    using Bytes = std::vector<uint8_t>;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    const Bytes Engine = {0x80, 0, 0, 0, 5, 2, 2, 2, 2, 2, 2, 2, 2};

    snmp::user auth_user() {
        return snmp::user{.name = "auth", .auth = snmp::auth::sha1, .auth_password = "authpass123"};
    }

    // A serve's settings for the agent (engine Engine, users noauth, auth)
    tracked_ptr<sd::SnmpAgentSettings> settings(const snmp::agent& a, size_t max_size = 1472) {
        auto cfg = sd::snmp_agent_settings(a.users, a.authorize, Engine, 4, max_size);
        EXPECT_TRUE(cfg);
        return *cfg;
    }

    sd::SnmpPdu pdu(uint8_t type, std::initializer_list<snmp::oid> names) {
        sd::SnmpPdu p;
        p.type = type;
        p.request_id = 99;
        for (const auto& n : names) {
            p.bindings.push_back(snmp::variable{n, snmp::value()});
        }
        return p;
    }

    sd::SnmpPdu process(const snmp::agent& a, const sd::SnmpPdu& req, const std::string& user = "noauth") {
        auto cfg = settings(a);
        return sd::snmp_agent_process(*sd::SnmpAgentAccess::state(a), *cfg, user, req, 1000);
    }

    // An agent of a few fixed names, a getter and a handled table 1.3.6.1.4.1.9.2.1.<1..5>
    snmp::agent sample(tracked_ptr<std::atomic<int>> commits = {}) {
        snmp::agent a;
        a.users = {snmp::user{.name = "noauth"}, auth_user()};
        a.set(snmp::oid("1.3.6.1.4.1.9.1.0"), snmp::value::integer(1));
        a.set(snmp::oid("1.3.6.1.4.1.9.3.0"), function<snmp::value()>([] { return snmp::value::integer(3); }));
        snmp::handler h;
        h.get = [](const snmp::oid& n) -> optional<snmp::value> {
            const uint64_t i = n.arc(9).value_or(0);
            if (n.size() != 10 || i < 1 || i > 5) {
                return nullopt;
            }
            return snmp::value::integer(int32_t(100 + i));
        };
        h.next = [](const snmp::oid& after) -> optional<snmp::variable> {
            const snmp::oid col("1.3.6.1.4.1.9.2.1");
            uint64_t i = after.starts_with(col) && after.size() > col.size() ? after.arc(9).value_or(0) + 1 : (after < col ? 1 : 6);
            if (i > 5) {
                return nullopt;
            }
            return snmp::variable{snmp::oid({1, 3, 6, 1, 4, 1, 9, 2, 1, i}), snmp::value::integer(int32_t(100 + i))};
        };
        h.check = [](const snmp::oid& n, const snmp::value& v) -> optional<snmp::errc> {
            if (v.type() != snmp::type::integer) {
                return snmp::errc::wrong_type;
            }
            return n.arc(9).value_or(0) == 5 ? optional<snmp::errc>(snmp::errc::not_writable) : nullopt;
        };
        h.set = [commits](const snmp::oid& n, const snmp::value&) -> optional<snmp::errc> {
            if (commits) {
                commits->fetch_add(1);
            }
            return n.arc(9).value_or(0) == 4 ? optional<snmp::errc>(snmp::errc::resource_unavailable) : nullopt;
        };
        a.handle(snmp::oid("1.3.6.1.4.1.9.2"), h);
        return a;
    }
}

// GET: values, noSuchInstance of an object's missing instance, noSuchObject of a name of no object
TEST(SnmpAgent, GetValuesAndExceptions) {
    auto a = sample();
    auto r = process(a, pdu(sd::ber::get, {snmp::oid("1.3.6.1.4.1.9.1.0"), snmp::oid("1.3.6.1.4.1.9.3.0"), snmp::oid("1.3.6.1.4.1.9.2.1.3"), snmp::oid("1.3.6.1.4.1.9.2.1.9"),
                                           snmp::oid("1.3.6.1.4.1.9.1.1"), snmp::oid("1.3.6.1.4.1.77.0"), snmp::oid("1.3.6.1.2.1.1.1.0")}));
    EXPECT_EQ(r.type, sd::ber::response);
    EXPECT_EQ(r.request_id, 99);
    EXPECT_EQ(r.error_status, 0);
    ASSERT_EQ(r.bindings.size(), 7u);
    EXPECT_EQ(*r.bindings[0].value.as_int(), 1);
    EXPECT_EQ(*r.bindings[1].value.as_int(), 3);
    EXPECT_EQ(*r.bindings[2].value.as_int(), 103);
    EXPECT_EQ(r.bindings[3].value.type(), snmp::type::no_such_instance);
    EXPECT_EQ(r.bindings[4].value.type(), snmp::type::no_such_instance);
    EXPECT_EQ(r.bindings[5].value.type(), snmp::type::no_such_object);
    EXPECT_EQ(str(*r.bindings[6].value.as_text()), "SGCL");
}

// GETNEXT and GETBULK walk fixed names, getters and the handler's rows in order
TEST(SnmpAgent, NextAndBulkInOrder) {
    auto a = sample();
    std::vector<std::string> walk;
    snmp::oid at("1.3.6.1.4.1.9");
    for (;;) {
        auto r = process(a, pdu(sd::ber::get_next, {at}));
        ASSERT_EQ(r.bindings.size(), 1u);
        if (r.bindings[0].value.type() == snmp::type::end_of_mib_view || !r.bindings[0].name.starts_with(snmp::oid("1.3.6.1.4.1.9"))) {
            break;
        }
        walk.push_back(str(r.bindings[0].name.to_string()));
        at = r.bindings[0].name;
    }
    EXPECT_EQ(walk, (std::vector<std::string>{"1.3.6.1.4.1.9.1.0", "1.3.6.1.4.1.9.2.1.1", "1.3.6.1.4.1.9.2.1.2", "1.3.6.1.4.1.9.2.1.3", "1.3.6.1.4.1.9.2.1.4",
                                              "1.3.6.1.4.1.9.2.1.5", "1.3.6.1.4.1.9.3.0"}));
    // GETBULK: one non-repeater, two repeaters four times
    auto b = pdu(sd::ber::get_bulk, {snmp::oid("1.3.6.1.4.1.9.1"), snmp::oid("1.3.6.1.4.1.9.2"), snmp::oid("1.3.6.1.4.1.9.3")});
    b.error_status = 1;
    b.error_index = 4;
    auto r = process(a, b);
    ASSERT_EQ(r.bindings.size(), 1u + 2 * 4);
    EXPECT_EQ(r.bindings[0].name, snmp::oid("1.3.6.1.4.1.9.1.0"));
    EXPECT_EQ(r.bindings[1].name, snmp::oid("1.3.6.1.4.1.9.2.1.1"));
    EXPECT_EQ(r.bindings[2].name, snmp::oid("1.3.6.1.4.1.9.3.0"));
    EXPECT_EQ(r.bindings[3].name, snmp::oid("1.3.6.1.4.1.9.2.1.2"));
    // after the MIB's end: endOfMibView
    auto end = process(a, pdu(sd::ber::get_next, {snmp::oid("2.999")}));
    EXPECT_EQ(end.bindings[0].value.type(), snmp::type::end_of_mib_view);
    // every repeater past the end: the bulk stops early
    auto past = pdu(sd::ber::get_bulk, {snmp::oid("2.999")});
    past.error_index = 1000;
    EXPECT_EQ(process(a, past).bindings.size(), 1u);
    // negative non-repeaters and repetitions read as 0
    auto neg = pdu(sd::ber::get_bulk, {snmp::oid("1.3.6.1.4.1.9")});
    neg.error_status = -5;
    neg.error_index = -5;
    EXPECT_EQ(process(a, neg).bindings.size(), 0u);
}

// authorize: names a user may not read are noSuchObject to GET and skipped by GETNEXT; writes need its yes
TEST(SnmpAgent, AuthorizeReadsAndWrites) {
    auto a = sample();
    a.authorize = [](const sgcl::string& user, const snmp::oid& n, snmp::access x) {
        if (x == snmp::access::write) {
            return user.as_string_view() == "auth";
        }
        return !n.starts_with(snmp::oid("1.3.6.1.4.1.9.2"));
    };
    auto g = process(a, pdu(sd::ber::get, {snmp::oid("1.3.6.1.4.1.9.2.1.1")}));
    EXPECT_EQ(g.bindings[0].value.type(), snmp::type::no_such_object);
    auto n = process(a, pdu(sd::ber::get_next, {snmp::oid("1.3.6.1.4.1.9.1.0")}));
    EXPECT_EQ(n.bindings[0].name, snmp::oid("1.3.6.1.4.1.9.3.0"));   // the table skipped
    auto s = pdu(sd::ber::set, {snmp::oid("1.3.6.1.4.1.9.2.1.1")});
    s.bindings[0].value = snmp::value::integer(5);
    EXPECT_EQ(process(a, s, "noauth").error_status, int(snmp::errc::no_access));
    EXPECT_EQ(process(a, s, "auth").error_status, 0);
    // the default: everyone reads, nobody writes
    auto d = sample();
    EXPECT_EQ(process(d, s, "auth").error_status, int(snmp::errc::no_access));
}

// SET: every binding checked before any commit; a commit's failure is commitFailed at its index
TEST(SnmpAgent, SetChecksThenCommits) {
    tracked_ptr<std::atomic<int>> commits = make_tracked<std::atomic<int>>(0);
    auto a = sample(commits);
    a.authorize = [](const sgcl::string&, const snmp::oid&, snmp::access) {
        return true;
    };
    auto s = pdu(sd::ber::set, {snmp::oid("1.3.6.1.4.1.9.2.1.1"), snmp::oid("1.3.6.1.4.1.9.2.1.5")});
    s.bindings[0].value = snmp::value::integer(1);
    s.bindings[1].value = snmp::value::integer(1);
    auto r = process(a, s);
    EXPECT_EQ(r.error_status, int(snmp::errc::not_writable));
    EXPECT_EQ(r.error_index, 2);
    EXPECT_EQ(commits->load(), 0);   // nothing committed: the check of the second refused
    s.bindings[1].name = snmp::oid("1.3.6.1.4.1.9.2.1.2");
    s.bindings[1].value = snmp::value::text("x");
    EXPECT_EQ(process(a, s).error_status, int(snmp::errc::wrong_type));
    EXPECT_EQ(commits->load(), 0);
    s.bindings[1].value = snmp::value::integer(2);
    r = process(a, s);
    EXPECT_EQ(r.error_status, 0);
    EXPECT_EQ(commits->load(), 2);
    ASSERT_EQ(r.bindings.size(), 2u);
    // a commit that fails: commitFailed at its index
    s.bindings[1].name = snmp::oid("1.3.6.1.4.1.9.2.1.4");
    r = process(a, s);
    EXPECT_EQ(r.error_status, int(snmp::errc::commit_failed));
    EXPECT_EQ(r.error_index, 2);
    // a fixed name: notWritable; a name of nothing: noCreation; an exception value: wrongType
    auto f = pdu(sd::ber::set, {snmp::oid("1.3.6.1.4.1.9.1.0")});
    f.bindings[0].value = snmp::value::integer(1);
    EXPECT_EQ(process(a, f).error_status, int(snmp::errc::not_writable));
    f.bindings[0].name = snmp::oid("1.3.6.1.4.1.10.0");
    EXPECT_EQ(process(a, f).error_status, int(snmp::errc::no_creation));
    f.bindings[0].value = snmp::value::exception(snmp::type::no_such_object);
    EXPECT_EQ(process(a, f).error_status, int(snmp::errc::wrong_type));
}

// Whole messages: discovery, USM's reports, the time window, v2c and garbage dropped and counted, tooBig,
// GETBULK cut to the size
TEST(SnmpAgent, MessagesAndReports) {
    auto a = sample();
    auto cfg = settings(a, 600);
    auto& st = *sd::SnmpAgentAccess::state(a);
    st.start_ns.store(time::detail::now_nanos());
    sd::UsmKeys keys = cfg->users[1].keys;
    auto request = [&](const std::string& user, uint8_t flags, const Bytes& engine, uint32_t boots, uint32_t time, const sd::SnmpPdu& p, const sd::UsmKeys* k) {
        sd::SnmpV3 m;
        m.msg_id = 555;
        m.flags = flags;
        m.engine_id = engine;
        m.boots = boots;
        m.time = time;
        m.user = user;
        m.pdu = p;
        return sd::v3_encode(m, k, 0);
    };
    auto answer = [&](const Bytes& in, sd::SnmpV3& out, const sd::UsmKeys* k = nullptr) {
        Bytes reply;
        if (!sd::snmp_agent_answer(st, *cfg, in.data(), in.size(), reply)) {
            return false;
        }
        sd::SnmpV3Head h;
        EXPECT_TRUE(sd::v3_parse(reply.data(), reply.size(), h));
        EXPECT_EQ(h.msg_id, 555);
        if (k && (h.flags & sd::SnmpFlagAuth)) {
            EXPECT_TRUE(sd::v3_authentic(reply.data(), reply.size(), h, *k));
        }
        EXPECT_TRUE(sd::v3_scoped(h, k, out));
        return true;
    };
    const auto get = pdu(sd::ber::get, {snmp::oid("1.3.6.1.4.1.9.1.0")});
    sd::SnmpV3 out;
    // discovery: an empty engine id → usmStatsUnknownEngineIDs with this engine's id, boots and time
    ASSERT_TRUE(answer(request("", sd::SnmpFlagReportable, {}, 0, 0, pdu(sd::ber::get, {}), nullptr), out));
    EXPECT_EQ(out.pdu.type, sd::ber::report);
    EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.15.1.1.4.0"));
    EXPECT_EQ(out.engine_id, Engine);
    EXPECT_EQ(out.boots, 4u);
    // not reportable: no report
    Bytes reply;
    EXPECT_FALSE(sd::snmp_agent_answer(st, *cfg, request("", 0, {}, 0, 0, get, nullptr).data(), request("", 0, {}, 0, 0, get, nullptr).size(), reply));
    // an unknown user; a level the user does not have
    ASSERT_TRUE(answer(request("who", sd::SnmpFlagReportable, Engine, 4, 0, get, nullptr), out));
    EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.15.1.1.3.0"));
    ASSERT_TRUE(answer(request("auth", sd::SnmpFlagReportable, Engine, 4, 0, get, nullptr), out));
    EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.15.1.1.1.0"));
    // a wrong key: wrongDigests, unauthenticated
    sd::UsmKeys wrong = keys;
    wrong.auth_key.as_span().data()[0] ^= byte(1);
    ASSERT_TRUE(answer(request("auth", sd::SnmpFlagReportable | sd::SnmpFlagAuth, Engine, 4, 0, get, &wrong), out));
    EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.15.1.1.5.0"));
    EXPECT_EQ(out.flags & 3, 0);
    // out of the time window (other boots, time 200 s off): notInTimeWindows, authenticated, with the time
    for (auto [boots, time] : {std::pair<uint32_t, uint32_t>{3, 0}, {4, 200}}) {
        ASSERT_TRUE(answer(request("auth", sd::SnmpFlagReportable | sd::SnmpFlagAuth, Engine, boots, time, get, &keys), out, &keys));
        EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.15.1.1.2.0"));
        EXPECT_EQ(out.flags & 3, sd::SnmpFlagAuth);
        EXPECT_EQ(out.boots, 4u);
    }
    // within the window: the answer, at the request's level
    ASSERT_TRUE(answer(request("auth", sd::SnmpFlagReportable | sd::SnmpFlagAuth, Engine, 4, 100, get, &keys), out, &keys));
    EXPECT_EQ(out.pdu.type, sd::ber::response);
    EXPECT_EQ(*out.pdu.bindings[0].value.as_int(), 1);
    // a context of another name: snmpUnknownContexts
    {
        sd::SnmpV3 m;
        m.msg_id = 555;
        m.flags = sd::SnmpFlagReportable;
        m.engine_id = Engine;
        m.boots = 4;
        m.user = "noauth";
        m.context_name = "vrf-blue";
        m.pdu = get;
        ASSERT_TRUE(answer(sd::v3_encode(m, nullptr, 0), out));
        EXPECT_EQ(out.pdu.bindings[0].name, snmp::oid("1.3.6.1.6.3.12.1.5.0"));
    }
    // v2c and garbage: dropped, counted
    const uint32_t models = st.stats.unknown_models.load(), invalid = st.stats.invalid.load();
    const Bytes v2 = sd::v2c_encode("public", get);
    EXPECT_FALSE(sd::snmp_agent_answer(st, *cfg, v2.data(), v2.size(), reply));
    const Bytes junk = {0x30, 0x84, 0xFF, 0xFF, 0xFF, 0xF0, 0x02, 0x01, 0x03};
    EXPECT_FALSE(sd::snmp_agent_answer(st, *cfg, junk.data(), junk.size(), reply));
    EXPECT_EQ(st.stats.unknown_models.load(), models + 1);
    EXPECT_EQ(st.stats.invalid.load(), invalid + 1);
    // 100 names in a GET of a 600-byte agent: tooBig with no bindings
    sd::SnmpPdu many;
    many.type = sd::ber::get;
    for (int i = 0; i < 100; ++i) {
        many.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.4.1.9.1.0"), snmp::value()});
    }
    ASSERT_TRUE(answer(request("noauth", sd::SnmpFlagReportable, Engine, 4, 0, many, nullptr), out));
    EXPECT_EQ(out.pdu.error_status, int(snmp::errc::too_big));
    EXPECT_TRUE(out.pdu.bindings.empty());
    // GETBULK of the whole MIB many times over: cut to what fits in 600 bytes
    auto bulk = pdu(sd::ber::get_bulk, {snmp::oid("1.3")});
    bulk.error_index = 1000;
    Bytes in = request("noauth", sd::SnmpFlagReportable, Engine, 4, 0, bulk, nullptr);
    ASSERT_TRUE(sd::snmp_agent_answer(st, *cfg, in.data(), in.size(), reply));
    EXPECT_LE(reply.size(), 600u);
    ASSERT_TRUE(answer(in, out));
    EXPECT_EQ(out.pdu.error_status, 0);
    EXPECT_GT(out.pdu.bindings.size(), 5u);
}

// One request's work is bounded: a GETBULK of 2^31 repetitions whose repeaters pass names the user may not
// read is genErr once its calls pass SnmpAgentWork, its cost not the MIB's size times the repeaters
TEST(SnmpAgent, WorkBounded) {
    snmp::agent a;
    a.users = {snmp::user{.name = "noauth"}};
    for (int i = 0; i < 5000; ++i) {
        a.set(snmp::oid({1, 3, 6, 1, 4, 1, 7, uint64_t(i)}), snmp::value::integer(i));
    }
    a.authorize = [](const sgcl::string&, const snmp::oid& n, snmp::access) {
        return !n.starts_with(snmp::oid("1.3.6.1.4.1.7"));
    };
    // a hundred repeaters, each passing the 5000 names it may not read
    sd::SnmpPdu b;
    b.type = sd::ber::get_bulk;
    for (int i = 0; i < 100; ++i) {
        b.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.4.1"), snmp::value()});
    }
    b.error_index = 2147483647;
    const auto t0 = std::chrono::steady_clock::now();
    auto r = process(a, b);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(2));
    EXPECT_EQ(r.error_status, int(snmp::errc::gen_err));
}

// The MIB changed while requests come: sets and removes during walks; every walk ends
TEST(SnmpAgent, MibChangesWhileServing) {
    snmp::agent a;
    a.users = {snmp::user{.name = "noauth"}};
    for (int i = 0; i < 200; ++i) {
        a.set(snmp::oid({1, 3, 6, 1, 4, 1, 8, uint64_t(i), 0}), snmp::value::integer(i));
    }
    auto bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(bound);
    auto served = async::spawn(a.async_serve(*bound));
    std::atomic<bool> done = {false};
    std::thread writer([&] {
        for (int k = 0; !done.load(); ++k) {
            a.set(snmp::oid({1, 3, 6, 1, 4, 1, 8, uint64_t(k % 300), 0}), snmp::value::integer(k));
            a.remove(snmp::oid({1, 3, 6, 1, 4, 1, 8, uint64_t((k * 7) % 300)}));
        }
    });
    snmp::options o;
    o.user = snmp::user{.name = "noauth"};
    o.timeout = 2 * second;
    auto c = snmp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(bound->local_endpoint().port())), o);
    ASSERT_TRUE(c);
    for (int i = 0; i < 10; ++i) {
        auto w = c->walk(snmp::oid("1.3.6.1.4.1.8"));
        ASSERT_TRUE(w) << str(w.error().message());
        EXPECT_LE(w->size(), 300u);
    }
    done.store(true);
    writer.join();
    a.close();
    EXPECT_FALSE(served.wait());
}

// The API's boundaries: names of no arcs, a name inside a handled subtree, a handled subtree inside
// another, the system group, an engine id of a wrong size, serving_engine_id
TEST(SnmpAgent, Boundaries) {
    snmp::agent a;
    EXPECT_THROW(a.set(snmp::oid(), snmp::value()), std::invalid_argument);
    EXPECT_THROW(a.set(snmp::oid("1.3.6.1"), function<snmp::value()>()), std::invalid_argument);
    EXPECT_THROW(a.handle(snmp::oid(), snmp::handler{}), std::invalid_argument);
    a.handle(snmp::oid("1.3.6.1.4.1.5"), snmp::handler{});
    EXPECT_THROW(a.set(snmp::oid("1.3.6.1.4.1.5.1.0"), snmp::value()), std::invalid_argument);
    EXPECT_THROW(a.handle(snmp::oid("1.3.6.1.4.1.5.2"), snmp::handler{}), std::invalid_argument);
    a.handle(snmp::oid("1.3.6.1.4.1"), snmp::handler{});   // takes the inner subtree's place
    a.remove(snmp::oid("1.3.6.1.4.1"));
    a.set(snmp::oid("1.3.6.1.4.1.5.1.0"), snmp::value::integer(1));   // no longer handled
    // the system group answers; removed, GETNEXT finds the next group
    auto r = process(a, pdu(sd::ber::get, {snmp::oid("1.3.6.1.2.1.1.2.0"), snmp::oid("1.3.6.1.2.1.1.5.0")}));
    EXPECT_EQ(*r.bindings[0].value.as_oid(), snmp::oid("0.0"));
    EXPECT_FALSE(r.bindings[1].value.as_text()->empty());
    a.remove(snmp::oid("1.3.6.1.2.1.1"));
    auto n = process(a, pdu(sd::ber::get_next, {snmp::oid("1.3.6.1.2.1")}));
    EXPECT_FALSE(n.bindings[0].name.starts_with(snmp::oid("1.3.6.1.2.1.1")));
    // an empty request: an empty answer
    EXPECT_TRUE(process(a, pdu(sd::ber::get, {})).bindings.empty());
    // the engine id: one made (enterprise 67295, format 5), or the field's; a wrong size refused at serve
    auto id = a.serving_engine_id();
    ASSERT_EQ(id.size(), 13u);
    EXPECT_EQ(uint8_t(id[0]), 0x80);
    EXPECT_EQ(uint8_t(id[4]), 0x05);
    EXPECT_NE(snmp::agent().serving_engine_id(), id);
    a.engine_id = sgcl::vector<byte>{byte(1), byte(2)};
    auto bad = a.serve(sgcl::string("127.0.0.1:0"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), std::errc::invalid_argument);
    a.engine_id = {};
    a.users = {snmp::user{.name = "short", .auth = snmp::auth::sha1, .auth_password = "1234567"}};
    bad = a.serve(sgcl::string("127.0.0.1:0"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), snmp::errc::weak_password);
    EXPECT_EQ(a.answered(), 0u);
    snmp::agent b;
    b.close();   // before any serve
    auto closed = b.serve(sgcl::string("127.0.0.1:0"));
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code(), sgcl::net::errc::server_closed);
}

// The receiver's queue: past its size the oldest go, counted; the process engine id made once
// RFC 3411 §5 (SnmpEngineID, item 3): the first four octets are the IANA
// Private Enterprise Number with the very first bit set — the RFC's Acme,
// enterprises 696, is '800002b8'H; the SGCL Project's 67295 (0x000106DF) is
// '800106DF'H — the fifth octet the format (5: octets, administratively
// assigned, at most 27 of them), then the octets: here 8 random ones, 13 in
// all, within SIZE(5..32), neither all zeros nor all 'ff'H. The process's id
// and an agent's made one alike; two agents differ only in the random part
TEST(SnmpAgent, EngineIdCarriesTheEnterpriseNumber) {
    static_assert((0x80000000u | 67295u) == 0x800106DFu);
    const uint8_t prefix[5] = {0x80, 0x01, 0x06, 0xDF, 0x05};
    const snmp::agent a, b;
    const sgcl::vector<byte> ids[] = {snmp::process_engine_id(), a.serving_engine_id(), b.serving_engine_id()};
    for (const auto& id : ids) {
        ASSERT_EQ(id.size(), 13u);
        for (size_t i = 0; i < 5; ++i) {
            EXPECT_EQ(uint8_t(id[i]), prefix[i]) << "octet " << i;
        }
        const uint32_t enterprise = (uint32_t(id[0]) << 24 | uint32_t(id[1]) << 16 | uint32_t(id[2]) << 8 | uint32_t(id[3])) & 0x7FFFFFFFu;
        EXPECT_EQ(enterprise, 67295u);
    }
    EXPECT_NE(ids[1], ids[2]);   // 8 random octets each: equal once in 2^64
}

TEST(SnmpAgent, ReceiverQueueDropsOldest) {
    snmp::receiver_options o;
    o.queue = 2;
    auto r = snmp::trap_receiver::listen("127.0.0.1:0", o);
    ASSERT_TRUE(r);
    auto u = sgcl::net::udp::connect(sgcl::string("127.0.0.1:" + std::to_string(r->local_endpoint().port())));
    ASSERT_TRUE(u);
    for (int i = 0; i < 4; ++i) {
        sd::SnmpPdu p;
        p.type = sd::ber::trap;
        p.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.2.1.1.3.0"), snmp::value::timeticks(uint32_t(i))});
        p.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.6.3.1.1.4.1.0"), snmp::value::object_id(snmp::oid("1.3.6.1.4.1.1.0.1"))});
        Bytes m = sd::v2c_encode("public", p);
        sgcl::vector<byte> b(m.size());
        std::copy(m.begin(), m.end(), reinterpret_cast<uint8_t*>(b.data()));
        ASSERT_TRUE(u->send(b.as_slice()));
    }
    for (int i = 0; i < 100 && r->dropped() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(r->dropped(), 2u);
    auto a = r->receive();
    auto b = r->receive();
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->uptime, 2u);
    EXPECT_EQ(b->uptime, 3u);
    // a trap without sysUpTime.0 and snmpTrapOID.0 first: dropped
    sd::SnmpPdu p;
    p.type = sd::ber::trap;
    p.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.4.1.1"), snmp::value::integer(1)});
    Bytes m = sd::v2c_encode("public", p);
    snmp::notification n;
    Bytes reply;
    EXPECT_FALSE(sd::snmp_receive(*tracked_ptr<sd::SnmpReceiverState>(make_tracked<sd::SnmpReceiverState>(1)), m.data(), m.size(), {}, n, reply));
    (void)u->close();
    r->close();   // a receiver's close() reports nothing (DESIGN 1017 (a))
    EXPECT_EQ(snmp::process_engine_id(), snmp::process_engine_id());
    EXPECT_EQ(snmp::process_engine_id().size(), 13u);
    // a v3 notification needs a user
    snmp::notify_options no;
    auto sent = snmp::notify("127.0.0.1:9", snmp::oid("1.3.6.1.4.1.1.0.1"), {}, no);
    ASSERT_FALSE(sent);
    EXPECT_EQ(sent.error().code(), std::errc::invalid_argument);
}

// An answer's memory and work grow with its bindings, bounded per binding
TEST(SnmpAgent, AnswerCostsPerBinding) {
    auto a = sample();
    auto cfg = settings(a, 65000);
    auto& st = *sd::SnmpAgentAccess::state(a);
    auto gen = [](size_t n) {
        sd::SnmpV3 m;
        m.msg_id = 1;
        m.flags = sd::SnmpFlagReportable;
        m.engine_id = Engine;
        m.boots = 4;
        m.user = "noauth";
        m.pdu.type = sd::ber::get;
        for (size_t i = 0; i < n; ++i) {
            m.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.4.1.9.1.0"), snmp::value()});
        }
        return sd::v3_encode(m, nullptr, 0);
    };
    auto run = [&](const Bytes& in) {
        Bytes reply;
        sd::snmp_agent_answer(st, *cfg, in.data(), in.size(), reply);
        return reply.size();
    };
    linearity::Options lo;
    lo.n = 32;
    lo.max_n = 2048;
    EXPECT_LINEAR(gen, run, lo);
    EXPECT_MEMORY_LINEAR(gen, run, memory_linearity::Options{.n = 500, .peak_per_unit = 1024, .allocated_per_unit = 2048});
}

// A handler's get that throws while the agent serves a socket, both kinds:
// that request goes unanswered (its GET stopped by the client), on_error is
// told once a request, and the serve goes on: a GET of a name the handler
// answers, from another client, then gets its value; on_unhandled hears
// nothing. Before, the serve ended with the exception, its socket closed
// (DESIGN 1144), and a program serving with async::go heard it in
// on_unhandled, whose default handler ends the process (DESIGN 1244)
TEST(SnmpAgent, AThrowingHandlerDropsThatRequestAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    snmp::agent a;
    a.users = {snmp::user{.name = "noauth"}};
    hook_throw::tell_into(a, log);
    // .1.1 throws a std::exception, .1.2 an int, .1.3 is answered 103
    snmp::handler h;
    h.get = [](const snmp::oid& n) -> optional<snmp::value> {
        const uint64_t i = n.arc(9).value_or(0);
        if (i == 1) {
            hook_throw::raise(hook_throw::kind::standard);
        }
        if (i == 2) {
            hook_throw::raise(hook_throw::kind::other);
        }
        return snmp::value::integer(int32_t(100 + i));
    };
    a.handle(snmp::oid("1.3.6.1.4.1.9.2"), h);
    auto bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(bound);
    auto served = async::spawn(a.async_serve(*bound));
    const sgcl::string at("127.0.0.1:" + std::to_string(bound->local_endpoint().port()));
    for (uint64_t i = 1; i <= 2; ++i) {
        snmp::options o;
        o.user = snmp::user{.name = "noauth"};
        o.retries = 0;
        o.timeout = 30 * second;   // the discovery's answer comes: a net (RULES, tests under load)
        async::stop_source stop;
        o.stop = stop.token();
        auto c = snmp::client::connect(at, o);
        ASSERT_TRUE(c) << str(c.error().message());
        auto got = async::spawn(c->async_get(snmp::oid({1, 3, 6, 1, 4, 1, 9, 2, 1, i})));
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == size_t(i); })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(size_t(i - 1)), hook_throw::kinds[i - 1])) << log->at(size_t(i - 1));
        EXPECT_NE(log->at(size_t(i - 1)).find("a hook on a request of 127.0.0.1:"), std::string::npos) << log->at(size_t(i - 1));
        stop.request_stop();
        EXPECT_FALSE(got.wait()) << i;   // never answered
        EXPECT_FALSE(bound->is_closed()) << i;
    }
    snmp::options o;
    o.user = snmp::user{.name = "noauth"};
    o.timeout = 30 * second;
    auto c = snmp::client::connect(at, o);
    ASSERT_TRUE(c) << str(c.error().message());
    auto v = c->get(snmp::oid("1.3.6.1.4.1.9.2.1.3"));
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_EQ(v->as_int(), optional<int64_t>(103));
    a.close();
    (void)served.wait();   // ended by close()
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// What the drop harness's row net::snmp::agent leaves while its serve runs
// (tests/drop/left.h: the agent's state, its serve's settings and the list
// of the serves running, SnmpAgentState::serves, which close() zeroes; DESIGN
// 1340, 1388) goes once that work ends: the serve ended by its socket's
// close, the agent never closed ("A serve that ends by itself (its socket
// closed) zeroes its keys as it ends", docs/sgcl/net/snmp/agent/close.md),
// and in a second round by the agent's close(); the agent and the socket
// dropped, a
// collection with wait leaves no more objects of a type named SnmpAgent* (the
// state, the settings, the list's buffer of tracked_ptr<SnmpAgentSettings>)
// than before it
TEST(SnmpAgent, AServesSettingsGoOnceItsServeEnds) {
    const auto live = [] {
        return live_objects_named("SnmpAgent");
    };
    for (const bool by_close : {false, true}) {
        collector::force_collect(true);
        const size_t before = live();   // counted from the test's own start (an earlier test's agent may still go)
        size_t serving = 0;
        off_frame([&] {
            snmp::agent a;
            a.users = {snmp::user{.name = "noauth"}, auth_user()};
            a.set(snmp::oid("1.3.6.1.4.1.9.1.0"), snmp::value::integer(1));
            auto bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
            ASSERT_TRUE(bound);
            auto served = async::spawn(a.async_serve(*bound));
            snmp::options o;
            o.user = snmp::user{.name = "noauth"};
            o.timeout = 30 * second;   // a net (RULES, tests under load)
            auto c = snmp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(bound->local_endpoint().port())), o);
            ASSERT_TRUE(c) << str(c.error().message());
            auto v = c->get(snmp::oid("1.3.6.1.4.1.9.1.0"));   // the serve runs, its settings listed
            ASSERT_TRUE(v) << str(v.error().message());
            serving = live();
            if (by_close) {
                a.close();
            } else {
                (void)bound->close();
            }
            EXPECT_FALSE(served.wait());   // ended: server_closed, or the socket's own close
        });
        // the state, a serve's settings and the list's buffer, at least
        EXPECT_GE(serving, before + 3) << "by_close " << by_close;
        EXPECT_TRUE(test_wait::eventually([&] {
            collector::force_collect(true);
            return live() <= before;
        })) << "by_close " << by_close << ": " << live() << " objects named SnmpAgent* left, " << before << " before";
    }
}

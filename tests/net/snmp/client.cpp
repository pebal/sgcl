//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp::client against agents of the test's own (a UDP socket that
// answers as each case needs): answers of another request id or msgID,
// unauthenticated answers at authPriv, and an unauthenticated
// notInTimeWindow report are waited past (off-path spoofing: the answer
// taken is the agent's to this request alone); request ids and msgIDs
// random, never a counter; retries and the timeout of a silent agent; stop
// and close in flight; a walk of an agent that does not move forward
// ended; many tasks at once on one client against the module's agent; the
// default handle and the API's boundaries.
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <sgcl/core/thread.h>
#include <sgcl/net/net.h>
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/message.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <set>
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

    // An agent of the test's: each datagram given to `answer`, whose datagrams go back to the sender
    class fake_agent {
    public:
        using Answer = std::function<std::vector<Bytes>(const Bytes&)>;

        explicit fake_agent(Answer answer)
        : _answer(std::move(answer)) {
            auto u = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
            _port = u->local_endpoint().port();
            // sgcl::thread: the closure holds a udp handle (a tracked word), kept in a managed node
            _thread = sgcl::thread([this, u = *u]() {
                sgcl::vector<byte> buf(65536);
                for (;;) {
                    auto d = u.receive_from(buf.as_slice());
                    if (!d) {
                        if (_stop.load() || u.is_closed()) {
                            return;
                        }
                        continue;
                    }
                    Bytes in(reinterpret_cast<const uint8_t*>(buf.data()), reinterpret_cast<const uint8_t*>(buf.data()) + d->size);
                    {
                        std::lock_guard<std::mutex> g(_lock);
                        _received.push_back(in);
                        _ports.insert(d->from.port());
                    }
                    for (const Bytes& out : _answer(in)) {
                        sgcl::vector<byte> b(out.size());
                        std::copy(out.begin(), out.end(), reinterpret_cast<uint8_t*>(b.data()));
                        (void)u.send_to(b.as_slice(), d->from);
                    }
                }
            });
            _socket = *u;
        }

        ~fake_agent() {
            _stop.store(true);
            (void)_socket.close();
            _thread.join();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

        std::vector<Bytes> received() {
            std::lock_guard<std::mutex> g(_lock);
            return _received;
        }

        // the source ports the datagrams came from
        size_t ports() {
            std::lock_guard<std::mutex> g(_lock);
            return _ports.size();
        }

    private:
        Answer _answer;
        int _port = 0;
        sgcl::net::udp::socket _socket;
        sgcl::thread _thread;
        std::atomic<bool> _stop = {false};
        std::mutex _lock;
        std::vector<Bytes> _received;
        std::set<uint16_t> _ports;
    };

    sd::SnmpPdu response_to(const sd::SnmpPdu& req, int32_t id_delta = 0) {
        sd::SnmpPdu r;
        r.type = sd::ber::response;
        r.request_id = req.request_id + id_delta;
        for (const auto& b : req.bindings) {
            r.bindings.push_back(snmp::variable{b.name, snmp::value::integer(id_delta == 0 ? 1 : 666)});
        }
        return r;
    }

    snmp::options quick() {
        snmp::options o;
        o.timeout = 300 * millisecond;
        o.retries = 0;
        return o;
    }

    const Bytes Engine = {0x80, 0, 0, 0, 5, 1, 1, 1, 1, 1, 1, 1, 1};

    snmp::user priv_user() {
        return snmp::user{.name = "u", .auth = snmp::auth::sha256, .auth_password = "authpass123", .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"};
    }

    sd::UsmKeys keys_of(const snmp::user& u) {
        sd::UsmKeys k;
        crypto::secret_bytes ku, pku;
        sd::usm_password_key(u.auth, u.auth_password.as_string_view(), ku);
        sd::usm_password_key(u.auth, u.privacy_password.as_string_view(), pku);
        k.auth = u.auth;
        k.privacy = u.privacy;
        k.auth_key = sd::usm_localize(u.auth, ku, Engine.data(), Engine.size());
        k.priv_key = sd::usm_priv_key(u.auth, u.privacy, pku, Engine.data(), Engine.size());
        return k;
    }
}

// v2c: an answer of another request id first, then the agent's: the agent's taken
TEST(SnmpClient, AnswerOfAnotherIdWaitedPast) {
    fake_agent a([](const Bytes& in) {
        std::string community;
        sd::SnmpPdu req;
        if (!sd::v2c_decode(in.data(), in.size(), community, req)) {
            return std::vector<Bytes>{};
        }
        return std::vector<Bytes>{sd::v2c_encode(community, response_to(req, 1)), sd::v2c_encode(community, response_to(req, -1)), sd::v2c_encode(community, response_to(req))};
    });
    auto c = snmp::client::connect(sgcl::string(a.address()), quick());
    ASSERT_TRUE(c);
    auto v = c->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_EQ(*v->as_int(), 1);
}

// Request ids (and v3 msgIDs) random: 200 requests, all different, never one after another
TEST(SnmpClient, IdsUnpredictable) {
    fake_agent a([](const Bytes& in) {
        std::string community;
        sd::SnmpPdu req;
        if (!sd::v2c_decode(in.data(), in.size(), community, req)) {
            return std::vector<Bytes>{};
        }
        return std::vector<Bytes>{sd::v2c_encode(community, response_to(req))};
    });
    auto c = snmp::client::connect(sgcl::string(a.address()), quick());
    ASSERT_TRUE(c);
    for (int i = 0; i < 200; ++i) {
        ASSERT_TRUE(c->get(snmp::oid("1.3.6.1.2.1.1.5.0")));
    }
    std::set<int32_t> ids;
    int32_t last = 0;
    int consecutive = 0;
    for (const Bytes& m : a.received()) {
        std::string community;
        sd::SnmpPdu req;
        ASSERT_TRUE(sd::v2c_decode(m.data(), m.size(), community, req));
        EXPECT_GT(req.request_id, 0);
        ids.insert(req.request_id);
        consecutive += req.request_id == last + 1;
        last = req.request_id;
    }
    EXPECT_EQ(ids.size(), 200u);
    EXPECT_LE(consecutive, 1);
    EXPECT_EQ(a.received().size(), 200u);
    // one request at a time: one socket (its random port) for them all, made once, not one a request (review
    // c1-g18-b M1: a socket made, connected and closed per request was 52 us of system time a GET)
    EXPECT_EQ(a.ports(), 1u);
}

// v3: the discovery answered, then a forged answer (no MAC) and one of another msgID before the agent's:
// the agent's taken; an unauthenticated notInTimeWindow report does not move the client's time
TEST(SnmpClient, ForgedV3AnswersWaitedPast) {
    const snmp::user u = priv_user();
    const sd::UsmKeys keys = keys_of(u);
    std::atomic<int> requests = {0};
    fake_agent a([&](const Bytes& in) {
        sd::SnmpV3Head h;
        std::vector<Bytes> out;
        if (!sd::v3_parse(in.data(), in.size(), h)) {
            return out;
        }
        sd::SnmpV3 m;
        m.msg_id = h.msg_id;
        m.engine_id = Engine;
        m.boots = 7;
        m.time = 1000;
        m.user = h.user;
        m.context_engine = Engine;
        if (h.engine_id.empty()) {
            // discovery: usmStatsUnknownEngineIDs
            m.pdu.type = sd::ber::report;
            m.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.6.3.15.1.1.4.0"), snmp::value::counter32(1)});
            out.push_back(sd::v3_encode(m, nullptr, 0));
            return out;
        }
        sd::SnmpV3 req;
        if (!sd::v3_authentic(in.data(), in.size(), h, keys) || !sd::v3_scoped(h, &keys, req)) {
            return out;
        }
        ++requests;
        // 1. an unauthenticated notInTimeWindow report with the right msgID (boots 99): ignored
        sd::SnmpV3 r = m;
        r.boots = 99;
        r.pdu.type = sd::ber::report;
        r.pdu.request_id = req.pdu.request_id;
        r.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.6.3.15.1.1.2.0"), snmp::value::counter32(1)});
        out.push_back(sd::v3_encode(r, nullptr, 0));
        // 2. an unauthenticated response at noAuthNoPriv: ignored
        sd::SnmpV3 f = m;
        f.pdu = response_to(req.pdu, 0);
        f.pdu.bindings[0].value = snmp::value::integer(666);
        out.push_back(sd::v3_encode(f, nullptr, 0));
        // 3. the right answer under another msgID: ignored
        sd::SnmpV3 g = m;
        g.flags = sd::SnmpFlagAuth | sd::SnmpFlagPriv;
        g.msg_id = h.msg_id + 1;
        g.pdu = response_to(req.pdu, 0);
        g.pdu.bindings[0].value = snmp::value::integer(667);
        out.push_back(sd::v3_encode(g, &keys, 1));
        // 4. the agent's own
        sd::SnmpV3 ok = m;
        ok.flags = sd::SnmpFlagAuth | sd::SnmpFlagPriv;
        ok.pdu = response_to(req.pdu, 0);
        out.push_back(sd::v3_encode(ok, &keys, 2));
        return out;
    });
    snmp::options o = quick();
    o.user = u;
    auto c = snmp::client::connect(sgcl::string(a.address()), o);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(c->engine_id().size(), Engine.size());
    for (int i = 0; i < 3; ++i) {
        auto v = c->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
        ASSERT_TRUE(v) << str(v.error().message());
        EXPECT_EQ(*v->as_int(), 1);
    }
    EXPECT_EQ(requests.load(), 3);
    // the time the forged report gave (boots 99) never used: every request carried boots 7
    for (const Bytes& m : a.received()) {
        sd::SnmpV3Head h;
        ASSERT_TRUE(sd::v3_parse(m.data(), m.size(), h));
        if (!h.engine_id.empty()) {
            EXPECT_EQ(h.boots, 7u);
        }
    }
}

// A silent agent: 1 + retries datagrams, then ETIMEDOUT
TEST(SnmpClient, RetriesThenTimeout) {
    fake_agent a([](const Bytes&) {
        return std::vector<Bytes>{};
    });
    snmp::options o = quick();
    o.timeout = 100 * millisecond;
    o.retries = 2;
    auto c = snmp::client::connect(sgcl::string(a.address()), o);
    ASSERT_TRUE(c);
    const auto t0 = std::chrono::steady_clock::now();
    auto v = c->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    const auto took = std::chrono::steady_clock::now() - t0;
    ASSERT_FALSE(v);
    EXPECT_TRUE(v.error().is_timeout());
    EXPECT_GE(took, std::chrono::milliseconds(290));
    for (int i = 0; i < 50 && a.received().size() < 3; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(a.received().size(), 3u);
    // v3: discovery of a silent agent fails with the timeout
    o.user = priv_user();
    auto d = snmp::client::connect(sgcl::string(a.address()), o);
    ASSERT_FALSE(d);
    EXPECT_TRUE(d.error().is_timeout());
}

// A stop and close() end what is in flight with ECANCELED; after close() a request fails at once
TEST(SnmpClient, StopAndClose) {
    fake_agent a([](const Bytes&) {
        return std::vector<Bytes>{};
    });
    async::stop_source stop;
    snmp::options o = quick();
    o.timeout = 10 * second;
    o.stop = stop.token();
    auto c = snmp::client::connect(sgcl::string(a.address()), o);
    ASSERT_TRUE(c);
    auto t = async::spawn(c->async_get(snmp::oid("1.3.6.1.2.1.1.5.0")));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    stop.request_stop();
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_canceled);
    o.stop = {};
    auto c2 = snmp::client::connect(sgcl::string(a.address()), o);
    ASSERT_TRUE(c2);
    auto t2 = async::spawn(c2->async_walk(snmp::oid("1.3.6.1.2.1")));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ASSERT_TRUE(c2->close());
    auto r2 = t2.wait();
    ASSERT_FALSE(r2);
    EXPECT_EQ(r2.error().code(), std::errc::operation_canceled);
    auto r3 = c2->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
    ASSERT_FALSE(r3);
    EXPECT_EQ(r3.error().code(), std::errc::operation_canceled);
}

// A walk whose agent answers a name not after the one asked: not_increasing, not a loop
TEST(SnmpClient, WalkOfALoopingAgentEnds) {
    fake_agent a([](const Bytes& in) {
        std::string community;
        sd::SnmpPdu req;
        if (!sd::v2c_decode(in.data(), in.size(), community, req)) {
            return std::vector<Bytes>{};
        }
        sd::SnmpPdu r;
        r.type = sd::ber::response;
        r.request_id = req.request_id;
        r.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.2.1.1.1.0"), snmp::value::text("again")});
        return std::vector<Bytes>{sd::v2c_encode(community, r)};
    });
    auto c = snmp::client::connect(sgcl::string(a.address()), quick());
    ASSERT_TRUE(c);
    auto w = c->walk(snmp::oid("1.3.6.1.2.1.1"));
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), snmp::errc::not_increasing);
    EXPECT_LE(a.received().size(), 2u);
}

// Many tasks on one client at once against the module's agent: each gets its own answers
TEST(SnmpClient, ManyTasksAtOnce) {
    snmp::agent agent;
    agent.users = {priv_user()};
    for (int i = 0; i < 64; ++i) {
        agent.set(snmp::oid({1, 3, 6, 1, 4, 1, 99999, 5, uint64_t(i), 0}), snmp::value::integer(i * 3));
    }
    auto bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(bound);
    const std::string at = "127.0.0.1:" + std::to_string(bound->local_endpoint().port());
    auto served = async::spawn(agent.async_serve(*bound));
    snmp::options o = quick();
    o.timeout = 2 * second;
    o.user = priv_user();
    auto c = snmp::client::connect(sgcl::string(at), o);
    ASSERT_TRUE(c) << str(c.error().message());
    std::atomic<int> wrong = {0}, failed = {0};
    async::task_group g;
    for (int t = 0; t < 16; ++t) {
        g.go([](snmp::client c, int t, std::atomic<int>* wrong, std::atomic<int>* failed) -> async::task<> {
            for (int k = 0; k < 16; ++k) {
                const int i = (t * 16 + k) % 64;
                auto v = co_await c.async_get(snmp::oid({1, 3, 6, 1, 4, 1, 99999, 5, uint64_t(i), 0}));
                if (!v) {
                    failed->fetch_add(1);
                } else if (*v->as_int() != i * 3) {
                    wrong->fetch_add(1);
                }
            }
        }(*c, t, &wrong, &failed));
    }
    g.wait();
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(failed.load(), 0);
    agent.close();
    (void)served.wait();
}

// DESIGN 773: a user's passwords are crypto::secret_texts — set from string
// variables by name and with non-ASCII bytes — against the module's agent
// (authPriv, SHA-256, AES-128): a GET answers; a copy of the user works the
// same; a moved-from (empty) password is weak_password, as the empty one
TEST(SnmpClient, SecretTextPasswordsAgainstTheAgent) {
    static_assert(std::is_same_v<decltype(snmp::user::auth_password), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(snmp::user::privacy_password), crypto::secret_text>);
    const sgcl::string auth_pw("hasło-ąęś-auth");
    const sgcl::string priv_pw("hasło-ąęś-priv");
    snmp::user u{.name = "pl", .auth = snmp::auth::sha256, .auth_password = crypto::secret_text(auth_pw.as_string_view()), .privacy = snmp::privacy::aes128,
                 .privacy_password = crypto::secret_text(priv_pw.as_string_view())};
    snmp::user copy = u;   // the struct copies its secrets with itself
    EXPECT_TRUE(copy.auth_password == u.auth_password);
    snmp::agent agent;
    agent.users = {u};
    agent.set(snmp::oid("1.3.6.1.4.1.99999.7.0"), snmp::value::integer(773));
    auto bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(bound);
    const std::string at = "127.0.0.1:" + std::to_string(bound->local_endpoint().port());
    auto served = async::spawn(agent.async_serve(*bound));
    snmp::options o = quick();
    o.timeout = 2 * second;
    o.user = std::move(copy);
    auto c = snmp::client::connect(sgcl::string(at), o);
    ASSERT_TRUE(c) << str(c.error().message());
    auto v = c->get(snmp::oid("1.3.6.1.4.1.99999.7.0"));
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_EQ(*v->as_int(), 773);
    // a wrong privacy password: the agent cannot decrypt; the client's request is not answered
    snmp::options wrong = quick();
    wrong.user = u;
    wrong.user.privacy_password = "another-privacy";
    auto w = snmp::client::connect(sgcl::string(at), wrong);
    ASSERT_TRUE(w) << str(w.error().message());   // discovery needs no privacy
    EXPECT_FALSE(w->get(snmp::oid("1.3.6.1.4.1.99999.7.0")));
    // a moved-from password is empty: weak_password, before any request
    crypto::secret_text moved_from("authpass123");
    crypto::secret_text taken = std::move(moved_from);
    snmp::options empty = quick();
    empty.user = snmp::user{.name = "pl", .auth = snmp::auth::sha256, .auth_password = std::move(moved_from)};
    auto e = snmp::client::connect(sgcl::string(at), empty);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), snmp::errc::weak_password);
    EXPECT_TRUE(taken.equals("authpass123"));
    agent.close();
    (void)served.wait();
}

// The API's boundaries: names of no arcs, empty lists, the default handle
TEST(SnmpClient, Boundaries) {
    fake_agent a([](const Bytes&) {
        return std::vector<Bytes>{};
    });
    auto c = snmp::client::connect(sgcl::string(a.address()), quick());
    ASSERT_TRUE(c);
    EXPECT_EQ(str(c->agent()), a.address());
    EXPECT_TRUE(c->engine_id().empty());   // v2c
    auto e1 = c->get(snmp::oid());
    ASSERT_FALSE(e1);
    EXPECT_EQ(e1.error().code(), std::errc::invalid_argument);
    auto e2 = c->get(sgcl::vector<snmp::oid>{});
    ASSERT_FALSE(e2);
    EXPECT_EQ(e2.error().code(), std::errc::invalid_argument);
    auto e3 = c->walk(snmp::oid());
    ASSERT_FALSE(e3);
    EXPECT_EQ(e3.error().code(), std::errc::invalid_argument);
    EXPECT_TRUE(a.received().empty());   // nothing sent for any of them
    snmp::client none;
    EXPECT_FALSE(bool(none));
    snmp::client copy = *c;
    EXPECT_TRUE(copy == *c);
    // a name that does not resolve
    auto bad = snmp::client::connect("no-such-host.invalid", quick());
    EXPECT_FALSE(bad);
}

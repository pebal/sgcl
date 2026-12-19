//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::server's lock (ServerImpl::lock) is taken by ~TestServerState, which
// the sweep runs for a test server in a garbage object and which closes its
// server (DESIGN 675), so nothing under it makes a managed object (RULES 3.8,
// DESIGN 1233): close() copied the listeners and filled the snapshot of the
// connections under it, a serve grew the listeners under it, and a route,
// use() and not_found() made their strings and grew their vectors under it.
// Now the lists grow with the lock let go and the registrations have a lock
// of their own. The check of a build with assertions (src/async/sweep_lock.h)
// records the sections that allocated; a build without it records nothing,
// and the cases check the work alone there.
//
// The http client's pool lock (Pool::lock, src/net/http/client_state.h) is
// held while managed memory is made (close_all, put, take, add_h2,
// begin_dial, h2_limit, keep_space), so no destructor the sweep runs takes it
// (DESIGN 684, 1236): a test server swept unclosed closes its server and
// leaves the client's pool alone (~TestServerState, test_server::_close_now
// on a sweeping thread). Before, both took the lock through
// close_idle_connections(), and a thread waiting for memory under it and the
// sweep waiting for it stopped each other. The cases hold the lock on the
// test's thread while a collection on a thread of its own sweeps the holder.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/runtime_warm.h>
#include <tests/common/sweep_lock_record.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/socket.h>
#include <src/net/http/client_state.h>   // Pool: its lock and its idle connections
#include <src/net/http/test_state.h>     // TestServerState: closed

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>

using namespace sgcl;

namespace {
    constexpr const char* Lock = "http::server's lock";

    void hello(net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    }

    struct HoldsATestServer {
        net::http::test_server ts;
        HoldsATestServer()
        : ts(hello) {
        }
        ~HoldsATestServer() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    SGCL_NOINLINE void drop_held_test_servers(int n, std::vector<uint16_t>& ports) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr<HoldsATestServer> h = make_tracked<HoldsATestServer>();
            ports.push_back(h->ts.endpoint().port());
        }
    }
}

TEST(HttpSweepLock_Tests, AServerClosedInTheSweepAllocatesNothingUnderItsLock) {
    constexpr int Servers = 16;
    SweepLockRecord record;
    const int before = HoldsATestServer::destroyed;
    std::vector<uint16_t> ports;
    drop_held_test_servers(Servers, ports);
    for (int i = 0; i < 30 && HoldsATestServer::destroyed - before < Servers; ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    ASSERT_EQ(HoldsATestServer::destroyed - before, Servers) << "the holders were not collected";
    for (auto port : ports) {   // 30 s a net, not a measure
        EXPECT_TRUE(test_wait::eventually([&] { return !net::tcp::connect(net::endpoint(net::ip_address::v4(127, 0, 0, 1), port)); })) << "port " << port << " still served";
    }
    EXPECT_EQ(record.count(Lock), 0u) << "sections that allocated:\n" << record.where(Lock);
}

TEST(HttpSweepLock_Tests, CloseAndServeAllocateNothingUnderTheLock) {
    SweepLockRecord record;
    net::http::server s;
    s.route("GET /", hello);
    // listeners past the list's first room (4), each served, then closed
    vector<async::task<expected<void, io::error>>> serving;
    vector<net::listener> ls;
    for (int i = 0; i < 9; ++i) {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l) << l.error().message();
        ls.push_back(*l);
        serving.push_back(async::spawn(s.async_serve(*l)));
    }
    // a connection in the list at the close: the client's, kept alive (its
    // body read, so that it waits in the client's pool, which the test
    // closes: a response holding an unread body keeps it out of the pool, and
    // the connection would wait for a later test's collection)
    net::http::client client;
    auto got = client.get(sgcl::string("http://127.0.0.1:" + std::to_string(ls[0].local_endpoint().port()) + "/"));
    ASSERT_TRUE(got) << got.error().message();
    EXPECT_EQ(got->status(), 200);
    auto body = got->text();
    ASSERT_TRUE(body);
    EXPECT_EQ(*body, "hello\n");
    s.close();
    for (auto& t : serving) {
        (void)t.wait();   // each serve ends with the close
    }
    client.close_idle_connections();
    EXPECT_EQ(record.count(Lock), 0u) << "sections that allocated:\n" << record.where(Lock);
}

TEST(HttpSweepLock_Tests, RegistrationsAllocateNothingUnderTheConnectionsLock) {
    SweepLockRecord record;
    net::http::server s;
    for (int i = 0; i < 40; ++i) {
        const std::string pattern = "GET /r" + std::to_string(i) + "/{name}";
        s.route(pattern, hello);
    }
    s.use([](net::http::request&, net::http::response_writer&) { return true; });
    s.not_found(hello);
    EXPECT_EQ(record.count(Lock), 0u) << "sections that allocated:\n" << record.where(Lock);
    // the routes serve as before
    net::http::test_server ts(s);
    auto r = ts.client().get(ts.url() + "/r39/x");
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->status(), 200);
    auto body = r->text();   // read to its end: the connection back in the pool, which close() closes
    ASSERT_TRUE(body);
    EXPECT_EQ(*body, "hello\n");
    ts.close();
}

// --- the client's pool lock (DESIGN 1236) ------------------------------------

namespace sgcl::inline v1::net::http::detail {
    // The state of a test server, held apart from its handle: a handle swept
    // while its state lives (test_server::_close_now in the sweep)
    struct TestServerAccess {
        static tracked_ptr<TestServerState> state(const test_server& t) noexcept {
            return t._s;
        }
    };
}

namespace {
    // The descriptors open in the process now
    int open_descriptors() {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // The count a test starts from: the runtime's own descriptors opened
    // and what earlier tests let go of swept first (a connection of theirs
    // whose descriptor a sweep closes is no part of this test's count, and
    // closed during its work it would hide one of the test's own)
    int descriptors_before() {
        sgcl_test::warm_the_runtime();
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        return open_descriptors();
    }

    // The idle connections in the pool of a client (and of its copies)
    size_t idle_connections(const net::http::client& c) {
        auto& pool = *net::http::detail::ClientAccess::pool(c);
        std::lock_guard<std::mutex> g(pool.lock);
        size_t n = 0;
        for (auto& kv : pool.idle) {
            n += kv.second.size();
        }
        return n;
    }

    // A test server held by a managed object that becomes garbage unclosed,
    // a copy of its client returned with an idle connection to it in the
    // pool; `state`: its state kept apart from the handle
    SGCL_NOINLINE net::http::client drop_a_held_test_server(uint16_t& port, sgcl::string& url, tracked_ptr<net::http::detail::TestServerState>* state = nullptr) {
        tracked_ptr<HoldsATestServer> h = make_tracked<HoldsATestServer>();
        port = h->ts.endpoint().port();
        url = h->ts.url();
        if (state) {
            *state = net::http::detail::TestServerAccess::state(h->ts);
        }
        net::http::client c = h->ts.client();
        auto r = c.get(url);
        if (!r) {
            ADD_FAILURE() << r.error().message();
            return c;
        }
        auto body = r->text();   // read to its end: the connection back in the pool
        EXPECT_TRUE(body && *body == "hello\n");
        return c;
    }

    // A forced collection on a thread of its own until `holders` holders
    // more than `before` are destroyed, while the test's thread holds the
    // pool's lock, as a thread making memory under it does: whether the
    // collection ended within the hang net. The lock is let go either way,
    // so that a sweep waiting for it goes on and the thread ends
    bool collected_with_the_pool_locked(const net::http::client& c, int before, int holders) {
        collector::clear_stack(SIZE_MAX);
        std::unique_lock<std::mutex> held(net::http::detail::ClientAccess::pool(c)->lock);
        std::atomic<bool> done = false;
        std::thread collecting([&done, before, holders] {   // plain data alone in the closure
            for (int i = 0; i < 30 && HoldsATestServer::destroyed - before < holders; ++i) {
                collector::clear_stack(SIZE_MAX);
                collector::force_collect(true);
            }
            done = true;
        });
        const bool ended = test_wait::eventually([&] { return done.load(); });
        held.unlock();
        collecting.join();
        return ended;
    }

    bool refused(uint16_t port) {
        return !net::tcp::connect(net::endpoint(net::ip_address::v4(127, 0, 0, 1), port));
    }

    // A handler that waits for its request's stop
    struct Stops {
        inline static std::atomic<int> started = 0;
        inline static std::atomic<int> stopped = 0;
    };

    async::task<> wait_for_the_stop(net::http::request r, net::http::response_writer) {   // writes nothing: its connection is closed
        ++Stops::started;
        co_await r.stop().stopped();
        ++Stops::stopped;
    }

    struct HoldsAStoppingServer {
        net::http::test_server ts;
        HoldsAStoppingServer()
        : ts(wait_for_the_stop) {
        }
        ~HoldsAStoppingServer() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    // A request on a thread of its own to a server held by a managed object,
    // which becomes garbage unclosed once the request has reached its
    // handler (the holder held until then: a collection meanwhile would
    // close the server before the request came)
    SGCL_NOINLINE std::thread request_a_held_stopping_server(uint16_t& port, int started) {
        tracked_ptr<HoldsAStoppingServer> h = make_tracked<HoldsAStoppingServer>();
        port = h->ts.endpoint().port();
        std::thread t([url = std::string(h->ts.url().as_string_view())] {
            net::http::client c;
            c.proxy = net::http::proxy();
            (void)c.get(sgcl::string(url));   // ends with the server's close
        });
        EXPECT_TRUE(test_wait::eventually([&] { return Stops::started.load() > started; })) << "the request never reached its handler";
        return t;
    }
}

// The decision's case: a test server in a garbage object, a copy of its
// client kept by the program, and the pool's lock held while the sweep
// collects the holder. Before, ~TestServerState closed the client's idle
// connections under that lock and the sweep stood until the lock was let go.
// Now the sweep closes the server and leaves the pool alone: the idle
// connection stays in the copy's pool, found stale at its next use. The
// copy then asks another test server, whose close() closes the idle
// connections of its own client() and not of this copy, which is another
// client: the copy's connection to it stays in the copy's pool, its
// descriptor open, until the copy closes its idle connections
TEST(HttpSweepLock_Tests, ASweptTestServerLeavesTheClientPoolsLockAlone) {
    const int before = descriptors_before();
    const int destroyed = HoldsATestServer::destroyed;
    uint16_t port = 0;
    sgcl::string url;
    net::http::client c = drop_a_held_test_server(port, url);
    ASSERT_EQ(idle_connections(c), 1u) << "no idle connection to the server";
    EXPECT_TRUE(collected_with_the_pool_locked(c, destroyed, 1)) << "the sweep waited for the client pool's lock (~TestServerState -> close_idle_connections -> Pool::close_all)";
    ASSERT_EQ(HoldsATestServer::destroyed - destroyed, 1) << "the holder was not collected";
    EXPECT_TRUE(test_wait::eventually([&] { return refused(port); })) << "port " << port << " still served";
    EXPECT_EQ(idle_connections(c), 1u) << "the sweep closed the client's pool";
    // the listener and the server's end of the connection closed by the sweep
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before + 1; })) << open_descriptors() << " open, " << before << " before";
    // its next use: the stale connection dropped, the request dialled anew and refused
    EXPECT_FALSE(c.get(url));
    EXPECT_EQ(idle_connections(c), 0u);
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
    // the copy against another server
    {
        net::http::test_server other(hello);
        auto r = c.get(other.url());
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->status(), 200);
        auto body = r->text();
        ASSERT_TRUE(body);
        EXPECT_EQ(*body, "hello\n");
        other.close();
    }
    EXPECT_EQ(idle_connections(c), 1u) << "the other server's close() closed the copy's pool";
    // the other server's listener and its end of the connection closed; the
    // copy's end, idle in its pool, open
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before + 1; })) << open_descriptors() << " open, " << before << " before";
    c.close_idle_connections();
    EXPECT_EQ(idle_connections(c), 0u);
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
}

// The handle swept while its state lives (something else holds the state:
// here the test, in a program a request's record that holds it for a
// moment): test_server::_close_now runs in the sweep with the state at hand.
// Before, it closed the client's idle connections under the pool's lock; now
// it closes the server alone on a sweeping thread
TEST(HttpSweepLock_Tests, ASweptHandleWhoseStateLivesLeavesTheClientPoolsLockAlone) {
    const int before = descriptors_before();
    const int destroyed = HoldsATestServer::destroyed;
    uint16_t port = 0;
    sgcl::string url;
    tracked_ptr<net::http::detail::TestServerState> state;
    net::http::client c = drop_a_held_test_server(port, url, &state);
    ASSERT_TRUE(state);
    ASSERT_EQ(idle_connections(c), 1u) << "no idle connection to the server";
    EXPECT_TRUE(collected_with_the_pool_locked(c, destroyed, 1)) << "the sweep waited for the client pool's lock (~test_server -> _close_now -> close_idle_connections -> Pool::close_all)";
    ASSERT_EQ(HoldsATestServer::destroyed - destroyed, 1) << "the holder was not collected";
    EXPECT_TRUE(state->closed.load()) << "the handle's destructor did not close the server";
    EXPECT_TRUE(test_wait::eventually([&] { return refused(port); })) << "port " << port << " still served";
    EXPECT_EQ(idle_connections(c), 1u) << "the sweep closed the client's pool";
    state = nullptr;
    // the program's close of the pool lets the connection go
    c.close_idle_connections();
    EXPECT_EQ(idle_connections(c), 0u);
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
}

// Outside a sweep nothing changed: a test server closed, or destroyed, on a
// thread of the program closes the client's idle connections with it, the
// copy's included
TEST(HttpSweepLock_Tests, ATestServerClosedOrDestroyedOnTheProgramsThreadClosesTheClientsIdleConnections) {
    for (bool by_close : {true, false}) {
        const int before = descriptors_before();
        net::http::client c;
        {
            net::http::test_server ts(hello);
            c = ts.client();
            auto r = c.get(ts.url());
            ASSERT_TRUE(r) << r.error().message();
            ASSERT_TRUE(r->text());
            ASSERT_EQ(idle_connections(c), 1u) << "no idle connection to the server";
            if (by_close) {
                ts.close();
                EXPECT_EQ(idle_connections(c), 0u) << "close() left the client's idle connection";
            }
        }
        EXPECT_EQ(idle_connections(c), 0u) << (by_close ? "close()" : "the destructor") << " left the client's idle connection";
        EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
    }
}

// A test server swept unclosed with a request in its handler: the listener
// and the connection closed, the request's stop stopped, every descriptor
// given back
TEST(HttpSweepLock_Tests, ASweptTestServerStopsItsRequestsAndClosesItsConnections) {
    const int before = descriptors_before();
    const int destroyed = HoldsAStoppingServer::destroyed;
    const int started = Stops::started;
    const int stopped = Stops::stopped;
    uint16_t port = 0;
    std::thread t = request_a_held_stopping_server(port, started);
    for (int i = 0; i < 30 && HoldsAStoppingServer::destroyed - destroyed < 1; ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    ASSERT_EQ(HoldsAStoppingServer::destroyed - destroyed, 1) << "the holder was not collected";
    EXPECT_TRUE(test_wait::eventually([&] { return Stops::stopped.load() > stopped; })) << "the request's stop was not stopped";
    EXPECT_TRUE(test_wait::eventually([&] { return refused(port); })) << "port " << port << " still served";
    t.join();   // its request ended with the connection
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
}

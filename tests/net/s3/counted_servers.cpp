//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// s3::server: what a request carries once its head is read (its bucket,
// key and query, the library's Ctx), which every coroutine of the request
// holds across the body's reads (DESIGN 1429): counted plain memory while
// the client holds the body (tests/net/held_plain.h); requests let go of
// mid-body leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/net/s3/common.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>

#include <sgcl/net/net.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

using namespace s3_test;
using namespace std::chrono_literals;

namespace {
    // A request served and counted while it runs: the test's sign that the
    // server's end of it is over
    async::task<> served(s3::server h, tracked_ptr<std::atomic<size_t>> live, http::request r, http::response_writer w) {
        live->fetch_add(1);
        co_await h.async_serve(r, w);
        live->fetch_sub(1);
    }

    // An anonymous server in memory, bucket "bkt", behind a front on the
    // loopback whose head limit takes a query of 200 000 bytes
    struct S3Server {
        optional<s3::server> server;
        tracked_ptr<std::atomic<size_t>> live = make_tracked<std::atomic<size_t>>(0);
        http::server front;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        std::string address;

        S3Server() {
            s3::server_options so;
            so.allow_anonymous = true;
            so.authorize = [](const s3::request_info&) { return true; };
            server.emplace(s3::storage::memory(), so);
            EXPECT_TRUE(server->create_bucket("bkt"));
            front.max_body_bytes = 0;
            front.max_header_bytes = 1 << 20;
            front.max_connections = 0;
            front.route("/", [h = *server, live = live](http::request r, http::response_writer w) { return served(h, live, r, w); });
            listener = *net::tcp::listen("127.0.0.1:0");
            address = "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
            serving = async::spawn(front.async_serve(listener));
        }

        ~S3Server() {
            front.close();
            (void)serving.wait();
            server->close();
        }

        void wait_idle() const {
            const auto limit = std::chrono::steady_clock::now() + sgcl_test::held_net();   // a net
            while (live->load() != 0) {
                if (std::chrono::steady_clock::now() >= limit) {
                    ADD_FAILURE() << "a request did not end within the net";
                    return;
                }
                std::this_thread::sleep_for(200us);
            }
        }
    };

    // A PUT whose query has a parameter of `query` bytes and whose head a
    // field of `pad` bytes, 16 bytes of a body that declares 1 000 000
    std::string put_with(size_t query, size_t pad) {
        return "PUT /bkt/k?a=" + std::string(query, 'q') + " HTTP/1.1\r\nHost: t\r\nX-Pad: " + std::string(pad, 'p') +
               "\r\nContent-Length: 1000000\r\n\r\n" + std::string(16, 'b');
    }

    // The request's bytes sent, its body unfinished: the server waits for
    // the rest and answers nothing. An answer within 20 ms (a refusal made
    // of the head) is a failure at once; a later one the held reading's
    // sign catches (k requests in flight)
    net::connection send_to(const std::string& address, const std::string& bytes) {
        auto c = net::tcp::connect(string(address));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        c->set_read_deadline(sgcl::clock::now() + 20ms);
        std::byte b[256];
        if (auto r = c->read(b); r && *r > 0) {
            ADD_FAILURE() << "answered before the body: " << std::string(reinterpret_cast<const char*>(b), *r).substr(0, 64);
        }
        c->set_read_deadline(sgcl::clock::time_point());
        return *c;
    }
    // The client's end of writing, then its reads to the server's close (a
    // net, not a measure), then its own close: the server's end of the
    // connection is over once the read sees the close
    void drain_and_close(net::connection c) {
        (void)c.close_write();
        c.set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        std::byte b[4096];
        while (true) {
            auto r = c.read(b);
            if (!r || *r == 0) {
                break;
            }
        }
        (void)c.close();
    }
}

// A PUT whose query holds 200 000 bytes, its body's read waiting for the
// rest, against a query of a byte and a field of 200 000 bytes (the head as
// long, so the connection's buffers are the control's). The request's Ctx
// is counted and two copies of it wait across the body's read: put_object's
// and receive's (each takes it by value, a coroutine's parameter living in
// its frame; serve moves its own into put_object, put_object reads its
// bucket, key, access key and request id after receive). Each copy's query
// holds the value in a block of its own, at least its 200 000 bytes (the
// key "a" and the map's node are small), so the rise, the count read whole
// (tests/net/held_plain.h), is at least 2 x 200 000 B a request less the
// count's slack, and under 2.5 x 200 000 B: a third copy (serve keeping its
// own) brings three blocks of at least 200 000 B: 600 024 B in the run
// before serve moved its own and in the run of a server.cpp whose serve
// passes `c` unmoved, where this test fails; 400 016 B with the move. Over
// the code before (6578f7a08)
// the query was a std::map of std::string the count does not see, and the
// rise is about 0
TEST(S3CountedServers, ARequestsQueryIsCounted) {
    S3Server s;
    const std::string control = put_with(1, 200000);
    const std::string input = put_with(200000, 1);
    const size_t k = 8;
    const auto held = sgcl_test::held_plain("s3 query", k, 0, 400000, [&](bool in) { return send_to(s.address, in ? input : control); },
                                            [&] { return s.live->load() == k; }, [&] { return s.live->load(); });
    EXPECT_GE(held.counted, 400000.0 - sgcl_test::count_slack);
    EXPECT_LT(held.counted, 2.5 * 200000.0);   // two copies, not three
}

// Requests let go of mid-body with such a query, their clients gone: what
// they leave the sweep. The bound: 4 096 B a request of the heap's whole
// figure, at n and 4n, n large enough that the count's lag (up to 64 KB a
// thread) stays under the bound. The loop cannot see the counted form: a
// request's end frees its Ctx either way; it bounds what the sweep is left
TEST(S3CountedServers, RequestsLetGoOfMidBodyLeaveNoPlainMemory) {
    S3Server s;
    const std::string control = put_with(1, 200000);
    const std::string input = put_with(200000, 1);
    for (size_t n : {size_t(32), size_t(128)}) {
        auto d = sgcl_test::dropped_plain("s3 query", n, [&](bool in) {
            // ended mid-body: the client's end of writing, then its reads to
            // the server's close, which comes after the connection's end
            // gave back its room (the request's end, live, comes before it)
            drain_and_close(send_to(s.address, in ? input : control));
            s.wait_idle();
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

// The test above with a leak planted in the input's requests: 32 768 B of
// the ordinary allocator a request, held by a managed object let go at the
// request's end, eight times the bound. The helper reads it at the share of
// the connections its input's window holds, and past the bound where that
// is a quarter of n or more (sgcl_test::expect_planted_leak). The helper of
// round 0 of package 1662 read 402 B a request here at n 32 (the review's
// probe, input windows of 8 to 10 connections) and fails it
TEST(DroppedPlainLeak, S3RequestsLeavingPlainMemoryReadInTheFigure) {
    S3Server s;
    const std::string control = put_with(1, 200000);
    const std::string input = put_with(200000, 1);
    constexpr size_t Leak = 32768;
    const size_t n = 32;
    auto d = sgcl_test::dropped_plain("s3 query leaking", n, [&](bool in) {
        tracked_ptr<sgcl_test::PlantedLeak> left;
        if (in) {
            left = make_tracked<sgcl_test::PlantedLeak>(Leak);
        }
        drain_and_close(send_to(s.address, in ? input : control));
        s.wait_idle();
    }, 2);
    sgcl_test::expect_planted_leak(d, Leak, 4096.0);
}

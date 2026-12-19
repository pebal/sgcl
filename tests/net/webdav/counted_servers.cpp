//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// webdav::server: the request's fields and the outcome of its handling no
// longer wait in the frame across the answer's stream, which the client
// holds by not reading (DESIGN 1429): a scope ends before it, and the
// blocking job the fields are moved into frees them when it ends (its
// closure lives in the job's managed state until the sweep); read from the
// malloc heap against the code before (tests/net/held_plain.h); requests
// let go of mid-answer leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>
#include <sgcl/net/webdav.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;

    // A request served and counted while it runs: the test's sign that the
    // server's end of it is over
    async::task<> served(dav::server h, tracked_ptr<std::atomic<size_t>> live, http::request r, http::response_writer w) {
        live->fetch_add(1);
        co_await h.async_serve(r, w);
        live->fetch_sub(1);
    }

    // A directory with a file of 8 MiB, served under /dav on the loopback
    // by a front whose head limit takes a field of 2 000 000 bytes
    struct DavServer {
        sgcl_test::TempDir dir{"dav-counted"};
        dav::server d;
        tracked_ptr<std::atomic<size_t>> live = make_tracked<std::atomic<size_t>>(0);
        http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        DavServer()
        : d((write_big(dir.path()), sgcl::string(dir.path().string())), {.prefix = "/dav", .allow_anonymous = true}) {
            dav::server h = d;
            srv.max_header_bytes = 4 << 20;
            srv.max_connections = 0;
            srv.route("/dav/", [h, live = live](http::request r, http::response_writer w) { return served(h, live, r, w); });
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~DavServer() {
            srv.close();
            (void)serving.wait();
            d.close();   // pitfall 17: a server made of a root gives its directory's descriptor back here, not at a collection
        }

        static int write_big(const std::filesystem::path& p) {
            std::ofstream f(p / "big", std::ios::binary);
            const std::string block(65536, 'b');
            for (int i = 0; i < 128; ++i) {
                f.write(block.data(), std::streamsize(block.size()));
            }
            return 0;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // A GET of the big file with a Destination field of `field` bytes (the
    // request's fields keep it; a GET reads it for nothing)
    std::string get_with(size_t field) {
        return "GET /dav/big HTTP/1.1\r\nHost: t\r\nDestination: http://t/" + std::string(field, 'd') + "\r\n\r\n";
    }

    // The request sent and the first 64 KiB of its answer read, the sign
    // that the server streams the file; then the client reads no more. An
    // answer other than 200 is a failure at once
    net::connection send_to(const std::string& address, const std::string& bytes) {
        auto c = net::tcp::connect(string(address));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        c->set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        std::string head;
        std::byte b[16384];
        for (size_t got = 0; got < 65536;) {
            auto r = c->read(b);
            if (!r || *r == 0) {
                ADD_FAILURE() << "the answer ended before 64 KiB";
                break;
            }
            if (head.size() < 12) {
                head.append(reinterpret_cast<const char*>(b), std::min<size_t>(*r, 12 - head.size()));
                if (head.size() == 12 && head != "HTTP/1.1 200") {
                    ADD_FAILURE() << "not a 200: " << head;
                    break;
                }
            }
            got += *r;
        }
        c->set_read_deadline(sgcl::clock::time_point());
        return *c;
    }
}

// A GET whose Destination field holds 2 000 000 bytes, its answer (8 MiB)
// blocked on a client that read its first 64 KiB and reads no more,
// against a field of a byte. Over the code before (6578f7a08) the
// request's fields (DavRequest) waited across the stream in plain memory:
// at least the field, 2 000 000 B a request; the heap's figure read
// 1 235 912 B a request over the count there (its control's own heap moving
// by 950 KB a connection: the figure is coarse, so the field is large
// enough to stand above it). The uncounted heap a request holds now stays
// under 1 000 000 B; under 0 (the heap below the count) in the run that set
// it
TEST(WebdavCountedServers, TheRequestsFieldsAreNotHeldAcrossTheStream) {
    DavServer s;
    const std::string control = get_with(1);
    const std::string input = get_with(2000000);
    const size_t k = 8;
    const auto held = sgcl_test::held_plain("webdav fields", k, 0, 0, [&](bool in) { return send_to(s.address(), in ? input : control); },
                                            [&] { return s.live->load() == k; }, [&] { return s.live->load(); });
    EXPECT_LT(held.heap - held.counted, 1000000.0);
}

// Requests let go of mid-answer with such a field, their clients gone: what
// they leave the sweep. The bound: 4 096 B a request of the heap's whole
// figure, at n and 4n. The fields moved into the blocking job that handles
// the request are freed when the job ends; over the code before
// (6578f7a08) the job's closure kept them until its own sweep: 753 590 B a
// request at n = 8, 182 012 at n = 32 (0 and 0 now)
TEST(WebdavCountedServers, RequestsLetGoOfMidAnswerLeaveNoPlainMemory) {
    DavServer s;
    const std::string control = get_with(1);
    const std::string input = get_with(2000000);
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("webdav fields", n, [&](bool in) {
            // closed 64 KiB into the answer; the server's end of the request
            // waited for (its count, never a time: held_net() is a net)
            auto c = send_to(s.address(), in ? input : control);
            (void)c.close();
            const auto limit = std::chrono::steady_clock::now() + sgcl_test::held_net();
            while (s.live->load() != 0) {
                if (std::chrono::steady_clock::now() >= limit) {
                    ADD_FAILURE() << "a request did not end within the net";
                    return;
                }
                std::this_thread::sleep_for(200us);
            }
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

// The test above with a leak planted in the input's requests (as s3's
// DroppedPlainLeak): 32 768 B of the ordinary allocator a request, read at
// the share of the connections the input's window holds; here the input's
// loop takes a cycle in nearly every request, its windows holding 3 to 6 of
// 32 connections in a probe of package 1662
TEST(DroppedPlainLeak, WebdavRequestsLeavingPlainMemoryReadInTheFigure) {
    DavServer s;
    const std::string control = get_with(1);
    const std::string input = get_with(2000000);
    constexpr size_t Leak = 32768;
    const size_t n = 32;
    auto d = sgcl_test::dropped_plain("webdav fields leaking", n, [&](bool in) {
        tracked_ptr<sgcl_test::PlantedLeak> left;
        if (in) {
            left = make_tracked<sgcl_test::PlantedLeak>(Leak);
        }
        auto c = send_to(s.address(), in ? input : control);
        (void)c.close();
        const auto limit = std::chrono::steady_clock::now() + sgcl_test::held_net();
        while (s.live->load() != 0) {
            if (std::chrono::steady_clock::now() >= limit) {
                ADD_FAILURE() << "a request did not end within the net";
                return;
            }
            std::this_thread::sleep_for(200us);
        }
    }, 2);
    sgcl_test::expect_planted_leak(d, Leak, 4096.0);
}

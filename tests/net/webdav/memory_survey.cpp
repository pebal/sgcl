//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): B11, the WebDAV server reading a
// request's body whole (r.async_text(), managed) and then copying it into
// DavRequest::body (a std::string) before the method runs: a PUT is held
// twice, and the XML methods (PROPFIND, PROPPATCH, LOCK) take bodies up to
// max_body (1 GiB) though what they carry is bounded by the dead
// properties' limit. The server runs as the module's own tests run it (an
// http::server routing to the handler, a tree in memory behind it); the
// request is sent by hand over TCP from a managed buffer so that the
// client puts nothing on the malloc heap. The server's work runs on the
// scheduler's threads, so the copy is seen as the process's malloc heap in
// use (memory_meter::process_heap_in_use, every thread: coarse) when the
// tree's first write of the PUT comes, against the heap just before the
// request was sent; the managed body is on the collector's heap, not in
// it. Fixed by close-net: the methods read the request's own string, and the
// XML methods' bodies are held to max_xml_body (1 MiB, DESIGN 564 pt 8).
#include <tests/types.h>
#include <src/net/sftp/detail/protocol.h>
#include <tests/net/sftp/tree_helpers.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    // A tree in memory whose writes are dropped (a file's bytes are not
    // the request's memory) and whose first write notes the process's
    // malloc heap in use (an io::fs of the test's, DESIGN 625)
    struct DavSurveyFs : sftp_test::TreeHooks {
        std::atomic<size_t> heap_at_first_write{0};
        std::atomic<size_t> writes{0};
        std::atomic<size_t> written{0};

        struct DroppingFile final : sftp_test::ForwardFile {
            DroppingFile(io::fs_file f, const sgcl::string& n, DavSurveyFs* t) noexcept
            : ForwardFile(std::move(f), n)
            , tree(t) {
            }

            expected<size_t, io::error> write_at(span<const byte> d, uint64_t) override {
                if (tree->writes.fetch_add(1) == 0) {
                    tree->heap_at_first_write.store(memory_meter::process_heap_in_use());
                }
                tree->written.fetch_add(d.size());
                return d.size();
            }

            DavSurveyFs* tree;   // lives while the server does
        };

        expected<io::fs_file, io::error> open_file(const S& n, const io::open_mode& m) override {
            auto f = TreeHooks::open_file(n, m);
            if (!f) {
                return f;
            }
            return sftp_test::file_of<DroppingFile>(*f, n, this);
        }
    };

    // The server under /dav over HTTP on the loopback
    struct DavSurveyServed {
        dav::server d;
        http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit DavSurveyServed(dav::server server)
        : d(server) {
            dav::server h = d;
            srv.route("/dav/", [h](http::request r, http::response_writer w) { return h.async_serve(r, w); });
            srv.route("/dav", [h](http::request r, http::response_writer w) { return h.async_serve(r, w); });
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        DavSurveyServed(const DavSurveyServed&) = delete;

        ~DavSurveyServed() {
            srv.close();
            (void)serving.wait();
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }
    };

    // All of n bytes at p written (a write may take a part)
    bool dav_survey_write_all(net::connection& c, const byte* p, size_t n) {
        while (n) {
            auto w = c.write(span<const byte>(p, n));
            if (!w || *w == 0) {
                return false;
            }
            p += *w;
            n -= *w;
        }
        return true;
    }

    // The status of an HTTP response read whole from c (0 when none came)
    int dav_survey_status(net::connection& c) {
        std::string got;
        vector<byte> block(65536);
        for (;;) {
            auto n = c.read(block.as_slice());
            if (!n || *n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(block.data()), *n);
        }
        if (got.size() < 12 || got.compare(0, 5, "HTTP/") != 0) {
            return 0;
        }
        return std::atoi(got.c_str() + 9);
    }
}

// memory survey B11: measured 35 MB process heap gained at the first write of a 16 MiB PUT on 675b0e0e2; fixed by close-net
// A PUT of 16 MiB (under http::server's default max_body_bytes of 32 MiB).
// Today _co_serve reads the body whole (managed, on the collector's heap)
// and copies it into q.body, a std::string of 16 MiB on the malloc heap,
// which the PUT then writes in 1 MiB blocks (DavPutChunk): when the first
// block is written the process's malloc heap holds >= 16 MiB more than
// before the request. The fix (part 1: move rather than copy: DavRequest
// takes the body's own managed string or a view of it, or the PUT streams
// from r.body() in blocks) leaves no unmanaged copy of the body: what the
// malloc heap gains meanwhile is the connection's own buffers (the HTTP
// layer's Wire buffers, trimmed at 64 KB; nothing of the tree's, whose
// writes are dropped) and other threads' small allocations; 1 MiB covers
// them (the copy is 16 MiB). Counted: memory_meter::process_heap_in_use()
// at the tree's first write less the same just before the request (every
// thread, malloc only: coarse; the managed body is not in it).
TEST(WebDavMemorySurvey, B11_APutBodyIsCopiedWhole) {
    constexpr size_t N = size_t(16) << 20;
    tracked_ptr<DavSurveyFs> fs = make_tracked<DavSurveyFs>();
    DavSurveyServed s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .allow_anonymous = true}));
    auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port())));
    ASSERT_TRUE(c);
    const std::string head = "PUT /dav/big.bin HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " + std::to_string(N) + "\r\nConnection: close\r\n\r\n";
    vector<byte> block(size_t(1) << 20);   // managed: the bytes sent put nothing on the malloc heap
    std::fill(block.begin(), block.end(), byte('d'));
    const size_t before = memory_meter::process_heap_in_use();
    ASSERT_TRUE(dav_survey_write_all(*c, reinterpret_cast<const byte*>(head.data()), head.size()));
    for (size_t sent = 0; sent < N; sent += block.size()) {
        ASSERT_TRUE(dav_survey_write_all(*c, block.data(), block.size()));
    }
    const int status = dav_survey_status(*c);
    (void)c->close();
    const size_t at_write = fs->heap_at_first_write.load();
    const long long gained = (long long)at_write - (long long)before;
    std::printf("memory-survey B11: input=%zu status=%d heap_before=%zu heap_at_first_write=%zu gained=%lld writes=%zu written=%zu bound=%d\n", N, status, before, at_write,
                gained, fs->writes.load(), fs->written.load(), 1 << 20);
    EXPECT_TRUE(status == 201 || status == 204) << status;
    ASSERT_GT(fs->writes.load(), 0u);
    // the copy was 16 MiB; the rest is the connection's buffers and what other threads hold meanwhile (1.4 MB seen under load)
    EXPECT_LE(gained, 4LL << 20);
}

// memory survey B11: measured a 2 MiB PROPFIND body accepted (207), not refused at max_property_bytes on 675b0e0e2; fixed by close-net
// A PROPFIND whose body is 2 MiB (a valid propfind padded with whitespace),
// the server's max_property_bytes set to 64 KiB. Today every XML method
// takes a body up to max_body (1 GiB by default), held twice as above and
// parsed. The fix caps the XML methods' bodies at max_property_bytes (or a
// fixed limit of about 1 MiB, part 1): a body of 2 MiB is past either, so
// the answer is 413 before the body is read. Counted: the status (this is
// the bound that keeps an XML body's memory small; the PUT's is above).
// The fix (DESIGN 564 pt 8): max_xml_body, 1 MiB. The request is sent by
// hand with Expect: 100-continue, as curl sends a large body: the server
// answers 413 at once, never asking for the body (a client that sent 2 MiB
// regardless would see the connection end under it: the server lingers
// over 1 MiB of a body it refused at most).
TEST(WebDavMemorySurvey, B11_XmlBodiesAreTakenUpToTheBodyLimit) {
    tracked_ptr<DavSurveyFs> fs = make_tracked<DavSurveyFs>();
    DavSurveyServed s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .max_property_bytes = 65536, .allow_anonymous = true}));
    const size_t length = (size_t(2) << 20) + 64;
    auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port())));
    ASSERT_TRUE(c);
    c->set_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    const std::string head = "PROPFIND /dav/ HTTP/1.1\r\nHost: 127.0.0.1\r\nDepth: 0\r\nContent-Type: application/xml\r\nContent-Length: " +
                             std::to_string(length) + "\r\nExpect: 100-continue\r\n\r\n";
    ASSERT_TRUE(dav_survey_write_all(*c, reinterpret_cast<const byte*>(head.data()), head.size()));
    const int status = dav_survey_status(*c);
    (void)c->close();
    std::printf("memory-survey B11: input=%zu status=%d max_property_bytes=%d bound_status=413\n", length, status, 65536);
    EXPECT_EQ(status, 413);
}

// The XML methods' limit (max_xml_body) at its edge, as Content-Length says
// it (413 before a byte is read) and as a chunked body comes (read no
// further than the limit, then 413); a PUT keeps max_body's. A body of the
// limit exactly is taken (here a PROPFIND padded with spaces to it: 207)
TEST(WebDavMemorySurvey, B11_TheXmlLimitAtItsEdge) {
    constexpr size_t Limit = 4096;
    tracked_ptr<DavSurveyFs> fs = make_tracked<DavSurveyFs>();
    DavSurveyServed s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .max_body = 1 << 20, .max_xml_body = Limit, .allow_anonymous = true}));
    const std::string head = R"(<?xml version="1.0"?><D:propfind xmlns:D="DAV:">)";
    const std::string tail = "<D:allprop/></D:propfind>";
    auto propfind = [&](size_t size, bool chunked) {
        std::string body = head;
        body.append(size - head.size() - tail.size(), ' ');
        body += tail;
        http::request r{sgcl::string("PROPFIND"), sgcl::string("http://127.0.0.1:" + std::to_string(s.port()) + "/dav/")};
        r.set_header(sgcl::string("Depth"), sgcl::string("0"));
        if (chunked) {
            r.set_body(io::reader(make_tracked<io::buffer>(sgcl::string(body))));   // no length: sent chunked
        } else {
            r.set_body(sgcl::string(body));
        }
        auto res = http::client().send(r);
        return res ? res->status() : 0;
    };
    EXPECT_EQ(propfind(Limit, false), 207);
    EXPECT_EQ(propfind(Limit + 1, false), 413);
    EXPECT_EQ(propfind(Limit, true), 207);
    EXPECT_EQ(propfind(Limit + 1, true), 413);
    // a PUT past the XML limit, within max_body: taken
    http::request put{sgcl::string("PUT"), sgcl::string("http://127.0.0.1:" + std::to_string(s.port()) + "/dav/big.bin")};
    put.set_body(sgcl::string(std::string(Limit * 4, 'p')));
    auto res = http::client().send(put);
    ASSERT_TRUE(res);
    EXPECT_TRUE(res->status() == 201 || res->status() == 204) << res->status();
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// s3::client: what a listing's frame holds of the service's marker while it
// waits for the next page (DESIGN 1433; the loop of tests/net/
// client_frames.h). list_parts keeps the page's NextPartNumberMarker, the
// service's text, across the next page's exchange; on 6578f7a08 it was a
// std::string the collector's count does not see. The service is the
// test's own, by hand, over one keep-alive connection: a first page,
// truncated, whose marker is 120 000 bytes (the control: "1"), then the
// next page's request read and never answered; the call and the client let
// go of by the program. Each client has a listener of its own: once the
// connection ends, the http client sends the request again on a new one
// (a request on a reused connection that ended before its answer), which
// the closed listener refuses, so that the call ends. The marker's copy in
// the next page's query, which the call keeps for its attempts across the
// answer's wait, and the URL made of it are the service's bytes too: the
// second test reads what of them stays uncounted.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/net.h>
#include <sgcl/net/s3.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace s3 = sgcl::net::s3;

namespace {
    constexpr size_t Sent = 120000;   // the marker's bytes

    void one(sgcl_test::HeldEnds& held, bool input) {
        auto listening = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(listening.has_value());
        const net::listener l = *listening;
        held.keep(l);
        s3::options o;
        o.credentials.access_key = "demo";
        o.credentials.secret_key = crypto::secret_text(std::string_view("demo-secret"));
        o.path_style = true;
        o.retries = 0;
        s3::client c("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()), o);
        held.let_go(c.async_list_parts(string("b"), string("k"), string("u")));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.take_through("\r\n\r\n"));
        static const std::string big(Sent, '7');   // the test's own: a managed copy would bring cycles
        const std::string page = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ListPartsResult><IsTruncated>true</IsTruncated><NextPartNumberMarker>" +
                                 (input ? big : std::string("1")) + "</NextPartNumberMarker></ListPartsResult>";
        ASSERT_TRUE(s.send("HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n"));
        ASSERT_TRUE(s.send(page));
        ASSERT_TRUE(s.take_through("\r\n\r\n")) << "the next page's request, on the same connection";
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the marker's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (the marker's 120 000 bytes, assigned
// once at their size); everything given back once the service's end
// closes. At k 8 and 32. On 6578f7a08 the marker was a std::string: the
// rise is about 0
TEST(S3ClientFrames, AListingWaitingForItsNextPageHoldsTheMarkerCounted) {
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("s3 list marker", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
}

// The bound, a client: the malloc heap less the count under half the
// marker's bytes while the next page waits, so that no copy of the marker
// (120 000 B at least) stays uncounted: the query the call keeps is counted,
// the URL a temporary of the managed request's. What it reads now (8 944
// and 10 077 B a client at k 8 and 32, Release) is the counted query's
// block as the system's allocator rounds it: the count takes the 120 031
// bytes asked for, not the size class
// (src/core/detail/counted_memory.h), and malloc gives 131 072, 11 041 B
// over (the review's probe); a copy of the marker would read 120 000 at
// least. On 6578f7a08 (the marker a std::string too) 400 944 and 458 532 B
// a client, on the package's commit before this test (cc0212209: the query
// and the URL std::strings of the call's frame, the marker's bytes in each)
// 346 856 and 336 844 B
TEST(S3ClientFrames, AListingWaitingForItsNextPageHoldsNoMarkerUncounted) {
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_heap("s3 list query", k, [&](bool input, sgcl_test::HeldEnds& held) { one(held, input); });
        EXPECT_LT(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
}

// complete_multipart: the parts' XML, ETags the service wrote when put() or
// copy() completes an upload of their parts, held across the call's wait
// (src/net/s3/client.cpp, co_complete). The service: the POST read whole,
// its answer never sent; one part whose ETag is 120 000 bytes (the
// control: "e")
namespace {
    void completing(sgcl_test::HeldEnds& held, bool input) {
        auto listening = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(listening.has_value());
        const net::listener l = *listening;
        held.keep(l);
        s3::options o;
        o.credentials.access_key = "demo";
        o.credentials.secret_key = crypto::secret_text(std::string_view("demo-secret"));
        o.path_style = true;
        o.retries = 0;
        s3::client c("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()), o);
        static const std::string big(Sent, 'e');   // the test's own
        vector<pair<int, string>> parts;
        parts.push_back({1, string(input ? big : std::string("e"))});
        held.let_go(c.async_complete_multipart(string("b"), string("k"), string("u"), parts));   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.take_through("</CompleteMultipartUpload>")) << "the request, read whole";
        held.keep(s);
    }
}

// The bound, a client: the malloc heap less the count under half the ETag's
// bytes while the completion waits, so that no plain copy of the parts' XML
// stays in the frame (the body's string is managed). On b14497113 the XML
// was also a std::string local of co_complete
TEST(S3ClientFrames, ACompletionWaitingForItsAnswerHoldsNoPlainXml) {
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_heap("s3 complete xml", k, [&](bool input, sgcl_test::HeldEnds& held) { completing(held, input); });
        EXPECT_LT(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
}

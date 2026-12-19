//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// s3: a service's answer that comes before the body of a put is read
// (DESIGN 1057; RFC 9112 §9.5, rfc9112.txt:1491, the client ceases
// transmitting on a response). The review of package 1007 (its X1) found
// the http client reporting the write's transport error instead: a 403 of
// the module's own server became "Broken pipe", a 503 SlowDown "Connection
// reset by peer", and with retries left s3 sent the whole body again each
// time, a transport error being retryable. Now the answer is the error: a
// 403 is not retried, a 503 SlowDown is, by s3's own rule, and each attempt
// stops its body at the answer (the server counts what it was sent).
#include <tests/net/s3/common.h>
#include <tests/net/raw_http_server.h>
// the client's unwatched bytes the bound counts (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/client_state.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

using namespace s3_test;
using sgcl_test::RawServer;

namespace {
    std::string outcome(const expected<s3::object_info, s3::error>& r) {
        if (r) {
            return "ok";
        }
        if (r.error().transport()) {
            return "transport: " + str(r.error().transport()->message());
        }
        return "service: " + str(r.error().code()) + " " + std::to_string(r.error().status());
    }
}

// The module's own server and a wrong secret: 403 SignatureDoesNotMatch
// whatever the body's size, the 4 MiB past what the http server drains of
// an unread body (256 KiB, then a linger of 1 MiB or 500 ms). On 21c8ffe3a
// the 4 MiB put was "transport: ... Broken pipe"
TEST(S3EarlyAnswer, AWrongSecretIsAnsweredWhateverTheBodysSize) {
    for (size_t size : {size_t(64) << 10, size_t(4) << 20}) {
        Fixture f;
        f.start();
        ASSERT_TRUE(f.client().create_bucket("bkt"));
        auto bad = f.client("demo", "not-the-secret");
        const std::string body = bytes_of(size);
        auto r = bad.put("bkt", "k", as_bytes(body));
        EXPECT_EQ(outcome(r), "service: SignatureDoesNotMatch 403") << size;
    }
}

// A service that answers 503 SlowDown after the head, then reads what is
// sent slowly to the client's end: with two retries left, three attempts,
// each its body stopped at the answer, and the result the service's error,
// not a transport one. The server counts the body's bytes of every attempt
TEST(S3EarlyAnswer, ASlowDownBeforeTheBodyIsRetriedByS3sRuleAndEachAttemptStops) {
    const size_t size = size_t(8) << 20;
    std::mutex lock;
    std::vector<size_t> sent;   // the body's bytes each attempt sent
    RawServer s(
        [&](RawServer& self, int fd, const std::string&, std::string&) {
            const std::string error = "<Error><Code>SlowDown</Code><Message>Please reduce your request rate.</Message></Error>";
            RawServer::send_all(fd, "HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/xml\r\nContent-Length: " + std::to_string(error.size()) +
                                        "\r\nConnection: close\r\n\r\n" + error);
            self.drain(fd, SIZE_MAX, true);
            std::lock_guard g(lock);
            sent.push_back(self.last_read.load());
        },
        4096);
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.retries = 2;
    s3::client c(sgcl::string("http://127.0.0.1:" + std::to_string(s.port)), o);
    const std::string body = bytes_of(size);
    auto r = c.put("bkt", "k", as_bytes(body));
    EXPECT_EQ(outcome(r), "service: SlowDown 503");
    ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 3; }));
    EXPECT_EQ(s.conns.load(), 3);
    std::lock_guard g(lock);
    ASSERT_EQ(sent.size(), 3u);
    size_t total = 0;
    for (size_t n : sent) {
        EXPECT_LT(n, size);
        total += n;
    }
    std::printf("body bytes the service was sent: %zu, %zu, %zu of %zu each\n", sent[0], sent[1], sent[2], size);
    EXPECT_LT(total, 3 * size);
}

// The same against a service that reads as fast as it comes after its
// answer (D2 of the review of DESIGN 1057): each attempt sends at most the
// bound of the http client's (the sockets' buffers, the 1 MiB it writes
// unwatched and two pieces of a write's call), not the whole 16 MiB: 1.07-1.13 MB here; on 21c8ffe3a
// 16 761 445 bytes came after the answer in each of the three attempts, on
// 48b693cb6 9 520 512 in one. The server counts what came after its answer
TEST(S3EarlyAnswer, ASlowDownAgainstAServiceThatDrainsAtFullSpeedSendsTheBoundPerAttempt) {
    const size_t size = size_t(16) << 20;
    const size_t bound = sgcl_test::after_answer_bound(net::http::detail::WatchedWritePiece, net::http::detail::UnwatchedBodyMax);
    std::mutex lock;
    std::vector<size_t> after;   // the body's bytes each attempt sent after the answer
    RawServer s([&](RawServer& self, int fd, const std::string&, std::string&) {
        const std::string error = "<Error><Code>SlowDown</Code><Message>Please reduce your request rate.</Message></Error>";
        RawServer::send_all(fd, "HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/xml\r\nContent-Length: " + std::to_string(error.size()) +
                                    "\r\nConnection: close\r\n\r\n" + error);
        const size_t at = self.last_read.load();
        self.drain_fast(fd);
        std::lock_guard g(lock);
        after.push_back(self.last_read.load() - at);
    });
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.retries = 2;
    s3::client c(sgcl::string("http://127.0.0.1:" + std::to_string(s.port)), o);
    const std::string body = bytes_of(size);
    auto r = c.put("bkt", "k", as_bytes(body));
    EXPECT_EQ(outcome(r), "service: SlowDown 503");
    ASSERT_TRUE(test_wait::eventually([&] { return s.ended.load() == 3; }));
    std::lock_guard g(lock);
    ASSERT_EQ(after.size(), 3u);
    for (size_t n : after) {
        EXPECT_LE(n, bound);
    }
    std::printf("bytes after the answer: %zu, %zu, %zu (bound %zu, body %zu)\n", after[0], after[1], after[2], bound, size);
}

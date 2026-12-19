//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The responses of a batch over HTTP matched to its calls by id (DESIGN 1017
// C1): (id, place) pairs sorted once and searched, never a table keyed by
// the server's ids. On b47e0c8d2 client::_co_batch put every element into
// a map<int64_t, json>, whose bucket of an integer key anyone can work out
// (sgcl/core/detail/hash_table.h hash_bucket): a server choosing its ids
// put them all in one bucket, 80 000 of them took 4.2 s against 3.5 ms (the
// module review's probe P3). An id the batch did not send is passed over; a
// call answered twice is errc::malformed (JSON-RPC 2.0 §6: one Response
// object per Request; the specification gives a client nothing to do with a
// response it did not ask for).
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <sgcl/net/http.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/jsonrpc.h>

#include <bit>
#include <cstdint>
#include <string>

namespace {
    namespace rpc = sgcl::net::jsonrpc;
    namespace http = sgcl::net::http;
    using encoding::json;

    // The bucket hash_table.h's hash_bucket gives an integer key in a table
    // of 2^width buckets, its part above the low `width` bits (std::hash of
    // an integer being the identity), from the formula of the header
    uint64_t mixed_high(uint64_t t) {
        const __uint128_t high = (__uint128_t)t * 0x9E3779B97F4A7C15ull;
        return uint64_t(high) ^ uint64_t(high >> 64);
    }

    // n responses of ids the batch never sent, each one that lands in
    // bucket 7 of a table of 2^width buckets, width the table's that holds
    // n keys at a load factor of 1: "{...},{...}," (the array's head and its
    // last element are the server's)
    std::string foreign(size_t n) {
        const unsigned width = unsigned(std::bit_width(n - 1));
        const uint64_t mask = (uint64_t(1) << width) - 1;
        std::string s;
        s.reserve(n * 48);
        for (size_t i = 0; i < n; ++i) {
            const uint64_t t = i + 1;
            const int64_t id = int64_t((t << width) | ((7 ^ mixed_high(t)) & mask));   // above 2^width: never a call's
            s += R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"result":0},)";
        }
        return s;
    }

    struct Answer {
        sgcl::string before;   // the elements the server puts before the call's own
        bool twice = false;    // the call's response sent twice
    };

    // A server answering a batch of one call: the elements of `answer`,
    // then the call's response (its id read from the request)
    http::server answering(const tracked_ptr<Answer>& answer) {
        http::server s;
        s.route("/rpc", [answer](http::request r, http::response_writer w) -> async::task<> {
            auto body = co_await r.async_text();
            auto req = json::parse(*body);
            const std::string id((*req)[0]["id"].to_string().as_string_view());
            std::string out = "[" + std::string(answer->before.as_string_view());
            out += R"({"jsonrpc":"2.0","id":)" + id + R"(,"result":"mine"})";
            if (answer->twice) {
                out += R"(,{"jsonrpc":"2.0","id":)" + id + R"(,"result":"again"})";
            }
            out += "]";
            w.set_header("Content-Type", "application/json");
            w.write(sgcl::string(out));
        });
        return s;
    }
}

// The work of a batch answered with n colliding foreign ids grows as n log n
// at most, counted (linearity.h), n against 4n; the call ends with its own
// response. On the old code the 4n call walks one bucket per insert
TEST(JsonRpcBatchIds, CollidingForeignIdsCostLinearWork) {
    tracked_ptr<Answer> answer = make_tracked<Answer>();
    http::test_server ts(answering(answer));
    rpc::client c(ts.url() + "/rpc");
    // 5000 sits above 4096, as each size the measure doubles to sits above
    // a power of two: the inserts past the last growth of the old table are
    // a fifth of them at every size
    EXPECT_LINEAR([](size_t n) { return sgcl::string(foreign(n)); },
                  [&](const sgcl::string& text) {
                      answer->before = text;
                      auto r = c.batch({{"m", json(), false}});
                      return r && r->size() == 1 && (*r)[0] && (*r)[0]->as_string() == "mine";
                  },
                  linearity::Options{.n = 5000, .max_n = size_t(1) << 18});
    answer->before = sgcl::string(foreign(80000));
    auto r = c.batch({{"m", json(), false}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 1u);
    ASSERT_TRUE((*r)[0]);
    EXPECT_EQ((*r)[0]->as_string(), "mine");
}

// A response of an id the batch did not send is passed over; a call
// answered twice is malformed, neither answer taken; a call not answered is
// malformed; an empty batch sends nothing
TEST(JsonRpcBatchIds, ForeignDuplicateAndMissingIds) {
    tracked_ptr<Answer> answer = make_tracked<Answer>();
    http::test_server ts(answering(answer));
    rpc::client c(ts.url() + "/rpc");
    answer->before = sgcl::string(R"({"jsonrpc":"2.0","id":-5,"result":0},{"jsonrpc":"2.0","id":"x","result":0},{"jsonrpc":"2.0","id":null,"result":0},)");
    auto r = c.batch({{"m", json(), false}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 1u);
    ASSERT_TRUE((*r)[0]);
    EXPECT_EQ((*r)[0]->as_string(), "mine");

    answer->before = sgcl::string();
    answer->twice = true;
    r = c.batch({{"m", json(), false}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 1u);
    ASSERT_FALSE((*r)[0]);
    EXPECT_EQ((*r)[0].error().code(), rpc::errc::malformed);
    EXPECT_NE(std::string((*r)[0].error().message().as_string_view()).find("two responses of the call"), std::string::npos);

    // two calls, the server answering only the first sent's id: the second
    // has no response
    answer->twice = false;
    r = c.batch({{"m", json(), false}, {"m", json(), false}});
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 2u);
    ASSERT_TRUE((*r)[0]);
    EXPECT_EQ((*r)[0]->as_string(), "mine");
    ASSERT_FALSE((*r)[1]);
    EXPECT_EQ((*r)[1].error().code(), rpc::errc::malformed);
    EXPECT_NE(std::string((*r)[1].error().message().as_string_view()).find("no response of the call"), std::string::npos);

    auto none = c.batch({});
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->empty());
}

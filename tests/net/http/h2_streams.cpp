//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http/2: the server's table of the streams whose handlers run or wait
// (detail/h2/serve.h, ServerStreams): open addressing in one managed array,
// 64 slots at first, twice as many past half full, back to 64 when it
// empties, deletion by backward shift. Against a model (std::map) under
// inserts and erases in any order; a thousand streams one after another on
// one connection keep it at 64; a queue of requests waiting for a handler
// (their predecessors reset by the client while their handlers still ran)
// grows it, and every request of the queue is served. Then a stream's body
// as it comes (detail/h2/stream.h, StreamState): its bytes against a model
// under any sizes of DATA and of reads, and a stream's first bytes held in
// a block of their size class, not an 8 KB block (DESIGN 564, P-D).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/net/http/detail/h2/serve.h>
#include <src/net/http/detail/h2/connection.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/http/http.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace h2 = net::http::detail::h2;

    tracked_ptr<h2::ServerStream> stream(uint32_t id) {
        return make_tracked<h2::ServerStream>(id, tracked_ptr<h2::StreamOwner>());
    }

    // The model holds raw pointers: a tracked_ptr lives on the stack or in a
    // managed object (Rule 1), never in a node of std::map; the table keeps
    // the streams alive, the model only names them
    void same(h2::ServerStreams& t, const std::map<uint32_t, h2::ServerStream*>& model) {
        ASSERT_EQ(t.size(), model.size());
        for (auto& [id, st] : model) {
            ASSERT_EQ(t.find(id).get(), st) << id;
        }
        size_t seen = 0;
        for (auto& [id, st] : t) {
            auto it = model.find(id);
            ASSERT_NE(it, model.end()) << id;
            ASSERT_EQ(st.get(), it->second);
            ++seen;
        }
        ASSERT_EQ(seen, model.size());
    }
}

TEST(H2Streams_Tests, AgainstAModel) {
    std::mt19937 rng(7);
    h2::ServerStreams t;
    std::map<uint32_t, h2::ServerStream*> model;
    for (int step = 0; step < 20000; ++step) {
        const uint32_t id = 1 + 2 * uint32_t(rng() % 400);   // odd ids, many collisions of homes
        if (rng() % 3 == 0) {
            t.erase(id);
            model.erase(id);
        } else {
            auto st = stream(id);
            t.insert_or_assign(id, st);
            model[id] = st.get();
        }
        if (step % 97 == 0) {
            same(t, model);
        }
        ASSERT_FALSE(t.find(id * 2).get());   // an even id: never there
    }
    same(t, model);
    EXPECT_LE(t.capacity(), 1024u);   // 400 ids at most: past half of 512, never past 1024
}

TEST(H2Streams_Tests, GrowsAndShrinksWhenEmpty) {
    h2::ServerStreams t;
    EXPECT_EQ(t.capacity(), 64u);
    for (uint32_t i = 0; i < 32; ++i) {
        t.insert_or_assign(2 * i + 1, stream(2 * i + 1));
    }
    EXPECT_EQ(t.capacity(), 64u);   // half full
    t.insert_or_assign(65, stream(65));
    EXPECT_EQ(t.capacity(), 128u);
    for (uint32_t i = 0; i < 32; ++i) {
        t.erase(2 * i + 1);
    }
    EXPECT_EQ(t.capacity(), 128u);   // a stream left: the room kept
    EXPECT_TRUE(t.find(65).get());
    t.erase(65);
    EXPECT_TRUE(t.empty());
    EXPECT_EQ(t.capacity(), 64u);    // the last one gone: a burst's room given back
    EXPECT_FALSE(t.find(65).get());
    t.insert_or_assign(67, stream(67));
    EXPECT_TRUE(t.find(67).get());
    t.erase(67);
    // one after another: the same few slots, no growth
    h2::ServerStreams one;
    for (uint32_t id = 1; id < 2000; id += 2) {
        one.insert_or_assign(id, stream(id));
        ASSERT_TRUE(one.find(id).get());
        one.erase(id);
    }
    EXPECT_EQ(one.capacity(), 64u);
    EXPECT_TRUE(one.empty());
}

TEST(H2Streams_Tests, AThousandStreamsInTurnKeep64Slots) {
    net::http::server srv;
    srv.h2c = true;
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.write("ok");
    });
    net::listener listener = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    const auto url = sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/");
    h2::stream_table_high.store(0);
    {
        net::http::client web;
        web.h2c = true;
        web.timeout = 30s;   // a net (RULES, tests under load), not a measure
        for (int i = 0; i < 1000; ++i) {
            auto r = web.get(url);
            ASSERT_TRUE(r) << i << ": " << std::string(r.error().message().as_string_view());
            ASSERT_EQ(*r->text(), "ok");
        }
    }
    EXPECT_EQ(h2::stream_table_high.load(), 0u);   // never grew past the first 64
    srv.close();
    (void)serving.wait();
}

TEST(H2Streams_Tests, AQueueOfWaitingRequestsGrowsItAndIsServed) {
    // 40 handlers held; the client gives their requests up (a timeout: RST
    // CANCEL), which frees the machine's places but not the handlers'; 40
    // more requests then wait for a handler: 80 streams in the table
    async::event gate;
    std::atomic<int> started{0};
    net::http::server srv;
    srv.h2c = true;
    srv.max_concurrent_streams = 40;
    srv.route("GET /hold", [gate, &started](net::http::request, net::http::response_writer w) -> async::task<> {
        started.fetch_add(1);
        co_await gate;
        w.write("held");
    });
    srv.route("GET /free", [](net::http::request, net::http::response_writer w) {
        w.write("free");
    });
    net::listener listener = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    const auto base = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
    h2::stream_table_high.store(0);
    net::http::client web;
    web.h2c = true;
    ASSERT_TRUE(web.get(sgcl::string(base + "/free")));   // one connection, the server's SETTINGS known
    // given up after 3 s: every handler started by then however slow the
    // machine (it was 300 ms, and a request given up before its handler
    // started left fewer than forty held: RULES, tests under load)
    web.timeout = 3s;
    std::vector<async::task<expected<net::http::response, io::error>>> first;
    for (int i = 0; i < 40; ++i) {
        first.push_back(async::spawn(web.async_get(sgcl::string(base + "/hold"))));
    }
    for (auto& t : first) {
        EXPECT_FALSE(t.wait());   // given up: the handlers still hold
    }
    EXPECT_EQ(started.load(), 40);
    web.timeout = 30s;   // a net, not a measure
    std::vector<async::task<expected<net::http::response, io::error>>> second;
    for (int i = 0; i < 40; ++i) {
        second.push_back(async::spawn(web.async_get(sgcl::string(base + "/free"))));
    }
    // they wait for a handler: the table's growth seen directly (it was a
    // sleep of 300 ms; 30 s a net, not a measure)
    (void)test_wait::eventually([] { return h2::stream_table_high.load() >= 256u; });
    EXPECT_GE(h2::stream_table_high.load(), 256u);   // 80 streams: past 64 and 128 half full
    gate.set();
    int ok = 0;
    for (auto& t : second) {
        auto r = t.wait();
        ok += r && r->status() == 200 && *r->text() == "free";
    }
    EXPECT_EQ(ok, 40);
    srv.close();
    (void)serving.wait();
}

// --- a stream's body as it comes (StreamState) ------------------------------------------------

namespace {
    // A connection that takes nothing but the bytes given back
    struct CountingOwner final : h2::StreamOwner {
        size_t given = 0;

        expected<void, io::error> send_headers(uint32_t, const h2::FieldBlock&, bool) override {
            return {};
        }

        async::task<expected<void, io::error>> send_data(uint32_t, span<const byte>, bool) noexcept override {
            co_return expected<void, io::error>();
        }

        void consumed(h2::StreamState&, size_t n) override {
            given += n;
        }

        void reset(uint32_t, h2::ErrorCode) override {
        }
    };

    tracked_ptr<h2::StreamState> body_stream(const tracked_ptr<CountingOwner>& owner) {
        return make_tracked<h2::StreamState>(1, tracked_ptr<h2::StreamOwner>(owner));
    }
}

// The bytes of a body read back as they came, whatever the sizes of its
// DATA (none to 20 000 bytes: within a first block of each class, across
// the step to the 8 KB blocks, straight into them) and of the reads (1 byte
// to 30 000), reads between the DATA or not; the window given back for
// every byte; the end read as 0 after the last
TEST(H2Streams_Tests, BodyBytesAgainstAModel) {
    std::mt19937 rng(564);
    const size_t sizes[][2] = {{0, 20}, {200, 300}, {900, 1100}, {3000, 5000}, {8000, 20000}};
    for (int round = 0; round < 200; ++round) {
        tracked_ptr<CountingOwner> owner = make_tracked<CountingOwner>();
        auto st = body_stream(owner);
        std::string model;
        std::string got;
        size_t sent = 0;
        std::vector<char> buf(30000);
        for (int step = 0; step < 40; ++step) {
            if (rng() % 3) {
                const auto& r = sizes[rng() % std::size(sizes)];
                const size_t n = r[0] + rng() % (r[1] - r[0] + 1);
                std::string bytes(n, '\0');
                for (auto& c : bytes) {
                    c = char(rng());
                }
                st->add(reinterpret_cast<const uint8_t*>(bytes.data()), n, false);
                model += bytes;
                sent += n;
            }
            if (rng() % 2 && st->buffered()) {
                const size_t k = 1 + rng() % buf.size();
                auto r = st->read(span<byte>(reinterpret_cast<byte*>(buf.data()), k)).wait();
                ASSERT_TRUE(r.has_value());
                ASSERT_GT(*r, 0u);
                got.append(buf.data(), *r);
            }
            ASSERT_EQ(st->buffered(), sent - got.size()) << round << " " << step;
        }
        st->add(nullptr, 0, true);
        for (;;) {
            auto r = st->read(span<byte>(reinterpret_cast<byte*>(buf.data()), 1 + rng() % buf.size())).wait();
            ASSERT_TRUE(r.has_value());
            if (*r == 0) {
                break;
            }
            got.append(buf.data(), *r);
        }
        ASSERT_EQ(got, model) << round;
        EXPECT_EQ(owner->given, sent);
        EXPECT_TRUE(st->ended());
    }
}

// A reset drops what came unread (counted for the window) and a read after
// it fails; drop_buffered gives the unread bytes back
TEST(H2Streams_Tests, BodyBytesDroppedByAResetOrADrop) {
    tracked_ptr<CountingOwner> owner = make_tracked<CountingOwner>();
    auto st = body_stream(owner);
    const std::string few(100, 'f');
    st->add(reinterpret_cast<const uint8_t*>(few.data()), few.size(), false);
    EXPECT_EQ(st->reset_by(h2::ErrorCode::cancel), 100u);
    EXPECT_EQ(st->buffered(), 0u);
    char b[16];
    EXPECT_FALSE(st->read(span<byte>(reinterpret_cast<byte*>(b), sizeof b)).wait().has_value());
    auto other = body_stream(owner);
    const std::string more(5000, 'm');
    other->add(reinterpret_cast<const uint8_t*>(few.data()), few.size(), false);   // a first block
    other->add(reinterpret_cast<const uint8_t*>(more.data()), more.size(), false);   // past it: both in the 8 KB blocks
    EXPECT_EQ(other->buffered(), 5100u);
    other->add(nullptr, 0, true);
    EXPECT_TRUE(other->drop_buffered());
    EXPECT_EQ(owner->given, 5100u);
    EXPECT_EQ(other->buffered(), 0u);
}

// A stream's first bytes take a block of their size class, not an 8 KB
// block (memory survey A3): n streams made (not measured), each given one
// DATA of 1, 1000 or 3000 bytes (measured): the managed bytes per stream
// are the block of its class, 256, 1024 or 4096 (a type of its own each,
// its slot its size); before, 8192 for any of them (a ByteChunk; the
// workers' pools do not serve this thread). Managed memory is counted in
// Debug builds
TEST(H2Streams_Tests, Memory_AStreamsFirstBytesTakeABlockOfTheirSize) {
    tracked_ptr<CountingOwner> owner = make_tracked<CountingOwner>();
    for (auto [n, block] : {std::pair<size_t, double>{1, 256}, {1000, 1024}, {3000, 4096}}) {
        const std::string data(n, 'd');
        auto r = memory_linearity::measure(
            [&](size_t k) {
                vector<tracked_ptr<h2::StreamState>> all;
                for (size_t i = 0; i < k; ++i) {
                    all.push_back(body_stream(owner));
                }
                return all;
            },
            [&](vector<tracked_ptr<h2::StreamState>>& all) {
                for (auto& st : all) {
                    st->add(reinterpret_cast<const uint8_t*>(data.data()), data.size(), false);
                }
                return all.size();
            },
            memory_linearity::Options{.n = 200, .peak_per_unit = block, .allocated_per_unit = block, .which = memory_linearity::memory::managed});
        std::printf("h2 stream, a first DATA of %zu bytes: %s\n", n, r.describe().c_str());
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

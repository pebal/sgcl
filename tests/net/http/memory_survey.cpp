//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of part 1 in
// net/http (HTTP/1.1, HTTP/2, WebSocket, Server-Sent Events, the client's
// cache, the reverse proxy, DNS over HTTPS, response compression), each a
// test that shows it on today's code and states the bound the fixed code
// must meet, derived in its comment. Disabled: they fail until their fix
// lands (run them with --gtest_also_run_disabled_tests). Each prints one
// line "memory-survey <ID>: ..." with what it measured.
//
// What is counted, and where: memory_meter sees the calling thread only
// (operator new in every build, managed slots in Debug), so a call driven
// on this thread (a detail class used directly, a task run on an executor
// of this thread) is metered; a server's work on the scheduler's workers is
// seen from outside: the process's malloc heap in use
// (memory_meter::process_heap_in_use, every thread), the collector's live
// bytes or a type's live bytes after full collections, or the managed pages
// taken while the collector stands parked (every thread).
#include <tests/types.h>
#include <sgcl/core/detail/memory_counters.h>
#include <src/net/http/detail/h2/serve.h>
#include <sgcl/compress/gzip.h>
#include <src/net/http/compression_state.h>
#include <src/net/http/detail/websocket.h>
#include <tests/common/memory_meter.h>
#include <tests/common/eventually.h>
#include <tests/source_root.h>
#include <tests/net/dns_server.h>
#include <sgcl/async.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/compression.h>
#include <sgcl/net/http/events.h>
#include <src/net/http/events_state.h>
#include <src/net/http/detail/chunks.h>
#include <src/net/http/detail/h2/frame.h>
#include <src/net/http/detail/h2/hpack.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>

#include <algorithm>
#include <limits>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <typeinfo>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace hd = sgcl::net::http::detail;
    namespace h2 = sgcl::net::http::detail::h2;

    // --- measuring ---------------------------------------------------------------------------

    // Garbage gone: the shared settle_heap() (three full collections; two
    // before DESIGN 1121) after the workers had a moment to finish what
    // they were doing. Forced inline as settle_heap is: a frame of its own
    // would keep the words of the caller's earlier calls it never writes
    // (rules_lint W3)
    SGCL_ALWAYS_INLINE void survey_settle() {
        std::this_thread::sleep_for(50ms);
        settle_heap();
    }

    size_t survey_heap() {
        return memory_meter::process_heap_in_use();
    }

    size_t survey_managed_live() {
        return collector::get_statistics().live_bytes;
    }

    // The bytes of the live objects of a type (not buffers), after a full cycle
    size_t survey_live_bytes_of(const std::type_info& type) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && *s.type == type) {
                n += s.live_bytes;
            }
        }
        return n;
    }

    long long survey_delta(size_t before, size_t after) {
        return (long long)after - (long long)before;
    }

    // The managed bytes `measured` calls of f allocate on every thread: the
    // pages the allocators take from the heap while the collector stands
    // parked (tests/types.h: managed_bytes_of, with a warm-up count of its
    // own: the calls before fill the free slots earlier sweeps left)
    template<class F>
    SGCL_NOINLINE size_t survey_parked_bytes(size_t warm, size_t measured, F&& f) {
        using sgcl::detail::MemoryCounters;
        collector::force_collect(true);
        collector::stepper parked(true);
        parked.advance_to(collector::stepper::phase::start);
        for (size_t i = 0; i < warm; ++i) {
            f();
        }
        auto before = MemoryCounters::alloc_since_cycle();
        for (size_t i = 0; i < measured; ++i) {
            f();
        }
        auto pages = MemoryCounters::alloc_since_cycle() - before;
        parked.finish_cycle();
        return pages * config::page_size;
    }

    void survey_print_linearity(const char* id, const char* what, const char* unit, const memory_linearity::Result& r) {
        std::printf("memory-survey %s: case=%s unit=%s n=%zu factor=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu peak_per_unit=%.1f allocated_per_unit=%.1f\n",
                    id, what, unit, r.n, r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes, r.at_kn.allocated_bytes, r.peak_per_unit,
                    r.allocated_per_unit);
        std::fflush(stdout);
    }

    // Letters of a 16-letter alphabet from a fixed generator: text that
    // deflate codes at about 4 bits a letter (no matches to speak of)
    std::string survey_letters(size_t n) {
        std::string s(n, 'a');
        uint32_t x = 20261012;
        for (size_t i = 0; i < n; ++i) {
            x = x * 1664525u + 1013904223u;
            s[i] = char('a' + (x >> 28));
        }
        return s;
    }

    // --- servers and clients -------------------------------------------------------------------

    // A server on a port of the loopback for as long as the object lives
    struct SurveyServing {
        net::http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        uint16_t port = 0;

        explicit SurveyServing(net::http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            port = listener.local_endpoint().port();
            serving = async::spawn(server.async_serve(listener));
        }

        ~SurveyServing() {
            server.close();
            (void)serving.wait();
        }
    };

    // A client of HTTP/2 by hand over a plain connection (h2c), as
    // h2_server.cpp's RawClient: frames written with FrameWriter and
    // HPACK's Encoder, the server's frames read back one at a time
    struct SurveyH2Client {
    public:
        using families = sgcl::families<io::family::reader, io::family::writer>;

        net::connection c;
        h2::Encoder enc;
        std::string in;

        explicit SurveyH2Client(uint16_t port) {
            c = *net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
            std::string out(h2::Preface, h2::PrefaceSize);
            h2::FrameWriter(out).settings(nullptr, 0);
            send(out);
        }

        // The server's SETTINGS acknowledged (sent apart from the preface, as h2_server.cpp's tests do)
        void ack_settings() {
            std::string out;
            h2::FrameWriter(out).settings_ack();
            send(out);
        }

        void send(const std::string& bytes) {
            EXPECT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        }

        void request(uint32_t id, const std::string& method, const std::string& path, bool end_stream) {
            std::string b;
            enc.encode(b, ":method", method);
            enc.encode(b, ":scheme", "http");
            enc.encode(b, ":authority", "localhost");
            enc.encode(b, ":path", path);
            std::string out;
            h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), end_stream, true);
            send(out);
        }

        // Windows as wide as they go: the stream's initial window and the connection's
        void open_windows() {
            std::string open;
            h2::Setting wide{uint16_t(h2::SettingId::initial_window_size), h2::LargestWindow};
            h2::FrameWriter(open).settings(&wide, 1);
            h2::FrameWriter(open).settings_ack();
            h2::FrameWriter(open).window_update(0, h2::LargestWindow - h2::DefaultWindow);
            send(open);
        }

        struct Got {
            h2::FrameType type;
            uint32_t stream;
            std::string payload;
        };

        // The next frame of the server's matching `want`, within the
        // deadline (30 s or more where the frame comes: a net, RULES,
        // tests under load, not a measure)
        bool next(const std::function<bool(const Got&)>& want, std::chrono::milliseconds within) {
            auto until = sgcl::clock::now() + within;
            for (;;) {
                while (in.size() >= h2::FrameHeaderSize) {
                    auto f = h2::parse_frame(reinterpret_cast<const uint8_t*>(in.data()), in.size(), h2::LargestMaxFrameSize);
                    if (!f.has_value() || f->size == 0) {
                        break;
                    }
                    Got g{f->frame.type(), f->frame.header.stream,
                          std::string(reinterpret_cast<const char*>(f->frame.payload.data()), f->frame.payload.size())};
                    in.erase(0, f->size);
                    if (want(g)) {
                        return true;
                    }
                }
                if (sgcl::clock::now() >= until) {
                    return false;
                }
                c.set_read_deadline(until);
                char buf[16384];
                auto r = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
                if (!r || *r == 0) {
                    return false;
                }
                in.append(buf, *r);
            }
        }

        // A PING and its ACK: every frame sent before it was read by the server
        bool ping(const char (&tag)[9]) {
            std::string out;
            h2::FrameWriter(out).ping(reinterpret_cast<const uint8_t*>(tag), false);
            send(out);
            const std::string want(tag, 8);
            return next([&](const Got& g) { return g.type == h2::FrameType::ping && g.payload == want; }, 30000ms);
        }
    };
}

// --- A2: h2's output buffers keep a burst's size -----------------------------------------------

// memory survey A2: measured 5.1-6.1 MB process heap and 9.5-13.5 MB managed kept per h2 connection after a burst on 675b0e0e2; fixed by P-D (DESIGN 564)
// A client that stops reading drives the server's unwritten output to
// OutputHighWater (1 MiB): answers of 400 B are copied into the machine's
// `_out` (InPlaceMin is 512), the writer swaps it with ServerH2's `_send`
// (connection.h take_output), and both strings keep their room after the
// client has read everything and the connection is idle (the HTTP/1.1
// wire trims its `out` past 64 KB; h2 never does). Measured: the process's
// malloc heap in use after the bursts drained, against the same
// connections idle before them (both after full collections), per
// connection; the server's workers do the work, so only the process-wide
// heap sees it (coarse). The same bursts first on connections closed
// before the measurement make what the process makes once for so many
// requests (the workers' caches). The fix: `_send`/`_out` given back past
// 64 KiB when they come back to the machine at the writer's next take, and
// the encoding `_block` past 64 KiB after each block: at most 3 x 64 KiB =
// 192 KiB stays per connection (P-D, 2026-10-12, the buffers looked at
// after the burst: two strings of 55 KB and the machine's 1 KB). The heap
// also holds the managed heap's page headers made for the burst's
// garbage, which the engine keeps for good (HeaderSlab, blocks of 64 KiB,
// bounded by the most pages ever in use at once): 0.2-0.6 MB a connection
// of the two measured, however warm the process: 192 KiB + 768 KiB =
// 1 MiB. Before: each of the two strings held 1-2 MiB (libc++ doubles a
// string's room), 2-4 MiB a connection on top of those headers.
TEST(HttpMemorySurvey, A2_H2OutputBuffersKeepABurstsRoom) {
    net::http::server s;
    s.h2c = true;
    s.max_concurrent_streams = 20000;   // the requests are taken, not refused (refusals end the connection by their count)
    s.route("GET /small", [](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string(std::string(400, 's')));
    });
    SurveyServing r(s);
    const size_t answer = 400;
    const size_t requests = 8000;   // 3.2 MB of answers: past the mark and the sockets' buffers
    // A connection after its first GET: windows open, the server's state made
    auto first = [&](SurveyH2Client& c, uint32_t& id) {
        c.open_windows();
        c.request(id, "GET", "/small", true);
        size_t body = 0;
        ASSERT_TRUE(c.next([&](const SurveyH2Client::Got& g) {
            if (g.type == h2::FrameType::data) {
                body += g.payload.size();
            }
            return body >= answer;
        }, 30000ms));
        id += 2;
        std::string().swap(c.in);
    };
    // The burst: requests sent while the client does not read, the output
    // piled up to the mark, then every answer read
    size_t high = 0;
    auto burst = [&](SurveyH2Client& c, uint32_t& id) {
        h2::output_high.store(0);
        size_t sent = 0;
        bool blocked = false;
        while (sent < requests && !blocked) {
            std::string batch;
            while (batch.size() < 65536 && sent < requests) {
                std::string b;
                c.enc.encode(b, ":method", "GET");
                c.enc.encode(b, ":scheme", "http");
                c.enc.encode(b, ":authority", "localhost");
                c.enc.encode(b, ":path", "/small");
                h2::FrameWriter(batch).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
                id += 2;
                ++sent;
            }
            c.c.set_write_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure: a reader that stopped blocks here
            blocked = !c.c.write(span<const byte>(reinterpret_cast<const byte*>(batch.data()), batch.size()));
        }
        ASSERT_EQ(sent, requests);
        c.c.set_write_deadline(time_point());
        (void)test_wait::eventually([] { return h2::output_high.load() >= (size_t(512) << 10); });   // 30 s a net, not a measure
        std::this_thread::sleep_for(300ms);
        high = std::max(high, h2::output_high.load());
        // the client reads now: every answer
        size_t body = 0;
        ASSERT_TRUE(c.next([&](const SurveyH2Client::Got& g) {
            if (g.type == h2::FrameType::data) {
                body += g.payload.size();
            }
            return body >= requests * answer;
        }, 60000ms));
        std::string().swap(c.in);
    };
    // The same bursts first on connections of their own, closed after:
    // what the process makes once for so many requests (the managed heap's
    // own slabs, the workers' caches) is made before the measurement, not
    // counted against the connections measured
    for (int round = 0; round < 2; ++round) {
        SurveyH2Client warm(r.port);
        uint32_t id = 1;
        first(warm, id);
        ASSERT_FALSE(HasFatalFailure());
        burst(warm, id);
        ASSERT_FALSE(HasFatalFailure());
    }
    SurveyH2Client one(r.port);
    SurveyH2Client two(r.port);
    SurveyH2Client* clients[2] = {&one, &two};
    uint32_t ids[2] = {1, 1};
    for (size_t k = 0; k < 2; ++k) {
        first(*clients[k], ids[k]);
        ASSERT_FALSE(HasFatalFailure());
    }
    survey_settle();
    const size_t heap0 = survey_heap();
    const size_t managed0 = survey_managed_live();
    high = 0;
    for (size_t k = 0; k < 2; ++k) {
        burst(*clients[k], ids[k]);
        ASSERT_FALSE(HasFatalFailure());
    }
    std::this_thread::sleep_for(200ms);   // the writers' last passes
    survey_settle();
    const long long held = survey_delta(heap0, survey_heap()) / 2;
    const long long managed = survey_delta(managed0, survey_managed_live()) / 2;
    std::printf("memory-survey A2: connections=2 requests=%zu answer=%zu output_high=%zu retained_heap_per_connection=%lld retained_managed_per_connection=%lld\n",
                requests, answer, high, held, managed);
    std::fflush(stdout);
    EXPECT_GE(high, size_t(512) << 10) << "the output did not pile up: the case was not reached";
    EXPECT_LE(held, 1LL << 20) << "the malloc heap an idle h2 connection keeps after a burst";
}

// --- A3: an 8 KB block per stream with any DATA ------------------------------------------------

// memory survey A3: measured 8 KB block per stream with 1 byte of DATA (7.6-8.2 KB in the chunk pools, 4-5.7 KB managed per stream) on 675b0e0e2; fixed by P-D (DESIGN 564)
// n streams on one connection, each HEADERS (no content-length: the
// handler starts at once) and 1 byte of DATA without END_STREAM; the
// handlers wait on an event before reading. Each stream's byte sits in a
// ByteChunk of 8192 B (chunks.h), so the connection holds n x 8 KB for
// n bytes. Measured: the live bytes of ByteChunk after full collections
// (managed, every thread), with every frame read by the server (a PING's
// ACK), against the connection before the streams; per stream. The pools
// keep up to 16 blocks a worker, taken first, so the figure before the fix
// was (n - the pooled blocks taken) x 8192 / n: about 7.5 KB at n = 240.
// The fix: a stream's first bytes in a block of their size class (256 B
// for 1 byte), an 8 KB block only past 4 KB: a stream with 1 byte unread
// takes no ByteChunk, so the ByteChunk bytes may grow by at most 256 B a
// stream (a few blocks for the whole connection).
TEST(HttpMemorySurvey, A3_AStreamWithOneByteTakesAWholeBlock) {
    async::event gate;
    std::atomic<int> started{0};
    std::atomic<int> finished{0};
    net::http::server s;
    s.h2c = true;
    s.route("POST /hold", [&](net::http::request, net::http::response_writer w) -> async::task<> {
        started.fetch_add(1);
        co_await gate;
        w.write("ok");
        finished.fetch_add(1);
    });
    SurveyServing r(s);
    const size_t n = 240;   // within the default max_concurrent_streams (250)
    {
        SurveyH2Client c(r.port);
        c.ack_settings();
        ASSERT_TRUE(c.ping("survey-0"));
        survey_settle();
        const size_t blocks0 = survey_live_bytes_of(typeid(hd::ByteChunk));
        const size_t managed0 = survey_managed_live();
        std::string frames;
        const char one = 'd';
        for (size_t i = 0; i < n; ++i) {
            const uint32_t id = uint32_t(1 + 2 * i);
            std::string b;
            c.enc.encode(b, ":method", "POST");
            c.enc.encode(b, ":scheme", "http");
            c.enc.encode(b, ":authority", "localhost");
            c.enc.encode(b, ":path", "/hold");
            h2::FrameWriter(frames).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), false, true);
            h2::FrameWriter(frames).data(id, reinterpret_cast<const uint8_t*>(&one), 1, false);
        }
        c.send(frames);
        ASSERT_TRUE(c.ping("survey-1"));
        (void)test_wait::eventually([&] { return started.load() >= int(n); });   // 30 s a net, not a measure
        survey_settle();
        const long long blocks = survey_delta(blocks0, survey_live_bytes_of(typeid(hd::ByteChunk)));
        const long long managed = survey_delta(managed0, survey_managed_live());
        std::printf("memory-survey A3: streams=%zu started=%d bytes_per_stream=1 chunk_bytes_per_stream=%lld managed_per_stream=%lld\n", n,
                    started.load(), blocks / (long long)n, managed / (long long)n);
        std::fflush(stdout);
        gate.set();
        // the handlers past the gate before the test's frame goes (30 s a net, not a measure)
        (void)test_wait::eventually([&] { return finished.load() >= started.load(); });
        EXPECT_EQ(started.load(), int(n));
        EXPECT_LE(blocks, 256LL * (long long)n) << "ByteChunk bytes for " << n << " streams of 1 byte";
    }
}

// --- A4: the HTTP/1.1 wire's input buffer stays grown ------------------------------------------

namespace {
    // A request head of about `bytes` bytes
    std::string survey_head(size_t bytes) {
        std::string h = "GET / HTTP/1.1\r\nHost: survey\r\n";
        if (bytes > h.size() + 16) {
            h += "X-Fill: " + std::string(bytes - h.size() - 12, 'f') + "\r\n";
        }
        return h + "\r\n";
    }

    // Bytes read until the response "ok" (Content-Length: 2) has come whole
    bool survey_read_ok(const net::connection& c) {
        std::string got;
        char buf[4096];
        c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        for (;;) {
            auto end = got.find("\r\n\r\n");
            if (end != std::string::npos && got.size() >= end + 4 + 2) {
                return got.compare(end + 4, 2, "ok") == 0;
            }
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!r || *r == 0) {
                return false;
            }
            got.append(buf, *r);
        }
    }
}

// memory survey A4: measured 26 KB kept per keep-alive connection after a 9 KB head on 675b0e0e2; fixed by fix-mem-pb: 0 B kept a connection (Release)
// Server: a head past the wire's 8 KB grows its buffer four times
// (wire.h read_head: _grow(min(max, _cap * 4))), to 32 KB for a 9 KB
// head, and nothing gives it back while the connection waits for its next
// request. n keep-alive connections each send a 100 B head, then (the
// same connections) a 9 KB head; measured: the process's malloc heap in
// use with all of them idle after each round (the server's workers own
// the wires: process-wide, after full collections), per connection. Today
// about 32 KB - 8 KB = 24 KB more per connection. The fix (part 1): back
// to io_buffer_size (8 KiB) where the connection waits for its next
// request when nothing is buffered: both rounds then hold 8 KiB a
// connection, the difference only the heap's noise: at most 4 KiB a
// connection (half the buffer).
TEST(HttpMemorySurvey, A4_ServerWireKeepsAGrownHeadBuffer) {
    net::http::server s;
    s.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.write("ok");
    });
    SurveyServing r(s);
    const size_t n = 48;   // 96 descriptors in this process
    sgcl::vector<net::connection> conns;
    for (size_t i = 0; i < n; ++i) {
        auto c = net::tcp::connect(r.listener.local_endpoint());
        ASSERT_TRUE(c);
        conns.push_back(*c);
    }
    auto round = [&](const std::string& head) {
        for (auto& c : conns) {
            ASSERT_TRUE(c.write(sgcl::string(head)));
            ASSERT_TRUE(survey_read_ok(c));
        }
    };
    round(survey_head(100));
    survey_settle();
    const size_t small = survey_heap();
    round(survey_head(9000));
    survey_settle();
    const long long grown = survey_delta(small, survey_heap()) / (long long)n;
    std::printf("memory-survey A4: side=server connections=%zu head=9000 retained_per_connection=%lld\n", n, grown);
    std::fflush(stdout);
    EXPECT_LE(grown, 4LL << 10) << "heap kept per idle connection after one 9 KB head";
    for (auto& c : conns) {
        (void)c.close();
    }
}

namespace {
    // The client's side of A4: a server of scripted bytes dialed in memory
    // (client.cpp's pattern), answering every request with a small head or
    // a big one (about 130 KB of fields)
    struct SurveyScript {
        std::atomic<bool> big{false};
    };

    std::string survey_answer(bool big) {
        std::string h = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n";
        if (big) {
            for (int i = 0; i < 130; ++i) {
                h += "X-Fill-" + std::to_string(i) + ": " + std::string(1000, 'v') + "\r\n";
            }
        }
        return h + "\r\nok";
    }

    async::task<> survey_serve_script(net::connection c, SurveyScript* s) {
        std::string pending;
        tracked_ptr<array<byte, 4096>> block = make_tracked<array<byte, 4096>>();
        for (;;) {
            size_t end;
            while ((end = pending.find("\r\n\r\n")) == std::string::npos) {
                slice<byte> room(block, block->data(), block->size());
                auto n = co_await c.async_read(room);
                if (!n || *n == 0) {
                    (void)co_await c.async_close();
                    co_return;
                }
                pending.append(reinterpret_cast<const char*>(block->data()), *n);
            }
            pending.erase(0, end + 4);
            const std::string answer = survey_answer(s->big.load());
            if (!co_await c.async_write(sgcl::string(answer))) {
                co_return;
            }
        }
    }

    async::task<expected<net::connection, io::error>> survey_dial(SurveyScript* s) {
        auto [a, b] = net::connection::in_memory();
        async::go(survey_serve_script(b, s));
        co_return a;
    }
}

// memory survey A4: measured 520 KB kept per pooled client connection after a 130 KB response head on 675b0e0e2; fixed by fix-mem-pb: 0 B kept a pooled connection (Release)
// Client: a response head of 130 KB grows the pooled connection's wire
// 8K -> 32K -> 128K -> 512K (max_response_header_bytes is 1 MiB) and the
// pool keeps the connection, buffer and all. n origins, each answered
// once with a small head, then once more (the pooled connection reused)
// with the big head; measured: the process's malloc heap in use with the
// connections idle in the pool after each round (after full collections;
// the scripted server's tasks run on the workers, so process-wide), per
// pooled connection. Today about 512 - 8 = 504 KB. The fix (part 1): the
// buffer back to 8 KiB when the connection returns to the pool: at most
// 8 KiB a pooled connection more than after the small round.
//
// Warmed up first: the same two rounds on n other origins, whose
// connections stay in the pool (trimmed) through the measurement. Without
// it the test failed run alone and passed in whole runs: the first big
// round of the process leaves 133-155 KB in the heap in all (8.3-9.7 KB
// "per connection" of the 16, measured 2026-10-16, Release), made once:
// warmed up as here, the same round adds 0-180 B a connection, so it is
// what the process makes for those rounds and keeps; by its size two
// blocks of 64 KiB of the managed heap's page headers (HeaderSlab, one a
// type, kept for good, as A2 above has it; not counted block by block),
// which an earlier test of the program had made. Even warmed up, 2 runs
// alone of 15 measured 16 654 and 45 387 B a connection: another cost the
// process pays once landed in the measured round. So the measurement is
// taken three times, each time on n fresh origins, and the least counts:
// a cost made once lands in one of them, a kept buffer in all three.
// Without the trim at the pool (client.cpp's wire->trim() taken out, the
// test built and run, 2026-10-16) the least is 253 952 B a connection.
TEST(HttpMemorySurvey, A4_PooledClientConnectionKeepsAGrownHeadBuffer) {
    SurveyScript* script = new SurveyScript;   // the run's: the scripted tasks can outlive the test
    net::http::client c;
    c.proxy = net::http::proxy();
    c.dial = [script](const net::url&, async::stop_token) { return survey_dial(script); };
    const size_t n = 16;
    auto round = [&](const std::string& origin) {
        for (size_t i = 0; i < n; ++i) {
            auto res = c.get(sgcl::string("http://" + origin + "-" + std::to_string(i) + ".survey.test/x"));
            ASSERT_TRUE(res) << res.error().message().c_str();
            auto t = res->text();
            ASSERT_TRUE(t);
            ASSERT_EQ(t->as_string_view(), "ok");
        }
    };
    // n origins answered once with a small head, then with the big one:
    // what the second round kept in the heap, per connection
    auto measure = [&](const std::string& origin) -> long long {
        script->big.store(false);
        round(origin);
        survey_settle();
        const size_t small = survey_heap();
        script->big.store(true);
        round(origin);
        survey_settle();
        return survey_delta(small, survey_heap()) / (long long)n;
    };
    (void)measure("w");   // the warm-up (above)
    long long grown = 0;
    for (int k = 0; k < 3; ++k) {
        const long long g = measure("o" + std::to_string(k));
        std::printf("memory-survey A4: side=client pooled=%zu head=%zu retained_per_connection=%lld\n", n, survey_answer(true).size(), g);
        std::fflush(stdout);
        grown = k == 0 ? g : std::min(grown, g);
    }
    EXPECT_LE(grown, 8LL << 10) << "heap kept per pooled connection after one 130 KB response head (the least of three)";
}

// --- A5: a body read whole doubles past its declared length -------------------------------------

// memory survey A5: measured 3.0 B held per body byte before the last byte (8.5 MB body) on 675b0e0e2; fixed by close-net
// A Content-Length L past what came plus 64 KB is gathered
// (io::detail::Gathered: realloc doubling from 8 KB, not capped at L),
// then copied once into the result. L = 8 MiB + 128 KiB arrives in 64 KB
// writes over the ends in memory; the read is held before the last byte.
// Measured at that point: what the read holds, the process's malloc heap
// in use (Gathered is realloc'd: only the process heap sees it, the meter
// does not count malloc) plus the collector's live bytes (a fix's managed
// buffer), each after full collections, against the read before its first
// byte. Today Gathered holds 16 MiB for 8.1 MiB (and the copy adds L more
// at the end: a peak of about 3 L). The fix (part 1): the result grown
// with IngressReserve{.declared = L}.next(have): doubling from 64 KiB,
// never past L, so at the pause it holds at most L (the steps before it
// are garbage); bound: L and 2 MiB of managed memory (what else the process
// has in flight under load), 1 MiB of malloc heap (close-net).
TEST(HttpMemorySurvey, A5_ABodyReadWholeHoldsTwiceItsLength) {
    const size_t length = (size_t(8) << 20) + (size_t(128) << 10);
    const std::string bytes(length, 'b');
    auto put = [](const net::connection& c, std::string_view s) {
        ASSERT_TRUE(c.write(sgcl::string(s)));
    };
    // A first round of each read, not counted: the first of the process
    // (the test run alone, 2026-10-16) held 10.2-11.7 MB of managed memory
    // for read_text (Release 1 run of 3, TSan), and with read_text warmed
    // up 9.8-9.9 MB for read_everything (Release 3 runs of 5), where the
    // rounds after them hold 8.8-9.5 MB (L is 8.1 MiB): what the process
    // makes once for each kind of read, which whole runs had made in an
    // earlier test
    for (int round = 0; round < 4; ++round) {
        const bool as_text = round % 2 == 0;
        const bool counted = round >= 2;
        SCOPED_TRACE(as_text ? "read_text" : "read_everything");
        auto [peer, near] = net::connection::in_memory();
        tracked_ptr<hd::Wire> wire = make_tracked<hd::Wire>(near);
        hd::BodyFraming f;
        f.kind = hd::Framing::length;
        f.length = length;
        tracked_ptr<hd::Body> body = make_tracked<hd::Body>(wire, f, 0, false);
        optional<async::task<expected<string, io::error>>> text_read;
        optional<async::task<expected<vector<byte>, io::error>>> bytes_read;
        if (as_text) {
            text_read = async::spawn(body->read_text());
        } else {
            bytes_read = async::spawn(body->read_everything());
        }
        survey_settle();
        const size_t heap0 = survey_heap();
        const size_t managed0 = survey_managed_live();
        const std::string_view all(bytes);
        // written from a thread of its own, which ends: the strings it wrote
        // leave no word on this thread's stack that would keep them (the
        // collector scans stacks conservatively)
        //
        // The read caught up with what was sent when the writes return: the
        // in-memory connection holds nothing (a write ends when the reader
        // took its bytes), and the read takes the next piece only after it
        // dealt with the one before, so the last 64 KB piece is followed by
        // one byte alone, whose write returning means the read dealt with
        // everything before it. Nothing of the read's state is read from
        // here while it runs (read_total() was polled: a data race under
        // TSan, 2026-10-16); that byte, past 8 MiB, finds the room at L
        // already and grows nothing.
        std::thread writer([&] {
            for (size_t at = 0; at < length - 2; at += 65536) {
                put(peer, all.substr(at, std::min<size_t>(65536, length - 2 - at)));
            }
            put(peer, all.substr(length - 2, 1));
        });
        writer.join();
        survey_settle();
        const long long held_heap = survey_delta(heap0, survey_heap());
        const long long held_managed = survey_delta(managed0, survey_managed_live());
        const long long held = held_heap + held_managed;
        put(peer, all.substr(length - 1));
        size_t got = 0;
        if (as_text) {
            auto r = text_read->wait();
            ASSERT_TRUE(r);
            got = r->size();
        } else {
            auto r = bytes_read->wait();
            ASSERT_TRUE(r);
            got = r->size();
        }
        EXPECT_EQ(body->read_total(), length);   // the read ended: its state is this thread's to read
        EXPECT_EQ(got, length);
        if (!counted) {
            (void)peer.close();
            (void)near.close();
            continue;
        }
        std::printf("memory-survey A5: read=%s input=%zu held_before_last_byte=%lld (heap %lld, managed %lld) peak_estimate=%lld bytes_per_byte=%.2f\n",
                    as_text ? "text" : "bytes", length, held, held_heap, held_managed, held + (long long)length, double(held + (long long)length) / double(length));
        std::fflush(stdout);
        // the managed room at most the body and 128 KiB; the malloc heap (every thread's: the
        // connection's buffers, the workers') at most 1 MiB, where the gathering held 16 MiB.
        // Not under the address sanitizer, whose heaps hold redzones and a quarantine of what
        // was freed (as memory_linearity checks no bound there)
#if !defined(SGCL_ASAN)
        // (the room is L; up to 2 MiB more for the managed objects the process has in flight at
        // that moment, the in-memory connection's and the workers', counted by whole pages of
        // 64 KiB: 0.4-1.44 MB seen with the rounds warmed up, 24 runs alone at load 7-11,
        // 2026-10-16 (the 1 MiB allowed before failed 2 of them); a room of twice the body, what
        // the gathering held, is 8 MiB past L)
        EXPECT_LE(held_managed, (long long)length + (2LL << 20)) << "managed bytes held for a body of " << length << " bytes before its last byte";
        EXPECT_LE(held_heap, 1LL << 20) << "malloc heap held for a body of " << length << " bytes before its last byte";
#endif
        (void)peer.close();
        (void)near.close();
    }
}

// --- A6: a cache hit copies the stored body twice ------------------------------------------------

namespace {
    // One request answered from the cache and its body read whole: the
    // body's size, 0 when it was no hit
    async::task<size_t> survey_cache_hit(net::http::client c, sgcl::string url) {
        auto r = co_await c.async_get(url);
        if (!r || r->from_cache() != net::http::response::cache_status::hit) {
            co_return 0;
        }
        auto b = co_await r->async_bytes();
        co_return b ? b->size() : 0;
    }
}

// memory survey A6: measured 2.1 MB unmanaged and 1.1 MB managed allocated per hit on a 1 MiB entry on 675b0e0e2; fixed by close-net
// A hit on a stored body of B bytes copies it into an std::string
// (client.h cached_bytes) and that into a fresh Wire's unmanaged buffer
// (cached_response: wire->preload), which the collector frees only when
// it reaches the Wire; the read then makes the B bytes of its result. The
// hits run on an executor of this thread (a hit never waits for the
// network), so the meter sees them: unmanaged in every build, managed in
// Debug, per hit, over 8 hits of a 1 MiB entry. Today unmanaged about
// 2 B + 8 KiB (the string, the preload, the wire's first block) a hit. The
// fix (part 1): the cached response's body read from a slice of the
// entry's managed vector: no string, no preload. Bound: unmanaged at most
// 16 KiB a hit (a wire's 8 KiB first block, should one remain, and small
// objects); managed at most B + 64 KiB + 32 KiB a hit (the read's own
// vector of B in whole pages of 64 KiB, and the response's objects).
TEST(HttpMemorySurvey, A6_ACacheHitCopiesTheBodyTwice) {
    const size_t body_size = size_t(1) << 20;
    net::http::server origin;
    origin.route("GET /cached", [](net::http::request, net::http::response_writer w) {
        w.set_header("Cache-Control", "max-age=3600");
        w.write(sgcl::string(std::string(size_t(1) << 20, 'c')));
    });
    net::http::test_server ts(origin);
    net::http::client c;
    c.proxy = net::http::proxy();
    c.cache = net::http::cache();
    const sgcl::string url = ts.url() + "/cached";
    {
        auto first = c.get(url);   // the miss that stores it
        ASSERT_TRUE(first);
        auto t = first->text();
        ASSERT_TRUE(t);
        ASSERT_EQ(t->size(), body_size);
    }
    async::executor ex;
    ASSERT_EQ(ex.run(survey_cache_hit(c, url)), body_size);   // one hit outside the meter: what a process makes once
    const size_t hits = 8;
    size_t read = 0;
    memory_meter m;
    for (size_t i = 0; i < hits; ++i) {
        read += ex.run(survey_cache_hit(c, url));
    }
    m.stop();
    const size_t unmanaged = m.unmanaged().allocated_bytes / hits;
    const size_t managed = m.managed().allocated_bytes / hits;
    std::printf("memory-survey A6: entry=%zu hits=%zu unmanaged_allocated_per_hit=%zu managed_allocated_per_hit=%zu unmanaged_peak=%zu managed_counted=%d\n",
                body_size, hits, unmanaged, managed, m.unmanaged().peak_bytes, int(memory_meter::managed_counted));
    std::fflush(stdout);
    EXPECT_EQ(read, hits * body_size);
    EXPECT_LE(unmanaged, size_t(16) << 10) << "unmanaged bytes a cache hit allocates";
    if (memory_meter::managed_counted) {
        // the read's vector of B bytes in whole pages of the heap (B and its header: B + 64 KiB at
        // most) and 32 KiB of the response's objects (its fields copied from the entry, the body's
        // state, the frames of the read: 16 KB measured)
        EXPECT_LE(managed, body_size + (size_t(64) << 10) + (size_t(32) << 10)) << "managed bytes a cache hit allocates";
    }
    ts.close();
}

// --- A7: every event copies the last event id ---------------------------------------------------

// memory survey A7: measured 20.6 KB per event under a 16 KB id on 675b0e0e2; fixed by close-net
// EventParser (events_state.h) copies the stream's last event id (`_id`, an
// std::string) into every event it dispatches, and parses a whole read at
// once: an id of 16 KB, then n events "data:x\n\n" of 8 bytes, makes n
// copies of 16 KB. Driven on this thread: unmanaged and managed (Debug)
// summed, per event (EXPECT_MEMORY_LINEAR's difference between n = 500
// and 2000 events, the id's constant cost cancelled). Today about 16.5 KB
// an event. The fix (part 1): `_id` and ParsedEvent::id an sgcl::string,
// copied as one word: an event is then its ParsedEvent (3 std::strings and
// an optional, 88 B, less with the id a word; data "x" and type "message"
// fit the strings' own room), 72 B, in the container the parser fills: a
// deque of exact blocks before DESIGN 756, at most 200 B an event; since
// then a vector grown by doubling, whose rooms add up to under 4 x 72 B an
// element (the last up to twice the count, the earlier ones as much again),
// 288 B, the managed peak the meter reports being the total: at most 300 B
// an event, peak and allocated (262 measured in Debug). Also a seed for
// http_events_fuzz: tests/net/http/fuzz/seeds/http_events/memory-survey-A7.
TEST(HttpMemorySurvey, A7_EveryEventCopiesTheLastId) {
    const size_t id_bytes = 16384;
    auto gen = [&](size_t n) {
        std::string s = "id:" + std::string(id_bytes, 'i') + "\n";
        s.reserve(s.size() + 8 * n);
        for (size_t i = 0; i < n; ++i) {
            s += "data:x\n\n";
        }
        return s;
    };
    auto f = [](const std::string& s) {
        hd::EventParser p(size_t(1) << 20);
        sgcl::vector<hd::ParsedEvent> out;
        const bool ok = p.feed(s.data(), s.size(), out);
        return ok ? out.size() : size_t(0);
    };
    ASSERT_EQ(f(gen(3)), 3u);
    auto r = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 300, .allocated_per_unit = 300});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    survey_print_linearity("A7", "parse", "event", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// --- A8: permessage-deflate's state from the handshake on ----------------------------------------

namespace {
    // n server WebSockets over the ends in memory, made as a handshake
    // makes them (WebSocketAccess::make), permessage-deflate agreed or not
    sgcl::vector<net::http::websocket> survey_websockets(size_t n, bool deflate, bool no_context_takeover) {
        sgcl::vector<net::http::websocket> out;
        out.reserve(n);
        net::http::websocket::options o;
        optional<hd::WsDeflateParams> d;
        if (deflate) {
            hd::WsDeflateParams p;
            p.server_no_context_takeover = no_context_takeover;
            p.client_no_context_takeover = no_context_takeover;
            d = p;
        }
        for (size_t i = 0; i < n; ++i) {
            auto ends = net::connection::in_memory();
            out.push_back(hd::WebSocketAccess::make(ends.second, false, std::string_view(), o, sgcl::string(), d));
        }
        return out;
    }

    void survey_idle_deflate(bool no_context_takeover) {
        auto gen = [](size_t n) {
            return n;
        };
        auto f = [no_context_takeover](size_t n) {
            return survey_websockets(n, true, no_context_takeover);
        };
        auto r = memory_linearity::measure(gen, f,
                                           memory_linearity::Options{.n = 16, .peak_per_unit = 1024, .allocated_per_unit = 1024, .which = memory_linearity::memory::unmanaged});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        survey_print_linearity("A8", no_context_takeover ? "idle_no_context_takeover_unmanaged" : "idle_context_kept_unmanaged", "connection", r);
        if (memory_meter::managed_counted) {
            // the managed side, for the record (the read buffer, A9 / mem-per-unit A3): no bound here
            auto m = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 16, .peak_per_unit = 1e12, .allocated_per_unit = 1e12, .which = memory_linearity::memory::managed});
            survey_print_linearity("A8", no_context_takeover ? "idle_no_context_takeover_managed" : "idle_context_kept_managed", "connection", m);
        }
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

// memory survey A8: measured 311 KB unmanaged + 80 KB managed per idle deflate connection on 675b0e0e2; fixed by close-net
// A connection that agreed permessage-deflate makes its WsDeflate at the
// handshake (WebSocketAccess::make): Deflater(1) (a window of 32 + 64 KB
// + 16 and two symbol buffers reserved for 16385 entries), InflateState
// (about 18 KB of tables) and the inflate window (2 x 32 KB + 266), about
// 245 KB, all unmanaged (std::vector, make_unique), before any message
// and whether or not one is ever compressed. Made on this thread: the
// meter's unmanaged bytes per idle connection (n = 16 and 64). The fix
// (part 1): each direction's state made at its first compressed message.
// Bound: an idle connection allocates at most 1 KiB unmanaged (no state;
// a shell holding the agreed parameters at most).
TEST(HttpMemorySurvey, A8_IdleDeflateConnectionHoldsItsState) {
    survey_idle_deflate(false);
}

// memory survey A8: measured 311 KB unmanaged + 80 KB managed per idle connection, no_context_takeover too on 675b0e0e2; fixed by close-net
// The same with server_ and client_no_context_takeover agreed: nothing in
// either direction has to outlive a message, yet the same state is made
// at the handshake. Same bound: at most 1 KiB unmanaged an idle connection.
TEST(HttpMemorySurvey, A8_IdleDeflateConnectionWithoutContextTakeoverHoldsItsState) {
    survey_idle_deflate(true);
}

// memory survey A8: measured 704 KB process heap kept per pair after one message on 675b0e0e2; fixed by close-net
// n pairs (a server and a client end, both with permessage-deflate and
// no_context_takeover both ways); each server sends one compressible
// message of 16 KB, its client reads it. With no context kept, nothing of
// the compressor or the decompressor is needed after the message; today
// both ends keep their WsDeflate for the connection's life (about 245 KB
// each, plus the deflater's hash tables made at its first compression).
// Measured: the process's malloc heap in use after the messages against
// before the pairs were made (after full collections; the sends and
// receives run on the workers), per pair. The fix (part 1): the state
// borrowed from a per-worker pool for the message (gorilla's flate pool)
// and given back. Bound: at most 8 KiB a pair (the sender's scratch with
// the compressed message, a few hundred bytes for this text, and the
// heap's noise). The warm-up makes the n pairs once and drops them: the
// engine's page headers (HeaderSlab blocks of 64 KiB, malloc, kept on the
// slab's free list when a page goes back) of the pages n live pairs take
// are then made before the count. Without it the count held them: 46.5 KB
// a pair in Debug run alone, 23 to 31.6 KB under ASan (more pages: each
// slot carries a redzone), 0.3 KB after the other surveys (ASan's live-heap
// profile, 2026-10-15: all the growth in HeaderSlab::_alloc_locked; one
// Deflater and one WsInflater made in the whole test, both before it).
TEST(HttpMemorySurvey, A8_DeflateStateStaysAfterAMessageWithoutContextTakeover) {
    const size_t n = 16;
    net::http::websocket::options o;
    hd::WsDeflateParams p;
    p.server_no_context_takeover = true;
    p.client_no_context_takeover = true;
    const optional<hd::WsDeflateParams> d = p;
    std::string phrase;
    while (phrase.size() < 16384) {
        phrase += "the same words again, ";
    }
    const sgcl::string text = sgcl::string(phrase);
    // the shared pool's states made once for the process (a compressor and
    // a decompressor: the messages below come one at a time, so they borrow
    // the same two), not per connection, and the page headers of n pairs
    // (above): made before the count
    auto pairs = [&](auto&& count) {
        sgcl::vector<net::connection> wires;
        sgcl::vector<net::http::websocket> servers;
        sgcl::vector<net::http::websocket> clients;
        for (size_t i = 0; i < n; ++i) {
            auto ends = net::connection::in_memory();
            wires.push_back(ends.first);
            wires.push_back(ends.second);
            servers.push_back(hd::WebSocketAccess::make(ends.second, false, std::string_view(), o, sgcl::string(), d));
            clients.push_back(hd::WebSocketAccess::make(ends.first, true, std::string_view(), o, sgcl::string(), d));
        }
        for (size_t i = 0; i < n; ++i) {
            auto receiving = async::spawn(clients[i].async_receive());
            ASSERT_TRUE(servers[i].send(text));
            auto m = receiving.wait();
            ASSERT_TRUE(m);
            ASSERT_EQ(m->data.size(), text.size());
        }
        count();
        for (auto& w : wires) {
            (void)w.close();
        }
    };
    off_frame([&] { pairs([] {}); });
    // Two windows, the smaller counting (package 1412, round 2): a window
    // in which a worker takes its first page of a type the pairs make (a
    // task of theirs run by a worker the warm-up did not give that type to)
    // can raise its type's high water of pages, and the engine then makes
    // a block of page headers (HeaderSlab: 64 KiB, or 80 KiB as one run
    // in the assertions build showed) that it keeps for good and no pair
    // holds: 4 096 or 5 120 B a pair over 16 for each. Beside a CPU load the
    // figure rose by one to three such steps in about one run of ten
    // (heap(1) at both readings, malloc_history of the block: HeaderSlab::
    // _alloc_locked under ObjectPoolAllocatorBase::_next_page for a
    // SelectState of ws_keep_alive, on a worker). Such a block is made once
    // for a high water, so the second window rarely meets one; what every
    // pair keeps shows in both windows, so the smaller hides none of it,
    // while a keep that comes and goes can miss one window and shows only
    // in some runs (one pair in sixteen: 41 % of them)
    long long held = std::numeric_limits<long long>::max();
    for (int window = 0; window < 2; ++window) {
        survey_settle();
        const size_t heap0 = survey_heap();
        off_frame([&] {
            pairs([&] {
                survey_settle();
                const long long one = survey_delta(heap0, survey_heap()) / (long long)n;
                std::printf("memory-survey A8: case=after_one_message_no_context_takeover pairs=%zu message=%zu window=%d retained_heap_per_pair=%lld\n", n, text.size(),
                            window, one);
                std::fflush(stdout);
                held = std::min(held, one);
            });
        });
    }
    EXPECT_LE(held, 8LL << 10) << "heap a pair keeps after one message without context takeover (the smaller of two windows)";
}

// --- A9: the WebSocket scratch keeps the largest message sent -----------------------------------

// memory survey A9: measured 4.2 MB process heap kept after one 4 MiB message sent on 675b0e0e2; fixed by close-net
// Only the scratch (the 32 KB read buffer, a 64 KB managed slot, is
// mem-per-unit's A3): a client masks each payload into WsImpl::scratch,
// an std::vector the write never shrinks, so one 4 MiB message leaves 4
// MiB for the connection's life (and a room kept a thread after it, the
// same 4 MiB for the thread's life, until 2026-10-15). A pair over the ends
// in memory: a warm-up first (below), then the client sends 4 MiB and one
// small message more. Measured: the process's malloc heap in use after the
// messages against after the warm-up (full collections; the sends run on
// the workers). Today about 4 MiB. The fix (part 1): the scratch
// swapped for an empty one after a send when its room is past 64 KiB; a
// payload past that masked into a room of its own, freed after the write.
// Bound: 1 MiB, a quarter of the message. The defect keeps the message's
// size (4 MiB, by the connection or by a thread). The noise is the engine's
// page headers (MallocStackLogging + heap/malloc_history, 2026-10-15): every
// live managed buffer past a page (the payloads, the message received)
// takes a page header of 81,920 bytes from HeaderSlab (malloc;
// sgcl/core/detail/header_slab.h, object_allocator.h), and a header
// given back stays on the slab's free list, never returned to the system:
// the malloc heap holds 80 KB per large buffer ever alive at once, 5 to 8
// in this test (0 to 640 KB), the same for 128 KiB, 4 MiB and 16 MiB.
TEST(HttpMemorySurvey, A9_TheScratchKeepsTheLargestMessageSent) {
    net::http::websocket::options o;
    auto ends = net::connection::in_memory();
    net::http::websocket client = hd::WebSocketAccess::make(ends.first, true, std::string_view(), o, sgcl::string(), nullopt);
    net::http::websocket server = hd::WebSocketAccess::make(ends.second, false, std::string_view(), o, sgcl::string(), nullopt);
    auto exchange = [&](const sgcl::vector<byte>& payload) {
        auto receiving = async::spawn(server.async_receive());
        ASSERT_TRUE(client.send(payload.as_slice()));
        auto m = receiving.wait();
        ASSERT_TRUE(m);
        ASSERT_EQ(m->data.size(), payload.size());
    };
    // A warm-up of 128 KiB each way (past WsScratchKeep: the client's large
    // path, a room of its size): it takes page headers for the large buffers
    // (above) without a message of the measured size.
    auto exchange_back = [&](const sgcl::vector<byte>& payload) {
        auto receiving = async::spawn(client.async_receive());
        ASSERT_TRUE(server.send(payload.as_slice()));
        auto m = receiving.wait();
        ASSERT_TRUE(m);
        ASSERT_EQ(m->data.size(), payload.size());
    };
    const size_t big_size = size_t(4) << 20;
    off_frame([&] {
        sgcl::vector<byte> medium(size_t(128) << 10);
        exchange_back(medium);
        exchange(medium);
    });
    sgcl::vector<byte> small(16);
    exchange(small);
    exchange_back(small);
    survey_settle();
    const size_t heap0 = survey_heap();
    {
        sgcl::vector<byte> big(big_size);
        for (size_t i = 0; i < big_size; ++i) {
            big[i] = byte(uint8_t(i * 131 >> 3));
        }
        exchange(big);
    }
    exchange(small);
    survey_settle();
    const long long held = survey_delta(heap0, survey_heap());
    std::printf("memory-survey A9: message=%zu retained_heap=%lld\n", big_size, held);
    std::fflush(stdout);
    EXPECT_LE(held, 1LL << 20) << "heap a client connection keeps after sending one message of " << big_size << " bytes";
    (void)ends.first.close();
    (void)ends.second.close();
}

// A9's read buffer (mem-per-unit's A3: a 64 KB managed slot per
// connection, WsReadBuffer of 32768 bytes past the 32752 of the class below
// it): an idle connection's first is 4080 bytes (one class whole), doubled
// within the classes as reads fill it, up to 32752. Measured: the managed
// bytes per idle connection without deflate (Debug: the managed counter),
// against n bare in-memory connection pairs, the difference per
// connection: the WebSocket's own state (WsImpl with its mutexes, done
// channel, message vector) and its read buffer. Bound: 8 KiB (below).
TEST(HttpMemorySurvey, A9_AnIdleConnectionReadsInto4KB) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    auto bare = memory_linearity::measure([](size_t n) { return n; },
                                          [](size_t n) {
                                              sgcl::vector<net::connection> out;
                                              out.reserve(2 * n);
                                              for (size_t i = 0; i < n; ++i) {
                                                  auto ends = net::connection::in_memory();
                                                  out.push_back(ends.first);
                                                  out.push_back(ends.second);
                                              }
                                              return out;
                                          },
                                          memory_linearity::Options{.n = 16, .peak_per_unit = 1e12, .allocated_per_unit = 1e12, .which = memory_linearity::memory::managed});
    auto ws = memory_linearity::measure([](size_t n) { return n; }, [](size_t n) { return survey_websockets(n, false, false); },
                                        memory_linearity::Options{.n = 16, .peak_per_unit = 1e12, .allocated_per_unit = 1e12, .which = memory_linearity::memory::managed});
    if (bare.skipped || ws.skipped) {
        GTEST_SKIP() << bare.reason << ws.reason;
    }
    const double per_connection = ws.peak_per_unit - bare.peak_per_unit;
    // 4080 for the buffer and the state (2.5 KB measured: two async mutexes and a channel state on lines of
    // their own, the handles): under 8 KiB, an eighth of the 64 KiB slot the buffer alone took before
    std::printf("memory-survey A9: case=idle_read_buffer bare_per_pair=%.1f websocket_per_connection=%.1f difference=%.1f bound=%.1f\n", bare.peak_per_unit,
                ws.peak_per_unit, per_connection, 8192.0);
    std::fflush(stdout);
    EXPECT_LE(per_connection, 8192.0);
}

// --- A10: a reverse proxy with a flush interval takes a block per read ---------------------------

// memory survey A10: measured 72 KB managed per backend read (flush_interval) on 675b0e0e2; fixed by close-net
// With flush_interval > 0 and a Content-Length, read_pieces
// (reverse_proxy.h) makes a fresh vector<byte>(buffer_size), 32 KB, for
// every read of the backend's body, however few bytes the read returns.
// A backend writes 128 KB in 128 flushed writes of 1 KB, a millisecond
// apart; the same transfer through a proxy that flushes after every read
// (flush_interval below zero: one block for the response, a flush a read,
// as the interval's path flushes here when its timer passes between the
// 1 KB reads) is the control, so the difference is the interval's own
// machinery, not the flushes (fixed by close-net: the control was a proxy
// flushing every 32 KB, so the interval's 128 flushes counted as its cost). Measured: the managed pages
// taken on every thread while the collector stands parked
// (survey_parked_bytes: 4 transfers to warm up, 2 measured), per transfer;
// the difference between the two is what the flush path adds. Today about
// one 32 KB block a read, up to 4 MB a transfer. The fix (part 1): two
// blocks that alternate between the reader and the writer. Bound: the
// flush path adds at most 2 x 32 KiB (its two blocks), 512 B a read (the
// piece, the select and timer of a wait: kept by that fix; an estimate,
// not derived from the structures) and 64 KiB of page granularity.
TEST(HttpMemorySurvey, A10_AFlushIntervalTakesABlockForEveryRead) {
    const size_t reads = 128;
    const size_t piece = 1024;
    net::http::test_server backend([](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("Content-Length", sgcl::string(std::to_string(128 * 1024)));
        const sgcl::string block = sgcl::string(std::string(1024, 'p'));
        for (int i = 0; i < 128; ++i) {
            w.write(block);
            if (!co_await w.async_flush()) {
                co_return;
            }
            co_await async::after(1ms);
        }
    });
    auto front = [&](const net::http::reverse_proxy& p) {
        net::http::server s;
        s.route("/", p);
        s.max_body_bytes = 0;
        return s;
    };
    net::http::reverse_proxy::options flushing;
    flushing.flush_interval = 1ms;
    net::http::test_server with_interval(front(net::http::reverse_proxy(backend.url(), flushing)));
    net::http::reverse_proxy::options every_read;
    every_read.flush_interval = -1ms;
    net::http::test_server without(front(net::http::reverse_proxy(backend.url(), every_read)));
    size_t bad = 0;
    auto transfer = [&](net::http::test_server& proxy) {
        auto c = proxy.client();
        auto r = c.get(proxy.url() + "/x");
        if (!r) {
            ++bad;
            return;
        }
        auto t = r->text();
        if (!t || t->size() != reads * piece) {
            ++bad;
        }
    };
    const size_t control = survey_parked_bytes(4, 2, [&] { transfer(without); }) / 2;
    const size_t flushed = survey_parked_bytes(4, 2, [&] { transfer(with_interval); }) / 2;
    const long long extra = survey_delta(control, flushed);
    std::printf("memory-survey A10: body=%zu reads=%zu managed_per_transfer_control=%zu managed_per_transfer_flush=%zu extra_per_transfer=%lld extra_per_read=%.1f\n",
                reads * piece, reads, control, flushed, extra, double(extra) / double(reads));
    std::fflush(stdout);
    EXPECT_EQ(bad, 0u);
    // the pages are each worker's (an allocator per thread): a page of granularity a worker the
    // reads ran on, not one in all (close-net: 229 KB seen under load against 196 KB allowed)
    const long long workers = (long long)async::scheduler::workers();
    EXPECT_LE(extra, (2LL * 32768) + 512LL * (long long)reads + (64LL << 10) * workers) << "managed bytes the flush interval adds to a transfer of " << reads << " reads";
}

// --- A12: DNS over HTTPS takes 64 KB for every answer ---------------------------------------------

namespace {
    std::string survey_testdata(const std::string& name) {
        std::ifstream in(source_root() / "tests/net/tls_testdata" / name);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // A DoH server (RFC 8484, POST) of the zone of tests/net/dns_server.h,
    // its answers application/dns-message, or text/plain when asked (the
    // client then drops the body through a 4 KB scratch, no answer buffer)
    struct SurveyDoh {
        dns_test::Behaviour b;
        std::atomic<bool> wrong_type{false};
        std::atomic<int> in_flight{0};
        net::http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        uint16_t port = 0;

        SurveyDoh() {
            b.zone = {dns_test::rr_mx("example.test.", 10, "mx1.example.test.")};
            SurveyDoh* d = this;
            server.route("POST /dns-query", [d](net::http::request req, net::http::response_writer w) -> async::task<> {
                d->in_flight.fetch_add(1);
                auto body = co_await req.async_bytes();
                dns_test::Query q;
                if (!body || !dns_test::read_query(reinterpret_cast<const uint8_t*>(body->data()), body->size(), q)) {
                    w.error(400);
                    d->in_flight.fetch_sub(1);
                    co_return;
                }
                sgcl::vector<byte> out(4096);
                const size_t n = dns_test::answer(d->b, q, reinterpret_cast<uint8_t*>(out.data()), out.size(), true);
                w.set_header("Content-Type", d->wrong_type.load() ? "text/plain" : "application/dns-message");
                w.write(static_cast<const sgcl::vector<byte>&>(out).as_slice().first(n));
                d->in_flight.fetch_sub(1);
            });
            net::tls::config c;
            c.identities = {net::tls::identity(sgcl::string(survey_testdata("ecdsa.pem")), sgcl::string(survey_testdata("ecdsa.key")).as_span())};
            c.alpn = {sgcl::string("h2"), sgcl::string("http/1.1")};
            auto l = net::tls::listen("127.0.0.1:0", c);
            EXPECT_TRUE(l.has_value());
            listener = *l;
            port = listener.local_endpoint().port();
            serving = async::spawn(server.async_serve(listener));
        }

        ~SurveyDoh() {
            server.close();
            (void)serving.wait();
            (void)test_wait::eventually([&] { return in_flight.load() <= 0; });   // the handlers' end (pitfall 19), 30 s a net
        }

        net::dns::options options() const {
            net::dns::options o;
            o.servers = {sgcl::string("https://127.0.0.1:" + std::to_string(port) + "/dns-query")};
            o.timeout = 30000ms;   // a net (RULES, tests under load): every lookup here is answered, the control's by a wrong type
            o.attempts = 1;
            o.roots_pem = sgcl::string(survey_testdata("ca.pem"));
            return o;
        }
    };
}

// memory survey A12: measured 61-106 KB managed per lookup above the control on 675b0e0e2; fixed by close-net
// doh_send (net/http/detail/doh.h) makes vector<byte>(DohMaxAnswer + 1),
// 65,536 B, for every answer, whose message here is about a hundred
// bytes. The same lookups with the server's answers labelled text/plain
// take the misbehaving path, which drops the body through a 4 KB scratch
// and makes no answer buffer, with the same exchange otherwise; the
// difference is the answer buffer less what the control's path takes
// beside it (below). Measured: the managed
// pages taken on every thread (the client's and the server's tasks) while
// the collector stands parked (256 lookups to warm up, 256 measured), per
// lookup. Today about 64 KB. The fix (part 1): the buffer sized from the
// response's Content-Length (at most 65,535), else 2 KB doubling. Bound:
// the difference at most 4 KiB a lookup (the answer's own buffer of a
// few hundred bytes, the records read from it, less the control's own).
// The figure counts whole 64 KB pages, each allocating thread's and type's
// own, so where the tasks of a lookup ran moves it by pages, not bytes,
// and the steps are pages a window whatever its length: at 16 lookups a
// side (package 1412, the assertions build beside a load, 24 runs) the
// difference spread over 270 KB a lookup and passed the bound in two runs
// (36 864 and 45 056 B); at 64 over 73 KB, at 256 over 18 KB. The control
// takes about 90 KB a lookup more than an answered lookup (189-193 KB
// against 97-102 KB at 256), so the fixed code reads -100 to -82 KB, and
// the 65,536-byte buffer of before, two 64 KB pages, adds about 128 KB:
// restored (package 1412, round 3), it read +34 560 to +40 448 B in 10
// runs of 10 at 256 lookups, while at 64 it passed one run of 9
// (-2 048 B). At 256 the bound lies 86 KB above the fixed code's figure
// and 30 KB below the defect's.
TEST(HttpMemorySurvey, A12_DohTakes64KBForEveryAnswer) {
    SurveyDoh server;
    const auto o = server.options();
    {
        auto mx = net::dns::lookup_mx("example.test", o);
        ASSERT_TRUE(mx.has_value()) << mx.error().message().c_str();
        ASSERT_EQ(mx->size(), 1u);
    }
    const size_t n = 256;
    size_t answered = 0;
    const size_t normal = survey_parked_bytes(n, n, [&] {
        answered += net::dns::lookup_mx("example.test", o).has_value();
    });
    server.wrong_type.store(true);
    size_t refused = 0;
    const size_t control = survey_parked_bytes(n, n, [&] {
        refused += !net::dns::lookup_mx("example.test", o).has_value();
    });
    server.wrong_type.store(false);
    const long long extra = survey_delta(control, normal) / (long long)n;
    std::printf("memory-survey A12: lookups=%zu managed_per_lookup=%zu managed_per_lookup_control=%zu answer_buffer_per_lookup=%lld\n", n, normal / n,
                control / n, extra);
    std::fflush(stdout);
    EXPECT_EQ(answered, 2 * n);
    EXPECT_EQ(refused, 2 * n);
    EXPECT_LE(extra, 4LL << 10) << "managed bytes a DoH answer takes beyond the misbehaving path's";
}

// --- A16: response compression passes through a kept std::string --------------------------------

namespace {
    using SurveyGzipFilter = hd::EncodingFilter<compress::gzip::writer, compress::gzip::options>;

    // A response body of n units of 64 KB of text, as a handler's BodyBuffer
    hd::BodyBuffer survey_body(size_t n) {
        hd::BodyBuffer b;
        const std::string t = survey_letters(n * 65536);
        b.append(t.data(), t.size());
        return b;
    }

    // The body coded whole and finished in one go (the filter's last
    // transform, as a response ending): the coded size
    size_t survey_gzip(hd::BodyBuffer& b) {
        tracked_ptr<SurveyGzipFilter> filter = make_tracked<SurveyGzipFilter>(compress::gzip::options{compress::level()});
        filter->transform(b, true);
        return b.size();
    }
}

// memory survey A16: measured 105 KB peak, 130 KB allocated per 64 KB of text on 675b0e0e2; fixed by close-net
// EncodingFilter (compression.h) has its encoder write into
// EncodedBytes::bytes, an std::string grown by appending, then copies
// those bytes into the BodyBuffer's blocks; the string keeps its room in
// the managed filter until a collection. A body of n x 64 KB of text,
// gzip-coded and finished in one transform, on this thread: unmanaged and
// managed (Debug) summed, per 64 KB unit. C, the coded bytes a unit makes,
// is measured first (outside the meter, the same coding: deterministic).
// Today: the string's growth (up to 2 C of room, about 2 C allocated in
// all) plus the copy (C): about 3 C allocated and 2-3 C at the peak. The
// fix (part 1): the encoder writing straight into the BodyBuffer
// (BodyBuffer::append): per unit the coded bytes once, in 8 KB blocks of
// 8176 B of room (0.2 % over); the encoder's own state is a constant.
// Bound: 1.1 C + 256 B a unit, peak and allocated.
TEST(HttpMemorySurvey, A16_CompressionPassesThroughAKeptString) {
    const size_t n = 4;
    size_t coded_n = 0, coded_kn = 0;
    {
        auto b1 = survey_body(n);
        coded_n = survey_gzip(b1);
        auto b4 = survey_body(4 * n);
        coded_kn = survey_gzip(b4);
    }
    ASSERT_GT(coded_kn, coded_n);
    const double c = double(coded_kn - coded_n) / double(3 * n);
    auto r = memory_linearity::measure([](size_t k) { return survey_body(k); }, [](hd::BodyBuffer& b) { return survey_gzip(b); },
                                       memory_linearity::Options{.n = n, .peak_per_unit = 1.1 * c + 256, .allocated_per_unit = 1.1 * c + 256});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("memory-survey A16: coded_per_unit=%.1f coded_n=%zu coded_4n=%zu\n", c, coded_n, coded_kn);
    survey_print_linearity("A16", "gzip_finished_once", "64KB_of_text", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// DESIGN 756: what a pipelined request costs the HTTP/1.1 server in
// managed memory, whatever its size: the frame of serve_one (2048 B in
// Debug), the head's read (its frame, 1.3 KB, and the head as a string),
// RequestImpl (544 B) and its fields' state, WriterImpl (416 B), the
// handler's frame (run_request's and the task's) and the response head;
// about 4.6 KB and 7 allocations on the serving worker for a GET whose
// handler writes nothing (the probes of 2026-10-26 on 9f6e3518c), 5.4 KB
// with the fuzz harness's handler (it reads the body and formats a line),
// and with the client's own reads about 5.8 KB a request in all; Go's
// net/http, the same exchange over a unix socket: 2142 B and 12 allocations
// a request, client included. The smallest request the server serves and
// keeps the connection for is 25 bytes ("GET / HTTP/1.1", an empty Host),
// so a stream of them allocates about 233 B a byte of input: the row of the
// http_server harness in tests/fuzz/memory_bounds.txt (320 x the input)
// rests on this figure, which this test keeps: every thread's managed
// bytes (the engine's Debug counter, the fuzzing's meter) for 200 and 400
// pipelined requests of 25 bytes with the harness's handler, the
// difference a request at most 8000 B (320 x 25). The frames are the
// compiler's: Release counts nothing (skipped there).
TEST(HttpMemorySurvey, A17_APipelinedRequestCostsItsFramesAndObjects) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    net::http::server s;
    s.route("/", [](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto body = co_await r.async_bytes();
        w.write(body ? txt::format("{} {}", r.method(), body->size()) : sgcl::string("E"));
    });
    s.on_error = [](const sgcl::string&) {};
    SurveyServing serving(s);
    auto exchange = [&](size_t n) {   // the requests written by a thread while this one reads the answers (the harness's way): every thread's managed bytes
        std::string request;
        for (size_t i = 0; i < n; ++i) {
            request += "GET / HTTP/1.1\r\nHost:\r\n\r\n";
        }
        auto c = *net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(serving.port)));
        const size_t before = sgcl::detail::debug_process_allocated_bytes.load();
        std::thread writer([&] {
            (void)c.write(sgcl::string(request));
            (void)c.close_write();
        });
        auto all = c.read_all_text();
        writer.join();
        (void)c.close();
        const size_t after = sgcl::detail::debug_process_allocated_bytes.load();
        EXPECT_TRUE(all.has_value());
        size_t answers = 0;
        for (size_t at = 0; all && (at = all->as_string_view().find("GET 0", at)) != std::string_view::npos; ++at) {
            ++answers;
        }
        EXPECT_EQ(answers, n);
        return after - before;
    };
    (void)exchange(20);   // the warm-up: what a process makes once
    const size_t at_200 = exchange(200);
    const size_t at_400 = exchange(400);
    const size_t a_request = at_400 > at_200 ? (at_400 - at_200) / 200 : 0;
    std::printf("memory-survey A17: pipelined GETs of 25 bytes, managed bytes every thread: 200 requests %zu, 400 requests %zu, a request %zu (Go's net/http 2142)\n",
                at_200, at_400, a_request);
    std::fflush(stdout);
    EXPECT_LE(a_request, 8000u) << "a pipelined request of 25 bytes, managed bytes allocated for it (the row of http_server in tests/fuzz/memory_bounds.txt: 320 x 25)";
}

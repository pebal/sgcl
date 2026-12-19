//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: Server-Sent Events (WHATWG HTML §9.2). The stream's interpretation
// on the standard's own examples and every rule of §9.2.6 (the three line
// ends, the BOM, comments, a field without a colon, the one space, retry
// of digits alone, an id with NUL, the last event id kept, empty data not
// dispatched, an event cut by the end dropped, the limits), the same
// bytes in pieces of every size; an event's text; event_stream over
// HTTP/1.1 and HTTP/2, each event flushed as it is sent; event_reader and
// event_source (reconnection with Last-Event-ID and the stream's retry,
// 204 and another type failing it, the stop, close); interop with Go's
// net/http both ways (go_sse/main.go) and with curl -N. The source's
// response, and a response itself, closed where the workers or the timers'
// thread cannot start (DESIGN 1495).
#include <tests/types.h>
#include <tests/net/helper_process.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/http/http.h>
#include <src/net/http/events_state.h>
#include <src/async/timer_state.h>   // the timers' thread stopped alone
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/thread.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/async/executor.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using namespace sgcl::net::http::detail;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // Every event of the bytes, fed `piece` bytes at a time (0: whole):
    // "type|id|data", data's LF as \n; "<too large>" when the limit was
    // passed; the markers (a dispatch without data that read a retry, or
    // the end after a retry in the block it cut) as "<mark>|id|" when asked
    std::vector<std::string> parse(const std::string& bytes, size_t piece = 0, size_t limit = 1 << 20, bool markers = false) {
        EventParser p(limit);
        sgcl::vector<ParsedEvent> out;
        size_t step = piece ? piece : std::max<size_t>(bytes.size(), 1);
        for (size_t i = 0; i < bytes.size(); i += step) {
            if (!p.feed(bytes.data() + i, std::min(step, bytes.size() - i), out)) {
                std::vector<std::string> r;
                for (auto& e : out) {
                    if (!e.marker() || markers) {
                        r.push_back((e.marker() ? "<mark>" : e.type) + "|" + std::string(e.id.as_string_view()) + "|" + e.data);
                    }
                }
                r.push_back("<too large>");
                return r;
            }
        }
        p.finish(out);
        std::vector<std::string> r;
        for (auto& e : out) {
            if (e.marker() && !markers) {
                continue;
            }
            std::string d;
            for (char c : e.data) {
                d += c == '\n' ? std::string("\\n") : std::string(1, c);
            }
            r.push_back((e.marker() ? "<mark>" : e.type) + "|" + std::string(e.id.as_string_view()) + "|" + d + (e.retry ? " retry=" + std::to_string(*e.retry) : ""));
        }
        return r;
    }

    using V = std::vector<std::string>;

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    const std::string& go_sse() {
        static std::string path = [] {
            if (!have("go")) {
                return std::string();
            }
            return test_helpers::go_helper("tests/net/http/go_sse/main.go", "sgcl_go_sse");
        }();
        return path;
    }

    // A reader over bytes that gives at most `piece` of them a read (0: all
    // it is asked for), and a connection reset at the end when asked
    struct Pieces : io::mixin::reader<Pieces> {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t at = 0;
        size_t piece = 0;
        bool fail_at_end = false;

        expected<size_t, io::error> read(span<byte> out) {
            if (at == data.size() && fail_at_end) {
                return unexpected(io::error(std::make_error_code(std::errc::connection_reset), "read"));
            }
            size_t n = std::min(out.size(), data.size() - at);
            if (piece) {
                n = std::min(n, piece);
            }
            std::copy(data.data() + at, data.data() + at + n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };

    // What a reader over the bytes shows after each next(): "data|the
    // reader's last_event_id|its retry in ms, - for none", "<end>|..." at
    // the stream's end, "<error>|..." when it failed
    std::vector<std::string> as_read(const std::string& bytes, size_t piece = 0, bool fail_at_end = false) {
        tracked_ptr src = make_tracked<Pieces>();
        src->data = bytes;
        src->piece = piece;
        src->fail_at_end = fail_at_end;
        net::http::event_reader r{io::reader(src)};
        std::vector<std::string> got;
        auto shown = [&](const std::string& what) {
            auto rt = r.retry();
            got.push_back(what + "|" + text(r.last_event_id()) + "|" +
                          (rt ? std::to_string(rt->milliseconds()) : std::string("-")));
        };
        for (size_t guard = 0; guard < 1000; ++guard) {
            auto e = r.next();
            if (!e) {
                shown("<error>");
                break;
            }
            if (!*e) {
                shown("<end>");
                break;
            }
            shown(text((*e)->data));
        }
        return got;
    }

    net::http::client direct() {
        net::http::client c;
        c.proxy = net::http::proxy();
        return c;
    }

    // What a server of the tests saw of its requests
    struct Seen {
        std::mutex lock;
        std::vector<std::string> last_ids;
        std::atomic<int> requests{0};
        std::atomic<bool> open{false};       // /slow's second event let out by the test
        std::atomic<bool> gave_up{false};    // /slow's wait for it ended by its net, not by the test
        std::atomic<int> held_entered{0};    // /held's requests come
        std::atomic<bool> head_open{false};  // /held's head let out by the test
        std::atomic<bool> end_open{false};   // /two_held's second event, the body's end, let out by the test
        std::atomic<bool> end_gave_up{false};  // /two_held's wait for it ended by its net, not by the test
        std::atomic<int> late_entered{0};    // /late's requests come
        std::atomic<int> two_port{0};        // the client's port of the last request of /two or /two_held
        std::atomic<int> late_port{0};       // the client's port of the last request of /late
        std::atomic<int> forever_ended{0};   // /forever's streams ended by the client's going (a reset over HTTP/2)
    };

    struct Server {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Seen> seen = make_tracked<Seen>();

        explicit Server(bool h2c = false) {
            srv.h2c = h2c;
            tracked_ptr<Seen> s = seen;
            // three events, then the end; resumed after Last-Event-ID
            srv.route("GET /events", [s](net::http::request req, net::http::response_writer w) -> async::task<> {
                ++s->requests;
                {
                    std::lock_guard g(s->lock);
                    s->last_ids.push_back(text(req.header("Last-Event-ID")));
                }
                net::http::event_stream events(w);
                int from = req.header("Last-Event-ID").empty() ? 0 : std::stoi(text(req.header("Last-Event-ID"))) + 1;
                for (int i = from; i < from + 3; ++i) {
                    net::http::event e;
                    e.type = "tick";
                    e.id = to_string(i);
                    e.data = "event " + to_string(i) + "\nsecond line";
                    if (i == 0) {
                        e.retry = 50 * millisecond;
                    }
                    if (!co_await events.async_send(e)) {
                        co_return;
                    }
                }
            });
            // one event, then a wait until the test lets the second out (30 s
            // a net): what was sent arrives before the rest is written
            srv.route("GET /slow", [s](net::http::request, net::http::response_writer w) -> async::task<> {
                net::http::event_stream events(w);
                co_await events.async_comment("open");
                co_await events.async_send("first");
                const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                while (!s->open.load() && std::chrono::steady_clock::now() < end) {
                    co_await async::sleep(5 * millisecond);
                }
                if (!s->open.load()) {
                    s->gave_up = true;
                }
                co_await events.async_send("second");
            });
            srv.route("GET /nothing", [](net::http::request, net::http::response_writer w) { w.set_status(204); });
            srv.route("GET /plain", [](net::http::request, net::http::response_writer w) { w.write("data: not an event stream\n\n"); });
            srv.route("GET /forever", [s](net::http::request req, net::http::response_writer w) -> async::task<> {
                net::http::event_stream events(w);
                for (int i = 0;; ++i) {
                    if (!co_await events.async_send(to_string(i))) {
                        ++s->forever_ended;
                        co_return;
                    }
                    co_await async::sleep(10 * millisecond);
                }
            });
            // the head held until the test lets it out (30 s a net), then
            // comments alone, never an event, until the client has gone
            srv.route("GET /held", [s](net::http::request, net::http::response_writer w) -> async::task<> {
                ++s->held_entered;
                const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                while (!s->head_open.load() && std::chrono::steady_clock::now() < end) {
                    co_await async::sleep(5 * millisecond);
                }
                net::http::event_stream events(w);
                for (;;) {
                    if (!co_await events.async_comment("held")) {
                        co_return;
                    }
                    co_await async::sleep(5 * millisecond);
                }
            });
            // events as fast as the client takes them, until it has gone
            srv.route("GET /rapid", [](net::http::request, net::http::response_writer w) -> async::task<> {
                net::http::event_stream events(w);
                for (int i = 0;; ++i) {
                    if (!co_await events.async_send(to_string(i))) {
                        co_return;
                    }
                }
            });
            // two events, the body sent whole with its length declared:
            // "data: a\n\ndata: b\n\n", 18 bytes
            srv.route("GET /two", [s](net::http::request req, net::http::response_writer w) {
                s->two_port = req.remote_endpoint().port();
                w.set_header("Content-Type", "text/event-stream");
                w.write("data: a\n\ndata: b\n\n");
            });
            // the same 18 bytes, the length declared before the first
            // event's flush; the second event, the body's end, let out by
            // the test (30 s a net)
            srv.route("GET /two_held", [s](net::http::request req, net::http::response_writer w) -> async::task<> {
                s->two_port = req.remote_endpoint().port();
                w.set_header("Content-Type", "text/event-stream");
                w.set_header("Content-Length", "18");
                w.write("data: a\n\n");
                if (!co_await w.async_flush()) {
                    co_return;
                }
                const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                while (!s->end_open.load() && std::chrono::steady_clock::now() < end) {
                    co_await async::sleep(5 * millisecond);
                }
                if (!s->end_open.load()) {
                    s->end_gave_up = true;
                }
                w.write("data: b\n\n");
            });
            // an answer 300 ms after its request came
            srv.route("GET /late", [s](net::http::request req, net::http::response_writer w) -> async::task<> {
                s->late_port = req.remote_endpoint().port();
                ++s->late_entered;
                co_await async::sleep(300 * millisecond);
                w.write("late");
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Server() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& path) const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + path);
        }
    };
}

TEST(HttpEventsParse_Tests, TheStandardsExamples) {
    // §9.2.6's examples
    EXPECT_EQ(parse("data: YHOO\ndata: +2\ndata: 10\n\n"), V{"message||YHOO\\n+2\\n10"});
    EXPECT_EQ(parse(": test stream\n\ndata: first event\nid: 1\n\ndata:second event\nid\n\ndata:  third event\n"),
              (V{"message|1|first event", "message||second event"}));   // the third has no empty line
    EXPECT_EQ(parse("data\n\ndata\ndata\n\ndata:"), (V{"message||", "message||\\n"}));
    EXPECT_EQ(parse("data:test\n\ndata: test\n\n"), (V{"message||test", "message||test"}));
    EXPECT_EQ(parse("event: add\ndata: 73857293\n\nevent: remove\ndata: 2153\n\nevent: add\ndata: 113411\n\n"),
              (V{"add||73857293", "remove||2153", "add||113411"}));
}

TEST(HttpEventsParse_Tests, EveryRuleOfTheInterpretation) {
    // the three line ends, mixed
    EXPECT_EQ(parse("data: a\r\ndata: b\rdata: c\n\r\n"), V{"message||a\\nb\\nc"});
    EXPECT_EQ(parse("data: cr\r\r"), V{"message||cr"});
    // the BOM, once, and only at the start
    EXPECT_EQ(parse("\xEF\xBB\xBF" "data: bom\n\n"), V{"message||bom"});
    EXPECT_EQ(parse("\xEF\xBB\xBF\xEF\xBB\xBF" "data: two\n\n"), V{});   // the second BOM starts a field's name
    EXPECT_EQ(parse("data: \xEF\xBB\xBF\n\n"), V{"message||\xEF\xBB\xBF"});
    // one space dropped, no more
    EXPECT_EQ(parse("data:  two spaces\n\n"), V{"message|| two spaces"});
    EXPECT_EQ(parse("data:\tx\n\n"), V{"message||\tx"});
    // a field without a colon: its value empty
    EXPECT_EQ(parse("data\ndata: x\n\n"), V{"message||\\nx"});
    // fields not known, comments: dropped
    EXPECT_EQ(parse("foo: bar\n:comment\nData: no\ndata: yes\n\n"), V{"message||yes"});
    // event: the type of the next dispatch only
    EXPECT_EQ(parse("event: one\ndata: 1\n\ndata: 2\n\n"), (V{"one||1", "message||2"}));
    EXPECT_EQ(parse("event: lost\n\ndata: x\n\n"), V{"message||x"});   // empty data: nothing dispatched, the type reset
    // id: kept across events, set to empty by "id", ignored with NUL
    EXPECT_EQ(parse("id: 7\ndata: a\n\ndata: b\n\nid\ndata: c\n\n"), (V{"message|7|a", "message|7|b", "message||c"}));
    EXPECT_EQ(parse(std::string("id: 1\ndata: a\n\nid: 2\0x\ndata: b\n\n", 32)), (V{"message|1|a", "message|1|b"}));
    EXPECT_EQ(parse("id: 3\n\ndata: x\n\n"), V{"message|3|x"});   // an id without data still sets it
    // a dispatch without data gives a marker where it read a retry, one for
    // a run of them, with the last event ID string there; an id alone none
    // (the next event's id holds it, and the parser's last_id at the end);
    // the end's marker for a retry of the block it cut, with the string as
    // it was (the cut block's id never dispatched)
    EXPECT_EQ(parse("id: 3\n\ndata: x\n\n", 0, 1 << 20, true), V{"message|3|x"});
    EXPECT_EQ(parse("id: 1\n\nid: 2\n\nretry: 5\n\nid: 2\n\n\nevent: e\n\nretry: 6\n\ndata: x\n\n", 0, 1 << 20, true),
              (V{"<mark>|2| retry=6", "message|2|x"}));
    EXPECT_EQ(parse("data: x\n\n\n\nevent: e\n\nid\n\n", 0, 1 << 20, true), (V{"message||x"}));
    EXPECT_EQ(parse("id: 1\ndata: x\n\nid: 2\nretry: 9\ndata: cut", 0, 1 << 20, true), (V{"message|1|x", "<mark>|1| retry=9"}));
    EXPECT_EQ(parse("id: 1\ndata: x\n\nid: 2\ndata: cut", 0, 1 << 20, true), (V{"message|1|x"}));
    // retry: ASCII digits alone
    EXPECT_EQ(parse("retry: 1500\ndata: x\n\n"), V{"message||x retry=1500"});
    for (const char* bad : {"retry: 15a\n", "retry: -1\n", "retry:\n", "retry: 1.5\n", "retry:  10\n"}) {
        EXPECT_EQ(parse(std::string(bad) + "data: x\n\n"), V{"message||x"}) << bad;
    }
    EXPECT_EQ(parse("retry: 99999999999999999999999\ndata: x\n\n"), V{"message||x retry=9223372036854"});
    // an event cut by the end: dropped
    EXPECT_EQ(parse("data: whole\n\ndata: cut"), V{"message||whole"});
    EXPECT_EQ(parse("data: cut\n"), V{});
    EXPECT_EQ(parse(""), V{});
    // the limits: a line, an event
    EXPECT_EQ(parse("data: " + std::string(100, 'x') + "\n\n", 0, 50), V{"<too large>"});
    EXPECT_EQ(parse("data: 0123456789\ndata: 0123456789\ndata: 0123456789\n\n", 0, 30), V{"<too large>"});
    EXPECT_EQ(parse("data: 0123456789\n\ndata: 0123456789\n\n", 0, 30), (V{"message||0123456789", "message||0123456789"}));
}

// The markers grow with the input no faster than the events: a dispatch
// without data gives one only where it read a retry, and a run of them is
// one. A block "retry: k\n\ndata: x\n\n" is then a marker and an event, a
// ParsedEvent of 72 B each (two std::strings whose own room holds
// "message" and "x", a word, an optional) in the vector the parser fills,
// which grows by doubling: the rooms it went through add up to under 4 x
// 72 B an element (the last up to twice the count, the earlier ones as
// much again), 576 B a block at most, 524 measured in Debug, peak and
// allocated (the managed peak the meter reports is the total; with a
// deque, exact blocks, 146 before DESIGN 756); 600 the bound. A run of
// retry-only blocks with no event between is one marker however long it is
// (without the merge, one each: the count below), and id-only blocks none
TEST(HttpEventsParse_Tests, MarkersGrowNoFasterThanTheEvents) {
    auto items = [](const std::string& s) {
        EventParser p(size_t(1) << 20);
        sgcl::vector<ParsedEvent> out;
        const bool ok = p.feed(s.data(), s.size(), out);
        return ok ? out.size() : size_t(0);
    };
    auto blocks = [](size_t n, bool with_data, const char* field = "retry") {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += field + (": " + std::to_string(i)) + (with_data ? "\n\ndata: x\n\n" : "\n\n");
        }
        return s;
    };
    EXPECT_EQ(items(blocks(100, true)), 200u);
    EXPECT_EQ(items(blocks(100, false)), 1u);
    EXPECT_EQ(items(blocks(100, false, "id")), 0u);
    const auto r = memory_linearity::measure([&](size_t n) { return blocks(n, true); },
                                             [](const std::string& s) {
                                                 EventParser p(size_t(1) << 20);
                                                 sgcl::vector<ParsedEvent> out;
                                                 (void)p.feed(s.data(), s.size(), out);
                                                 memory_linearity::keep(&out);
                                                 return out.size();
                                             },
                                             memory_linearity::Options{.peak_per_unit = 600, .allocated_per_unit = 600});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("markers and events, a block: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// A reader given one event a read costs the queue nothing an event
// (DESIGN 756). The parser appends a block's events to the state's vector,
// the reader gives them from `next` on and clears the vector once all are
// given, its room kept for the next block's (at most a block's events, 2731
// of 6 bytes, in a buffer of at most 3640 slots of 72 bytes, 262 080 B:
// ABlockOfTheSmallestEventsBoundsTheQueue): a stream of one event a read
// allocates for the queue once. Before, the queue was a deque, which drops
// its blocks when it empties and takes a new one for the next event: 2340
// B an event of 8 bytes ("data:x\n\n") in Debug on 9f6e3518c (the
// http_events harness's input of 4091 bytes, one event a block, at 1.27
// MB of managed memory). Now an event costs what is given of it: the
// event's strings (type "message", data "x": a `string` each, one slot
// of the smallest class each), 28 B and 2 allocations an event measured
// in Debug, peak and allocated. Bound: 400 B an event (the
// reader's block of 16 KB and the vector's room are in the constant part;
// the difference of n and 4n events cancels them). The reads are the
// source's `read` on this thread (no frame), so the meter sees everything.
TEST(HttpEvents_Tests, OneEventAReadCostsTheQueueNothing) {
    struct OneEventARead : io::mixin::reader<OneEventARead> {
    public:
        using families = sgcl::families<io::family::reader>;

        size_t left = 0;

        expected<size_t, io::error> read(span<byte> out) noexcept {
            if (!left || out.size() < 8) {
                return size_t(0);
            }
            std::copy_n("data:x\n\n", 8, reinterpret_cast<char*>(out.data()));
            --left;
            return size_t(8);
        }
    };
    auto gen = [](size_t n) {
        return n;
    };
    auto f = [](size_t n) {
        tracked_ptr src = make_tracked<OneEventARead>();
        src->left = n;
        net::http::event_reader r(io::reader(src), size_t(1) << 20);
        size_t given = 0;
        for (;;) {
            auto e = r.next();
            if (!e || !*e) {
                break;
            }
            ++given;
        }
        return given;
    };
    ASSERT_EQ(f(3), 3u);
    const auto r = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 400, .allocated_per_unit = 400});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("one event a read: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// The queue's room is bounded by the block (DESIGN 756): the smallest event
// is `data` and an empty line, 6 bytes (WHATWG §9.2.6 dispatches it, its
// data empty), so a block of 16 KiB completes at most 2731 events, one of
// them begun in the block before. The reader's queue is a vector the parser
// appends a block's events to one at a time, reserving nothing, emptied
// before the next block; its buffer is the vector's doubling: the last
// growth, at a push onto a full buffer of c <= size - 1 events, asks for
// 2c <= 2 (size - 1), which the engine gives as whole pages past a page
// (less than a page of slack) and exactly under the address sanitizer
// (maker.h: SGCL_ASAN), so the bound holds in every build and the exact
// capacity is the engine's, not the parser's (DESIGN 938). Printed by this
// code: 2730 events of a block alone and 2731 with one begun before, in a
// buffer of 3640 slots of 72 bytes (262 080 B, four pages) in Release and
// the build with assertions, 4096 (294 912 B, the doubling of 2048) under
// the address sanitizer; the bound is 458 512 B (2730 events) and 458 656 B
// (2731).
TEST(HttpEventsParse_Tests, ABlockOfTheSmallestEventsBoundsTheQueue) {
    auto block_of_smallest = [](bool begun_before) {
        std::string b = begun_before ? "\n" : "";
        while (b.size() + 6 <= 16384) {
            b += "data\n\n";
        }
        b += std::string("data").substr(0, 16384 - b.size());
        return b;
    };
    for (bool begun_before : {false, true}) {
        EventParser p(size_t(1) << 20);
        sgcl::vector<ParsedEvent> out;
        if (begun_before) {
            ASSERT_TRUE(p.feed("data\n", 5, out));
            ASSERT_EQ(out.size(), 0u);
        }
        const std::string b = block_of_smallest(begun_before);
        ASSERT_EQ(b.size(), 16384u);
        ASSERT_TRUE(p.feed(b.data(), b.size(), out));
        std::printf("a block of `data` and an empty line%s: %zu events, capacity %zu of %zu B, %zu B\n", begun_before ? ", one begun before" : "", out.size(),
                    out.capacity(), sizeof(ParsedEvent), out.capacity() * sizeof(ParsedEvent));
        EXPECT_EQ(out.size(), begun_before ? 2731u : 2730u);
        const size_t bound = 2 * (out.size() - 1) * sizeof(ParsedEvent) + config::page_size;
        std::printf("  the doubling's bound: %zu B\n", bound);
        EXPECT_LE(out.capacity() * sizeof(ParsedEvent), bound);
    }
}

TEST(HttpEventsParse_Tests, TheSameBytesInPiecesOfEverySize) {
    const std::string bytes = "\xEF\xBB\xBF: c\r\nevent: a\r\nid: 9\r\nretry: 20\r\ndata: one\r\ndata\r\n\r\ndata: two\rdata: x\r\rdata: three\n\n"
                              "event: e\ndata:" + std::string(3000, 'z') + "\n\n";
    auto whole = parse(bytes);
    ASSERT_EQ(whole.size(), 4u);
    for (size_t piece : {1, 2, 3, 4, 5, 7, 13, 64, 1000}) {
        EXPECT_EQ(parse(bytes, piece), whole) << piece;
    }
    // a BOM cut over three pieces, and one that is not a BOM
    EXPECT_EQ(parse("\xEF\xBB\xBF" "data: x\n\n", 1), V{"message||x"});
    EXPECT_EQ(parse("\xEF\xBB" "data: x\n\n", 1), V{});
}

TEST(HttpEventsWrite_Tests, AnEventsText) {
    net::http::event e;
    e.data = "one";
    EXPECT_EQ(*event_text(e), "data: one\n\n");
    e.type = "update";
    e.id = "42";
    e.retry = 2500 * millisecond;
    e.data = "a\r\nb\rc\nd";
    EXPECT_EQ(*event_text(e), "event: update\nid: 42\nretry: 2500\ndata: a\ndata: b\ndata: c\ndata: d\n\n");
    EXPECT_EQ(parse(*event_text(e)), V{"update|42|a\\nb\\nc\\nd retry=2500"});
    net::http::event empty;
    EXPECT_EQ(*event_text(empty), "data: \n\n");   // an empty message is dispatched
    EXPECT_EQ(parse(*event_text(empty)), V{"message||"});
    net::http::event trailing;
    trailing.data = "ends\n";
    EXPECT_EQ(parse(*event_text(trailing)), V{"message||ends\\n"});
    net::http::event bad;
    bad.type = "a\nb";
    EXPECT_FALSE(event_text(bad));
    bad.type = "";
    bad.id = "1\r";
    EXPECT_FALSE(event_text(bad));
    bad.id = sgcl::string(std::string("1\0", 2));
    EXPECT_FALSE(event_text(bad));
    EXPECT_EQ(comment_text("keep-alive"), ": keep-alive\n\n");
    EXPECT_EQ(comment_text(""), ":\n\n");
    EXPECT_EQ(comment_text("two\nlines"), ": two\n: lines\n\n");
    EXPECT_EQ(parse(comment_text("x") + "data: y\n\n"), V{"message||y"});
}

// The line ends found sixteen bytes a step, by the parser and the
// writer: each of the three on every place of a long line, the type and
// the id refused for a CR or LF on any place
TEST(HttpEventsParse_Tests, LineEndsOnEveryPlace) {
    for (size_t place = 0; place < 70; ++place) {
        const std::string run(place, 'x');
        for (const char* end : {"\n", "\r", "\r\n"}) {
            EXPECT_EQ(parse("data: " + run + end + "data: y\n\n"), V{"message||" + run + "\\ny"}) << place;
            EXPECT_EQ(parse("data: " + run + end + "data: y\n\n", 7), V{"message||" + run + "\\ny"}) << place;
            net::http::event e;
            e.data = sgcl::string(run + end + "z");
            EXPECT_EQ(*event_text(e), "data: " + run + "\ndata: z\n\n") << place;
            e.data = "";
            e.type = sgcl::string(run + end + "t");
            EXPECT_FALSE(event_text(e)) << place;
            e.type = "";
            e.id = sgcl::string(run + end);
            EXPECT_FALSE(event_text(e)) << place;
            EXPECT_EQ(comment_text(run + end + "c"), ": " + run + "\n: c\n\n") << place;
        }
    }
}

TEST(HttpEvents_Tests, AStreamOverHttp1AndHttp2) {
    for (bool h2 : {false, true}) {
        Server server(h2);
        net::http::client c = direct();
        c.h2c = h2;
        auto res = c.get(server.url("/events"));
        ASSERT_TRUE(res) << text(res.error().message());
        EXPECT_EQ(text(res->proto()), h2 ? "HTTP/2.0" : "HTTP/1.1");
        EXPECT_EQ(res->header("Content-Type"), "text/event-stream");
        EXPECT_EQ(res->header("Cache-Control"), "no-cache");
        if (!h2) {
            EXPECT_EQ(res->header("Transfer-Encoding"), "chunked");
        }
        net::http::event_reader r(*res);
        std::vector<std::string> got;
        while (auto e = r.next()) {
            if (!*e) {
                break;
            }
            got.push_back(text((*e)->type) + "|" + text((*e)->id) + "|" + text((*e)->data));
        }
        EXPECT_EQ(got, (V{"tick|0|event 0\nsecond line", "tick|1|event 1\nsecond line", "tick|2|event 2\nsecond line"}));
        EXPECT_EQ(text(r.last_event_id()), "2");
        ASSERT_TRUE(r.retry());
        EXPECT_EQ(*r.retry(), 50 * millisecond);
        auto end = r.next();
        ASSERT_TRUE(end);
        EXPECT_FALSE(*end);   // and again at the end
    }
}

TEST(HttpEvents_Tests, EachEventFlushedAsItIsSent) {
    Server server;
    auto res = direct().get(server.url("/slow"));
    ASSERT_TRUE(res);
    net::http::event_reader r(*res);
    auto first = r.next();
    // read while the server still waits for the test, seen directly, not
    // against the clock (RULES, tests under load; the bound was 250 ms
    // against a pause of 300): an event held back arrives only once the
    // server's wait ends by its net
    EXPECT_FALSE(server.seen->gave_up.load());
    server.seen->open = true;
    ASSERT_TRUE(first && *first);
    EXPECT_EQ(text((*first)->data), "first");
    auto second = r.next();
    ASSERT_TRUE(second && *second);
    EXPECT_EQ(text((*second)->data), "second");
    // the task form
    auto reading = [](net::http::client c, sgcl::string url) -> async::task<std::string> {
        auto res = co_await c.async_get(url);
        net::http::event_reader r(*res);
        std::string all;
        while (auto e = co_await r.async_next()) {
            if (!*e) {
                break;
            }
            all += text((*e)->data) + ";";
        }
        co_return all;
    };
    EXPECT_EQ(async::spawn(reading(direct(), server.url("/slow"))).wait(), "first;second;");
    net::http::event_reader none;
    EXPECT_FALSE(none);
}

TEST(HttpEvents_Tests, AReaderOverAnyStreamAndItsLimit) {
    tracked_ptr b = make_tracked<io::buffer>(sgcl::string("data: in memory\n\nevent: x\ndata: " + std::string(5000, 'q') + "\n\n"));
    net::http::event_reader r(io::reader(b), 1000);
    auto e = r.next();
    ASSERT_TRUE(e && *e);
    EXPECT_EQ(text((*e)->type), "message");
    auto big = r.next();
    ASSERT_FALSE(big);
    EXPECT_EQ(big.error().code(), net::errc::body_too_large);
    EXPECT_FALSE(r.next());   // kept
}

// The last event id a reader shows is the stream's last event ID string as
// of the events it gave (WHATWG HTML §9.2.6, from memory: an id field sets
// the last event ID buffer, a dispatch, an empty line, copies the buffer to
// the string, also when the data is empty and no event is given; the end
// of the stream dispatches nothing). The reader parses a whole block
// ahead, so the buffer may already hold the id of an event not given yet,
// or of one the end cut: that id is never shown. The expected values are
// the spec's, worked by hand for each stream
TEST(HttpEvents_Tests, TheLastEventIdIsOfTheEventsGiven) {
    // two events: after the first, its id, not the second's
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 42\ndata: b\n\n"), (V{"a|41|-", "b|42|-", "<end>|42|-"}));
    // the second cut by the stream's end, or by a failure: never dispatched
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 42\ndata: cu"), (V{"a|41|-", "<end>|41|-"}));
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 42\ndata: cu", 0, true), (V{"a|41|-", "<error>|41|-"}));
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 42\n"), (V{"a|41|-", "<end>|41|-"}));
    // an id with no data: dispatched without an event, shown once the
    // events before it are given
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 50\n\n"), (V{"a|41|-", "<end>|50|-"}));
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid: 50\n\nid: 51\n\ndata: b\n\n"), (V{"a|41|-", "b|51|-", "<end>|51|-"}));
    // an id holding NUL: ignored, the buffer as it was
    EXPECT_EQ(as_read(std::string("id: 41\ndata: a\n\nid: 4") + '\0' + "2\ndata: b\n\nid: 43\ndata: c\n\n"),
              (V{"a|41|-", "b|41|-", "c|43|-", "<end>|43|-"}));
    // an empty id resets it, with data and without
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid\ndata: b\n\n"), (V{"a|41|-", "b||-", "<end>||-"}));
    EXPECT_EQ(as_read("id: 41\ndata: a\n\nid:\n\n"), (V{"a|41|-", "<end>||-"}));
    // the same in pieces of every size: the reader's queue empty at each
    // read or holding every event of the stream
    const std::string bytes = "id: 1\ndata: a\n\nid: 2\n\nid: 3\ndata: b\n\nid\n\nid: 4\ndata: c\n\nid: 5\ndata: cu";
    const V whole{"a|1|-", "b|3|-", "c|4|-", "<end>|4|-"};
    for (size_t piece : {0, 1, 2, 3, 5, 8, 13}) {
        EXPECT_EQ(as_read(bytes, piece), whole) << piece;
    }
}

// The reconnection time (a retry field) is set when the field is read,
// with data in its block or not, and by a block the end cut (§9.2.6, from
// memory: a retry field of digits sets the reconnection time at once; it
// is not a part of the event); shown as of the events given, as the id is
TEST(HttpEvents_Tests, ARetryWithoutDataIsKept) {
    EXPECT_EQ(as_read("retry: 7000\n\ndata: a\n\n"), (V{"a||7000", "<end>||7000"}));
    EXPECT_EQ(as_read("data: a\n\nretry: 8000\n\n"), (V{"a||-", "<end>||8000"}));
    EXPECT_EQ(as_read("data: a\n\nretry: 9000\ndata: cu"), (V{"a||-", "<end>||9000"}));
    EXPECT_EQ(as_read("data: a\n\nretry: 9000\ndata: cu", 0, true), (V{"a||-", "<error>||9000"}));   // a connection failure cuts it
    EXPECT_EQ(as_read("data: a\n\nretry: 9000\ndata: cu", 4, true), (V{"a||-", "<error>||9000"}));
    {
        // and the limit: a line past it ends the stream after the retry was read
        tracked_ptr b = make_tracked<io::buffer>(sgcl::string("data: a\n\nretry: 600\ndata: " + std::string(100, 'q') + "\n\n"));
        net::http::event_reader r(io::reader(b), 50);
        auto a = r.next();
        ASSERT_TRUE(a && *a);
        EXPECT_FALSE(r.retry());
        auto big = r.next();
        ASSERT_FALSE(big);
        EXPECT_EQ(big.error().code(), net::errc::body_too_large);
        ASSERT_TRUE(r.retry());
        EXPECT_EQ(r.retry()->milliseconds(), 600);
    }
    EXPECT_EQ(as_read("id: 1\ndata: a\n\nid: 2\nretry: 300\n\ndata: b\n\n"), (V{"a|1|-", "b|2|300", "<end>|2|300"}));
    // with data, as before: each event's own
    EXPECT_EQ(as_read("retry: 100\ndata: a\n\nretry: 200\ndata: b\n\n"), (V{"a||100", "b||200", "<end>||200"}));
}

TEST(HttpEvents_Tests, ASourceReconnectsWithLastEventId) {
    Server server;
    net::http::event_source::options o;
    o.max_reconnects = 2;
    o.retry = 10 * second;   // the stream's retry (50 ms) takes its place
    o.headers.set("X-Client", "test");
    net::http::event_source src(direct(), server.url("/events"), o);
    std::vector<std::string> got;
    for (int i = 0; i < 7; ++i) {
        auto e = src.next();
        if (!e) {
            got.push_back("<" + text(e.error().message()) + ">");
            break;
        }
        got.push_back(text(e->id));
    }
    EXPECT_EQ(got, (V{"0", "1", "2", "3", "4", "5", "6"}));
    EXPECT_EQ(src.retry(), 50 * millisecond);
    EXPECT_EQ(text(src.last_event_id()), "6");
    std::lock_guard g(server.seen->lock);
    ASSERT_GE(server.seen->last_ids.size(), 3u);
    EXPECT_EQ(server.seen->last_ids[0], "");
    EXPECT_EQ(server.seen->last_ids[1], "2");
    EXPECT_EQ(server.seen->last_ids[2], "5");
}

TEST(HttpEvents_Tests, ASourceGivesUp) {
    Server server;
    auto failed = [&](const char* path, int reconnects = 2) {
        net::http::event_source::options o;
        o.max_reconnects = reconnects;
        o.retry = 20 * millisecond;
        net::http::event_source src(direct(), server.url(path), o);
        auto e = src.next();
        return e ? std::string("event") : text(e.error().message());
    };
    // ASSERT: the sources below that reconnect without end wait for this
    // server, so a server not reached ends the test here instead of a wait
    // that never ends (fix-load-net)
    ASSERT_NE(failed("/nothing").find("(204)"), std::string::npos) << failed("/nothing");   // 204: the server's way to stop it
    EXPECT_NE(failed("/missing").find("(404)"), std::string::npos);
    EXPECT_NE(failed("/plain").find("(Content-Type"), std::string::npos);
    // a server that is not there: tries, then no more
    net::http::event_source::options o;
    o.max_reconnects = 2;
    o.retry = 20 * millisecond;
    net::http::event_source gone(direct(), "http://127.0.0.1:1/events", o);
    auto t0 = std::chrono::steady_clock::now();
    auto e = gone.next();
    ASSERT_FALSE(e);
    EXPECT_NE(text(e.error().message()).find("no more reconnections"), std::string::npos);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 40ms);
    EXPECT_FALSE(gone.next());   // kept
    // the stop, and close
    async::stop_source stop;
    net::http::event_source::options so;
    so.stop = stop.token();
    net::http::event_source forever(direct(), server.url("/forever"), so);
    EXPECT_TRUE(forever.next());
    stop.request_stop();
    for (int i = 0; i < 100; ++i) {
        auto x = forever.next();
        if (!x) {
            EXPECT_EQ(x.error().code(), std::errc::operation_canceled);
            break;
        }
    }
    net::http::event_source closing(direct(), server.url("/forever"), net::http::event_source::options());
    EXPECT_TRUE(closing.next());
    closing.close();
    auto after = closing.next();
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed);
    net::http::event_source none;
    EXPECT_FALSE(none);
}

TEST(HttpEvents_Tests, AWriterRefusesWhatWouldBreakALine) {
    Server server;
    net::http::server s;
    tracked_ptr<std::string> got = make_tracked<std::string>();
    s.route("GET /", [got](net::http::request, net::http::response_writer w) -> async::task<> {
        net::http::event_stream events(w);
        net::http::event bad;
        bad.type = "a\nb";
        auto r = co_await events.async_send(bad);
        *got = r ? "sent" : text(r.error().message());
        co_await events.async_send("fine");
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(s.async_serve(l));
    auto res = direct().get(sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/"));
    EXPECT_EQ(text(*res->text()), "data: fine\n\n");
    EXPECT_EQ(*got, "events an event's type or id: Invalid argument");
    s.close();
    (void)serving.wait();
}

TEST(HttpEventsInterop_Tests, GoBothWaysAndCurl) {
    Server server;
    if (have("curl")) {
        auto out = run("curl -sN --max-time 30 " + text(server.url("/events")));
        EXPECT_EQ(out, "event: tick\nid: 0\nretry: 50\ndata: event 0\ndata: second line\n\n"
                       "event: tick\nid: 1\ndata: event 1\ndata: second line\n\n"
                       "event: tick\nid: 2\ndata: event 2\ndata: second line\n\n");
    }
    if (go_sse().empty()) {
        GTEST_SKIP() << "no go to build the peer with";
    }
    // Go's client reads this server's stream
    EXPECT_EQ(run("'" + go_sse() + "' client " + text(server.url("/events"))),
              "tick|0|event 0\\nsecond line\ntick|1|event 1\\nsecond line\ntick|2|event 2\\nsecond line\n");
    // this client reads Go's
    test_helpers::helper_process p("'" + go_sse() + "' server", test_helpers::ServeCap);   // stopped on every way out
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << p.note();
    for (const char* path : {"/events", "/cr"}) {
        auto res = direct().get(sgcl::string("http://127.0.0.1:" + std::to_string(port) + path));
        ASSERT_TRUE(res);
        net::http::event_reader r(*res);
        std::string all;
        while (auto e = r.next()) {
            if (!*e) {
                break;
            }
            all += text((*e)->type) + "|" + text((*e)->id) + "|" + text((*e)->data) + ";";
        }
        EXPECT_EQ(all, "tick|0|first line 0\nsecond line;tick|1|first line 1\nsecond line;tick|2|first line 2\nsecond line;tick|3|first line 3\nsecond line;")
            << path;
        EXPECT_EQ(*r.retry(), 50 * millisecond);
    }
    // a source resumed by Go after Last-Event-ID
    net::http::event_source::options o;
    o.max_reconnects = 1;
    net::http::event_source src(direct(), sgcl::string("http://127.0.0.1:" + std::to_string(port) + "/events"), o);
    for (int i = 0; i < 4; ++i) {
        auto e = src.next();
        ASSERT_TRUE(e);
        EXPECT_EQ(text(e->id), std::to_string(i));
    }
    auto e = src.next();   // the stream ended at 3: resumed after 3, nothing more, then no more tries
    ASSERT_FALSE(e);
    (void)direct().get(sgcl::string("http://127.0.0.1:" + std::to_string(port) + "/quit"));
}

// An id with a control byte (the stream's parser keeps any id but NUL)
// cannot go back as a field: the reconnect goes without Last-Event-ID
// instead of failing before it is sent, again and again
TEST(HttpEvents_Tests, AnIdWithAControlByteIsNotSentBack) {
    net::http::server srv;
    tracked_ptr<Seen> seen = make_tracked<Seen>();
    srv.route("GET /badid", [seen](net::http::request req, net::http::response_writer w) {
        const int n = ++seen->requests;
        {
            std::lock_guard g(seen->lock);
            seen->last_ids.push_back(req.headers().contains("Last-Event-ID") ? "<" + text(req.header("Last-Event-ID")) + ">" : "none");
        }
        w.set_header("Content-Type", "text/event-stream");
        w.write(n == 1 ? sgcl::string(std::string("id: a\x01" "b\ndata: x\n\n")) : sgcl::string("id:  7 \ndata: y\n\n"));
    });
    net::listener listener = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    net::http::event_source::options o;
    o.max_reconnects = 3;
    o.retry = 20 * millisecond;
    net::http::event_source src(direct(), sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/badid"), o);
    auto a = src.next();
    ASSERT_TRUE(a) << text(a.error().message());
    EXPECT_EQ(text(a->data), "x");
    auto b = src.next();
    ASSERT_TRUE(b) << text(b.error().message());
    EXPECT_EQ(text(b->data), "y");
    auto c = src.next();   // a fine id goes back (the spaces at its ends are a field's OWS either way)
    {
        std::lock_guard g(seen->lock);
        ASSERT_GE(seen->last_ids.size(), 3u);
        EXPECT_EQ(seen->last_ids[0], "none");
        EXPECT_EQ(seen->last_ids[1], "none");
        EXPECT_EQ(seen->last_ids[2], "<7>");
    }
    (void)c;
    src.close();
    srv.close();
    (void)serving.wait();
}

// A source reconnects with the last event ID string as of the events it
// gave (§9.2.3 and §9.2.6, from memory: the reconnection's Last-Event-ID is
// the source's last event ID string, set at each dispatch). A stream cut
// inside event 42 resumes after 41, so the server sends 42 again; a stream
// that gives nothing keeps it; an id-only block sets it; an empty id
// clears it, and the reconnection then sends no Last-Event-ID
TEST(HttpEvents_Tests, ASourceResumesAfterTheLastEventGiven) {
    net::http::server srv;
    tracked_ptr<Seen> seen = make_tracked<Seen>();
    srv.route("GET /cut", [seen](net::http::request req, net::http::response_writer w) {
        const int n = ++seen->requests;
        {
            std::lock_guard g(seen->lock);
            seen->last_ids.push_back(req.headers().contains("Last-Event-ID") ? "<" + text(req.header("Last-Event-ID")) + ">" : "none");
        }
        w.set_header("Content-Type", "text/event-stream");
        const char* const streams[] = {
            "id: 41\ndata: a\n\nid: 42\ndata: cu",   // the end inside event 42
            "",                                      // nothing at all
            "id: 42\ndata: b\n\nid: 50\n\n",         // an id-only block after b
            "id\ndata: c\n\n",                       // the id cleared
            "data: d\n\n",
        };
        w.write(n <= 5 ? streams[n - 1] : "");
    });
    net::listener listener = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(listener));
    net::http::event_source::options o;
    o.max_reconnects = 3;
    o.retry = 20 * millisecond;
    net::http::event_source src(direct(), sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/cut"), o);
    std::vector<std::string> got;
    for (int i = 0; i < 4; ++i) {
        auto e = src.next();
        ASSERT_TRUE(e) << text(e.error().message());
        got.push_back(text(e->data) + "|" + text(e->id) + "|" + text(src.last_event_id()));
    }
    EXPECT_EQ(got, (V{"a|41|41", "b|42|42", "c||", "d||"}));
    {
        std::lock_guard g(seen->lock);
        EXPECT_EQ(seen->last_ids, (V{"none", "<41>", "<41>", "<50>", "none"}));
    }
    src.close();
    srv.close();
    (void)serving.wait();
}

// An empty event_reader or event_source (default-constructed, or moved
// from one) dereferenced null (the module review's D4; on 00ffad52c a
// SIGSEGV). Now every operation but operator bool and == throws the
// logic_error of an empty handle at the call, an async form before a task
// is made (DESIGN 1002); a handle moved from a live one is that handle
TEST(HttpEvents_Tests, AnEmptyHandleThrowsLogicError) {
    namespace http = sgcl::net::http;
    http::event_reader reader;
    http::event_reader reader_moved;
    http::event_reader reader_taken = std::move(reader_moved);
    for (const http::event_reader* r : {&reader, &reader_moved, &reader_taken}) {
        EXPECT_FALSE(bool(*r));
        EXPECT_TRUE(*r == http::event_reader());
        EXPECT_THROW((void)r->next(), std::logic_error);
        EXPECT_THROW((void)r->async_next(), std::logic_error);
        EXPECT_THROW((void)r->last_event_id(), std::logic_error);
        EXPECT_THROW((void)r->retry(), std::logic_error);
    }
    http::event_source source;
    http::event_source source_moved;
    http::event_source source_taken = std::move(source_moved);
    for (const http::event_source* s : {&source, &source_moved, &source_taken}) {
        EXPECT_FALSE(bool(*s));
        EXPECT_TRUE(*s == http::event_source());
        EXPECT_THROW((void)s->next(), std::logic_error);
        EXPECT_THROW((void)s->async_next(), std::logic_error);
        EXPECT_THROW((void)s->last_event_id(), std::logic_error);
        EXPECT_THROW((void)s->retry(), std::logic_error);
        EXPECT_THROW(s->close(), std::logic_error);
    }
    // moved from a live reader: the same reader, its events read through
    // either
    http::event_reader live(io::reader(make_tracked<io::buffer>(sgcl::string("data: a\n\ndata: b\n\n"))));
    http::event_reader live_taken = std::move(live);
    EXPECT_TRUE(live == live_taken);
    auto a = live.next();
    ASSERT_TRUE(a && *a);
    EXPECT_EQ((*a)->data, "a");
    auto b = live_taken.next();
    ASSERT_TRUE(b && *b);
    EXPECT_EQ((*b)->data, "b");
}

// --- close() beside the source's other work (package 1412, round 3) -------
//
// close() takes part in the source's work as a user, and every read and
// write of the exchange, the reader and the source's end is ordered by the
// source's lock (src/net/http/events_state.h): two copies closed on two
// threads, or a close() against the next() that leaves last, never meet the
// exchange while the other resets it (the review's R2-F1 of package 1412;
// RULES 3.14)

namespace {
    // Nothing of the reading stays once its users have left: the reader
    // (its parser's room given back) and the exchange let go of, no user
    void expect_reading_ended(const net::http::event_source& src, int round) {
        EventSourceState& s = *sgcl::detail::HandleWord::word(src);
        std::lock_guard g(s.lock);
        EXPECT_FALSE(s.reader.has_value()) << "round " << round;
        EXPECT_FALSE(s.current.has_value()) << "round " << round;
        EXPECT_EQ(s.users.load(), 0) << "round " << round;
    }

    // The reading still stands (close() returned while a next() was a
    // user, which ends it when it leaves)
    bool reading_stands(const net::http::event_source& src) {
        EventSourceState& s = *sgcl::detail::HandleWord::word(src);
        std::lock_guard g(s.lock);
        return s.reader.has_value() || s.current.has_value();
    }

    unsigned closing_threads() {
        return std::max(8u, std::thread::hardware_concurrency());
    }
}

// A close() while a next() waits for the response's head: the response
// that comes after it is closed at once and the next() ends with closed.
// Before round 3 the next() stored the response close() had not seen and
// read on it, here for good: the stream sends comments alone (the review's
// doubtful point of round 2, confirmed by this test on 15099d660: the next()
// did not end within the net)
TEST(HttpEventSourceClose_Tests, ACloseWhileTheResponseIsAwaitedEndsTheNext) {
    Server server;
    net::http::event_source src(direct(), server.url("/held"), net::http::event_source::options());
    auto pending = async::spawn(async::with_timeout(src.async_next(), 20s));
    ASSERT_TRUE(test_wait::eventually([&] { return server.seen->held_entered.load() > 0; })) << "the request did not come";
    src.close();
    server.seen->head_open = true;
    auto r = pending.wait();
    ASSERT_TRUE(r.has_value()) << "the next() did not end within the net: the response opened after close() was read on";
    ASSERT_FALSE(*r);
    EXPECT_EQ(r->error().code(), io::errc::closed);
    expect_reading_ended(src, 0);
}

// Copies of one source closed on as many threads as the machine has cores
// (at least 8) at once, while a next() of it waits for an event: every
// round ends with the reading ended and a next() that gives closed; none
// meets the exchange another resets
TEST(HttpEventSourceClose_Tests, CopiesClosedOnSeveralThreadsAtOnce) {
    Server server;
    const unsigned n = closing_threads();
    for (int round = 0; round < 100; ++round) {
        net::http::event_source src(direct(), server.url("/rapid"), net::http::event_source::options());
        ASSERT_TRUE(src.next()) << "round " << round;   // the exchange and the reader stand
        auto pending = async::spawn(async::with_timeout(src.async_next(), 20s));
        std::atomic<unsigned> ready{0};
        std::vector<sgcl::thread> threads;
        for (unsigned i = 0; i < n; ++i) {
            threads.emplace_back([copy = src, &ready, n] {
                ready.fetch_add(1);
                while (ready.load() < n) {
                }
                copy.close();
            });
        }
        for (auto& t : threads) {
            t.join();
        }
        auto r = pending.wait();
        ASSERT_TRUE(r.has_value()) << "round " << round << ": the next() did not end within the net";
        if (*r) {
            auto after = src.next();   // it took an event before the closes
            ASSERT_FALSE(after) << "round " << round;
            EXPECT_EQ(after.error().code(), io::errc::closed) << "round " << round;
        } else {
            EXPECT_EQ(r->error().code(), io::errc::closed) << "round " << round;
        }
        expect_reading_ended(src, round);
    }
}

// A next() taking events on another thread while close() runs: whichever
// leaves last, close() or that next(), ends the reading (the leaver's path
// when the next() is still a user as close() returns). close() stops the
// body's read beside the next(), never closes the response under it: a
// response's close beside its read moved the body's end callback on both
// threads, and one called it empty (std::bad_function_call, about a run in
// three in the assertions build before close() stopped the read). How many
// rounds the next() ended the reading is printed, never asserted (a
// scheduling outcome)
TEST(HttpEventSourceClose_Tests, ANextTakingEventsWhileCloseRuns) {
    Server server;
    int by_next = 0;
    for (int round = 0; round < 200; ++round) {
        net::http::event_source src(direct(), server.url("/rapid"), net::http::event_source::options());
        ASSERT_TRUE(src.next()) << "round " << round;
        std::atomic<int> taken{0};
        std::atomic<bool> closed_seen{false};
        sgcl::thread reader([copy = src, &taken, &closed_seen] {
            for (;;) {
                auto e = copy.next();
                if (!e) {
                    closed_seen = e.error().code() == io::errc::closed;
                    return;
                }
                taken.fetch_add(1);
            }
        });
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (taken.load() < 1 + round % 5 && std::chrono::steady_clock::now() < end) {
        }
        EXPECT_GE(taken.load(), 1 + round % 5) << "round " << round << ": the events did not come within the net";
        src.close();
        by_next += reading_stands(src);
        reader.join();
        EXPECT_TRUE(closed_seen.load()) << "round " << round;
        expect_reading_ended(src, round);
    }
    std::printf("event-source close: 200 rounds, the reading ended by the next() in %d\n", by_next);
}

// A source closed after its stream ended leaves the connection the stream
// gave back alone (package 1412, round 4; the review's R3-F1): the stream
// of two events with its length declared comes whole with the first event,
// the body is read to its end there and its connection goes back to the
// client's pool, where another request of the same client takes it (the
// server sees both on one port); the source is closed while that request
// waits for its answer, and the answer comes. On c4a62482e close() stopped
// the read of the ended body: the past read deadline it put on the
// connection reached the other request, which failed with "Operation timed
// out". The 50 ms after the request came leave the client in its read of
// the answer's head, the read the defect's deadline reached (the review's
// probe P5): a margin of the old code's failure, never a bound of this test
TEST(HttpEventSourceClose_Tests, ACloseAfterTheStreamEndedLeavesAnotherRequestAlone) {
    Server server;
    net::http::client c = direct();
    net::http::event_source src(c, server.url("/two"), net::http::event_source::options());
    auto first = src.next();
    ASSERT_TRUE(first) << text(first.error().message());
    EXPECT_EQ(text(first->data), "a");
    const sgcl::string late_url = server.url("/late");
    auto late = async::spawn(c.async_get(late_url));
    ASSERT_TRUE(test_wait::eventually([&] { return server.seen->late_entered.load() > 0; })) << "the request did not come";
    ASSERT_EQ(server.seen->late_port.load(), server.seen->two_port.load()) << "the request took a connection of its own, not the one the stream gave back";
    std::this_thread::sleep_for(50ms);
    src.close();
    auto r = late.wait();
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 200);
    auto body = r->text();
    ASSERT_TRUE(body) << text(body.error().message());
    EXPECT_EQ(text(*body), "late");
    auto after = src.next();
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed);
    expect_reading_ended(src, 0);
}

// The same with the body's end coming while a next() runs: the first next()
// gives "a" with the rest of the body still to come, a second next() enters
// and waits in the body's read, the server sends the second event and the
// body's end, and that next() reads them and gives "b"; the connection is
// back in the pool, another request takes it, and the source is closed
// while that request waits: the answer comes. On c4a62482e the request
// failed with "Operation timed out", as in the test above
TEST(HttpEventSourceClose_Tests, ACloseAfterTheEndCameWhileANextRanLeavesAnotherRequestAlone) {
    Server server;
    net::http::client c = direct();
    net::http::event_source src(c, server.url("/two_held"), net::http::event_source::options());
    auto first = src.next();
    ASSERT_TRUE(first) << text(first.error().message());
    EXPECT_EQ(text(first->data), "a");
    auto second = async::spawn(async::with_timeout(src.async_next(), 20s));
    EventSourceState& s = *sgcl::detail::HandleWord::word(src);
    ASSERT_TRUE(test_wait::eventually([&] { return s.users.load() == 1; })) << "the second next() did not enter";
    server.seen->end_open = true;
    auto got = second.wait();
    ASSERT_TRUE(got.has_value()) << "the second next() did not end within the net";
    ASSERT_TRUE(*got) << text(got->error().message());
    EXPECT_EQ(text((*got)->data), "b");
    EXPECT_FALSE(server.seen->end_gave_up.load());
    const sgcl::string late_url = server.url("/late");
    auto late = async::spawn(c.async_get(late_url));
    ASSERT_TRUE(test_wait::eventually([&] { return server.seen->late_entered.load() > 0; })) << "the request did not come";
    ASSERT_EQ(server.seen->late_port.load(), server.seen->two_port.load()) << "the request took a connection of its own, not the one the stream gave back";
    std::this_thread::sleep_for(50ms);
    src.close();
    auto r = late.wait();
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 200);
    auto body = r->text();
    ASSERT_TRUE(body) << text(body.error().message());
    EXPECT_EQ(text(*body), "late");
    expect_reading_ended(src, 0);
}

// --- the source's response closed where the workers cannot start ----------
//
// A response of HTTP/2 closed before its stream's end resets the stream, and
// the reset wakes the connection's writer task (a send on its channel); with
// the workers stopped that wake starts them, and a start the system refuses
// is std::system_error (async's rule 5). The source's ends close its
// response so: close(), and the end of the reading in a next() that sees the
// stop or the source given up (end_source_reading, noexcept), which a next()
// on an executor's thread runs where no worker does (DESIGN 1495)

// The end of the reading in a next() on this thread, the source stopped: on
// c227b4240 the wake's std::system_error left end_source_reading (noexcept)
// and the program ended. In a child of its own (a death test's, the
// threadsafe style). Exit codes: 0 the next() ended with the stop and a start
// was refused, 2 no start refused (the case not reached), 3 the first event
// did not come, 4 the next() gave an event, 5 the reading not ended
TEST(HttpEventSourceRefusedStart_Tests, AStoppedSourceWhoseResponseCannotWakeItsWriterKeepsTheProgram) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            int code = 0;
            {
                Server server(true);
                net::http::client c = direct();
                c.h2c = true;
                async::stop_source stop;
                net::http::event_source::options o;
                o.stop = stop.token();
                net::http::event_source src(c, server.url("/forever"), o);
                if (!src.next()) {
                    std::_Exit(3);   // the exchange and the reader stand
                }
                stop.request_stop();
                {
                    sgcl_test::RefusedStart no_workers;   // the workers joined, the connection's tasks suspended
                    async::executor here;
                    auto r = here.run(src.async_next());   // its body on this thread: the stop seen, the reading ended here
                    code = r ? 4 : sgcl_test::refused_starts.load() == 0 ? 2 : 0;
                }
                EventSourceState& s = *sgcl::detail::HandleWord::word(src);
                {
                    std::lock_guard g(s.lock);
                    if (code == 0 && (s.reader || s.current || s.users.load() != 0)) {
                        code = 5;
                    }
                }
                src.close();
            }
            std::_Exit(code);
        },
        testing::ExitedWithCode(0), "");
}

// close() on a thread where the workers cannot start: it returns, the
// reading ended and nothing of the source left claimed; the next() after it
// gives closed; the reset queued for the workers' next start, which runs
// it, and the server's stream ends. On c227b4240 close() threw
// std::system_error before its user left: the source stayed claimed and the
// client's credentials were not zeroed. On aa06cfd8b the test ended before
// the queued reset had reached the server, at times (2 runs of 6 alone), and
// the server's close at its end left the stream's handler writing on into a
// connection it had closed for minutes, its connection, request and writer
// alive: in the order of definition the two counting tests after it failed
// (DESIGN 1620). The stream's end is waited for here now, so that the close
// comes after it; AServerClosedWhereTheWorkersCannotStartEndsItsStream below
// holds the close that comes first. The order, kept as a regression by the
// filter HttpEventSourceClose_Tests.ACloseAfterTheEndCameWhileANextRanLeaves
// AnotherRequestAlone:HttpEventSourceRefusedStart_Tests.ACloseWhereThe
// WorkersCannotStartClosesTheSource:HttpEventSourceRefusedStart_Tests.
// AServerClosedWhereTheWorkersCannotStartEndsItsStream:HttpServer_Tests.
// NothingOfAThousandClosedRequestsStaysAlive:H2Client_Tests.AClosedConnection
// IsGarbageAtOnce, fails three of its tests on aa06cfd8b and passes on the fix
TEST(HttpEventSourceRefusedStart_Tests, ACloseWhereTheWorkersCannotStartClosesTheSource) {
    Server server(true);
    net::http::client c = direct();
    c.h2c = true;
    net::http::event_source src(c, server.url("/forever"), net::http::event_source::options());
    ASSERT_TRUE(src.next());   // the exchange and the reader stand
    bool threw = false;
    {
        sgcl_test::RefusedStart no_workers;
        try {
            src.close();
        } catch (const std::system_error& e) {   // the old library
            threw = true;
            ADD_FAILURE() << "close threw: " << e.what();
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the reset woke nothing: the case was not reached";
    }
    EXPECT_FALSE(threw);
    expect_reading_ended(src, 0);
    EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the queued writer runs
    auto after = src.next();
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed);
    EXPECT_TRUE(test_wait::eventually([&] { return server.seen->forever_ended.load() > 0; })) << "the server's stream never ended";
    c.close();
}

// The server closed on a thread where the workers cannot start, its HTTP/2
// stream open and its client neither resetting it nor closing its end: the
// close queues the connection's end for the workers' next start, which
// resets the stream, and the handler's next send fails: the stream ends.
// On aa06cfd8b the connection's end reset the stream for its handler alone,
// while the HTTP/2 machine still had it open, and the handler's sends went
// on succeeding into an output nothing wrote any more, up to its mark of
// 1 MiB (minutes of an event every 10 ms): the stream did not end within
// the net (DESIGN 1620)
TEST(HttpEventSourceRefusedStart_Tests, AServerClosedWhereTheWorkersCannotStartEndsItsStream) {
    Server server(true);
    net::http::client c = direct();
    c.h2c = true;
    net::http::event_source src(c, server.url("/forever"), net::http::event_source::options());
    ASSERT_TRUE(src.next());   // the exchange and the handler stand
    {
        sgcl_test::RefusedStart no_workers;   // the workers joined, the connection's tasks suspended
        server.srv.close();
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "nothing woke where the workers could not start: the case was not reached";
    }
    EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the connection's end runs
    EXPECT_TRUE(test_wait::eventually([&] { return server.seen->forever_ended.load() > 0; })) << "the server's close did not end its stream";
    src.close();
    c.close();
}

// --- response::close() where a thread of the library cannot start ----------

namespace {
    bool refuse_timers_start() noexcept {
        sgcl_test::refused_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }
}

// A response of an HTTP/2 stream not read to its end, closed where the
// workers cannot start: the close resets the stream, whose wake of the
// connection's writer has to start them. close() returns, the body is closed
// (a text after it gives closed), and the reset goes out at the workers'
// next start: the server's stream ends. On 83a108b5e close() threw
// std::system_error, its page saying "Exceptions: None" (DESIGN 1495)
TEST(HttpResponseRefusedStart_Tests, ACloseOfAnHttp2BodyWhereTheWorkersCannotStartReturns) {
    constexpr bool declared_noexcept = noexcept(std::declval<const net::http::response&>().close());
    EXPECT_TRUE(declared_noexcept);   // a value, not a static_assert: the old code's test builds and fails
    Server server(true);
    net::http::client c = direct();
    c.h2c = true;
    auto res = c.get(server.url("/forever"));
    ASSERT_TRUE(res) << text(res.error().message());
    ASSERT_EQ(text(res->proto()), "HTTP/2.0");
    bool threw = false;
    {
        sgcl_test::RefusedStart no_workers;   // the workers joined, the connection's tasks suspended
        try {
            res->close();
        } catch (const std::system_error& e) {   // the old library
            threw = true;
            ADD_FAILURE() << "close threw: " << e.what();
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the reset woke nothing: the case was not reached";
    }
    EXPECT_FALSE(threw);
    EXPECT_GE(async::scheduler::workers(), 1u);   // the next start: the queued writer sends the reset
    auto body = res->text();
    ASSERT_FALSE(body);
    EXPECT_EQ(body.error().code(), io::errc::closed);
    EXPECT_TRUE(test_wait::eventually([&] { return server.seen->forever_ended.load() > 0; })) << "the stream's reset never reached the server";
}

// A response of HTTP/1.1 whose whole body came with its head, closed where
// the timers' thread cannot start: the close drops the buffered rest and
// gives the connection back to the client's pool, whose idle expiry arms a
// timer, and that timer's start of the thread is refused (std::system_error,
// not a wake: the quiet scope does not cover it; the catch in close() does).
// close() returns, the body is closed, and the connection is in the pool:
// the next request of the client takes it (the server sees one port). On
// 83a108b5e close() threw
TEST(HttpResponseRefusedStart_Tests, ACloseThatGivesTheConnectionBackWhereTheTimersCannotStartReturns) {
    Server server;
    net::http::client c = direct();
    auto res = c.get(server.url("/two"));   // 18 bytes, the length declared, written with the head
    ASSERT_TRUE(res) << text(res.error().message());
    bool threw = false;
    // the timers' thread joined alone: the workers and the reactor keep
    // serving (scheduler::stop() would end the server's accepts as well, and
    // the next request would wait for an accept for good)
    async::detail::timers_instance().stop();
    sgcl_test::refused_starts = 0;
    async::detail::timers_start_test_hook.store(&refuse_timers_start);
    try {
        res->close();
    } catch (const std::system_error& e) {   // the old library
        threw = true;
        ADD_FAILURE() << "close threw: " << e.what();
    }
    async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_FALSE(threw);
    EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "no timer armed: the case was not reached (the body not all in the buffer)";
    auto body = res->text();
    ASSERT_FALSE(body);
    EXPECT_EQ(body.error().code(), io::errc::closed);
    const sgcl::string late_url = server.url("/late");
    auto waited = async::spawn(async::with_timeout(c.async_get(late_url), 20s)).wait();   // a net, never the assertion
    ASSERT_TRUE(waited.has_value()) << "the next request did not end within the net";
    auto& again = *waited;
    ASSERT_TRUE(again) << text(again.error().message());
    EXPECT_EQ(server.seen->late_port.load(), server.seen->two_port.load()) << "the connection given back was not in the pool";
    auto late = again->text();
    ASSERT_TRUE(late);
    EXPECT_EQ(text(*late), "late");
}


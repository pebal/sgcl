//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// live_reload: where the script goes (before the last </body>, at the end
// without one), what is left untouched (not HTML, encoded, flushed, past 4
// MiB), the CSP nonce on it, and the event stream: a change event after a
// file is written (the test waits for the event, a cap of 60 s as a net),
// a stylesheet's change its own kind, the bound of streams.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <tests/common/runtime_warm.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/csp.h>
#include <sgcl/net/http/live_reload.h>
#include <src/io/watch_snapshot.h>             // watch_fsevents_held, watch_note_wakes (DESIGN 1051)
#include <src/net/http/live_reload_hooks.h>    // live_reload_note_wait_ms
#include <sgcl/async/scheduler.h>                // scheduler_start_test_hook
#include <sgcl/core/collector.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <climits>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string page(const http::server& s, const char* path = "/") {
        http::response_recorder rec;
        rec.serve(s, http::test_request("GET", path));
        return text(rec.body());
    }

    http::server with(const http::live_reload& lr) {
        http::server s;
        s.use(lr);
        s.route("/", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html; charset=utf-8");
            w.set_header("ETag", "\"x\"");
            w.write("<html><body><p>a</p></BODY></html>");
        });
        s.route("/bare", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html");
            w.write("<p>no body tag</p>");
        });
        s.route("/two", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html");
            w.write("<body>x</body><!-- </body> -->y</body >z");
        });
        s.route("/short", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html");
            w.write("a</body");   // a "</body" that ends the page (the review's L7: missed in the first 7 bytes)
        });
        s.route("/json", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write("{\"a\":\"</body>\"}");
        });
        s.route("/gz", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html");
            w.set_header("Content-Encoding", "gzip");
            w.write("<body></body>");
        });
        s.route("/big", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "text/html");
            w.write(sgcl::string(std::string(size_t(4) << 20, 'x') + "</body>"));
        });
        return s;
    }
}

TEST(HttpLiveReload_Tests, WhereTheScriptGoes) {
    http::live_reload lr({.watch = {}});
    auto s = with(lr);
    const std::string p = page(s);
    const size_t script = p.find("<script>");
    ASSERT_NE(script, std::string::npos);
    EXPECT_EQ(p.substr(0, script), "<html><body><p>a</p>");
    EXPECT_TRUE(p.ends_with("</script></BODY></html>"));
    EXPECT_NE(p.find("new EventSource(\"/__sgcl/live\")"), std::string::npos);
    EXPECT_LT(p.size(), 600u);
    // the ETag went with the old bytes
    http::response_recorder rec;
    rec.serve(s, http::test_request("GET", "/"));
    EXPECT_EQ(rec.header("ETag"), "");
    // no </body>: at the end; several: before the last
    EXPECT_TRUE(page(s, "/bare").starts_with("<p>no body tag</p><script>"));
    const std::string two = page(s, "/two");
    EXPECT_TRUE(two.starts_with("<body>x</body><!-- </body> -->y<script>")) << two;
    EXPECT_TRUE(two.ends_with("</script></body >z"));
    const std::string short_page = page(s, "/short");
    EXPECT_TRUE(short_page.starts_with("a<script>") && short_page.ends_with("</script></body")) << short_page;
    // untouched: not HTML, encoded already, past 4 MiB
    EXPECT_EQ(page(s, "/json"), "{\"a\":\"</body>\"}");
    EXPECT_EQ(page(s, "/gz"), "<body></body>");
    EXPECT_EQ(page(s, "/big").size(), (size_t(4) << 20) + 7);
    // the endpoint's path escaped into the script's string
    http::live_reload odd({.watch = {}, .endpoint = "/a\"b<"});
    EXPECT_NE(page(with(odd)).find("new EventSource(\"/a\\u0022b\\u003c\")"), std::string::npos);
}

TEST(HttpLiveReload_Tests, TheNonceOfCsp) {
    http::live_reload lr({.watch = {}});
    http::server s;
    s.use(http::csp());
    s.use(lr);
    std::string nonce;
    s.route("/", [&](http::request r, http::response_writer w) {
        nonce = text(r.csp_nonce());
        w.set_header("Content-Type", "text/html");
        w.write("<body></body>");
    });
    const std::string p = page(s);
    EXPECT_EQ(p.substr(0, 6 + 15 + nonce.size() + 2), "<body><script nonce=\"" + nonce + "\">");
}

TEST(HttpLiveReload_Tests, AFlushedResponseIsUntouched) {
    http::live_reload lr({.watch = {}});
    http::server s;
    s.use(lr);
    s.route("/", [](http::request, http::response_writer w) -> async::task<> {
        w.set_header("Content-Type", "text/html");
        w.write("<body>");
        (void)co_await w.async_flush();
        w.write("</body>");
    });
    http::test_server ts(s);
    auto r = ts.client().get(ts.url() + "/");
    ASSERT_TRUE(r);
    EXPECT_EQ(text(*r->text()), "<body></body>");
}

namespace {
    // live_reload's wait for FSEvents' records after a wake by a kqueue note
    // alone (DESIGN 1051: 1 s in a program) given the test's net for the
    // guard's life: a stylesheet's kind is told by the daemon's records,
    // which come seconds late under load, never taken for none
    struct NoteWaitIsTheNet {
        int64_t before = http::detail::live_reload_note_wait_ms.load();
        NoteWaitIsTheNet() noexcept {
            http::detail::live_reload_note_wait_ms = 60000;
        }
        NoteWaitIsTheNet(const NoteWaitIsTheNet&) = delete;
        NoteWaitIsTheNet& operator=(const NoteWaitIsTheNet&) = delete;
        ~NoteWaitIsTheNet() {
            http::detail::live_reload_note_wait_ms = before;
        }
    };
}

TEST(HttpLiveReload_Tests, AChangeIsAnEvent) {
    const NoteWaitIsTheNet net;
    sgcl_test::TempDir dir("sgcl-live");
    std::filesystem::create_directories(dir / "static");
    http::live_reload lr({.watch = {sgcl::string((dir / "static").string())}, .coalesce = std::chrono::milliseconds(20)});
    http::server s;
    s.use(lr);
    http::test_server ts(s);
    auto c = ts.client();
    auto res = c.get(ts.url() + "/__sgcl/live");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 200);
    EXPECT_EQ(res->header("Content-Type"), "text/event-stream");
    http::event_reader events(*res);
    // a page's file written: "reload"
    std::ofstream(dir / "static" / "page.html") << "<p>new</p>";
    auto first = events.next();
    ASSERT_TRUE(first && *first);
    EXPECT_EQ((*first)->type, "reload");
    // a stylesheet alone: "css"
    std::ofstream(dir / "static" / "site.css") << "p{color:red}";
    auto second = events.next();
    ASSERT_TRUE(second && *second);
    EXPECT_EQ((*second)->type, "css");
    EXPECT_GE(lr.changes(), 2u);
}

#if defined(__APPLE__)
// DESIGN 1051: a stylesheet saved (renamed into place) while FSEvents' daemon
// delivers nothing (io::detail::watch_fsevents_held drops every batch): the
// directory's kqueue note wakes the watch with no path, live_reload waits
// past its window for the daemon's records (1 s), none come, and the change
// is the page's, "reload", not left until the daemon speaks. On the old code
// no event came at all (FSEvents its only wake)
TEST(HttpLiveReload_Tests, AStylesheetWokenByTheNoteAloneReloadsThePage) {
    sgcl_test::TempDir dir("sgcl-live-note");
    std::filesystem::create_directories(dir / "static");
    http::live_reload lr({.watch = {sgcl::string((dir / "static").string())}, .coalesce = std::chrono::milliseconds(20)});
    http::server s;
    s.use(lr);
    http::test_server ts(s);
    auto c = ts.client();
    auto res = c.get(ts.url() + "/__sgcl/live");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 200);
    http::event_reader events(*res);
    struct Held {
        Held() noexcept {
            sgcl::io::detail::watch_fsevents_held = true;
        }
        Held(const Held&) = delete;
        Held& operator=(const Held&) = delete;
        ~Held() {
            sgcl::io::detail::watch_fsevents_held = false;
        }
    } held;
    const uint64_t wakes = sgcl::io::detail::watch_note_wakes.load();
    std::ofstream(dir / "static" / ".site.css.part") << "p{color:red}";
    std::filesystem::rename(dir / "static" / ".site.css.part", dir / "static" / "site.css");
    // the change published, waited for with the hang net (the stream's own
    // read would wait for good: its comments every 15 s keep it open)
    ASSERT_TRUE(test_wait::eventually([&] { return lr.changes() >= 1; })) << "note wakes " << sgcl::io::detail::watch_note_wakes.load() - wakes;
    auto first = events.next();
    ASSERT_TRUE(first && *first);
    EXPECT_EQ((*first)->type, "reload");
    EXPECT_GT(sgcl::io::detail::watch_note_wakes.load(), wakes);
}
#endif

TEST(HttpLiveReload_Tests, AtMost64Streams) {
    http::live_reload lr({.watch = {}});
    http::server s;
    s.use(lr);
    http::test_server ts(s);
    auto c = ts.client();
    vector<http::response> open;   // sgcl::vector: a handle in a std container is not seen by the collector
    for (int i = 0; i < 64; ++i) {
        auto r = c.get(ts.url() + "/__sgcl/live");
        ASSERT_TRUE(r);
        ASSERT_EQ(r->status(), 200);
        open.push_back(*r);
    }
    auto refused = c.get(ts.url() + "/__sgcl/live");
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->status(), 503);
    (void)refused->text();
    for (auto& r : open) {
        r.close();
    }
    ts.close_client_connections();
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
}

// The watches held the system's descriptors until the collector swept the
// state (RULES 3.13). close() ends them: their descriptors given back, the
// open event stream ended, later requests passed on untouched (no script,
// the endpoint the next handler's). On 00ffad52c live_reload has no close().
// The runtime is warmed first (DESIGN 1082 D, tests/common/runtime_warm.h since 1085): run alone, the test counted
// the runtime's own descriptors, opened by its first use inside the test and
// kept for the process, as the watches' (5 open, 3 before; lsof: two
// KQUEUE); in the program's order an earlier test had opened them
TEST(HttpLiveReload_Tests, CloseEndsTheWatchesAndTheStreams) {
    sgcl_test::TempDir dir("sgcl-live-close");
    for (const char* d : {"a", "b", "c"}) {
        std::filesystem::create_directories(dir / d);
    }
    sgcl_test::warm_the_runtime();
    const int before = open_descriptors();
    http::live_reload lr({.watch = {sgcl::string((dir / "a").string()), sgcl::string((dir / "b").string()), sgcl::string((dir / "c").string())}});
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() > before; }));   // the watches' own
    http::server s = with(lr);
    http::test_server ts(s);
    auto c = ts.client();
    auto res = c.get(ts.url() + "/__sgcl/live");
    ASSERT_TRUE(res);
    ASSERT_EQ(res->status(), 200);
    http::event_reader events(*res);
    lr.close();
    auto end = events.next();   // the stream ended: its end, no event
    ASSERT_TRUE(end);
    EXPECT_FALSE(*end);
    res->close();
    ts.close_client_connections();
    EXPECT_NE(page(s).find("</p></BODY>"), std::string::npos);
    EXPECT_EQ(page(s).find("<script"), std::string::npos);   // no script after close
    lr.close();   // again: nothing
    ts.close();
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
}

namespace {
    bool refuse_start(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// DESIGN 1082 D: close() ends both the watches and the streams whatever its
// stop does. With the workers stopped (every ready task run to its wait: the
// watch's task waits on its stop, the stream's on the changes) and their
// start refused, the stop's wake of the watch's task throws
// (std::system_error, the stop recorded first): close() rethrows it, as its
// page says, but closes the changes too, so the open event stream ends once
// the workers run again, and the watch's descriptors with it; a second call
// does nothing. On the old code the throw skipped the changes' close: the
// stream waited for good (its end not come within the 30 s net)
TEST(HttpLiveReload_Tests, ACloseWhoseStopThrowsEndsTheStreamsToo) {
    sgcl_test::TempDir dir("sgcl-live-close-throws");
    std::filesystem::create_directories(dir / "a");
    sgcl_test::warm_the_runtime();
    const int before = open_descriptors();
    http::live_reload lr({.watch = {sgcl::string((dir / "a").string())}});
    http::server s = with(lr);
    http::test_server ts(s);
    auto c = ts.client();
    auto res = c.get(ts.url() + "/__sgcl/live");
    ASSERT_TRUE(res);
    ASSERT_EQ(res->status(), 200);
    http::event_reader events(*res);
    sgcl::async::scheduler::stop();
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        lr.close();
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1) << "the stop's wake did not throw: the test's premise";
    lr.close();   // again: nothing, no throw
    (void)sgcl::async::scheduler::workers();   // the woken tasks run
    auto end = async::spawn(events.async_next());
    EXPECT_TRUE(test_wait::eventually([&] { return end.done(); })) << "the stream did not end: the changes left open";
    res->close();   // ends the read on the old code
    auto last = end.wait();
    ASSERT_TRUE(last) << text(last.error().message());
    EXPECT_FALSE(*last);   // the stream's end, no event
    EXPECT_EQ(page(s).find("<script"), std::string::npos);   // closed: passed on
    ts.close_client_connections();
    ts.close();
    EXPECT_TRUE(test_wait::eventually([&] { return open_descriptors() <= before; })) << open_descriptors() << " open, " << before << " before";
}

#if defined(__APPLE__)
namespace {
    // The descriptors of the process open on the directory `p` (its
    // device and inode), by number: a watch's notes and FSEvents' root
    std::vector<int> descriptor_numbers_of(const std::string& p) {
        std::vector<int> out;
        struct stat want;
        if (::stat(p.c_str(), &want) != 0) {
            return out;
        }
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino) {
                out.push_back(fd);
            }
        }
        return out;
    }

    int descriptors_of(const std::string& p) {
        return int(descriptor_numbers_of(p).size());
    }

    std::string real_path(const std::string& p) {
        char real[PATH_MAX];
        return ::realpath(p.c_str(), real) ? std::string(real) : p;
    }

    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    // The directory whose notes' refresh (io::detail::watch_notes_listed,
    // run inside the start of its watch) stops the workers and refuses
    // their next start, so that its watch's async::go throws: written only
    // while the hook is not installed
    std::string refuse_at;

    // The descriptors open on that directory when its listing has ended:
    // its FSEvents stream has started and its note is not open yet, the
    // listing's own descriptor closed, so they are the framework's alone
    // (kFSEventStreamCreateFlagWatchRoot's descriptor on the root)
    std::vector<int> framework_at_listing;

    // The hook runs inside the refresh's park: the workers are stopped by
    // a plain thread of its own, joined (scheduler::stop() parks, and a
    // park inside a park is refused in a build with assertions)
    void refuse_when_listed(const char* listed) {
        if (refuse_at == listed) {
            framework_at_listing = descriptor_numbers_of(listed);
            std::thread([] { sgcl::async::scheduler::stop(); }).join();
            sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
        }
    }
}

// RULES 3.13 (DESIGN 1070 F6, D1): a constructor whose start fails for a
// later directory (its watch's async::go refused: the workers stopped, from
// the third directory's notes refresh, once the first two directories'
// watches had started) ends the watches it had started: their stop
// requested at the throw, so their notes are let go of when the workers run
// them again. Two started watches: the stop's wake of the first throws, and
// the stop goes on to the second (D1). The collector is held paused for
// the test, so nothing comes from the state's collection: on the old code
// the started watches went on until the collector swept the state; with
// F6 alone (one stop that ended at its first throw) the first directory's
// went on. What the library opened for the third directory (its note) is
// closed at the throw, counted by number; its FSEvents stream is released
// at the throw, and the framework closes its own descriptor on the root
// (WatchRoot's) on its queue shortly after: 150-350 us at load 13 in a
// probe of plain CoreServices, never by the time the release returned
// (DESIGN 1107 F3), so that one is waited for, with the workers still
// stopped, so that nothing of the library's closes it
TEST(HttpLiveReload_Tests, AConstructorWhoseStartFailsEndsTheWatchesItStarted) {
    sgcl_test::TempDir dir("sgcl-live-unstarted");
    for (const char* d : {"a", "b", "c"}) {
        std::filesystem::create_directories(dir / d);
    }
    const std::string a = real_path((dir / "a").string());
    const std::string b = real_path((dir / "b").string());
    const std::string c = real_path((dir / "c").string());
    auto [paused, live] = sgcl::collector::get_live_objects();   // no collection until the test ends
    live.clear();
    refuse_at = c;
    framework_at_listing.clear();
    sgcl::io::detail::watch_notes_listed.store(&refuse_when_listed);
    int threw = 0;
    off_frame([&] {
        try {
            http::live_reload lr({.watch = {sgcl::string(a), sgcl::string(b), sgcl::string(c)}});
        } catch (const std::system_error&) {
            ++threw;
        }
    });
    sgcl::io::detail::watch_notes_listed.store(nullptr);
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_LE(framework_at_listing.size(), 1u) << "FSEvents' root descriptor while the stream runs";
    std::vector<int> own;   // what is open on the directory at the throw, the framework's one aside
    for (int fd : descriptor_numbers_of(c)) {
        if (std::find(framework_at_listing.begin(), framework_at_listing.end(), fd) == framework_at_listing.end()) {
            own.push_back(fd);
        }
    }
    EXPECT_TRUE(own.empty()) << own.size() << " descriptors of the library's on the third directory at its throw (F2)";
    EXPECT_TRUE(test_wait::eventually([&] { return descriptors_of(c) == 0; }))
        << "the framework's descriptor on the third directory, the workers stopped: " << descriptors_of(c);
    (void)sgcl::async::scheduler::workers();   // the started watches run again: stopped, they let go of their notes
    EXPECT_TRUE(test_wait::eventually([&] { return descriptors_of(a) == 0 && descriptors_of(b) == 0 && descriptors_of(c) == 0; }))
        << "the directories' descriptors " << descriptors_of(a) << ", " << descriptors_of(b) << ", " << descriptors_of(c);
}
#endif

// The handle protocol (RULES 4 "Shape of types"): copies are one handle,
// == by the state; and a cycle through a callable the state keeps does not
// apply here (the watches take no callable of the program's): the cycle
// test is a program object holding the handle and reached from nothing
TEST(HttpLiveReload_Tests, AHandle) {
    static_assert(req::handle<http::live_reload>);
    http::live_reload a({.watch = {}});
    http::live_reload b = a;
    http::live_reload other({.watch = {}});
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == other);
    a.close();
    other.close();
}

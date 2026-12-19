//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::watch: the changes of a directory, its tree, a file, with real files of
// this machine (FSEvents on macOS): created, modified, removed, renamed, the
// attributes, the coalescing of a path's events, the paths given back under
// the path named (macOS's temporary directory is a link, /var into
// /private/var), the stop, the channel closed by its receiver, the errors.
// Audit io-slog 10: a batch of records merged in time linear in its size.
// fix-watch-load: events the system dropped (or past the records' cap) are
// found by a rescan and sent, then the overflow; the snapshot it compares
// with, its order, its fold of what the program was told, its scan.
#include <sgcl/async/select.h>
#include <sgcl/async/timeout.h>
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/io/fsevents_net.h>
#include <src/io/watch_snapshot.h>
#include <tests/common/deep_tree.h>
#include <tests/common/small_stack.h>

#include <algorithm>
#include <chrono>
#include <fcntl.h>
#include <map>
#include <set>
#include <unistd.h>
#include <string>
#include <thread>

namespace {
    namespace io = sgcl::io;
    using namespace std::chrono_literals;
    using sgcl::string;

    // The net against a hang of a wait for the system's events, 300 s, and
    // its derivation: tests/io/fsevents_net.h (shared with watch_text_files'
    // test)
    using sgcl_test::FsEventsNet;

    // The one net of a test's waits for the system's events: FsEventsNet
    // from before the test's first action, the first wait taking what it
    // needs, the later ones what is left (each still has one round of a
    // second, for an event already on its way). A net per wait added up past
    // the tests' watchdog (tests/common/watchdog.h: 10 min in Release, 30
    // under ASan, 40 under TSan, against a net of 300 s, 1 200 under a
    // sanitizer): six waits of ADirectorysEntries, 1 800 s, were aborted at
    // 10 min while FSEvents' daemon was behind (DESIGN 1034). With one net a
    // test whose stream gets nothing ends after it and the library's own nets
    // (ends: 60 s). The net also takes the count of the batches the system
    // has handed to the process's watches (io::detail::watch_deliveries: on
    // macOS FSEvents' callbacks, counted at their entry before anything of
    // the library's; on Linux the task's reads of inotify), so that a failed
    // wait counts what came since the test's first action, a batch delivered
    // before the wait began included (review D1: counted from the wait's
    // start, a batch the library got and lost while the test still made its
    // files was told as the daemon's silence). Made before the first action
    struct SystemNet {
        std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() + FsEventsNet;
        uint64_t delivered = io::detail::watch_deliveries.load();   // the batches before the test's first action
    };

    std::string batches(uint64_t n) {
        return std::to_string(n) + (n == 1 ? " batch" : " batches");
    }

    // Why a wait begun at `began`, with `before` batches delivered then,
    // ended without its event: the channel closed, or the test's net used up
    // after the time this wait had of it; then what the system delivered
    // since the net (the test's first action) and during the wait. The
    // system's side is named only when nothing came since the first action,
    // in words that do not blame its daemon alone: a stream that never
    // started gives the same nothing
    std::string why_not(const SystemNet& net, std::chrono::steady_clock::time_point began, uint64_t before, bool closed) {
        const auto waited = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - began).count();
        const uint64_t now = io::detail::watch_deliveries.load();
        std::string out = closed ? "[the channel closed after " + std::to_string(waited) + " s"
                                 : "[the test's net of " + std::to_string(FsEventsNet.count()) + " s used up, this wait's part "
                                       + std::to_string(waited) + " s";
        if (now == net.delivered) {
#if defined(__linux__)
            out += ": nothing read from inotify since the test's first action: the system's side (the kernel) or the task's wake";
#else
            out += ": no batch delivered to the process's watches since the test's first action: the system's side (FSEvents' daemon "
                   "behind) or a stream that never started";
#endif
        } else {
            out += ": the system delivered " + batches(now - net.delivered) + " to the process's watches since the test's first action, "
                 + std::to_string(now - before) + " during this wait";
        }
        return out + "]";
    }

    // The events until one for `path` with `op`, kept in `seen` (on a
    // failure with why_not's line); `net` is a net against a hang, not a
    // bound on FSEvents' latency, which is best effort and grows with the
    // machine's load. Each wait is a select of a receive and a second's
    // timeout: a receive that lost to the time is cancelled with its select.
    // It was a task raced by with_timeout, whose loser runs on
    // (async/timeout.h): under load, with events more than a second apart,
    // every timed-out receive stayed waiting on the channel and took the next
    // event for nobody, and the test saw none
    bool wait_for(sgcl::async::channel<io::watch_event>& changes, const std::string& path, io::watch_op op, std::string& seen,
                  const SystemNet& net) {
        const auto began = std::chrono::steady_clock::now();
        const uint64_t before = io::detail::watch_deliveries.load();
        bool found = false;
        bool closed = false;
        bool first = true;
        while (!found && !closed && (first || std::chrono::steady_clock::now() < net.until)) {
            first = false;
            (void)sgcl::async::select(
                changes.on_receive([&](sgcl::optional<io::watch_event> e) {
                    if (!e) {
                        closed = true;
                        return;
                    }
                    seen += std::string(e->path.as_string_view()) + " " + std::to_string(int(e->ops)) + "\n";
                    found = e->path.as_string_view() == path && (e->ops & op);
                }),
                sgcl::async::timeout(1 * sgcl::second, [] {}))
                .wait();
        }
        if (!found) {
            seen += why_not(net, began, before, closed) + "\n";
        }
        return found;
    }

    // Whether the channel ends, closed, within `most` (a net against a
    // hang): the events still on their way before the close are taken and
    // passed over (a stop ends the channel; what the system delivered
    // before it may come first, later under load)
    bool ends(sgcl::async::channel<io::watch_event>& changes, std::chrono::seconds most = 60s) {
        auto deadline = std::chrono::steady_clock::now() + most;
        bool closed = false;
        while (!closed && std::chrono::steady_clock::now() < deadline) {
            (void)sgcl::async::select(changes.on_receive([&](sgcl::optional<io::watch_event> e) { closed = !e; }),
                                      sgcl::async::timeout(1 * sgcl::second, [] {}))
                .wait();
        }
        return closed;
    }

    // Whatever comes within `d`
    std::vector<std::pair<std::string, int>> drain(sgcl::async::channel<io::watch_event>& changes, std::chrono::milliseconds d) {
        std::vector<std::pair<std::string, int>> out;
        auto deadline = std::chrono::steady_clock::now() + d;
        while (std::chrono::steady_clock::now() < deadline) {
            if (auto e = changes.try_receive()) {
                out.push_back({std::string(e->path.as_string_view()), int(e->ops)});
            } else {
                std::this_thread::sleep_for(5ms);
            }
        }
        return out;
    }

    struct IoWatch_Tests : testing::Test {
        std::string _dir;   // as io names it: $TMPDIR, a link on macOS

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-watch-*").value().str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        std::string at(const std::string& name) const {
            return _dir + "/" + name;
        }
    };
}

TEST_F(IoWatch_Tests, ADirectorysEntries) {
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {.coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes) << changes.error().message();
    std::string seen;
    const SystemNet net;   // the six waits' one net
    ASSERT_TRUE(io::write_file(string(at("a.txt")), "one"));
    EXPECT_TRUE(wait_for(*changes, at("a.txt"), io::watch_op::created, seen, net)) << seen;
    std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(io::append_file(string(at("a.txt")), "two"));
    EXPECT_TRUE(wait_for(*changes, at("a.txt"), io::watch_op::modified, seen, net)) << seen;
    ASSERT_TRUE(io::chmod(string(at("a.txt")), io::permissions(0600)));
    EXPECT_TRUE(wait_for(*changes, at("a.txt"), io::watch_op::attribute, seen, net)) << seen;
    ASSERT_TRUE(io::rename(string(at("a.txt")), string(at("b.txt"))));
    EXPECT_TRUE(wait_for(*changes, at("b.txt"), io::watch_op::renamed, seen, net)) << seen;
    ASSERT_TRUE(io::remove(string(at("b.txt"))));
    EXPECT_TRUE(wait_for(*changes, at("b.txt"), io::watch_op::removed, seen, net)) << seen;
    ASSERT_TRUE(io::mkdir(string(at("sub"))));
    seen.clear();
    EXPECT_TRUE(wait_for(*changes, at("sub"), io::watch_op::created, seen, net)) << seen;
    // a directory's entry says it is one
    EXPECT_NE(seen.find(at("sub")), std::string::npos);
    // not recursive: an entry of sub is not this watch's
    ASSERT_TRUE(io::write_file(string(at("sub/deep.txt")), "x"));
    for (auto& [path, ops] : drain(*changes, 300ms)) {
        EXPECT_NE(path, at("sub/deep.txt"));
    }
    stop.request_stop();
    EXPECT_TRUE(ends(*changes));
}

// An event that comes more than a second after the change: FSEvents holds
// it for its latency, the coalescing interval, here 1.5 s, as a loaded
// machine delays every event (the tests after FiftyThousandFiles waited
// past 10 s for theirs). The helper's receive that timed out a second in
// is not left on the channel to take it
TEST_F(IoWatch_Tests, AnEventLaterThanASecond) {
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {.coalesce = 1500 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes) << changes.error().message();
    std::string seen;
    const SystemNet net;
    ASSERT_TRUE(io::write_file(string(at("late.txt")), "x"));
    EXPECT_TRUE(wait_for(*changes, at("late.txt"), io::watch_op::created, seen, net)) << seen;
    stop.request_stop();
    EXPECT_TRUE(ends(*changes));
}

TEST_F(IoWatch_Tests, ATree) {
    ASSERT_TRUE(io::mkdir_all(string(at("x/y"))));
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {.recursive = true, .coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes);
    std::string seen;
    const SystemNet net;   // the two waits' one net
    ASSERT_TRUE(io::write_file(string(at("x/y/z.txt")), "deep"));
    EXPECT_TRUE(wait_for(*changes, at("x/y/z.txt"), io::watch_op::created, seen, net)) << seen;
    ASSERT_TRUE(io::mkdir_all(string(at("new/dir"))));
    ASSERT_TRUE(io::write_file(string(at("new/dir/f")), ""));
    EXPECT_TRUE(wait_for(*changes, at("new/dir/f"), io::watch_op::created, seen, net)) << seen;   // a directory made after the start
    stop.request_stop();
}

TEST_F(IoWatch_Tests, AFile) {
    ASSERT_TRUE(io::write_file(string(at("watched.txt")), "v1"));
    ASSERT_TRUE(io::write_file(string(at("other.txt")), "v1"));
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(at("watched.txt")), {.coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes) << changes.error().message();
    std::this_thread::sleep_for(50ms);
    const SystemNet net;   // the two waits' one net, from before the first change
    ASSERT_TRUE(io::append_file(string(at("other.txt")), "v2"));
    ASSERT_TRUE(io::append_file(string(at("watched.txt")), "v2"));
    std::string seen;
    EXPECT_TRUE(wait_for(*changes, at("watched.txt"), io::watch_op::modified, seen, net)) << seen;
    EXPECT_EQ(seen.find("other.txt"), std::string::npos) << seen;
    for (auto& [path, ops] : drain(*changes, 200ms)) {
        EXPECT_EQ(path, at("watched.txt"));
    }
    ASSERT_TRUE(io::remove(string(at("watched.txt"))));
    EXPECT_TRUE(wait_for(*changes, at("watched.txt"), io::watch_op::removed, seen, net)) << seen;
    stop.request_stop();
}

TEST_F(IoWatch_Tests, TheEventsOfAPathCoalesced) {
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {.coalesce = 300 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes);
    const SystemNet net;
    for (int i : sgcl::range(20)) {
        ASSERT_TRUE(io::append_file(string(at("burst.txt")), string(std::to_string(i))));
    }
    std::string seen;
    ASSERT_TRUE(wait_for(*changes, at("burst.txt"), io::watch_op::modified, seen, net)) << seen;
    auto rest = drain(*changes, 700ms);
    size_t events = 1 + rest.size();
    EXPECT_LE(events, 4u) << seen;   // twenty writes, a few events at most
    stop.request_stop();
}

TEST_F(IoWatch_Tests, TheChannelClosedByItsReceiver) {
    auto changes = io::watch(string(_dir), {.coalesce = 10 * sgcl::millisecond});   // no stop
    ASSERT_TRUE(changes);
    changes->close();
    ASSERT_TRUE(io::write_file(string(at("after.txt")), "x"));   // the next change ends the watch
    // waited for with a hang net, not after a sleep of 300 ms (the flag is
    // the receiver's own close, set already; the watch's end behind it is
    // not something the test can see)
    EXPECT_TRUE(test_wait::eventually([&] { return changes->closed(); }));
}

TEST_F(IoWatch_Tests, ThePathsAsNamed) {
    // a path with a trailing separator and a link in it ($TMPDIR on macOS)
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir + "/"), {.coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes);
    const SystemNet net;
    ASSERT_TRUE(io::write_file(string(at("named.txt")), "x"));
    std::string seen;
    EXPECT_TRUE(wait_for(*changes, at("named.txt"), io::watch_op::created, seen, net)) << seen;
    stop.request_stop();
}

TEST_F(IoWatch_Tests, TheDirectoryRemoved) {
    ASSERT_TRUE(io::mkdir(string(at("gone"))));
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(at("gone")), {.coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes);
    const SystemNet net;
    std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(io::remove(string(at("gone"))));
    std::string seen;
    EXPECT_TRUE(wait_for(*changes, at("gone"), io::watch_op::removed, seen, net)) << seen;
    stop.request_stop();
}

TEST_F(IoWatch_Tests, Errors) {
    auto missing = io::watch(string(at("missing")));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "watch");
    // a stop requested before the first event ends it at once
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {}, stop.token());
    ASSERT_TRUE(changes);
    stop.request_stop();
    EXPECT_TRUE(ends(*changes));
}

namespace {
    sgcl::async::task<std::string> watch_in_a_task(string dir) {
        sgcl::async::stop_source stop;
        auto changes = io::watch(dir, {.coalesce = 10 * sgcl::millisecond}, stop.token());
        if (!changes) {
            co_return "watch failed";
        }
        (void)co_await io::async_write_file(dir + "/task.txt", string("x"));
        std::string out;
        while (auto e = co_await changes->receive()) {
            if (e->path.as_string_view().ends_with("/task.txt")) {
                out = "created " + std::to_string((e->ops & io::watch_op::created) ? 1 : 0);
                break;
            }
        }
        stop.request_stop();
        co_return out;
    }
}

TEST_F(IoWatch_Tests, FromATask) {
    // a net against a hang (FsEventsNet): FSEvents' latency grows with the load
    auto t = sgcl::async::spawn(sgcl::async::with_timeout(watch_in_a_task(string(_dir)), int64_t(FsEventsNet.count()) * sgcl::second));
    auto& r = t.wait();
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, "created 1");
}

// Audit io-slog 10: the records of a batch merged by a keyed index, not by a
// scan of the paths merged so far (65536 records were 2·10^9 compares): the
// time linear in the batch; a path's records merged in the order of their
// first, none merged without coalescing, a record outside dropped
TEST(IoWatch_Merge, LinearInTheBatch) {
    using sgcl::io::detail::WatchRecord;
    auto path_of = [](const WatchRecord& r) { return r.path; };
    EXPECT_LINEAR([](size_t n) {
        std::vector<WatchRecord> records;
        records.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            records.push_back(WatchRecord{"/watched/dir/file-" + std::to_string(i), uint8_t(io::watch_op::created), false});
        }
        return records;
    }, [&](std::vector<WatchRecord>& records) {
        return sgcl::io::detail::merge_watch_records(records, path_of, true).size();
    }, linearity::Options{.n = 4096, .max_n = 65536});

    std::vector<WatchRecord> records = {
        {"/a", uint8_t(io::watch_op::created), false},
        {"/b", uint8_t(io::watch_op::created), true},
        {"", uint8_t(io::watch_op::created), false},   // outside what is watched
        {"/a", uint8_t(io::watch_op::modified), false},
        {"/b", uint8_t(io::watch_op::removed), false},
        {"/c", uint8_t(io::watch_op::modified), false},
    };
    auto merged = sgcl::io::detail::merge_watch_records(records, path_of, true);
    ASSERT_EQ(merged.size(), 3u);
    EXPECT_EQ(merged[0].path, "/a");
    EXPECT_EQ(merged[0].ops, uint8_t(io::watch_op::created | io::watch_op::modified));
    EXPECT_FALSE(merged[0].dir);
    EXPECT_EQ(merged[1].path, "/b");
    EXPECT_EQ(merged[1].ops, uint8_t(io::watch_op::created | io::watch_op::removed));
    EXPECT_TRUE(merged[1].dir);
    EXPECT_EQ(merged[2].path, "/c");
    auto plain = sgcl::io::detail::merge_watch_records(records, path_of, false);
    ASSERT_EQ(plain.size(), 5u);   // without coalescing every record, the one outside dropped
    EXPECT_EQ(plain[3].path, "/b");
    std::vector<WatchRecord> none;
    EXPECT_TRUE(sgcl::io::detail::merge_watch_records(none, path_of, true).empty());
    // more paths than the index scans before it makes its table: 40 paths, each twice
    std::vector<WatchRecord> many;
    for (int round : sgcl::range(2)) {
        for (int i : sgcl::range(40)) {
            many.push_back(WatchRecord{"/p" + std::to_string(i), uint8_t(round == 0 ? io::watch_op::created : io::watch_op::modified), false});
        }
    }
    auto both = sgcl::io::detail::merge_watch_records(many, path_of, true);
    ASSERT_EQ(both.size(), 40u);
    for (int i : sgcl::range(40)) {
        EXPECT_EQ(both[i].path, "/p" + std::to_string(i));
        EXPECT_EQ(both[i].ops, uint8_t(io::watch_op::created | io::watch_op::modified));
    }
}

namespace {
    // The events by path, each event's ops, and the paths of the overflows
    struct Seen {
        std::map<std::string, std::vector<int>> ops;
        std::vector<std::string> overflows;
        size_t events = 0;
        std::string first;   // the first path delivered
        std::string why;     // why the last collect failed (why_not), empty after one that did not

        bool any(const std::string& path, io::watch_op op) const {
            auto it = ops.find(path);
            if (it == ops.end()) {
                return false;
            }
            for (int o : it->second) {
                if (o & int(op)) {
                    return true;
                }
            }
            return false;
        }

        // the last event of the path has `op`
        bool last(const std::string& path, io::watch_op op) const {
            auto it = ops.find(path);
            return it != ops.end() && (it->second.back() & int(op));
        }
    };

    // The events until done(seen), under the test's one net (SystemNet), a
    // net against a hang only. Not a bound on the delivery: under load
    // FSEvents' daemon gives a few hundred events a second (16 burners:
    // ~370, gaps of 0.5 to 1 s, 50 000 created over 40 s), slow but going
    // on. Its own nets were FsEventsNet with no event and twice it in all:
    // twice it alone is the watchdog's 10 min in Release, and a test's
    // collects added up past it; the test's one net holds both (the one with
    // no event is never shorter than what is left of it). On a failure
    // seen.why says why (why_not)
    template<class Done>
    bool collect(sgcl::async::channel<io::watch_event>& changes, Seen& seen, const SystemNet& net, Done done) {
        const auto began = std::chrono::steady_clock::now();
        const uint64_t before = io::detail::watch_deliveries.load();
        seen.why.clear();
        bool closed = false;
        bool first = true;
        while (!done(seen) && !closed && (first || std::chrono::steady_clock::now() < net.until)) {
            first = false;
            (void)sgcl::async::select(
                changes.on_receive([&](sgcl::optional<io::watch_event> e) {
                    if (!e) {
                        closed = true;
                        return;
                    }
                    if (seen.events++ == 0) {
                        seen.first = std::string(e->path.as_string_view());
                    }
                    if (e->ops & io::watch_op::overflow) {
                        seen.overflows.push_back(std::string(e->path.as_string_view()));
                    } else {
                        seen.ops[std::string(e->path.as_string_view())].push_back(int(e->ops));
                    }
                }),
                sgcl::async::timeout(1 * sgcl::second, [] {}))
                .wait();
        }
        const bool all = done(seen);
        if (!all) {
            seen.why = why_not(net, began, before, closed);
        }
        return all;
    }

    std::string describe(const Seen& seen) {
        std::string out = (seen.why.empty() ? "" : seen.why + " ") + std::to_string(seen.events) + " events, overflows:";
        for (auto& o : seen.overflows) {
            out += " '" + o + "'";
        }
        size_t shown = 0;
        for (auto& [path, ops] : seen.ops) {
            if (++shown > 40) {
                out += "\n...";
                break;
            }
            out += "\n" + path;
            for (int o : ops) {
                out += " " + std::to_string(o);
            }
        }
        return out;
    }
}

// review D1 of DESIGN 1034: what a failed wait says, every branch, with no
// daemon: wait_for and collect over a channel nobody sends to, under a net
// of two seconds, the delivery count moved by the test (a batch the system
// handed to the process's watches). Nothing since the net: the system's
// side, named without blaming its daemon alone. A batch between the net and
// the wait (the test's action delivered before its wait began): counted
// since the first action, none during the wait, the system not named. A
// batch during the wait: counted in both. A channel closed: said. On
// 846971f14 the count began at the wait: the batch before it was not seen
// and the daemon was named
TEST(IoWatch_Net, AFailedWaitCountsWhatTheSystemDeliveredSinceTheFirstAction) {
    auto& deliveries = io::detail::watch_deliveries;
    sgcl::async::channel<io::watch_event> quiet(1);   // nobody sends
    const std::string side = "the system's side";
    const std::string first = "since the test's first action";
    auto two_seconds = [] {
        SystemNet net;
        net.until = std::chrono::steady_clock::now() + 2s;
        return net;
    };
    {
        const SystemNet net = two_seconds();
        std::string seen;
        EXPECT_FALSE(wait_for(quiet, "/nothing", io::watch_op::created, seen, net));
        EXPECT_NE(seen.find("used up"), std::string::npos) << seen;
        EXPECT_NE(seen.find(side), std::string::npos) << seen;
        EXPECT_NE(seen.find(first), std::string::npos) << seen;
    }
    {
        const SystemNet net = two_seconds();
        deliveries.fetch_add(1);   // delivered before the wait began
        std::string seen;
        EXPECT_FALSE(wait_for(quiet, "/nothing", io::watch_op::created, seen, net));
        EXPECT_EQ(seen.find(side), std::string::npos) << seen;
        EXPECT_NE(seen.find("the system delivered 1 batch to the process's watches " + first + ", 0 during this wait"), std::string::npos) << seen;
    }
    {
        const SystemNet net = two_seconds();
        std::thread late([&] {
            std::this_thread::sleep_for(500ms);
            deliveries.fetch_add(1);   // delivered during the wait
        });
        std::string seen;
        EXPECT_FALSE(wait_for(quiet, "/nothing", io::watch_op::created, seen, net));
        late.join();
        EXPECT_EQ(seen.find(side), std::string::npos) << seen;
        EXPECT_NE(seen.find("the system delivered 1 batch to the process's watches " + first + ", 1 during this wait"), std::string::npos) << seen;
    }
    {
        const SystemNet net = two_seconds();
        Seen seen;
        EXPECT_FALSE(collect(quiet, seen, net, [](const Seen&) { return false; }));
        EXPECT_NE(seen.why.find(side), std::string::npos) << seen.why;
        EXPECT_EQ(describe(seen).find(seen.why), 0u) << describe(seen);
    }
    {
        const SystemNet net = two_seconds();
        deliveries.fetch_add(2);
        Seen seen;
        EXPECT_FALSE(collect(quiet, seen, net, [](const Seen&) { return false; }));
        EXPECT_EQ(seen.why.find(side), std::string::npos) << seen.why;
        EXPECT_NE(seen.why.find("the system delivered 2 batches to the process's watches " + first + ", 0 during this wait"), std::string::npos)
            << seen.why;
    }
    {
        sgcl::async::channel<io::watch_event> ended(1);
        ended.close();
        const SystemNet net = two_seconds();
        std::string seen;
        EXPECT_FALSE(wait_for(ended, "/nothing", io::watch_op::created, seen, net));
        EXPECT_NE(seen.find("[the channel closed after"), std::string::npos) << seen;
        Seen of_collect;
        EXPECT_FALSE(collect(ended, of_collect, net, [](const Seen&) { return false; }));
        EXPECT_NE(of_collect.why.find("[the channel closed after"), std::string::npos) << of_collect.why;
    }
}

// fix-watch-load: a watch whose every event is lost (its records' cap 0, as
// when the system's queue overflows each time) still gives the program every
// change, found by its rescans: created, modified (an append: the time and
// the size), attribute (a chmod: the ctime alone), removed (a file, and a
// directory with what was in it), a new directory's tree; the untouched
// entry never; each overflow names the watched path (the rescan done).
// Fails on the old code: an overflow and nothing else
TEST_F(IoWatch_Tests, EveryChangeFoundByTheRescan) {
    ASSERT_TRUE(io::write_file(string(at("grow.txt")), "one"));
    ASSERT_TRUE(io::write_file(string(at("gone.txt")), "x"));
    ASSERT_TRUE(io::write_file(string(at("mode.txt")), "x"));
    ASSERT_TRUE(io::write_file(string(at("keep.txt")), "x"));
    ASSERT_TRUE(io::mkdir_all(string(at("old/inner"))));
    ASSERT_TRUE(io::write_file(string(at("old/inner/deep.txt")), "x"));
    ASSERT_TRUE(io::chmod(string(at("mode.txt")), io::permissions(0644)));
    sgcl::async::stop_source stop;
    auto changes = sgcl::io::detail::watch_with(string(_dir), {.recursive = true, .coalesce = 10 * sgcl::millisecond}, stop.token(), 0);
    ASSERT_TRUE(changes) << changes.error().message();
    const SystemNet net;   // from before the first change
    for (int i : sgcl::range(100)) {
        ASSERT_TRUE(io::write_file(string(at("new" + std::to_string(i))), ""));
    }
    ASSERT_TRUE(io::append_file(string(at("grow.txt")), "two"));
    ASSERT_TRUE(io::remove(string(at("gone.txt"))));
    ASSERT_TRUE(io::chmod(string(at("mode.txt")), io::permissions(0600)));
    ASSERT_TRUE(io::remove_all(string(at("old"))));
    ASSERT_TRUE(io::mkdir_all(string(at("made/in"))));
    ASSERT_TRUE(io::write_file(string(at("made/in/f.txt")), "x"));
    Seen seen;
    const bool all = collect(*changes, seen, net, [&](const Seen& s) {
        for (int i : sgcl::range(100)) {
            if (!s.any(at("new" + std::to_string(i)), io::watch_op::created)) {
                return false;
            }
        }
        return s.any(at("grow.txt"), io::watch_op::modified) && s.last(at("gone.txt"), io::watch_op::removed)
            && s.any(at("mode.txt"), io::watch_op::attribute) && s.last(at("old"), io::watch_op::removed)
            && s.last(at("old/inner"), io::watch_op::removed) && s.last(at("old/inner/deep.txt"), io::watch_op::removed)
            && s.any(at("made"), io::watch_op::created) && s.any(at("made/in"), io::watch_op::created) && s.any(at("made/in/f.txt"), io::watch_op::created)
            && !s.overflows.empty();   // sent after the changes of its rescan
    });
    stop.request_stop();
    EXPECT_TRUE(all) << describe(seen);
    EXPECT_FALSE(seen.ops.count(at("keep.txt"))) << describe(seen);
    EXPECT_FALSE(seen.any(at("mode.txt"), io::watch_op::modified)) << "a chmod changes the ctime alone";
    EXPECT_FALSE(seen.overflows.empty());
    for (auto& o : seen.overflows) {
        EXPECT_EQ(o, _dir);
    }
    EXPECT_TRUE(ends(*changes));
}

// The same for a file watched, and a directory's entries alone (not
// recursive: what is made in a subdirectory is not this watch's)
TEST_F(IoWatch_Tests, AFileAndEntriesFoundByTheRescan) {
    ASSERT_TRUE(io::write_file(string(at("watched.txt")), "v1"));
    ASSERT_TRUE(io::mkdir(string(at("sub"))));
    sgcl::async::stop_source stop;
    auto file = sgcl::io::detail::watch_with(string(at("watched.txt")), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 0);
    ASSERT_TRUE(file);
    auto entries = sgcl::io::detail::watch_with(string(_dir), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 0);
    ASSERT_TRUE(entries);
    const SystemNet net;   // the three collects' one net, from before the first change
    ASSERT_TRUE(io::append_file(string(at("watched.txt")), "v2"));
    Seen of_file;
    EXPECT_TRUE(collect(*file, of_file, net, [&](const Seen& s) { return s.any(at("watched.txt"), io::watch_op::modified); })) << describe(of_file);
    ASSERT_TRUE(io::write_file(string(at("sub/deep.txt")), "x"));
    ASSERT_TRUE(io::write_file(string(at("top.txt")), "x"));
    ASSERT_TRUE(io::remove(string(at("watched.txt"))));
    EXPECT_TRUE(collect(*file, of_file, net, [&](const Seen& s) { return s.last(at("watched.txt"), io::watch_op::removed); })) << describe(of_file);
    for (auto& [path, ops] : of_file.ops) {
        EXPECT_EQ(path, at("watched.txt"));
    }
    for (auto& o : of_file.overflows) {
        EXPECT_EQ(o, at("watched.txt"));
    }
    Seen of_entries;
    EXPECT_TRUE(collect(*entries, of_entries, net, [&](const Seen& s) { return s.any(at("top.txt"), io::watch_op::created) && s.last(at("watched.txt"), io::watch_op::removed); }))
        << describe(of_entries);
    EXPECT_FALSE(of_entries.ops.count(at("sub/deep.txt"))) << describe(of_entries);
    stop.request_stop();
    EXPECT_TRUE(ends(*file));
    EXPECT_TRUE(ends(*entries));
}

// What load does, without a loaded machine: the system drops some events and
// says so (FSEvents' UserDropped, inotify's IN_Q_OVERFLOW), the events around
// them still come, so the rescan meets the paths the program was told folded
// into its snapshot. Every 7th record lost: every file made is delivered as
// created, every file removed as removed, each overflow naming the watched
// path. Fails on the old code: the dropped files never come
TEST_F(IoWatch_Tests, EventsTheSystemDropsFoundByTheRescan) {
    constexpr int Old = 200;
    constexpr int Made = 1000;
    for (int i : sgcl::range(Old)) {
        ASSERT_TRUE(io::write_file(string(at("old" + std::to_string(i))), "x"));
    }
    sgcl::async::stop_source stop;
    auto changes = sgcl::io::detail::watch_with(string(_dir), {.recursive = true, .coalesce = 10 * sgcl::millisecond}, stop.token(),
                                                sgcl::io::detail::WatchMaxRecords, 7);
    ASSERT_TRUE(changes) << changes.error().message();
    const SystemNet net;   // from before the first change
    for (int i : sgcl::range(Made)) {
        ASSERT_TRUE(io::write_file(string(at("new" + std::to_string(i))), ""));
    }
    for (int i : sgcl::range(Old)) {
        ASSERT_TRUE(io::remove(string(at("old" + std::to_string(i)))));
    }
    Seen seen;
    int created = 0;
    int removed = 0;
    const bool all = collect(*changes, seen, net, [&](const Seen& s) {
        for (; created < Made && s.any(at("new" + std::to_string(created)), io::watch_op::created); ++created) {
        }
        for (; removed < Old && s.last(at("old" + std::to_string(removed)), io::watch_op::removed); ++removed) {
        }
        return created == Made && removed == Old && !s.overflows.empty();
    });
    stop.request_stop();
    EXPECT_TRUE(all) << "created through new" << created << ", removed through old" << removed << "; " << describe(seen);
    for (auto& o : seen.overflows) {
        EXPECT_EQ(o, _dir);
    }
    EXPECT_TRUE(ends(*changes));
}

// A receiver that does not read for a while: the task holds 64 events in the
// channel, the records wait past their cap (64 here, 65536 in watch()) and
// are dropped; once it reads, every file made comes, those dropped found by
// the rescan, and an overflow naming the watched path. A second watch of the
// same directory, read all along, says when the system has delivered the
// last file (a marker made after them)
TEST_F(IoWatch_Tests, ASilentReceiverPastTheRecordsCap) {
    constexpr int Made = 2000;
    sgcl::async::stop_source stop;
    auto silent = sgcl::io::detail::watch_with(string(_dir), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 64);
    ASSERT_TRUE(silent) << silent.error().message();
    auto observer = io::watch(string(_dir), {.coalesce = 10 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(observer) << observer.error().message();
    const SystemNet net;   // the two collects' one net, from before the first change
    for (int i : sgcl::range(Made)) {
        ASSERT_TRUE(io::write_file(string(at("f" + std::to_string(i))), ""));
    }
    ASSERT_TRUE(io::write_file(string(at("marker")), ""));
    Seen marker;
    EXPECT_TRUE(collect(*observer, marker, net, [&](const Seen& s) { return s.any(at("marker"), io::watch_op::created); })) << describe(marker);
    Seen seen;
    int created = 0;
    const bool all = collect(*silent, seen, net, [&](const Seen& s) {
        for (; created < Made && s.any(at("f" + std::to_string(created)), io::watch_op::created); ++created) {
        }
        return created == Made && s.any(at("marker"), io::watch_op::created) && !s.overflows.empty();
    });
    stop.request_stop();
    EXPECT_TRUE(all) << "created through f" << created << "; " << describe(seen);
    for (auto& o : seen.overflows) {
        EXPECT_EQ(o, _dir);
    }
    EXPECT_TRUE(ends(*silent));
    EXPECT_TRUE(ends(*observer));
}

// Past the snapshot's budget (32 MB in watch(), 100 bytes here) the watch
// keeps none and cannot tell what changed: an overflow with no path, the
// program's to rescan, and nothing else; the same when the tree grows past
// the budget after the start (the first rescan's snapshot refused). The
// first change under small passes the budget alone (an entry is 40 bytes
// and its name, here 100), so whichever batch the system delivers first,
// its rescan lists more than the budget: a tree grown file by file was
// rescanned at the system's first batch, which under load came after two
// files (two entries and 3 bytes of names, 83, a snapshot kept, its files
// named: the stage close of 1103)
TEST_F(IoWatch_Tests, PastTheSnapshotsBudgetAnOverflowNamesNothing) {
    ASSERT_TRUE(io::mkdir(string(at("big"))));
    ASSERT_TRUE(io::mkdir(string(at("small"))));
    for (int i : sgcl::range(10)) {
        ASSERT_TRUE(io::write_file(string(at("big/f" + std::to_string(i))), ""));
    }
    sgcl::async::stop_source stop;
    auto big = sgcl::io::detail::watch_with(string(at("big")), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 0, 0, 100);
    ASSERT_TRUE(big);
    auto small = sgcl::io::detail::watch_with(string(at("small")), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 0, 0, 100);
    ASSERT_TRUE(small);
    const SystemNet net;   // the two collects' one net, from before the first change
    ASSERT_TRUE(io::write_file(string(at("big/new")), ""));
    ASSERT_TRUE(io::write_file(string(at("small/" + std::string(100, 'n'))), ""));
    for (int i : sgcl::range(10)) {
        ASSERT_TRUE(io::write_file(string(at("small/f" + std::to_string(i))), ""));
    }
    for (auto* changes : {&*big, &*small}) {
        Seen seen;
        EXPECT_TRUE(collect(*changes, seen, net, [](const Seen& s) { return !s.overflows.empty(); })) << describe(seen);
        EXPECT_TRUE(seen.ops.empty()) << describe(seen);
        for (auto& o : seen.overflows) {
            EXPECT_EQ(o, "");
        }
    }
    stop.request_stop();
    EXPECT_TRUE(ends(*big));
    EXPECT_TRUE(ends(*small));
}

// The watch without a listing (watch_unlisted: follow, watch_text_files,
// http::live_reload, which read again at any overflow): events lost (every
// one here, a records' cap of 0) come as an overflow with no path and
// nothing else, as before the rescan; nothing is listed to rescan. On macOS
// a kqueue note of the directory also wakes it (DESIGN 1051): such a wake
// comes as an event of no path and no op (io::detail::watch_note_wake),
// which names nothing either and is left out of what is checked
TEST_F(IoWatch_Tests, WithoutAListingALossIsAnOverflowNamingNothing) {
    ASSERT_TRUE(io::write_file(string(at("there.txt")), "x"));
    sgcl::async::stop_source stop;
    auto changes = sgcl::io::detail::watch_with(string(_dir), {.coalesce = 10 * sgcl::millisecond}, stop.token(), 0, 0, sgcl::io::detail::WatchSnapshotBudget, false);
    ASSERT_TRUE(changes);
    const SystemNet net;
    ASSERT_TRUE(io::write_file(string(at("new.txt")), "x"));
    ASSERT_TRUE(io::remove(string(at("there.txt"))));
    Seen seen;
    EXPECT_TRUE(collect(*changes, seen, net, [](const Seen& s) { return !s.overflows.empty(); })) << describe(seen);
    // the note's wakes: the path "" with no op
    if (auto wakes = seen.ops.find(""); wakes != seen.ops.end() && std::all_of(wakes->second.begin(), wakes->second.end(), [](int o) { return o == 0; })) {
        seen.ops.erase(wakes);
    }
    EXPECT_TRUE(seen.ops.empty()) << describe(seen);
    for (auto& o : seen.overflows) {
        EXPECT_EQ(o, "");
    }
    stop.request_stop();
    EXPECT_TRUE(ends(*changes));
}

namespace {
    namespace d = sgcl::io::detail;

    // A snapshot of the entries (path, type, flags, mtime, ctime, size),
    // sorted into the order of paths first
    struct Entry {
        std::string path;
        io::file_type type = io::file_type::regular;
        uint8_t flags = 0;
        int64_t mtime = 1;
        int64_t ctime = 1;
        uint64_t size = 0;
    };

    d::WatchSnapshot snapshot_of(std::vector<Entry> entries) {
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return d::watch_compare(a.path, b.path) < 0; });
        d::WatchBuilder b;
        for (auto& e : entries) {
            EXPECT_TRUE(b.add(e.path, uint8_t(e.type), e.flags, e.mtime, e.ctime, e.size)) << e.path;
        }
        return b.finish();
    }

    std::vector<std::string> paths_of(const d::WatchSnapshot& s) {
        std::vector<std::string> out;
        for (d::WatchCursor c(s); !c.done(); c.next()) {
            out.push_back(std::string(c.path()));
        }
        return out;
    }

    std::map<std::string, int> changes_of(const d::WatchSnapshot& before, const d::WatchSnapshot& now) {
        std::map<std::string, int> out;
        for (auto& r : d::watch_changes(before, now)) {
            EXPECT_TRUE(out.emplace(r.path, int(r.ops)).second) << "a path twice: " << r.path;
        }
        return out;
    }

    constexpr int C = int(io::watch_op::created);
    constexpr int M = int(io::watch_op::modified);
    constexpr int R = int(io::watch_op::removed);
    constexpr int A = int(io::watch_op::attribute);
    constexpr auto Dir = io::file_type::directory;
}

// The order of paths: component by component, '/' below every other byte,
// so a directory's entries come right after it, before its next sibling
TEST(IoWatch_Snapshot, TheOrderOfPaths) {
    EXPECT_EQ(d::watch_compare("a", "a"), 0);
    EXPECT_EQ(d::watch_compare("", "a"), -1);
    EXPECT_EQ(d::watch_compare("a", "a/x"), -1);
    EXPECT_EQ(d::watch_compare("a/x", "a-b"), -1);   // '-' (0x2D) is below '/' (0x2F) as bytes, not as paths
    EXPECT_EQ(d::watch_compare("a/zzz", "a0"), -1);
    EXPECT_EQ(d::watch_compare("ab", "a/c"), 1);
    EXPECT_EQ(d::watch_compare("a\xff", "a\x01"), 1);  // bytes unsigned
    // front coding: the paths come back whole, in order
    auto s = snapshot_of({{"a-b"}, {"a", Dir}, {"a/x"}, {"a/x2"}, {"b"}, {"a/y", Dir}, {"a/y/z"}});
    ASSERT_TRUE(s.valid);
    EXPECT_EQ(paths_of(s), (std::vector<std::string>{"a", "a/x", "a/x2", "a/y", "a/y/z", "a-b", "b"}));
    // out of order, or twice: refused
    d::WatchBuilder b;
    EXPECT_TRUE(b.add("b", 1, 0, 0, 0, 0));
    EXPECT_FALSE(b.add("a", 1, 0, 0, 0, 0));
    EXPECT_FALSE(b.finish().valid);
    d::WatchBuilder twice;
    EXPECT_TRUE(twice.add("a", 1, 0, 0, 0, 0));
    EXPECT_FALSE(twice.add("a", 1, 0, 0, 0, 0));
    // an empty directory: valid, no entries
    EXPECT_TRUE(d::WatchBuilder().finish().valid);
    // past the budget: refused (two entries of 40 bytes and 1 byte each)
    d::WatchBuilder small(81);
    EXPECT_TRUE(small.add("a", 1, 0, 0, 0, 0));
    EXPECT_FALSE(small.add("b", 1, 0, 0, 0, 0));
    EXPECT_FALSE(small.finish().valid);
    // the budget is checked where a buffer grows and exactly at finish(),
    // not an entry (fix-watch-load D4): room made for both entries, the
    // second passes the budget within it, and finish() refuses; exactly the
    // budget is kept
    d::WatchBuilder roomy(81);
    EXPECT_TRUE(roomy.reserve(2, 2));
    (void)roomy.add("a", 1, 0, 0, 0, 0);
    (void)roomy.add("b", 1, 0, 0, 0, 0);
    EXPECT_FALSE(roomy.finish().valid);
    d::WatchBuilder exact(82);
    EXPECT_TRUE(exact.reserve(2, 2));
    EXPECT_TRUE(exact.add("a", 1, 0, 0, 0, 0));
    EXPECT_TRUE(exact.add("b", 1, 0, 0, 0, 0));
    EXPECT_TRUE(exact.finish().valid);
    // entries alone past the budget (40 bytes each at least): refused at once
    d::WatchBuilder few(79);
    EXPECT_FALSE(few.reserve(2, 0));
    EXPECT_FALSE(few.add("a", 1, 0, 0, 0, 0));
    EXPECT_FALSE(few.finish().valid);
}

// What differs, each rule of watch_changes once (the expected ops from the
// rules in watch_snapshot.h, by hand)
TEST(IoWatch_Snapshot, TheChanges) {
    auto before = snapshot_of({
        {"same"},
        {"gone"},
        {"newer", io::file_type::regular, 0, 1, 1, 5},
        {"longer", io::file_type::regular, 0, 1, 1, 5},
        {"chmod", io::file_type::regular, 0, 1, 1, 5},
        {"was-file"},
        {"tree", Dir},
        {"tree/a"},
        {"tree/sub", Dir},
        {"tree/sub/b"},
        {"dirtime", Dir, 0, 1, 1, 0},
        {"dirmode", Dir, 0, 1, 1, 0},
        {"told", io::file_type::regular, d::WatchNode::Dirty},
        {"told-dir", Dir, d::WatchNode::Dirty},
        {"open", io::file_type::regular, d::WatchNode::Unknown},
        {"open-dir", Dir, d::WatchNode::Unknown},
        {"unread", Dir},
        {"unread/x"},
    });
    auto now = snapshot_of({
        {"same"},
        {"newer", io::file_type::regular, 0, 2, 2, 5},
        {"longer", io::file_type::regular, 0, 1, 2, 6},
        {"chmod", io::file_type::regular, 0, 1, 2, 5},
        {"was-file", Dir},
        {"was-file/in"},
        {"made", Dir},
        {"made/a"},
        {"dirtime", Dir, 0, 2, 2, 0},
        {"dirmode", Dir, 0, 1, 2, 0},
        {"told"},
        {"told-dir", Dir},
        {"open"},
        {"open-dir", Dir},
        {"unread", Dir, d::WatchNode::Unlisted},
    });
    auto got = changes_of(before, now);
    std::map<std::string, int> want = {
        {"gone", R},
        {"newer", M},
        {"longer", M},
        {"chmod", A},
        {"was-file", R | C},
        {"was-file/in", C},
        {"tree", R},
        {"tree/a", R},
        {"tree/sub", R},
        {"tree/sub/b", R},
        {"made", C},
        {"made/a", C},
        {"dirmode", A},       // a directory's mtime alone is its entries': nothing ("dirtime")
        {"told", M},          // told there, its state not known: modified
        {"open", C | M},      // left open: there now
        {"open-dir", C},
    };                        // "unread/x": not listed now, nothing said
    EXPECT_EQ(got, want);
    // the paths in order
    auto records = d::watch_changes(before, now);
    for (size_t i = 1; i < records.size(); ++i) {
        EXPECT_LT(d::watch_compare(records[i - 1].path, records[i].path), 0);
    }
    // handed out a piece at a time (WatchDiff, fix-watch-load D1), a piece
    // as small as one record: the same records, in the same order
    for (size_t bytes : {size_t(1), size_t(100), d::WatchChangesChunk}) {
        d::WatchDiff diff(snapshot_of({
                              {"same"}, {"gone"}, {"newer", io::file_type::regular, 0, 1, 1, 5}, {"tree", Dir}, {"tree/a"}, {"unread", Dir}, {"unread/x"},
                          }),
                          snapshot_of({{"same"}, {"newer", io::file_type::regular, 0, 2, 2, 5}, {"made", Dir}, {"made/a"}, {"unread", Dir, d::WatchNode::Unlisted}}));
        std::vector<std::pair<std::string, int>> pieces;
        size_t most = 0;
        while (!diff.done()) {
            std::vector<d::WatchRecord> piece;
            diff.next(piece, bytes);
            most = std::max(most, piece.size());
            for (auto& r : piece) {
                pieces.push_back({r.path, int(r.ops)});
            }
        }
        std::vector<std::pair<std::string, int>> want_all = {{"gone", R}, {"made", C}, {"made/a", C}, {"newer", M}, {"tree", R}, {"tree/a", R}};
        EXPECT_EQ(pieces, want_all) << bytes;
        // a piece ends at the first record that reaches its bytes
        EXPECT_EQ(most, bytes == 1 ? 1u : bytes == 100 ? 2u : want_all.size()) << bytes;
        EXPECT_EQ(paths_of(diff.take_now()), (std::vector<std::string>{"made", "made/a", "newer", "same", "unread"}));
    }
    // an invalid side: nothing to hand out
    EXPECT_TRUE(d::WatchDiff(d::WatchSnapshot(), snapshot_of({{"a"}})).done());
    EXPECT_TRUE(d::WatchDiff().done());
    // nothing changed: nothing; both empty: nothing
    EXPECT_TRUE(d::watch_changes(now, now).empty());
    EXPECT_TRUE(d::watch_changes(d::WatchSnapshot(), d::WatchSnapshot()).empty());
}

// What the program was told folded into the snapshot: a path told gone
// dropped with what was under it, told there Dirty, left open Unknown, the
// last of a path's events kept; then the rescan's changes from it
TEST(IoWatch_Snapshot, WhatWasToldFolded) {
    EXPECT_EQ(d::watch_belief(uint8_t(C)), 1);
    EXPECT_EQ(d::watch_belief(uint8_t(M | A)), 1);
    EXPECT_EQ(d::watch_belief(uint8_t(R)), 0);
    EXPECT_EQ(d::watch_belief(uint8_t(C | R)), -1);
    EXPECT_EQ(d::watch_belief(uint8_t(io::watch_op::renamed)), -1);
    auto base = snapshot_of({{"a"}, {"d", Dir}, {"d/x"}, {"d/y"}, {"z"}});
    std::vector<d::WatchTold> told = {
        {"new", uint8_t(C), false},
        {"d", uint8_t(R), true},
        {"z", uint8_t(M), false},
        {"new", uint8_t(R), false},   // its last event: gone
        {"d/y", uint8_t(C), false},   // made again in the directory told gone
        {"q", uint8_t(C | R), false},
        {"nd", uint8_t(C), true},
    };
    ASSERT_TRUE(d::watch_fold(base, told));
    EXPECT_EQ(paths_of(base), (std::vector<std::string>{"a", "d/y", "nd", "q", "z"}));
    std::map<std::string, uint8_t> flags;
    for (d::WatchCursor c(base); !c.done(); c.next()) {
        flags[std::string(c.path())] = c.node().flags;
    }
    EXPECT_EQ(flags["a"], 0);
    EXPECT_EQ(flags["d/y"], d::WatchNode::Dirty);
    EXPECT_EQ(flags["nd"], d::WatchNode::Dirty | d::WatchNode::Unlisted);
    EXPECT_EQ(flags["q"], d::WatchNode::Unknown);
    EXPECT_EQ(flags["z"], d::WatchNode::Dirty);
    // the program told "new" was made and then removed; then (lost) "new" made
    // again, "d/y" removed, "q" gone: each told
    auto now = snapshot_of({{"a"}, {"nd", Dir}, {"new"}, {"z"}});
    std::map<std::string, int> want = {{"d/y", R}, {"new", C}, {"q", R}, {"z", M}};
    EXPECT_EQ(changes_of(base, now), want);
    // a directory told gone, then one under it: what lies under the outer
    // one still dropped ("a/y"; the fold kept only the last such path, found
    // by tests/io/fuzz/watch_snapshot_fuzz.cpp)
    auto nested = snapshot_of({{"a", Dir}, {"a/x", Dir}, {"a/x/f"}, {"a/y"}, {"b"}});
    std::vector<d::WatchTold> both_gone = {{"a", uint8_t(R), true}, {"a/x", uint8_t(R), true}};
    ASSERT_TRUE(d::watch_fold(nested, both_gone));
    EXPECT_EQ(paths_of(nested), std::vector<std::string>{"b"});
    // past the budget: none kept
    auto big = snapshot_of({{"a"}});
    std::vector<d::WatchTold> more = {{"b", uint8_t(C), false}, {"c", uint8_t(C), false}};
    EXPECT_FALSE(d::watch_fold(big, more, 100));
    EXPECT_FALSE(big.valid);
}

// fix-io-load-failures (DESIGN 911): under load FSEvents gives one file's
// creation and its next change (the xattr the system sets on a new file:
// flags 0x10100 and 0x18000, in either order, seen in the traces of the
// fix's load runs) as two events; when the creation is lost (dropped by
// the system, or every 7th record by the test hook) and the change told,
// the program was told an attribute of a file it was never told was made.
// The fold keeps such a path Unknown, not Dirty, so the rescan says created
// (and modified, a file); the same for one told gone and then changed. A
// creation told before the change, in this fold or an earlier one (the
// snapshot), stays Dirty: modified alone. The integration run of
// 2026-10-31 (IoWatch_Tests.EventsTheSystemDropsFoundByTheRescan, 300 s:
// "created through new427", its events an attribute and a modified).
// Fails on the old code: every one of them Dirty and modified alone
TEST(IoWatch_Snapshot, AChangeOfAPathNeverToldMadeIsFoldedOpen) {
    auto base = snapshot_of({{"known"}, {"gone-then-changed"}, {"gone-dir", Dir}, {"gone-dir/in"}});
    std::vector<d::WatchTold> told = {
        {"change-only", uint8_t(A), false},             // its creation's event lost
        {"made", uint8_t(C | A), false},                // made as told, one event
        {"made-then-changed", uint8_t(C), false},       // made as told, then a change
        {"made-then-changed", uint8_t(A), false},
        {"known", uint8_t(M), false},                   // in the snapshot: made as told before
        {"gone-then-changed", uint8_t(R), false},       // told gone, then a change
        {"gone-then-changed", uint8_t(M), false},
        {"gone-made-changed", uint8_t(R), false},       // told gone, made again, changed
        {"gone-made-changed", uint8_t(C), false},
        {"gone-made-changed", uint8_t(M), false},
        {"dir-change-only", uint8_t(A), true},          // a directory never told made
        {"gone-dir", uint8_t(R), true},                 // in the snapshot, under a directory told gone
        {"gone-dir/in", uint8_t(M), false},
    };
    ASSERT_TRUE(d::watch_fold(base, told));
    std::map<std::string, uint8_t> flags;
    for (d::WatchCursor c(base); !c.done(); c.next()) {
        flags[std::string(c.path())] = c.node().flags;
    }
    const std::map<std::string, uint8_t> want_flags = {
        {"change-only", d::WatchNode::Unknown},
        {"dir-change-only", d::WatchNode::Unknown | d::WatchNode::Unlisted},
        {"gone-dir/in", d::WatchNode::Unknown},
        {"gone-made-changed", d::WatchNode::Dirty},
        {"gone-then-changed", d::WatchNode::Unknown},
        {"known", d::WatchNode::Dirty},
        {"made", d::WatchNode::Dirty},
        {"made-then-changed", d::WatchNode::Dirty},
    };
    EXPECT_EQ(flags, want_flags);
    auto now = snapshot_of({{"change-only"}, {"dir-change-only", Dir}, {"gone-dir", Dir}, {"gone-dir/in"}, {"gone-made-changed"}, {"gone-then-changed"}, {"known"},
                            {"made"}, {"made-then-changed"}});
    const std::map<std::string, int> want = {
        {"change-only", C | M},
        {"dir-change-only", C},
        {"gone-dir", C},
        {"gone-dir/in", C | M},
        {"gone-made-changed", M},
        {"gone-then-changed", C | M},
        {"known", M},
        {"made", M},
        {"made-then-changed", M},
    };
    EXPECT_EQ(changes_of(base, now), want);
}

// fix-io-load-failures fix round 1 (DESIGN 911, review D1): a path's "never
// told made" state lasts across folds. A periodic fold (the told paths
// reaching WatchToldFloor) leaves a path told only an attribute Unknown; a
// later change folded by the rescan's fold must not turn it Dirty because it
// is in the snapshot now: Unknown comes only from a fold, never from a scan.
// Beside it, paths made as told (in the snapshot, or created told in either
// fold) stay Dirty. Fails on 3a2a028ea (the first fix, the base 70b92ccb4 has
// no such fold state): "changed-twice" Dirty and modified alone
TEST(IoWatch_Snapshot, ANeverToldMadePathStaysOpenAcrossFolds) {
    auto base = snapshot_of({{"known"}});
    std::vector<d::WatchTold> first = {
        {"changed-twice", uint8_t(A), false},           // its creation's event lost
        {"known", uint8_t(M), false},                   // in the snapshot: made as told before
        {"made-then-changed", uint8_t(C), false},       // made as told in the first fold
        {"open-then-made", uint8_t(A), false},          // its creation told in the second fold
    };
    ASSERT_TRUE(d::watch_fold(base, first));
    std::vector<d::WatchTold> second = {
        {"changed-twice", uint8_t(M), false},
        {"known", uint8_t(A), false},
        {"made-then-changed", uint8_t(M), false},
        {"open-then-made", uint8_t(C), false},
    };
    ASSERT_TRUE(d::watch_fold(base, second));
    std::map<std::string, uint8_t> flags;
    for (d::WatchCursor c(base); !c.done(); c.next()) {
        flags[std::string(c.path())] = c.node().flags;
    }
    const std::map<std::string, uint8_t> want_flags = {
        {"changed-twice", d::WatchNode::Unknown},
        {"known", d::WatchNode::Dirty},
        {"made-then-changed", d::WatchNode::Dirty},
        {"open-then-made", d::WatchNode::Dirty},
    };
    EXPECT_EQ(flags, want_flags);
    auto now = snapshot_of({{"changed-twice"}, {"known"}, {"made-then-changed"}, {"open-then-made"}});
    const std::map<std::string, int> want = {
        {"changed-twice", C | M},
        {"known", M},
        {"made-then-changed", M},
        {"open-then-made", M},
    };
    EXPECT_EQ(changes_of(base, now), want);
}

// The scan of a real tree: every entry under the root in the order of paths,
// a link not followed, a directory not entered when not recursive (Unlisted),
// one file alone, a root that is not there invalid
TEST_F(IoWatch_Tests, TheScan) {
    ASSERT_TRUE(io::mkdir_all(string(at("t/a/b"))));
    ASSERT_TRUE(io::write_file(string(at("t/a/b/f")), "12345"));
    ASSERT_TRUE(io::write_file(string(at("t/a-b")), ""));
    ASSERT_TRUE(io::write_file(string(at("t/z")), ""));
    ASSERT_TRUE(io::symlink(string(at("t/a")), string(at("t/link"))));
    char real[PATH_MAX];
    ASSERT_TRUE(::realpath(at("t").c_str(), real));
    auto tree = d::watch_scan(real, "", true);
    ASSERT_TRUE(tree.snapshot.valid);
    EXPECT_FALSE(tree.incomplete);
    EXPECT_EQ(paths_of(tree.snapshot), (std::vector<std::string>{"a", "a/b", "a/b/f", "a-b", "link", "z"}));
    for (d::WatchCursor c(tree.snapshot); !c.done(); c.next()) {
        if (c.path() == "a/b/f") {
            EXPECT_EQ(c.node().size, 5u);
            EXPECT_EQ(c.node().type, uint8_t(io::file_type::regular));
        }
        if (c.path() == "link") {
            EXPECT_EQ(c.node().type, uint8_t(io::file_type::symlink));
        }
        if (c.path() == "a") {
            EXPECT_EQ(c.node().flags, 0);
        }
    }
    auto flat = d::watch_scan(real, "", false);
    ASSERT_TRUE(flat.snapshot.valid);
    EXPECT_EQ(paths_of(flat.snapshot), (std::vector<std::string>{"a", "a-b", "link", "z"}));
    EXPECT_EQ(flat.snapshot.nodes[0].flags, d::WatchNode::Unlisted);
    auto one = d::watch_scan(real, "z", false);
    ASSERT_TRUE(one.snapshot.valid);
    EXPECT_EQ(paths_of(one.snapshot), std::vector<std::string>{"z"});
    auto none = d::watch_scan(real, "missing", false);
    ASSERT_TRUE(none.snapshot.valid);
    EXPECT_TRUE(none.snapshot.nodes.empty());
    EXPECT_FALSE(d::watch_scan(std::string(real) + "/missing", "", true).snapshot.valid);
    // the budget: the tree's six entries do not fit in 100 bytes
    EXPECT_FALSE(d::watch_scan(real, "", true, 100).snapshot.valid);
    // the directory the hook is called with, each before it is listed
    std::vector<std::string> dirs;
    auto hook = [](void* c, const std::string& dir) {
        static_cast<std::vector<std::string>*>(c)->push_back(dir);
        return dir.size() < 1 || dir.back() != 'b';   // "a/b" refused: incomplete
    };
    auto hooked = d::watch_scan(real, "", true, d::WatchSnapshotBudget, hook, &dirs);
    EXPECT_TRUE(hooked.incomplete);
    // a directory that cannot be listed (no permission): Unlisted, and the
    // recursive scan incomplete; not recursive, its entries are not wanted
    ASSERT_TRUE(io::chmod(string(at("t/a/b")), io::permissions(0)));
    auto shut = d::watch_scan(real, "", true);
    ASSERT_TRUE(shut.snapshot.valid);
    EXPECT_TRUE(shut.incomplete);
    EXPECT_EQ(paths_of(shut.snapshot), (std::vector<std::string>{"a", "a/b", "a-b", "link", "z"}));
    EXPECT_FALSE(d::watch_scan(real, "", false).incomplete);
    // readable but not searchable (mode r--): its names can be read but not
    // its entries' states (fix-watch-load D3: Linux's fstatat refused each
    // and the entries were passed over, the scan complete; macOS's
    // getattrlistbulk refuses the directory): Unlisted, the scan incomplete
    ASSERT_TRUE(io::chmod(string(at("t/a/b")), io::permissions(0444)));
    auto unsearchable = d::watch_scan(real, "", true);
    ASSERT_TRUE(unsearchable.snapshot.valid);
    EXPECT_TRUE(unsearchable.incomplete);
    EXPECT_EQ(paths_of(unsearchable.snapshot), (std::vector<std::string>{"a", "a/b", "a-b", "link", "z"}));
    ASSERT_TRUE(io::chmod(string(at("t/a/b")), io::permissions(0755)));
    EXPECT_EQ(dirs, (std::vector<std::string>{real, std::string(real) + "/a", std::string(real) + "/a/b"}));
}

// A directory removed after its parent was listed and before its own
// listing (a change while the scan walks: the test's remove_all racing a
// rescan, as EveryChangeFoundByTheRescan saw under load): it is not there,
// nor anything under it, and the scan is complete, so the rescan says it and
// what was under it removed and the overflow names the watched path. On
// ae5c32e67 it was kept Unlisted and the scan incomplete: an overflow with
// an empty path, the entries under it never said removed
TEST_F(IoWatch_Tests, ADirectoryRemovedWhileTheScanWalks) {
    ASSERT_TRUE(io::mkdir_all(string(at("t/a/b"))));
    ASSERT_TRUE(io::write_file(string(at("t/a/b/f")), "x"));
    ASSERT_TRUE(io::write_file(string(at("t/z")), ""));
    char real[PATH_MAX];
    ASSERT_TRUE(::realpath(at("t").c_str(), real));
    // the hook runs before each directory is listed: "a/b" removed there
    auto remove_b = [](void*, const std::string& dir) {
        if (dir.size() >= 4 && dir.compare(dir.size() - 4, 4, "/a/b") == 0) {
            EXPECT_TRUE(io::remove_all(string(dir)));
        }
        return true;
    };
    auto before = d::watch_scan(real, "", true);
    ASSERT_TRUE(before.snapshot.valid);
    auto r = d::watch_scan(real, "", true, d::WatchSnapshotBudget, remove_b, nullptr);
    ASSERT_TRUE(r.snapshot.valid);
    EXPECT_FALSE(r.incomplete);
    EXPECT_EQ(paths_of(r.snapshot), (std::vector<std::string>{"a", "z"}));
    std::map<std::string, int> want = {{"a/b", R}, {"a/b/f", R}};
    auto got = changes_of(before.snapshot, r.snapshot);
    got.erase("a");   // its times moved with the removal: attribute or nothing
    EXPECT_EQ(got, want);
}

// The snapshot's memory per entry (DESIGN 554): a node of 40 bytes and the
// bytes of its path it does not share ("f-000123": about 3), the scan's
// listing (an entry of 32 bytes and its name, 8) while it walks, a vector's
// doubling and the copy that makes the kept one exact: at most
// 40 * 3 + 32 * 2 + 8 * 2 + 3 * 3 = 209 bytes of peak an entry, 256 with
// slack; allocated: 40 * 3 + 32 * 2 + 8 * 2 + 3 * 3 the same, 300 with slack
TEST_F(IoWatch_Tests, TheScansMemoryPerEntry) {
    std::map<size_t, std::string> made;
    auto gen = [&](size_t n) {
        auto& dir = made[n];
        if (dir.empty()) {
            dir = at("m" + std::to_string(n));
            EXPECT_TRUE(io::mkdir(string(dir)));
            char name[32];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(name, sizeof name, "/f-%06zu", i);
                int fd = ::open((dir + name).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
                EXPECT_GE(fd, 0);
                ::close(fd);
            }
        }
        return dir;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& dir) {
        auto r = d::watch_scan(dir, "", true);
        memory_linearity::keep(r.snapshot.nodes.data());
        return r.snapshot.nodes.size();
    }, memory_linearity::Options{.n = 1024, .peak_per_unit = 256, .allocated_per_unit = 300, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // A path of nine directories of 99 bytes each: 899 bytes, deep in a tree
    // as PATH_MAX (1024 on macOS) still lets a file under it be opened
    std::string deep_prefix() {
        std::string p;
        for (int i : sgcl::range(9)) {
            if (i) {
                p += '/';
            }
            p += std::string(99, 'd');
        }
        return p;
    }
}

// fix-watch-load D1: a rescan's changes are handed out a piece at a time
// (WatchDiff, WatchChangesChunk bytes of records), never as one list: a
// path is up to PATH_MAX each where the snapshots keep an entry in about its
// name. n files under a prefix of 899 bytes, all new to the rescan: its
// peak is the scan's (as TheScansMemoryPerEntry, 256 bytes an entry; 216
// measured), the records of one piece on top, whatever the paths' lengths.
// Allocated: the scan's, and each record's path once (899 + 10 bytes, a
// block of 1024 on macOS): 1 362 measured, 1 600 allowed. On ae5c32e67 the
// whole list of records lay at once beside the snapshots
TEST_F(IoWatch_Tests, TheRescansMemoryPerEntry) {
    const std::string chain = deep_prefix();
    std::map<size_t, std::string> made;
    auto gen = [&](size_t n) {
        auto& dir = made[n];
        if (dir.empty()) {
            const std::string root = at("r" + std::to_string(n));
            EXPECT_TRUE(io::mkdir_all(string(root + "/" + chain)));
            char name[32];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(name, sizeof name, "/f-%06zu", i);
                int fd = ::open((root + "/" + chain + name).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
                EXPECT_GE(fd, 0);
                ::close(fd);
            }
            char real[PATH_MAX];
            EXPECT_TRUE(::realpath(root.c_str(), real));
            dir = real;
        }
        return dir;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& root) {
        d::WatchRescan r = d::watch_rescan(d::WatchBuilder().finish(), {}, root, "", true);
        EXPECT_TRUE(r.complete);
        size_t created = 0;
        std::vector<d::WatchRecord> piece;
        while (!r.diff.done()) {
            piece.clear();
            r.diff.next(piece, d::WatchChangesChunk);
            created += piece.size();
        }
        memory_linearity::keep(piece.data());
        return created;
    }, memory_linearity::Options{.n = 1024, .peak_per_unit = 256, .allocated_per_unit = 1600, .which = memory_linearity::memory::unmanaged});
}

// fix-watch-load D1: the paths told since the last scan are folded into the
// snapshot when their bytes reach its own (WatchToldList: at least
// WatchToldFloor), not their count: what they hold stays within the
// snapshot's bytes whatever the paths' lengths. A snapshot of n files under
// a prefix of 899 bytes (about 43 bytes an entry), each told modified twice:
// the told list about the snapshot's bytes, the fold's new snapshot made
// beside the old (its vectors doubling, then made exact): 108 bytes an entry
// measured, 200 allowed. Allocated: each path told (a block of 1024) twice,
// and a fold for about every 43 n bytes told (about 46 folds of the
// snapshot's 43 bytes an entry and its doubling): 5 971 measured, 8 000
// allowed; a fold costs O(the snapshot) for as many bytes told, so the
// work per path told is linear in its length. On ae5c32e67 the told list
// was folded only at max(4096, n) paths, whatever their bytes
TEST(IoWatch_Snapshot, ThePathsToldMemoryPerEntry) {
    const std::string chain = deep_prefix();
    auto gen = [&](size_t n) {
        d::WatchBuilder b;
        char name[32];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(name, sizeof name, "/f-%06zu", i);
            EXPECT_TRUE(b.add(chain + name, uint8_t(io::file_type::regular), 0, 1, 1, 0));
        }
        return b.finish();
    };
    EXPECT_MEMORY_LINEAR(gen, [&](d::WatchSnapshot& base) {
        const size_t n = base.nodes.size();
        d::WatchToldList told;
        char name[32];
        size_t folds = 0;
        for (size_t i = 0; i < 2 * n; ++i) {
            std::snprintf(name, sizeof name, "/f-%06zu", i % n);
            told.add(d::WatchTold{chain + name, uint8_t(M), false});
            if (told.due(base)) {
                EXPECT_TRUE(d::watch_fold(base, told.paths));
                told.clear();
                ++folds;
            }
        }
        memory_linearity::keep(base.nodes.data());
        return folds;
    }, memory_linearity::Options{.n = 8192, .peak_per_unit = 200, .allocated_per_unit = 8000, .which = memory_linearity::memory::unmanaged});
}

// fix-watch-load D2: a directory's listing is checked against the budget
// while it is read (a batch of getattrlistbulk, a growth of the listing on
// Linux) and its reading stops past it: a flat directory of n files scanned
// with a budget of 64 KB holds about the budget whatever n (0 bytes an entry
// of peak and allocated measured; 4 and 8 allowed). On ae5c32e67 the whole listing was
// read first: about 71 bytes an entry, at every start and every rescan
TEST_F(IoWatch_Tests, AListingPastTheBudgetIsNotReadOn) {
    std::map<size_t, std::string> made;
    auto gen = [&](size_t n) {
        auto& dir = made[n];
        if (dir.empty()) {
            const std::string root = at("l" + std::to_string(n));
            EXPECT_TRUE(io::mkdir(string(root)));
            char name[32];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(name, sizeof name, "/f-%06zu", i);
                int fd = ::open((root + name).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
                EXPECT_GE(fd, 0);
                ::close(fd);
            }
            char real[PATH_MAX];
            EXPECT_TRUE(::realpath(root.c_str(), real));
            dir = real;
        }
        return dir;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& dir) {
        auto r = d::watch_scan(dir, "", false, 64 * 1024);
        EXPECT_FALSE(r.snapshot.valid);
        return r.snapshot.nodes.size();
    }, memory_linearity::Options{.n = 4096, .peak_per_unit = 4, .allocated_per_unit = 8, .which = memory_linearity::memory::unmanaged});
}

// Audit io-slog 10 end to end, and fix-watch-load: 50,000 files made in a
// watched directory within one coalescing interval, every one of them
// delivered as created. Under load FSEvents drops events (MustScanSubDirs
// with UserDropped: 4 times alone, 10 beside 16 burners, 177 to 1 700 files
// never delivered) and delivers the rest slowly (49 047 by 40 s under the
// burners): the watch rescans and sends what the system dropped, the waiting
// a net against a hang only (the test's one net, SystemNet), never the 30 s bound
// that failed under load. It was skipped on an overflow: now none is skipped.
// The merge's own cost is held linear by IoWatch_Merge.LinearInTheBatch
TEST_F(IoWatch_Tests, FiftyThousandFiles) {
    sgcl::async::stop_source stop;
    auto changes = io::watch(string(_dir), {.coalesce = 1000 * sgcl::millisecond}, stop.token());
    ASSERT_TRUE(changes) << changes.error().message();
    const SystemNet net;   // from before the files are made: a batch delivered while they are made is counted
    constexpr int Files = 50000;
    for (int i : sgcl::range(Files)) {
        const std::string name = at("f" + std::to_string(i));
        int fd = ::open(name.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        ASSERT_GE(fd, 0);
        ::close(fd);
    }
    Seen seen;
    size_t created = 0;
    const bool all = collect(*changes, seen, net, [&](const Seen& s) {
        // counted as they come: a path's first created
        for (; created < Files && s.any(at("f" + std::to_string(created)), io::watch_op::created); ++created) {
        }
        return created == Files;
    });
    stop.request_stop();
    for (auto& o : seen.overflows) {
        EXPECT_EQ(o, _dir) << "an overflow after a rescan names the watched path";
    }
    // on a failure, which side stopped (P8 of the review of DESIGN 997):
    // the system's deliveries since the files were made, the first path
    // the program got
    EXPECT_TRUE(all) << seen.why << " created through f" << created << " of " << Files << "; " << seen.events << " events, "
                     << seen.overflows.size() << " overflows; the first path delivered '" << seen.first << "'";
    EXPECT_TRUE(ends(*changes)) << "the channel did not end within 60 s of the stop: the library's (the stop's wake waits on nothing of the system)";
}

// DESIGN 545: a recursive watch of a tree as deep as a path can name, started
// on a thread of 128 KB of stack: inotify's watches added a directory at a
// time by a loop (detail::watch_tree), where a call a level went down the
// tree before, and on every system the start's listing (watch_scan: a level
// a frame of an explicit stack); a file made in the deepest directory is
// heard. (macOS's FSEvents watches a tree in one stream: deep_walks.cpp
// checks watch_tree's order and depth on every system)
TEST_F(IoWatch_Tests, ADeepTreeStartedOnASmallStack) {
    const size_t levels = deep_tree::deepest(_dir, "d", "new");
    ASSERT_TRUE(deep_tree::make_chain(_dir, levels, "d"));
    // the whole watch on the small thread: its handles on that thread's stack
    sgcl::async::stop_source stop;
    bool heard = false;
    std::string seen;
    const std::string deepest = deep_tree::chain_path(_dir, levels, "d") + "/new";
    small_stack::on_stack([&] {
        auto changes = io::watch(string(_dir), {.recursive = true, .coalesce = 10 * sgcl::millisecond}, stop.token());
        ASSERT_TRUE(changes) << changes.error().message();
        const SystemNet net;
        ASSERT_TRUE(io::write_file(string(deepest), "x"));
        heard = wait_for(*changes, deepest, io::watch_op::created, seen, net);
    }, 128 * 1024);
    EXPECT_TRUE(heard) << "the events and why:\n" << seen;
    stop.request_stop();
    EXPECT_TRUE(deep_tree::remove_chain(_dir, levels, "d"));
}

#if defined(__linux__)
// Past what a path can name (DESIGN 550): a directory of the tree inotify
// cannot watch, its path too long, refuses the watch with ENAMETOOLONG
// naming it (its real path), never a watch that misses it in silence
TEST_F(IoWatch_Tests, ATreePastWhatAPathNamesIsRefused) {
    const size_t levels = deep_tree::deepest(_dir, "d");
    ASSERT_TRUE(deep_tree::make_chain(_dir, levels + 2, "d"));
    char real[PATH_MAX];
    ASSERT_TRUE(::realpath(_dir.c_str(), real));
    sgcl::async::stop_source stop;
    small_stack::on_stack([&] {
        auto c = io::watch(string(_dir), {.recursive = true}, stop.token());
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), std::errc::filename_too_long);
        EXPECT_EQ(std::string(c.error().path().as_string_view()), deep_tree::chain_path(real, levels + 1, "d"));
    }, 128 * 1024);
    EXPECT_TRUE(deep_tree::remove_chain(_dir, levels + 2, "d"));
}

#endif

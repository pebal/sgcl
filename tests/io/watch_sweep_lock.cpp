//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The reactor's lock taken in a sweep: an io::watch whose channel is dropped
// unread while its task waits in a send is garbage with the task's frame and
// its source; the sweep runs ~WatchSource, whose stop() ends the waits on
// its descriptors (cancel_waits, Reactor::cancel) under the reactor's lock.
// The one-shot waits of the reactor were held by root_ptrs moved from table
// to table under that lock, and every move took a root's cell, a block of
// cells a managed allocation (RULES 3.8, DESIGN 1233): on a collector's
// thread, whose first cell makes a block. Now a wait keeps itself and the
// tables move addresses. The check of a build with assertions
// (src/async/sweep_lock.h) records the sections that allocated, on any
// thread; a build without it records nothing, and the case checks the
// collection and the descriptors alone there.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/sweep_lock_record.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/async.h>
#include <sgcl/io.h>
#include <src/io/watch_snapshot.h>

#include <chrono>
#include <fcntl.h>
#include <string>
#include <thread>
#include <unistd.h>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    int open_descriptors() {
        int n = 0;
        const int top = int(::getdtablesize());
        for (int fd = 0; fd < top && fd < 65536; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // The watches made, their channels filled until their tasks wait in a
    // send, then dropped unread (nothing of them left on this frame)
    SGCL_NOINLINE bool fill_and_drop(const std::string& dir, int watches, int files) {
        vector<async::channel<io::watch_event>> held;
        for (int i = 0; i < watches; ++i) {
            auto w = io::detail::watch_with(string(dir), {.coalesce = 5 * millisecond}, {}, 1 << 20);
            if (!w) {
                return false;
            }
            held.push_back(*w);
        }
        for (int i = 0; i < files; ++i) {
            if (!io::write_file(string(dir + "/f" + std::to_string(i)), "x")) {
                return false;
            }
        }
        // each channel full (64 events): its task waits in a send. 60 s a
        // net, not a measure: the system's events may come late under load
        bool full = test_wait::eventually([&] {
            for (auto& ch : held) {
                if (ch.size() < ch.capacity()) {
                    return false;
                }
            }
            return true;
        });
        return full;
    }
}

TEST(IoWatchSweepLock_Tests, AWatchDroppedUnreadWhileItsTaskSendsIsCollected) {
    constexpr int Watches = 8;
    SweepLockRecord record;   // from the first watch on: the warming one's sections are the reactor's too
    sgcl_test::TempDir dir("sgcl-watch-sweep-lock");
    // warm: a first watch starts what lives for the process (the reactor's
    // queue), collected the same way before the count is taken
    sgcl_test::TempDir warm("sgcl-watch-sweep-lock-warm");
    ASSERT_TRUE(fill_and_drop(warm.str(), 1, 80)) << "the warming watch's channel never filled";
    int before = open_descriptors();
    for (int i = 0; i < 20; ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        before = open_descriptors();
    }
    ASSERT_TRUE(fill_and_drop(dir.str(), Watches, 200)) << "the watches' channels never filled";
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        return open_descriptors() == before;
    })) << "descriptors left: " << open_descriptors() - before;
    EXPECT_EQ(record.count("the reactor's lock"), 0u) << "sections that allocated:\n" << record.where("the reactor's lock");
}

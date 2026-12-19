//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a server's coroutine frames hold of a peer's input while the peer
// holds their suspension, read two ways (DESIGN 1429): the counted plain
// bytes (collector::statistics::plain_bytes, tests/common/plain_bytes.h) and
// the process's malloc heap in use (memory_meter::process_heap_in_use),
// both against a control. A local that takes the counted form shows in the
// count; a local that a scope or a view takes out of the frame shows in
// neither, and the heap is where the code before showed it.
//
// k connections are opened and sent their bytes (`open(input)` returns the
// client's end, its bytes sent, once the client saw what it can of the
// server's answer; a wrong answer is a failure at once) and held open. The
// readings wait for a positive sign that the servers reached the
// suspension, one both the code before and the code now give: the heap
// risen by k times `ready_control` or `ready_input` (the bytes each holds
// somewhere, counted or not; no rise waited for where 0 is asked) and
// `ready()` true (the server's own sign,
// such as k requests in flight), within held_net(), a failure when they do
// not come; then the heap read once its figure holds still over three
// samples 20 ms apart (a net of 2 s), and the count. The count is read
// whole: before each reading every worker of the scheduler brings its word
// to it (flush_workers_counts: a task a worker, each held until all have
// started, so each runs on a worker of its own, then counted_flush), so the
// 64 KB a thread the count lags (tests/common/plain_bytes.h) is out of the
// figure for the workers, where the servers' frames run; the collector's
// sweep brings its own at its end. The clients are closed
// and the server's end of each waited for (`live()` reaching zero, within
// held_net()). Once with the control's bytes to warm the path (its
// figures discarded: the first use of the path, the engine's page metadata
// for the first pages of its managed types and a worker's thread-local
// block, would otherwise fall into the control's rise and out of the
// figure, 3 MB in the run that found it), then once with the control's
// bytes and once with the input's; each figure is the input's rise less
// the control's, a connection. After a
// failure nothing more is opened or waited for, so that a test that goes
// wrong ends in seconds. The heap's figure is coarse (every thread and
// every malloc of the process): a bound on it is set at a fraction of what
// the code before held, never near zero
#pragma once

#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>

#include <tests/common/sanitizer_slowdown.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <thread>

namespace sgcl_test {
    // The net of the held tests' waits and reads: 10 s, times the
    // sanitizer's slowdown; a net for an answer that never comes, never a
    // measure of how soon it comes
    inline std::chrono::steady_clock::duration held_net() {
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(10.0 * sanitizer::slowdown));
    }

    // One worker's part of flush_workers_counts: held until every task has
    // started (or the net passed), then its worker's word brought
    inline sgcl::async::task<> flush_one_worker(sgcl::tracked_ptr<std::atomic<unsigned>> started, unsigned workers,
                                                std::chrono::steady_clock::time_point until) {
        started->fetch_add(1);
        while (started->load() < workers && std::chrono::steady_clock::now() < until) {
            std::this_thread::yield();
        }
        sgcl::detail::counted_flush();
        co_return;
    }

    // Every worker's count brought to the shared one; false when the
    // workers did not all start within the net (a worker held elsewhere)
    inline bool flush_workers_counts() {
        const unsigned workers = sgcl::async::scheduler::workers();
        sgcl::tracked_ptr<std::atomic<unsigned>> started = sgcl::make_tracked<std::atomic<unsigned>>(0u);
        const auto until = std::chrono::steady_clock::now() + held_net();
        sgcl::vector<sgcl::async::task<>> tasks;
        tasks.reserve(workers);
        for (unsigned i = 0; i < workers; ++i) {
            tasks.push_back(sgcl::async::spawn(flush_one_worker(started, workers, until)));
        }
        for (auto& t : tasks) {
            (void)t.wait();
        }
        return started->load() >= workers;
    }

    // What a bound on the count leaves aside a connection: the count is
    // read whole on the scheduler's workers, where the servers' frames run,
    // but a thread outside them keeps its word until it passes 64 KB (the
    // collector's sweep helpers, which bring what they gave back of earlier
    // objects at no end of their own; the blocking pool's threads), and that
    // word moves between two readings by what those threads did, none of it
    // the connection's. 1 KiB a connection: the runs that set it read 24 B a
    // connection short of the blocks' bytes (mqtt's four topics) and 24 B
    // over them (s3's three queries)
    constexpr double count_slack = 1024;

    struct HeldPlain {
        double counted = 0;   // the counted plain bytes a connection held beyond the control's
        double heap = 0;      // the malloc heap's bytes a connection held beyond the control's, counted or not
    };

    template<class Open, class Ready, class Live>
    HeldPlain held_plain(const char* name, size_t k, size_t ready_control, size_t ready_input, Open open, Ready ready, Live live) {
        struct Rise {
            size_t counted = 0;
            size_t heap = 0;
        };
        auto hold = [&](bool input) -> Rise {
            sgcl::collector::force_collect(true);
            EXPECT_TRUE(flush_workers_counts()) << name << ": the workers did not all start within the net";
            const size_t p0 = counted_plain_bytes();
            const size_t h0 = memory_meter::process_heap_in_use();
            sgcl::vector<sgcl::net::connection> conns;
            conns.reserve(k);
            for (size_t i = 0; i < k && !::testing::Test::HasFailure(); ++i) {
                conns.push_back(open(input));
            }
            // the heap's rise is a sign only where one is asked: a rise of
            // 0 B asks the heap never to fall below h0, which the frees of
            // other threads after h0 was read may break for good (16
            // connections of smtp's control raise it by about 7 KB; the
            // address sanitizer's random order read it under h0 for the
            // whole net, DESIGN 1669)
            const size_t rise = k * (input ? ready_input : ready_control);
            const size_t goal = h0 + rise;
            const auto net = std::chrono::steady_clock::now() + held_net();
            size_t heap_now = memory_meter::process_heap_in_use();
            while (!::testing::Test::HasFailure() && ((rise != 0 && heap_now < goal) || !ready())) {
                if (std::chrono::steady_clock::now() >= net) {
                    ADD_FAILURE() << name << ": the heap did not rise by " << rise << " B (" << h0 << " B before, " << heap_now
                                  << " B now), or the server's sign did not come (" << (ready() ? "came" : "not come") << "), within the net";
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                heap_now = memory_meter::process_heap_in_use();
            }
            size_t h1 = memory_meter::process_heap_in_use();
            const auto still = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            for (int same = 0; same < 3 && !::testing::Test::HasFailure() && std::chrono::steady_clock::now() < still;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                const size_t h = memory_meter::process_heap_in_use();
                const size_t d = h > h1 ? h - h1 : h1 - h;
                same = d < 4096 ? same + 1 : 0;
                h1 = h;
            }
            if (!::testing::Test::HasFailure()) {
                EXPECT_TRUE(flush_workers_counts()) << name << ": the workers did not all start within the net";
            }
            const size_t p1 = counted_plain_bytes();
            for (auto& c : conns) {
                (void)c.close();
            }
            const auto end = std::chrono::steady_clock::now() + held_net();   // a net
            while (live() != 0) {
                if (std::chrono::steady_clock::now() >= end) {
                    ADD_FAILURE() << name << ": the server's end of a connection did not end within the net";
                    break;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            return Rise{p1 > p0 ? p1 - p0 : 0, h1 > h0 ? h1 - h0 : 0};
        };
        // the path warmed first: one hold of the control's bytes, its figures
        // discarded, so that the first use of the path (the engine's page
        // metadata for the first pages of its managed types, a worker's
        // thread-local block and registration) falls before the readings
        // and the control's rise is the control's alone, whatever ran before
        // in the process (DESIGN 1429)
        (void)hold(false);
        const Rise control = ::testing::Test::HasFailure() ? Rise{} : hold(false);
        const Rise input = ::testing::Test::HasFailure() ? Rise{} : hold(true);
        HeldPlain out;
        out.counted = input.counted > control.counted ? double(input.counted - control.counted) / double(k) : 0.0;
        out.heap = input.heap > control.heap ? double(input.heap - control.heap) / double(k) : 0.0;
        std::printf("held-plain %s: k=%zu control counted=%zu heap=%zu input counted=%zu heap=%zu per connection counted=%.0f heap=%.0f\n", name, k,
                    control.counted, control.heap, input.counted, input.heap, out.counted, out.heap);
        return out;
    }
}

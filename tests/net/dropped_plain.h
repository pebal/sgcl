//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory a server's connections leave for the collector's sweep
// when their clients go away mid-input (DESIGN 1388, the loop of DESIGN
// 1378; RULES pitfall 34). The collector starts a cycle by what was
// allocated in managed memory; plain memory a dropped connection's state
// keeps until the sweep frees it is not counted, so a loop of such
// connections piles it up with no cycle due. The loop: n connections, each
// run to its end on the server's side (one(input) returns once the server
// has let go of it), then two waited collections: the process's malloc heap
// in use before them less after them is what waited for the sweep (probe
// 1385's freed_by_sweep). Once with the clients sending nothing past what
// makes the connection's state (the control), once with the input that
// fills the member under test. What one connection with input left for the
// sweep beyond the control's is the figure the tests bound: memory a
// connection's end gives back, or that is managed (the collector's trigger
// counts it), leaves nothing there.
//
// The heap is the process's (memory_meter::process_heap_in_use): the
// servers' work runs on the workers, not on the test's thread. A cycle the
// loop brings (the connections' managed memory) sweeps what the connections
// before it left before the window's first reading and lowers that window's
// figure, never raises it. In the input's window that can only hide a
// defect; in the control's it raises input less control and can fail the
// fixed code: package 1413's assertions build read a DTLS control of
// 101 200 B over 16 associations where the same control read 543 232 to
// 560 320 B in a probe's reruns, and the input 7 065 B an association above
// it. So each loop, the control's and the input's alike, runs again while a
// cycle ran during it, up to four windows free of a change, and the largest
// figure of each counts (at 39f17e0a1 the imap command's input loop passed
// in two runs of two, a cycle in each); the cycles and the runs are printed
// beside the figures.
//
// Plain memory a connection takes from the counted allocator (src/core/
// detail/counted_memory.h, DESIGN 1399, 1402) is malloc's too, but the
// collector's trigger counts it: holders let go of with it bring their
// cycle, as managed memory does. What the sweep gave back of it is read
// from the count itself (collector::statistics::plain_bytes before the two
// collections less after them, tests/common/plain_bytes.h) and taken off
// the heap's figure, and kept as a figure of its own. A holder whose
// counted memory rightly waits for the sweep (an ssh channel's data nobody
// read, which the program may still read) is bounded by the uncounted
// figure alone; a holder that gives its memory back at the end of its work
// (RULES 3.6 e) is bounded by the counted figure too
// (counted_per_connection()), so that a free taken out of the end of the
// work shows there (DESIGN 1402: with the subtraction alone, a let-go
// removed read 0). The counted figure is the largest of each loop's runs
// too: a cycle during a run sweeps what the connections before it left and
// can only lower it.
//
// The count is the truth less what each thread's word has not brought to
// it yet, at most 64 KB a thread (plain_bytes.h): a thread that frees
// counted blocks in the window without reaching its step leaves them out of
// the counted figure, and the subtraction puts them in the uncounted one.
// Blocks of 8 KB a connection showed it (DESIGN 1412): of 32 connections'
// read blocks swept in a control run 25 reached the count, 57 344 B read as
// uncounted, while the heap's whole figures of the control and of the
// input were equal within 576 B. So a holder that gives all its memory
// back at the end of its work is bounded by the heap's whole figure,
// counted and uncounted together, which no word holds back
// (heap_per_connection(): a free taken out shows there as it does in the
// counted figure); the split figures, printed beside it, bound a holder
// whose counted memory rightly waits for the sweep, with the noise of a
// step a thread over the loop's n.
//
// A thread that starts or ends between the two readings of the heap moves
// the figure by its thread-local blocks: the collector's workers start when
// a cycle needs them and leave when idle (sgcl/core/detail/collector.h,
// Collector::WorkerPool), and the first touch of a thread's thread-local
// variables mallocs their block (212 992 B in the assertions build). Package
// 1412 caught it: beside a CPU load, in the assertions build, a control run
// read 0 (clamped from below) because two such workers started during its
// collections and made 430 336 B in the window (the heap's blocks taken at
// both readings, their allocation stacks by malloc_history: two blocks of
// dyld's instantiateVariable on Collector::WorkerPool::_run), and
// AClientsHeadNeverEnded read 16 384 B a connection against its bound. A
// thread that starts lowers the figure, one that ends raises it, so a run
// in whose window the process's threads changed (compared by identity, so
// that one ending while another starts is seen too) never counts: it is
// run again, the control's and the input's alike, up to eight windows each,
// and a loop that finds no window free of a change fails, naming the
// changes (a failure there is the signal to look, never a figure taken from
// a window known to be wrong). The repeats are printed beside the figures.
// The list is a proxy: a thread made before the first reading that touches
// its thread-local variables only inside the window is not seen by it.
//
// A reading's two figures are taken one after the other, and a cycle may be
// sweeping between them. Package 1412's round 4 caught it: beside a CPU
// load, in Release, a cycle that the loop's counted growth had started was
// still sweeping the event reader's loop at the first reading, with no
// helper thread and no thread change; it gave back 23 to 31 readers'
// counted blocks (552 368 to 744 496 B, whole multiples of a reader's 24 016
// counted bytes) after the heap's figure and before the count, so the heap's
// figure had them and the count's did not, and the uncounted figure read
// them as left: 16 315 to 23 836 B a reader against 4 096, in 3 of 473
// windows, in each the excess over the passing windows' equal to what the
// count moved across the heap's figure (the probe of the round's report).
// So a reading takes the count before the heap's figure and after it,
// again until the two agree (dropped_plain_reading): a free the count saw
// between them moves it. A free the sweeping thread has not brought to the
// count yet (its word, at most 64 KB) is in both figures alike when it
// comes after the heap's figure, and lowers the uncounted one by at most
// that word when it comes before: it can only hide. A first reading across
// which the count moved is taken as a cycle during the loop (the cycle had
// swept some of the loop's holders before the window: it runs again); a
// reading that never held still in 64 tries does not count, as a change of
// threads does not. A cycle still running at the first reading that frees
// uncounted memory alone moves no count, and the part it freed before the
// heap's figure falls out of the window: such a cycle shows as more than the
// two forced cycles completed between the loop's end and the second reading
// (the collector's cycle number, 13 16 18 at the three readings where a
// window without it reads 13 15 17: package 1412's probe), and a window
// across which more completed is taken as a cycle during the loop too, so
// that it runs again (package 1413).
//
// A block the connections' ends gave back can stand in the heap's figure
// after the loop's last sign, for a few milliseconds, its count already
// gone: package 1438 caught it in the assertions build, where the counted
// allocator's head of 16 bytes takes a connection's head buffer of 256 KiB
// (http's wire grown for a head of 200 KB) into malloc's 278 528-byte class.
// The malloc zone listed the block as in use after the loop, its counted
// head read 262 144 bytes with the check word zeroed (counted_free had
// run), and the count did not move when it went; it went before the second
// reading, so the window read it as what the sweep freed: 274 432 B in one
// window of four, 8 034 to 9 368 B a request at n 32 and 34 816 at n 8
// against the bound of 4 096 (S3CountedServers.RequestsLetGoOfMidBody
// LeaveNoPlainMemory in 3 runs of 4, HttpCountedServers' in 2 of 4), at
// n 128 and in the optimized build within the bound. So the first reading
// waits for the heap's figure to hold still (dropped_plain_settle: three
// samples 20 ms apart within 4 KB; a cycle during that wait is one during
// the loop, and the window runs again; a figure that does not hold still
// within 2 s makes the window not count, as a change of threads does, and
// a loop left with no window that counts fails, saying so). The wait hides
// no block a connection leaves for the sweep: such a block is in use at
// every sample, so the figure settles with it and the forced collections
// take it out: a probe copy of the s3 test that let each request with
// input leave 32 768 B of the ordinary allocator to the sweep read 4 177 to
// 10 584 B a request at n 32 with the wait and 10 590 to 16 169 without it
// (assertions), 7 934 with it and 5 882 to 7 440 without (optimized), over
// its bound in every run (the cycles the loop's requests bring sweep part
// of the blocks before the window). After it, in both builds, every user
// of this loop read within its bound in five runs (three with
// assertions); the s3 test 0 to 7 B a request at n 32 with assertions, 0
// and 542 without.
//
// A cycle during the loop takes a part of the loop's connections out of
// the window, and the part is not the same on the two sides: the control's
// and the input's work bring their cycles at their own rates, by the
// managed memory each takes. Package 1662 caught it in the s3 test, red in
// the full tests' random order (seeds 68058 and 41108: 5 848.5 and 6 379.5
// B a request against 4 096, the control's figure 86 768 and 69 776 B, the
// input's 273 920 at n 32). Every request, the control's and the input's,
// leaves the sweep its wire's 8 KB at rest (src/net/http/detail/
// wire_state.h, counted), and the zone's blocks gone across the window
// read 32 such blocks in each window of the input's loop, which took no
// cycle, and 10 to 18 in the control's, whose loop took one each time: a
// difference no request made. The largest of four windows did not help: in
// that order the control's loop took its cycle in every run, at the same
// request.
//
// So the loop counts the connections its window holds, from the cycles it
// saw end (the collector's cycle number read after each connection): a
// young cycle sweeps what died before it began and makes old what lived
// then, the connection in flight among it, whose leavings only a full
// cycle sweeps (sticky marks: docs/garbage_collector/overview.md,
// Generations); a full cycle sweeps the old ones too. The window holds the
// connections after the one the last cycle ended during, that one, and one
// for each earlier young cycle since the loop's last full one. The count
// matched the zone's blocks in each of a probe's 28 windows of the s3 test
// (a request takes about 21 ms, a cycle about 1 ms): the control's at n 32
// a cycle during its 18th request and 15 blocks, the input's one during
// its 32nd and 1 block; at n 128 seven young cycles and 10 to 13 blocks,
// four and 5 to 9. It matched in each of 16 windows of the webdav test
// (tests/net/webdav/counted_servers.cpp), whose input's loop took a cycle
// in nearly every request, a full one among them every six to eleven: 3
// to 6 connections and as many blocks in each of the input's 8.
//
// So the control gives what one of its connections leaves: its clean
// window holding the most connections, its figures over that count (the
// larger figure where two windows hold as many; the window holding the most
// divides its blocks no connection left by the most). Each input window
// loses that times the connections it holds, and what is beyond it, the
// largest over the input's windows, is the input's figure over n. Scaling
// an input window up to n instead multiplies the blocks no connection
// left (the webdav test's control windows held one of 16 384 B each beside
// their 32 of the wire): in a run of the webdav test whose input's windows
// held 1 or 2 of 32 connections, the input scaled read 546 816 B (34 176 B
// a window holding 2, whose blocks of the wire make 16 384), 8 576 B a
// request over the control's against the bound of 4 096. Scaling the
// control up to n and taking the input as read (round 0 of package 1662)
// lost the base leavings of the input's missing connections besides: the
// review's leak of 32 768 B a request read 402 B a request at n 32 (input
// windows of 8 to 10 connections), where the helper before it read 9 790
// and the control taken off each input window by its connections 9 008
// (the review's probe, with the control's largest figure a connection).
//
// What it does not catch: a defect of the input reads at the share of its
// connections its window holds, the after/n the line prints
// (input_after; input_least the fewest of its clean windows): a leak of L a
// connection reads as L x after / n, so a loop whose cycles leave its
// window a tenth of its connections sees a tenth of a leak. The figure
// rests on the count of a window's connections, which holds while a cycle
// is short beside a connection (about 1 ms beside 21 in the s3 test); a
// loop of connections shorter than a cycle would want the cycles' starts
// too. A window holding none of the loop's connections (a full cycle
// after its last one) does not count; a loop with no window that counts
// fails, saying so. DroppedPlainLeak (tests/net/s3/counted_servers.cpp,
// tests/net/webdav/counted_servers.cpp) holds the helper to a planted leak
// (PlantedLeak, expect_planted_leak below).
#pragma once

#include <sgcl/core/collector.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <libproc.h>
#include <unistd.h>
#elif defined(__linux__)
#include <dirent.h>
#endif

namespace sgcl_test {
    struct DroppedPlain {
        size_t n = 0;
        // The figures stand for n connections: the control's, what one of its
        // connections left to the sweep times n; the input's, the control's
        // and what the input's window freed beyond the control's for the
        // connections it held (the largest of its runs; the head comment)
        size_t control = 0;           // what the sweep freed after the control's loop, uncounted
        size_t input = 0;             // after the loop with input, uncounted
        size_t control_counted = 0;   // what of the control's the trigger counted (taken off control)
        size_t input_counted = 0;     // what of the input's the trigger counted (taken off input)
        size_t cycles = 0;            // the collector's cycles during the loops
        size_t control_heap = 0;      // what the sweep freed after the control's loop, counted or not
        size_t input_heap = 0;        // after the loop with input, counted or not
        size_t control_runs = 0;      // the control's runs (more than one: a cycle during a run, threads started or ended in a window, a reading or the heap's figure never held still)
        size_t thread_changes = 0;    // the runs in whose window the process's threads changed
        size_t unsteady = 0;          // the runs with a reading across which the count never held still
        size_t unsettled = 0;         // the runs whose heap's figure never held still after the loop (dropped_plain_settle)
        size_t swept = 0;             // the runs whose window held none of the loop's connections (a full cycle after its last)
        size_t control_after = 0;     // the connections the control's counted window held (of n)
        size_t input_after = 0;       // the connections the input's window of the largest heap figure held (of n): a defect reads at that share of n
        size_t input_least = 0;       // the fewest connections a clean window of the input held

        // What a connection with input left beyond the control's, uncounted
        double per_connection() const noexcept {
            return input > control ? double(input - control) / double(n) : 0.0;
        }

        // The same of the counted memory: what a connection with input left
        // to the sweep that its holder counted
        double counted_per_connection() const noexcept {
            return input_counted > control_counted ? double(input_counted - control_counted) / double(n) : 0.0;
        }

        // The same of the heap's whole figure: what a connection with input
        // left to the sweep beyond the control's, counted or not
        double heap_per_connection() const noexcept {
            return input_heap > control_heap ? double(input_heap - control_heap) / double(n) : 0.0;
        }
    };

    // What the sweep gave back after a loop: the heap's bytes, and what of
    // them the counted allocator had counted
    struct SweptPlain {
        size_t heap = 0;
        size_t counted = 0;
        bool threads_changed = false;   // the process's threads (by identity) differ between the readings
        bool unsteady = false;          // the count moved across every try of a reading (dropped_plain_reading)
        bool unsettled = false;         // the heap's figure never held still after the loop (dropped_plain_settle)
        size_t after = 0;               // the loop's connections whose leavings the window holds (the head comment)

        bool counts() const noexcept {
            return !threads_changed && !unsteady && !unsettled;
        }

        size_t uncounted() const noexcept {
            return heap > counted ? heap - counted : 0;
        }
    };

    // The process's threads, by identity: their ids sorted (macOS:
    // proc_pidinfo's list of the task's threads; Linux: the entries of
    // /proc/self/task, UNTESTED there); empty when unknown. Compared, not
    // counted: a thread that ends while another starts leaves the count as
    // it was and the heap's figure moved by a block
    inline std::vector<uint64_t> dropped_plain_threads() {
        std::vector<uint64_t> ids;
#if defined(__APPLE__)
        ids.resize(512);
        for (;;) {
            const int got = ::proc_pidinfo(::getpid(), PROC_PIDLISTTHREADS, 0, ids.data(), int(ids.size() * sizeof(uint64_t)));
            if (got <= 0) {
                return {};
            }
            if (size_t(got) < ids.size() * sizeof(uint64_t)) {
                ids.resize(size_t(got) / sizeof(uint64_t));
                break;
            }
            ids.resize(ids.size() * 2);   // the list filled the room: more threads than it held
        }
#elif defined(__linux__)
        DIR* dir = ::opendir("/proc/self/task");
        if (!dir) {
            return {};
        }
        while (auto e = ::readdir(dir)) {
            if (e->d_name[0] != '.') {
                ids.push_back(std::strtoull(e->d_name, nullptr, 10));
            }
        }
        ::closedir(dir);
#endif
        std::sort(ids.begin(), ids.end());
        return ids;
    }

    // One reading of the heap and of the count, taken so that nothing the
    // count saw falls between them: the count before the heap's figure and
    // after it, again until the two agree (a sweep's frees end within a few
    // tries). `moved`: the count moved across a try; `steady`: the two
    // agreed within the tries
    struct DroppedPlainReading {
        size_t heap = 0;
        size_t counted = 0;
        bool moved = false;
        bool steady = false;
    };

    inline DroppedPlainReading dropped_plain_reading() {
        DroppedPlainReading r;
        for (int i = 0; i < 64; ++i) {
            const size_t before = counted_plain_bytes();
            r.heap = memory_meter::process_heap_in_use();
            r.counted = counted_plain_bytes();
            if (r.counted == before) {
                r.steady = true;
                return r;
            }
            r.moved = true;
        }
        return r;
    }

    // Waits until the heap's figure holds still after a loop: three samples
    // 20 ms apart within 4 KB of each other; false when it did not within
    // 2 s (a net, never a measure), and the window then does not count, as
    // one with a change of threads does not: it runs again, and a loop with
    // no window that counts fails, naming it. A block the connections' ends
    // gave back moments before (its count gone) can still stand in the
    // figure for some milliseconds after the loop's last sign (the head
    // comment); read before it falls, it would be taken for what the sweep
    // freed. The wait hides nothing the sweep frees: a block that waits for
    // the sweep is in use at every sample, so the figure it settles at
    // still holds it, and the window's two forced collections take it out
    inline bool dropped_plain_settle() {
        size_t h = memory_meter::process_heap_in_use();
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        for (int same = 0; std::chrono::steady_clock::now() < net;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const size_t now = memory_meter::process_heap_in_use();
            const size_t d = now > h ? now - h : h - now;
            same = d < 4096 ? same + 1 : 0;
            h = now;
            if (same == 3) {
                return true;
            }
        }
        return false;
    }

    template<class One>
    SweptPlain dropped_plain_loop(size_t n, bool input, One& one, size_t& cycles) {
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        const auto s0 = sgcl::collector::get_statistics();
        const size_t c0 = s0.cycles;
        size_t seen = s0.cycles, seen_full = s0.full_cycles;
        size_t last = n;   // the connection during which the loop's last cycle ended (n: none ended)
        size_t kept = 0;   // the connections a young cycle ended during, since the last full one
        for (size_t i = 0; i < n; ++i) {
            one(input);
            const auto st = sgcl::collector::get_statistics();
            if (st.cycles != seen) {
                kept = st.full_cycles != seen_full ? 1 : kept + 1;
                last = i;
                seen = st.cycles;
                seen_full = st.full_cycles;
            }
        }
        const bool settled = dropped_plain_settle();
        const auto s1 = sgcl::collector::get_statistics();
        const size_t c1 = s1.cycles;
        size_t after = 0;   // the connections whose leavings the window holds
        if (c1 != seen) {
            after = s1.full_cycles != seen_full ? 0 : kept;   // a cycle after the last connection, while the figure settled
        } else {
            after = last == n ? n : kept + (n - last - 1);
        }
        cycles += c1 - c0;
        const std::vector<uint64_t> t1 = dropped_plain_threads();
        const DroppedPlainReading r1 = dropped_plain_reading();
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        const size_t c2 = sgcl::collector::get_statistics().cycles;
        if (r1.moved || c2 - c1 > 2) {
            // a cycle ran across the window's first reading besides the two
            // forced ones: it was sweeping the loop's holders there, counted
            // memory or not, as one during the loop
            ++cycles;
        }
        const DroppedPlainReading r2 = dropped_plain_reading();
        const std::vector<uint64_t> t2 = dropped_plain_threads();
        return {r1.heap > r2.heap ? r1.heap - r2.heap : 0, r1.counted > r2.counted ? r1.counted - r2.counted : 0, t1 != t2,
                !r1.steady || !r2.steady, !settled, after};
    }

    // The loop's n times SGCL_DROPPED_PLAIN_SCALE (1 to 64; 1 when unset or
    // out of that range): a measurement's knob for the peak resident memory
    // of a loop at n and at 4n (package 1413), the bounds per connection
    // unchanged
    inline size_t dropped_plain_scale() {
        const char* v = std::getenv("SGCL_DROPPED_PLAIN_SCALE");
        const long k = v ? std::strtol(v, nullptr, 10) : 1;
        return k >= 1 && k <= 64 ? size_t(k) : 1;
    }

    // The windows of one loop, the control's or the input's: again while a
    // cycle ran during one (up to four clean windows) or the threads changed
    // in it or a reading never held still or it held none of the loop's
    // connections (up to eight windows in all); only a window free of a
    // change counts. The control gives what one connection leaves, from its
    // clean window holding the most connections (the larger figure where two
    // hold as many); each input window loses that times the connections it
    // holds, and of those the largest figures count (the head comment)
    struct DroppedPlainWindows {
        double heap = 0;        // the control's: a connection's; the input's: a window's less the control's for its connections
        double counted = 0;
        double uncounted = 0;
        size_t after = 0;       // the connections the window of those figures holds
        size_t least = 0;       // the fewest connections a clean window held
        size_t runs = 0;
        size_t clean = 0;
        size_t changes = 0;
    };

    template<class One>
    DroppedPlainWindows dropped_plain_windows(size_t n, const DroppedPlainWindows* control, One& one, DroppedPlain& d) {
        const bool input = control != nullptr;
        DroppedPlainWindows w;
        while (w.runs < 8 && w.clean < 4) {
            ++w.runs;
            const size_t before = d.cycles;
            const SweptPlain s = dropped_plain_loop(n, input, one, d.cycles);
            if (!s.counts()) {
                d.thread_changes += s.threads_changed;
                d.unsteady += s.unsteady;
                d.unsettled += s.unsettled;
                ++w.changes;
                continue;
            }
            if (s.after == 0) {
                ++d.swept;   // the window holds none of the loop's connections
                ++w.changes;
                continue;
            }
            w.least = w.clean == 0 ? s.after : std::min(w.least, s.after);
            ++w.clean;
            const double held = double(s.after);
            if (!input) {
                const double heap = double(s.heap) / held;
                if (s.after > w.after || (s.after == w.after && heap > w.heap)) {
                    w.after = s.after;
                    w.heap = heap;
                    w.counted = double(s.counted) / held;
                    w.uncounted = double(s.uncounted()) / held;
                }
            } else {
                auto beyond = [&](size_t figure, double each) { return std::max(0.0, double(figure) - each * held); };
                const double heap = beyond(s.heap, control->heap);
                if (w.clean == 1 || heap > w.heap) {
                    w.after = s.after;
                }
                w.heap = std::max(w.heap, heap);
                w.counted = std::max(w.counted, beyond(s.counted, control->counted));
                w.uncounted = std::max(w.uncounted, beyond(s.uncounted(), control->uncounted));
            }
            if (d.cycles == before) {
                break;
            }
        }
        return w;
    }

    // `warm` connections of each kind first: what the process makes once
    // (the workers' lent blocks, a pool's first pages) is not a connection's
    template<class One>
    DroppedPlain dropped_plain(const char* what, size_t n, One&& one, size_t warm = 8) {
        n *= dropped_plain_scale();
        for (size_t i = 0; i < warm; ++i) {
            one(false);
            one(true);
        }
        DroppedPlain d;
        d.n = n;
        const DroppedPlainWindows control = dropped_plain_windows(n, nullptr, one, d);
        if (control.clean == 0) {
            ADD_FAILURE() << "dropped-plain " << what << ": the process's threads changed, the count never held still across a reading, or the heap's figure never held still after the loop, in each of the control's "
                          << control.changes << " windows (" << d.thread_changes << " thread changes, " << d.unsteady << " unsteady readings, " << d.unsettled
                          << " unsettled loops, " << d.swept << " loops swept late so far); no window free of a change to count";
        }
        d.control_runs = control.runs;
        // the control's figures for n connections; the input's, what its
        // window held beyond the control's for as many, over the same base
        auto whole = [n](double each) { return size_t(each * double(n)); };
        d.control = whole(control.uncounted);
        d.control_counted = whole(control.counted);
        d.control_heap = whole(control.heap);
        d.control_after = control.after;
        const DroppedPlainWindows input = dropped_plain_windows(n, &control, one, d);
        if (input.clean == 0) {
            ADD_FAILURE() << "dropped-plain " << what << ": the process's threads changed, the count never held still across a reading, or the heap's figure never held still after the loop, in each of the input's "
                          << input.changes << " windows (" << d.thread_changes << " thread changes, " << d.unsteady << " unsteady readings, " << d.unsettled
                          << " unsettled loops, " << d.swept << " loops swept late so far); no window free of a change to count";
        }
        d.input = d.control + size_t(input.uncounted);
        d.input_counted = d.control_counted + size_t(input.counted);
        d.input_heap = d.control_heap + size_t(input.heap);
        d.input_after = input.after;
        d.input_least = input.least;
        const size_t runs = input.runs;
        std::printf("dropped-plain %s: n=%zu control=%zu input=%zu counted_control=%zu counted_input=%zu cycles=%zu control_runs=%zu input_runs=%zu thread_changes=%zu unsteady=%zu unsettled=%zu swept=%zu control_after=%zu input_after=%zu input_least=%zu per_connection=%.0f counted_per_connection=%.0f heap_per_connection=%.0f\n",
                    what, n, d.control, d.input, d.control_counted, d.input_counted, d.cycles, d.control_runs, runs, d.thread_changes, d.unsteady, d.unsettled, d.swept, d.control_after, d.input_after, d.input_least, d.per_connection(), d.counted_per_connection(), d.heap_per_connection());
        std::fflush(stdout);
        return d;
    }

    // A leak planted to hold the helper to it (DroppedPlainLeak in the s3
    // and webdav tests): plain memory of the ordinary allocator that a
    // managed object holds, made at a connection's start and let go at its
    // end, so the sweep frees it, as a library keeping a block in a dropped
    // connection's state would. Its bytes are written: pages taken.
    struct PlantedLeak {
        std::unique_ptr<char[]> bytes;   // plain: the planted leak itself, freed with the sweep on purpose

        explicit PlantedLeak(size_t n)
        : bytes(new char[n]) {
            std::fill_n(bytes.get(), n, char(1));
        }
    };

    // What a planted leak of `leak` bytes a connection must read as: at
    // least three quarters of its share of the connections the input's
    // window held (the helper's head: a leak reads as leak x after / n),
    // and past `bound` where that window held a quarter of n or more
    inline void expect_planted_leak(const DroppedPlain& d, size_t leak, double bound) {
        ASSERT_GT(d.input_after, 0u) << "the input's window held none of its connections";
        const double share = double(leak) * double(d.input_after) / double(d.n);
        EXPECT_GE(d.heap_per_connection(), 0.75 * share) << "n " << d.n << ": a planted leak of " << leak << " B a connection, the input's window holding "
                                                          << d.input_after << " connections, read " << d.heap_per_connection() << " B a connection";
        if (d.input_after * 4 >= d.n) {
            EXPECT_GE(d.heap_per_connection(), bound) << "n " << d.n << ": a planted leak of " << leak << " B a connection under the test's bound";
        }
    }
}

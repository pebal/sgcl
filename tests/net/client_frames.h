//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a client's coroutine frames hold of a server's answer, counted
// (DESIGN 1433, the clients' side of tests/net/held_counted.h; RULES 3.6 e:
// a local across a suspension is the frame's memory, the frame a holder the
// collector destroys). k clients are let go of by the program while their
// calls wait inside an answer that the test's server began and holds open:
// a client's frame that waits for the rest is reachable while its read is
// registered with the reactor, so what it holds is live, and the collector's
// trigger sees it only counted. The counted plain bytes (collector::
// statistics::plain_bytes, tests/common/plain_bytes.h), read whole (every
// worker's word brought to it first), are waited for to rise by the
// control's rise and k times `want` (30 s a net, not a measure), then read; the servers' ends are closed, each frame ends at the end of its
// connection and gives its local back, and the count is waited for to come
// down again (30 s a net).
// Once with the control's answer (the frame's local left small) and once
// with the input's; the figure is the input's rise less the control's, a
// client. A local on the ordinary allocator is not in the count: over the
// code before the counted form the wait ends at its net and the figure is
// about the control's.
//
// The servers are the tests' own, by hand, over a connection of the library
// on the test's thread (blocking calls, a net of 60 s on each).
#pragma once

#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>
#include <tests/net/held_plain.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

namespace sgcl_test {
    // A test server's end of a connection: what it read and has not taken
    struct ServerEnd {
        sgcl::net::connection c;
        std::string in;

        explicit ServerEnd(const sgcl::net::connection& conn)
        : c(conn) {
            c.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        }

        bool fill(size_t n) {
            while (in.size() < n) {
                char b[16384];
                auto r = c.read(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(b), sizeof b));
                if (!r || *r == 0) {
                    return false;
                }
                in.append(b, *r);
            }
            return true;
        }

        // Read up to and with `marker`, all of it taken
        bool take_through(std::string_view marker) {
            for (;;) {
                if (size_t at = in.find(marker); at != std::string::npos) {
                    in.erase(0, at + marker.size());
                    return true;
                }
                if (!fill(in.size() + 1)) {
                    return false;
                }
            }
        }

        // One line, its CRLF taken off
        bool take_line(std::string& line) {
            for (;;) {
                if (size_t at = in.find("\r\n"); at != std::string::npos) {
                    line = in.substr(0, at);
                    in.erase(0, at + 2);
                    return true;
                }
                if (!fill(in.size() + 1)) {
                    return false;
                }
            }
        }

        bool send(std::string_view b) {
            return bool(c.write(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(b.data()), b.size())));
        }
    };

    // The calls a test lets go of, counted to their ends: a test waits for
    // them (wait_ended) once the servers' ends are closed, so that none runs
    // on past the test (pitfall 17); the program lets go of each call as
    // before, the frame that counts it holding nothing of the call's but its
    // task
    struct LetGo {
        struct Count {
            std::atomic<size_t> started = {0};
            std::atomic<size_t> ended = {0};
        };

        sgcl::tracked_ptr<Count> n = sgcl::make_tracked<Count>();

        template<class T>
        static sgcl::async::task<> to_end(sgcl::async::task<T> t, sgcl::tracked_ptr<Count> n) {
            (void)co_await t;
            n->ended.fetch_add(1);
        }

        template<class T>
        void run(sgcl::async::task<T> t) {
            n->started.fetch_add(1);
            sgcl::async::go(to_end(std::move(t), n));
        }

        // true once every call it ran has ended (60 s a net, not a measure)
        bool wait_ended() const {
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (n->ended.load() != n->started.load() && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return n->ended.load() == n->started.load();
        }
    };

    // The servers' ends kept open past their calls, closed by close() or at
    // the end, and the calls let go of inside them, waited for to their ends
    // once the ends are closed (held_frames and held_heap check it; the
    // destructor waits too)
    struct HeldEnds {
        sgcl::vector<sgcl::net::connection> ends;
        sgcl::vector<sgcl::net::listener> listeners;   // a client's own listener: what it dials again is refused once closed
        LetGo calls;

        template<class T>
        void let_go(sgcl::async::task<T> t) {
            calls.run(std::move(t));
        }

        void keep(const ServerEnd& s) {
            ends.push_back(s.c);
        }

        void keep(const sgcl::net::connection& c) {
            ends.push_back(c);
        }

        void keep(const sgcl::net::listener& l) {
            listeners.push_back(l);
        }

        void close() {
            for (auto& c : ends) {
                (void)c.close();
            }
            ends.clear();
            for (auto& l : listeners) {
                (void)l.close();
            }
            listeners.clear();
        }

        ~HeldEnds() {
            close();
            (void)calls.wait_ended();
        }
    };

    // The figures of held_frames
    struct HeldFrames {
        size_t control = 0;      // the count's rise over the control's clients
        size_t input = 0;        // over the input's
        bool given_back = true;  // the count came down to the start's within the net after the ends closed
        size_t left = 0;         // the count above the start's after that wait, the input's

        double per_client(size_t k) const noexcept {
            return input > control ? double(input - control) / double(k) : 0.0;
        }
    };

    // `open(input, held)`: one client let go of inside an answer, the
    // server's end kept in `held`
    template<class Open>
    HeldFrames held_frames(const char* name, size_t k, size_t want, Open open) {
        HeldFrames f;
        // `over`: the control's rise, which the figure takes off the
        // input's; in the goal, or the wait ends up to it early (imap's
        // command response: a control of 65 536 B a client against a margin
        // of a quarter of `Sent`, 30 000; package 1438)
        // The count is read whole: every worker of the scheduler, where the
        // clients' frames run and take their locals, brings its word to it
        // first (flush_workers_counts, tests/net/held_plain.h). Read as it
        // stood, a worker's word lagged by up to 64 KB, a whole local of
        // 64 KiB: ssh's lying length read 393 200 B for 8 clients, six
        // locals less 16 B, against its goal of 8 times 48 KiB, and ended
        // the wait at its net (the address sanitizer's repeated pass,
        // DESIGN 1669)
        auto whole = [&] {
            EXPECT_TRUE(flush_workers_counts()) << name << ": the workers did not all start within the net";
            return counted_plain_bytes();
        };
        auto hold = [&](bool input, size_t over) -> size_t {
            sgcl::collector::force_collect(true);
            const size_t p0 = whole();
            HeldEnds held;
            for (size_t i = 0; i < k; ++i) {
                open(input, held);
            }
            const size_t goal = p0 + (input ? over + k * want : 0);
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            size_t p1 = whole();
            while (p1 < goal && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                p1 = whole();
            }
            held.close();
            EXPECT_TRUE(held.calls.wait_ended()) << name << ": a call let go of did not end once its connection closed";
            // the frames end at the end of their connections and give their
            // locals back, the clients' states (let go of) go with the sweep;
            // the count lags the truth by up to 64 KB a thread (plain_bytes.h)
            const size_t back = p0 + (p1 > p0 ? (p1 - p0) / 4 : 0) + (size_t(256) << 10);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);   // a net
            for (;;) {
                sgcl::collector::force_collect(true);
                if (counted_plain_bytes() <= back || std::chrono::steady_clock::now() >= end) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const size_t p2 = counted_plain_bytes();
            f.given_back = f.given_back && p2 <= back;
            f.left = p2 > p0 ? p2 - p0 : 0;
            return p1 > p0 ? p1 - p0 : 0;
        };
        f.control = hold(false, 0);
        f.input = hold(true, f.control);
        std::printf("held-frames %s: k=%zu control=%zu input=%zu counted_per_client=%.0f want=%zu given_back=%d left=%zu\n", name, k, f.control, f.input, f.per_client(k), want,
                    int(f.given_back), f.left);
        std::fflush(stdout);
        return f;
    }

    // The process's malloc heap after two waited collections (what the
    // setup left as garbage swept; a held client's frame is reachable)
    inline size_t heap_settled() {
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        return memory_meter::process_heap_in_use();
    }

    // The same loop for a local that the conversion lets go of before the
    // wait (a scope that ends there): nothing of it stays in the frame, so
    // the figure is the process's malloc heap less the count (memory_meter::
    // process_heap_in_use less counted_plain_bytes: what the trigger does
    // not see) while the k clients are held, input less control, a client.
    // `open` returns once the client is past the point under test (the
    // server read what the client writes after it). The count lags the
    // truth by up to 64 KB a thread (plain_bytes.h): a counted rise not yet
    // brought to it reads as uncounted here
    template<class Open>
    HeldFrames held_heap(const char* name, size_t k, Open open) {
        HeldFrames f;
        auto uncounted = [] {
            const size_t heap = heap_settled();
            const size_t counted = counted_plain_bytes();
            return heap > counted ? heap - counted : 0;
        };
        auto hold = [&](bool input, size_t clients) -> size_t {
            const size_t p0 = uncounted();
            HeldEnds held;
            for (size_t i = 0; i < clients; ++i) {
                open(input, held);
            }
            const size_t p1 = uncounted();
            held.close();
            EXPECT_TRUE(held.calls.wait_ended()) << name << ": a call let go of did not end once its connection closed";
            return p1 > p0 ? p1 - p0 : 0;
        };
        // A warm-up of each kind: what the process makes once, for the
        // control's work and for the input's, the input's by one client (a
        // store that kept something a client after its close would be filled
        // by a warm-up of k and read nothing). With the control's alone, what
        // the input's first k clients made once stood in the input's figure:
        // in pop3's list at k 8 five new blocks of 64 KiB (327 680 B), still
        // held after the clients closed and the calls ended (the zone's
        // blocks in use, DESIGN 1662), the figure 330 304 B over the
        // control's, 41 288 B a client, and 0 at k 32 after them;
        // Pop3ClientFrames.AListWaitingForItsUidlHoldsNoListing read 66 032 B
        // a client against its bound of 60 447 (shared, random order, seed
        // 39655)
        (void)hold(false, k);
        (void)hold(true, 1);
        f.control = hold(false, k);
        f.input = hold(true, k);
        std::printf("held-heap %s: k=%zu control=%zu input=%zu uncounted_per_client=%.0f\n", name, k, f.control, f.input, f.per_client(k));
        std::fflush(stdout);
        return f;
    }
}

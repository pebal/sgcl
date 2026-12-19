//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::delay_queue (DESIGN 625) against a model, on the manual clock: the
// input a program of bytes — insert, a burst of inserts, reset, remove,
// advance the clock, try_receive, a drain of everything due, look at
// next() — each run on the queue and on the model, a sorted multiset by
// (time, order of insertion; a reset is an insertion again), the queue's
// specification. What must hold: the same elements come out in the same
// order with their values, remove and reset find what the model finds,
// size() and next() agree; a key that came out or was removed is refused.
// On half the inputs (the first byte's high bit) the queue is closed before
// the drain: the elements not due are dropped (their keys refused), the due
// ones still come out in their order (the heap made again over them,
// DESIGN 1005). Every program runs twice, on a queue of int (its values in
// one plain table) and on a queue of strings, whose values hold a tracked
// word and lie in managed blocks of doubling size (DESIGN 1509: the first
// block of 16 kept when the queue empties, the blocks past it let go of and
// made again; the bursts take the queue past 16, 32, 64 ... up to 4096
// elements, the drains empty it).
// How many inputs reached the blocks is counted over the process and
// reported at its exit: a queue of strings past its first block (more than
// 16 elements), past 64, and one that grew past 16 again after it emptied
// (the blocks made again); a run of 1 000 inputs or more with none past 16 or
// none grown again fails at its exit (a mapping of the operations that lost
// them).
// Memory: the queue holds what the program inserted, at most 4096 elements
// a run (a burst is 3 bytes of input for up to 255 of them): under the
// default parser row's megabyte.
#include <sgcl/async.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Element {
        int64_t when;
        uint64_t order;
        int value;
        bool alive;
    };

    // One clock for the process: installed at the first input, never let go
    async::manual_clock& the_clock() {
        static async::manual_clock* c = [] {
            auto* m = new async::manual_clock();
            m->install();
            return m;
        }();
        return *c;
    }

    // The two kinds of element: the program's value as an int, and as a
    // string holding its digits
    struct Ints {
        using Value = int;

        static int make(int v) noexcept {
            return v;
        }

        static int value(int v) noexcept {
            return v;
        }
    };

    struct Strings {
        using Value = sgcl::string;

        static sgcl::string make(int v) {
            return sgcl::string(std::to_string(v));
        }

        static int value(const sgcl::string& s) {
            return std::stoi(std::string(s.as_string_view()));
        }
    };

    constexpr size_t MostElements = 4096;

    struct Reach {
        size_t inputs = 0;
        size_t past_first = 0;   // a queue of strings past its first block
        size_t past_64 = 0;
        size_t grown_again = 0;  // past 16 again after it emptied
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "delay_queue_fuzz: of %zu inputs, past the first block %zu, past 64 %zu, grown again after an emptying %zu\n",
                     reach.inputs, reach.past_first, reach.past_64, reach.grown_again);
        const bool lost = reach.inputs >= ReachInputs && (reach.past_first == 0 || reach.grown_again == 0);
        if (lost) {
            std::fprintf(stderr, "delay_queue_fuzz: the blocks were never reached: the run fails\n");
        }
        check(!lost);
    }

    template<class Kind>
    void run(const uint8_t* data, size_t size) {
        using V = typename Kind::Value;
        async::manual_clock& clk = the_clock();
        async::delay_queue<V> q;
        std::vector<Element> model;   // by key index
        std::set<std::tuple<int64_t, uint64_t, size_t>> live;   // (time, order, key index) of the elements held: the model's order
        std::vector<typename async::delay_queue<V>::key> keys;   // a std container of plain keys (two integers, no tracked word)
        uint64_t order = 0;
        auto now_ticks = [&] { return clk.now().time_since_epoch().count(); };
        auto model_first_due = [&]() -> int {
            if (live.empty() || std::get<0>(*live.begin()) > now_ticks()) {
                return -1;
            }
            return int(std::get<2>(*live.begin()));
        };
        auto take_model = [&](size_t k) {
            live.erase({model[k].when, model[k].order, k});
            model[k].alive = false;
        };
        auto insert = [&](uint8_t d) {
            const time_point when = d == 255 ? time_point::max() : clk.now() + std::chrono::microseconds(d);
            const int value = int(keys.size());
            keys.push_back(q.insert(Kind::make(value), when));
            model.push_back(Element{when.time_since_epoch().count(), order, value, true});
            live.insert({when.time_since_epoch().count(), order, keys.size() - 1});
            ++order;
        };
        auto receive = [&]() -> bool {   // one try_receive against the model
            auto r = q.try_receive();
            const int m = model_first_due();
            check(bool(r) == (m >= 0));
            if (r) {
                check(Kind::value(*r) == model[size_t(m)].value);
                take_model(size_t(m));
            }
            return bool(r);
        };
        size_t most = 0;   // the most held at once
        bool emptied_after_first = false;
        bool grown_again = false;
        auto note = [&] {
            const size_t held = live.size();
            if (held == 0 && most > 16) {
                emptied_after_first = true;
            } else if (held > 16 && emptied_after_first) {
                grown_again = true;
            }
            most = held > most ? held : most;
        };
        size_t at = 0;
        auto byte = [&]() -> uint8_t { return at < size ? data[at++] : 0; };
        size_t steps = 0;
        while (at < size && steps++ < 4096) {
            const uint8_t op = byte() % 8;
            if (op == 0) {   // insert at now + d (d in microseconds, a byte; 255: the end of time)
                const uint8_t d = byte();
                if (keys.size() < MostElements) {
                    insert(d);
                }
            } else if (op == 1 && !keys.empty()) {   // reset
                const size_t k = byte() % keys.size();
                const uint8_t d = byte();
                const time_point when = d == 255 ? time_point::max() : clk.now() + std::chrono::microseconds(d);
                const bool ok = q.reset(keys[k], when);
                check(ok == model[k].alive);
                if (ok) {
                    live.erase({model[k].when, model[k].order, k});
                    model[k].when = when.time_since_epoch().count();
                    model[k].order = order++;
                    live.insert({model[k].when, model[k].order, k});
                }
            } else if (op == 2 && !keys.empty()) {   // remove
                const size_t k = byte() % keys.size();
                auto r = q.remove(keys[k]);
                check(bool(r) == model[k].alive);
                if (r) {
                    check(Kind::value(*r) == model[k].value);
                    take_model(k);
                }
            } else if (op == 3) {   // the clock forward
                clk.advance(std::chrono::microseconds(byte() % 64));
            } else if (op == 4) {   // try_receive
                (void)receive();
            } else if (op == 5) {   // a burst: n inserts at now + d, d stepping by a byte (no end of time)
                const size_t n = byte();
                const uint8_t step = byte() % 8;
                for (size_t i = 0; i < n && keys.size() < MostElements; ++i) {
                    insert(uint8_t((i * step) % 255));
                }
            } else if (op == 6) {   // the clock past every time but the end of time, everything due drained: the queue emptied unless an element waits for the end of time
                clk.advance(std::chrono::microseconds(256));
                while (receive()) {
                }
            } else {   // size and next
                check(q.size() == live.size());
                auto n = q.next();
                check(bool(n) == !live.empty());
                check(!n || n->time_since_epoch().count() == std::get<0>(*live.begin()));   // the earliest time held
            }
            note();
        }
        if constexpr (std::is_same_v<Kind, Strings>) {
            reach.past_first += most > 16;
            reach.past_64 += most > 64;
            reach.grown_again += grown_again;
        }
        if (size > 0 && (data[0] & 0x80) != 0) {
            q.close();
            for (size_t k = 0; k < model.size(); ++k) {
                if (model[k].alive && model[k].when > now_ticks()) {
                    take_model(k);   // dropped by the close
                }
            }
            check(q.closed() && q.size() == live.size());
            for (size_t k = 0; k < keys.size(); ++k) {
                if (!model[k].alive) {
                    check(!q.deadline(keys[k]));   // a dropped element's key refused
                }
            }
        }
        // the rest drained in order once its time came (the end of time never)
        clk.advance(std::chrono::milliseconds(1));
        while (receive()) {
        }
        q.close();
        check(q.empty());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    run<Ints>(data, size);
    run<Strings>(data, size);
    return 0;
}

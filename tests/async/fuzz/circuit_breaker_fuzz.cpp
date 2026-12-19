//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::circuit_breaker on one thread under a manual clock, driven by a
// sequence of operations read from the input, against a model of its state
// machine: the window of the last outcomes, the shares that open it, the
// open time, the trial calls of the half-open state, reset and trip. Every
// call must be let through or refused as the model says, and the state must
// read as the model's after it. The calls of many threads at once are the
// unit tests' and TSan's (tests/async/circuit_breaker.cpp).
//
// The input: the options in four bytes (window, minimum, failure share,
// half-open trials, slow share and bound), then operations of two bytes.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/async/fuzz/circuit_breaker_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/circuit_breaker.h>
#include <sgcl/async/timer.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <source_location>

namespace {
    using namespace sgcl;
    using namespace std::chrono_literals;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "circuit_breaker_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    struct Model {
        async::circuit_options o;
        async::circuit_state state = async::circuit_state::closed;
        int64_t opened = 0;            // ns of the clock
        std::deque<uint8_t> window;    // bit 0 failed, bit 1 slow
        size_t trials = 0, successes = 0;

        void change(async::circuit_state to, int64_t now) {
            state = to;
            window.clear();
            trials = successes = 0;
            if (to == async::circuit_state::open) {
                opened = now;
            }
        }

        bool allow(int64_t now) {
            if (state == async::circuit_state::open) {
                if (now - opened < o.open_for.nanoseconds()) {
                    return false;
                }
                change(async::circuit_state::half_open, now);
            }
            if (state == async::circuit_state::half_open) {
                if (trials < o.half_open_calls) {
                    ++trials;
                    return true;
                }
                return false;
            }
            return true;
        }

        void record(bool failed, bool slow, int64_t now) {
            if (state == async::circuit_state::half_open) {
                if (failed || slow) {
                    change(async::circuit_state::open, now);
                } else if (++successes >= o.half_open_calls) {
                    change(async::circuit_state::closed, now);
                }
                return;
            }
            if (window.size() == o.window) {
                window.pop_front();
            }
            window.push_back((uint8_t)((failed ? 1 : 0) | (slow ? 2 : 0)));
            size_t f = 0, s = 0;
            for (uint8_t w : window) {
                f += w & 1;
                s += w >> 1 & 1;
            }
            double count = (double)window.size();
            if (window.size() >= o.minimum_calls
                && ((double)f >= o.failure_rate * count || (o.slow_call > duration::zero() && (double)s >= o.slow_rate * count))) {
                change(async::circuit_state::open, now);
            }
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4) {
        return 0;
    }
    async::manual_clock clock;
    clock.install();
    const time_point start = clock::now();
    auto now_ns = [&] { return std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - start).count(); };

    Model m;
    m.o.window = 1 + data[0] % 16;
    m.o.minimum_calls = data[0] >> 4;
    m.o.failure_rate = (1 + data[1] % 10) / 10.0;
    m.o.half_open_calls = 1 + (data[1] >> 4) % 4;
    m.o.slow_rate = (1 + data[2] % 10) / 10.0;
    m.o.slow_call = (data[2] >> 4) ? duration(std::chrono::milliseconds(data[2] >> 4)) : duration::zero();
    m.o.open_for = std::chrono::milliseconds(1 + data[3]);
    async::circuit_breaker b(m.o);

    for (size_t i = 4; i + 1 < size; i += 2) {
        const uint8_t what = data[i];
        const uint8_t arg = data[i + 1];
        switch (what % 7) {
        case 0:
        case 1:
        case 2: {   // a call: failing or not, slow or not
            bool fail = arg & 1;
            int64_t takes = (arg >> 1) % 32;   // ms
            bool want = m.allow(now_ns());
            bool called = false;
            auto r = b.call([&]() -> expected<int, int> {
                called = true;
                if (takes) {
                    clock.advance(std::chrono::milliseconds(takes));
                }
                if (fail) {
                    return unexpected(1);
                }
                return 0;
            });
            check(called == want);
            check(r.has_value() == want);
            if (want) {
                bool slow = m.o.slow_call > duration::zero() && std::chrono::milliseconds(takes) > std::chrono::nanoseconds(m.o.slow_call);
                m.record(fail, slow, now_ns());
            }
            break;
        }
        case 3:   // the clock
            clock.advance(std::chrono::milliseconds(arg));
            break;
        case 4:
            if ((arg & 7) == 0) {
                b.reset();
                m.change(async::circuit_state::closed, now_ns());
            } else if ((arg & 7) == 1) {
                b.trip();
                m.change(async::circuit_state::open, now_ns());
            }
            break;
        case 5: {   // the look
            bool want;
            switch (m.state) {
                case async::circuit_state::closed: want = true; break;
                case async::circuit_state::half_open: want = m.trials < m.o.half_open_calls; break;
                default: want = now_ns() - m.opened >= m.o.open_for.nanoseconds(); break;
            }
            check(b.allows() == want);
            break;
        }
        case 6:   // an exception: a failure
            if (m.allow(now_ns())) {
                bool threw = false;
                try {
                    (void)b.call([]() -> int { throw 1; });
                } catch (int) {
                    threw = true;
                }
                check(threw);
                m.record(true, false, now_ns());
            } else {
                check(!b.call([] { return 1; }).has_value());
            }
            break;
        }
        check(b.state() == m.state);
    }
    clock.uninstall();
    return 0;
}

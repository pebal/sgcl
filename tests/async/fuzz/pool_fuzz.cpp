//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::pool on one thread under a manual clock, driven by a sequence of
// operations read from the input, against a model: the permits, the idle
// resources in the order they came back with their times, the ones out, the
// maker's failures, the health check, max_idle, max_lifetime, max_idle_time
// and the close. A get is carried out only when the model has a permit free
// (a get without one waits for a lease's end, which one thread cannot give);
// it must give the resource the model picks, or the model's error. The
// waits of many tasks are the unit tests' and TSan's (tests/async/pool.cpp).
//
// The input: the options in three bytes, then operations of two bytes.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/async/fuzz/pool_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/pool.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <set>
#include <source_location>

namespace {
    using namespace sgcl;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "pool_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    struct Res {
        int id;
    };

    struct Idle {
        int id;
        int64_t made, returned;
    };

    struct Model {
        async::pool_options o;
        std::deque<Idle> idle;
        int out = 0;              // permits taken by the leases held
        int live = 0;
        bool closed = false;
        int next_id = 0;
        std::set<int> broken;

        bool expired(int64_t made, int64_t returned, int64_t now) const {
            return (o.max_lifetime > duration::zero() && now - made >= o.max_lifetime.nanoseconds())
                || (o.max_idle_time > duration::zero() && now - returned >= o.max_idle_time.nanoseconds());
        }
    };

    struct Held {
        optional<async::pool<Res>::lease> l;
        int64_t made = 0;
    };

    struct Slots {   // the leases hold tracked words: in a managed object
        Held at[4];
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    async::manual_clock clock;
    clock.install();
    const time_point start = clock::now();
    auto now_ns = [&] { return std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - start).count(); };

    Model m;
    m.o.max_size = 1 + data[0] % 4;
    m.o.max_idle = data[0] >> 4 & 3;
    m.o.max_lifetime = (data[1] & 0x0f) ? duration(std::chrono::milliseconds((data[1] & 0x0f) * 10)) : duration::zero();
    m.o.max_idle_time = (data[1] >> 4) ? duration(std::chrono::milliseconds((data[1] >> 4) * 10)) : duration::zero();
    bool fail_next = false;
    std::set<int>* broken = &m.broken;
    async::pool<Res> p([&]() -> expected<Res, int> {
        if (fail_next) {
            return unexpected(1);
        }
        return Res{m.next_id};
    }, [broken](Res& r) { return !broken->count(r.id); }, m.o);
    tracked_ptr<Slots> slots = make_tracked<Slots>();
    (void)data[2];

    for (size_t i = 3; i + 1 < size; i += 2) {
        const uint8_t what = data[i];
        const uint8_t arg = data[i + 1];
        Held& h = slots->at[arg & 3];
        const int64_t now = now_ns();
        switch (what % 7) {
        case 0:
        case 1: {   // a get into a free slot, when a permit is free
            if (h.l || m.out >= (int)m.o.max_size) {
                break;
            }
            fail_next = arg & 0x80;
            auto r = p.get(duration::zero()).wait();
            if (m.closed) {
                check(!r && r.error().why() == async::pool_error::reason::closed);
                break;
            }
            // the model's pick: the expired dropped from the oldest end, the newest idle that is healthy, or a new one
            while (!m.idle.empty() && m.expired(m.idle.front().made, m.idle.front().returned, now)) {
                m.idle.pop_front();
                --m.live;
            }
            optional<Idle> pick;
            while (!m.idle.empty()) {
                Idle c = m.idle.back();
                m.idle.pop_back();
                if (m.broken.count(c.id)) {
                    --m.live;
                    while (!m.idle.empty() && m.expired(m.idle.front().made, m.idle.front().returned, now)) {
                        m.idle.pop_front();
                        --m.live;
                    }
                    continue;
                }
                pick = c;
                break;
            }
            if (pick) {
                check(r.has_value() && (**r).id == pick->id);
                h.made = pick->made;
            } else if (fail_next) {
                check(!r && r.error().why() == async::pool_error::reason::failed);
                break;
            } else {
                check(r.has_value() && (**r).id == m.next_id);
                ++m.next_id;
                ++m.live;
                h.made = now;
            }
            h.l.emplace(std::move(*r));
            ++m.out;
            break;
        }
        case 2: {   // a lease's end: back, or dropped
            if (!h.l) {
                break;
            }
            int id = (**h.l).id;
            h.l.reset();
            --m.out;
            if (m.closed || m.idle.size() >= m.o.max_idle || m.expired(h.made, now, now)) {
                --m.live;
            } else {
                m.idle.push_back(Idle{id, h.made, now});
            }
            break;
        }
        case 3:   // a discard
            if (h.l) {
                h.l->discard();
                check(!(bool)*h.l);
                h.l.reset();
                --m.out;
                --m.live;
            }
            break;
        case 4:   // the clock
            clock.advance(std::chrono::milliseconds(arg % 64));
            break;
        case 5:   // a resource marked broken, or the close
            if ((arg & 0x1f) == 0) {
                p.close();
                if (!m.closed) {
                    m.closed = true;
                    m.live -= (int)m.idle.size();
                    m.idle.clear();
                }
            } else {
                m.broken.insert(arg % 8);
            }
            break;
        case 6:   // the observers
            check(p.closed() == m.closed);
            break;
        }
        check(p.size() == (size_t)m.live);
        check(p.idle() == m.idle.size());
    }
    for (Held& h : slots->at) {
        h.l.reset();
    }
    clock.uninstall();
    return 0;
}

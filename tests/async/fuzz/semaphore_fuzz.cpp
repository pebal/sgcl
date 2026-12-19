//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::semaphore's permits in amounts on one thread, driven by a sequence
// of operations read from the input, against a model: the free permits,
// the maximum, and a list of waiting select cases in their order (the
// cases are made and kept, carried out with otherwise beside them, or
// dropped). try_acquire(n) must succeed exactly when the model has n free
// and nobody waits; release(n) adds up to the maximum and grants the waiting
// cases from the head while they fit, as the model does; a case dropped
// unserved gives back what it was granted and leaves the list. The waits of
// threads and tasks are the unit tests' and TSan's
// (tests/async/semaphore_weighted.cpp).
//
// The input: the permits and the maximum in two bytes, then operations of
// two bytes (what, argument).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/async/fuzz/semaphore_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/select.h>
#include <sgcl/async/semaphore.h>

#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <source_location>

namespace {
    using namespace sgcl;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "semaphore_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    struct Body {
        int* served;
        void operator()() const {
            ++*served;
        }
    };

    using Case = decltype(std::declval<async::semaphore&>().on_acquire(size_t(1), std::declval<Body>()));

    // The model of a case: its amount, whether the model granted it
    struct Pending {
        size_t n;
        bool granted;
    };

    struct Model {
        size_t free = 0;
        size_t max = 0;
        std::deque<Pending> waiting;   // the cases on the list, in order (granted ones are off the list but held)

        bool nobody_waits() const {
            for (auto& p : waiting) {
                if (!p.granted) {
                    return false;
                }
            }
            return true;
        }

        void grant() {
            for (auto& p : waiting) {
                if (p.granted) {
                    continue;
                }
                if (p.n > free) {
                    return;
                }
                free -= p.n;
                p.granted = true;
            }
        }

        void release(size_t n) {
            free = max - free < n ? max : free + n;
            grant();
        }
    };

    struct Slots {   // the cases hold tracked words: in a managed object
        optional<Case> at[4];
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    size_t permits = data[0] % 33, max = data[1] % 33;
    async::semaphore sem(permits, max);
    Model m;
    m.max = max ? max : permits ? permits : 1;
    m.free = permits < m.max ? permits : m.max;
    check(sem.max() == m.max);
    check(sem.available() == m.free);
    tracked_ptr<Slots> slots = make_tracked<Slots>();
    std::optional<size_t> model_of[4];   // the index in m.waiting of each slot's case
    int served = 0;

    auto drop = [&](int k) {
        // the case destroyed unserved: its permits back if granted, its place gone
        if (!slots->at[k]) {
            return;
        }
        size_t idx = *model_of[k];
        Pending p = m.waiting[idx];
        m.waiting.erase(m.waiting.begin() + (long)idx);
        for (auto& o : model_of) {
            if (o && *o > idx) {
                --*o;
            }
        }
        model_of[k].reset();
        slots->at[k].reset();
        if (p.granted) {
            m.release(p.n);
        } else {
            m.grant();
        }
    };

    for (size_t i = 2; i + 1 < size; i += 2) {
        const uint8_t what = data[i];
        const uint8_t arg = data[i + 1];
        const int k = arg & 3;
        const size_t n = (arg >> 2) % 40;   // past the max sometimes
        switch (what % 6) {
        case 0: {   // try_acquire(n)
            bool want = n <= m.max && m.nobody_waits() && n <= m.free;
            check(sem.try_acquire(n) == want);
            if (want) {
                m.free -= n;
            }
            break;
        }
        case 1:   // release(n)
            sem.release(n);
            if (n) {
                m.release(n);
            }
            break;
        case 2: {   // a case made and kept
            drop(k);
            if (n > m.max) {
                break;   // a case never served: not modelled on the list
            }
            bool now = m.nobody_waits() && n <= m.free;
            slots->at[k].emplace(sem.on_acquire(n, Body{&served}));
            m.waiting.push_back(Pending{n, now});
            if (now) {
                m.free -= n;
            }
            model_of[k] = m.waiting.size() - 1;
            break;
        }
        case 3: {   // a kept case carried out beside otherwise
            if (!slots->at[k]) {
                break;
            }
            size_t idx = *model_of[k];
            bool granted = m.waiting[idx].granted;
            int before = served;
            size_t won = async::select(std::move(*slots->at[k]), async::otherwise([] {})).wait();
            check(won == (granted ? 0u : 1u));
            check(served == before + (granted ? 1 : 0));
            if (granted) {
                // served: the permits are the program's now, the case gone
                Pending p = m.waiting[idx];
                (void)p;
                m.waiting.erase(m.waiting.begin() + (long)idx);
                for (auto& o : model_of) {
                    if (o && *o > idx) {
                        --*o;
                    }
                }
                model_of[k].reset();
                slots->at[k].reset();   // the moved-from case: nothing to give back
            } else {
                // the case moved into the select and dropped there: its place gone
                Pending p = m.waiting[idx];
                m.waiting.erase(m.waiting.begin() + (long)idx);
                for (auto& o : model_of) {
                    if (o && *o > idx) {
                        --*o;
                    }
                }
                model_of[k].reset();
                slots->at[k].reset();
                (void)p;
                m.grant();
            }
            break;
        }
        case 4:   // a kept case dropped
            drop(k);
            break;
        case 5:   // the observers
            check(sem.available() == m.free);
            check(sem.max() == m.max);
            break;
        }
        check(sem.available() == m.free);
    }
    for (int k = 0; k < 4; ++k) {
        drop(k);
    }
    check(sem.available() == m.free);
    return 0;
}

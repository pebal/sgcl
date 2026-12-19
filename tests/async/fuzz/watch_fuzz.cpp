//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::watch on one thread, driven by a sequence of operations read from
// the input, against a model: the value, the version, the close, and the
// version each of four receivers has seen. send, update (changing and not),
// close, subscribe, load, has_changed, changed() (carried out only where the
// model says it ends at once: a change there, or the close) and a select of
// on_changed beside otherwise, which must take the otherwise exactly when
// the model has nothing for the receiver. The waits across threads are the
// unit tests' and TSan's (tests/async/watch.cpp).
//
// The input: operations of two bytes (what, argument).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/async/fuzz/watch_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/select.h>
#include <sgcl/async/watch.h>

#include <cstdint>
#include <cstdio>
#include <source_location>

namespace {
    using namespace sgcl;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "watch_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    struct Model {
        int value = 0;
        uint64_t version = 0;
        bool closed = false;
        uint64_t seen[4] = {0, 0, 0, 0};
        bool subscribed[4] = {false, false, false, false};
    };

    struct Receivers {   // receivers hold a tracked word: in a managed object
        explicit Receivers(const async::watch<int>& w)
        : at{w.subscribe(), w.subscribe(), w.subscribe(), w.subscribe()} {
        }

        async::watch<int>::receiver at[4];
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    async::watch<int> w;
    Model m;
    tracked_ptr<Receivers> rs = make_tracked<Receivers>(w);
    for (bool& s : m.subscribed) {
        s = true;
    }
    tracked_ptr<const int> held = w.load();
    int held_value = 0;

    for (size_t i = 0; i + 1 < size; i += 2) {
        const uint8_t what = data[i];
        const uint8_t arg = data[i + 1];
        auto& r = rs->at[arg & 3];
        uint64_t& seen = m.seen[arg & 3];
        switch (what % 10) {
        case 0:
        case 1: {   // send
            bool ok = w.send((int)arg);
            check(ok == !m.closed);
            if (ok) {
                m.value = arg;
                ++m.version;
            }
            break;
        }
        case 2: {   // update, changing or saying it changed nothing
            bool change = arg & 0x80;
            bool ok = w.update([&](int& v) {
                if (!change) {
                    return false;
                }
                v += arg & 0x7f;
                return true;
            });
            check(ok == (!m.closed && change));
            if (ok) {
                m.value += arg & 0x7f;
                ++m.version;
            }
            break;
        }
        case 3:   // close, sometimes
            if ((arg & 0x1f) == 0) {
                w.close();
                m.closed = true;
            }
            break;
        case 4:   // subscribe anew
            r = w.subscribe();
            seen = m.version;
            break;
        case 5: {   // a receiver's load
            check(r.has_changed() == (seen != m.version));
            check(*r.load() == m.value);
            seen = m.version;
            check(r.version() == m.version);
            check(!r.has_changed());
            break;
        }
        case 6: {   // changed(), where it ends at once
            check(r.has_changed() == (seen != m.version));
            check(r.closed() == m.closed);
            if (seen != m.version || m.closed) {
                bool c = r.changed().wait();
                check(c == (seen != m.version));
                seen = m.version;
                check(r.version() == m.version);
            }
            break;
        }
        case 7: {   // a select of the change beside otherwise
            int body = -1;
            size_t k = async::select(r.on_changed([&](bool c) { body = c; }), async::otherwise([] {})).wait();
            bool ready = seen != m.version || m.closed;
            check(k == (ready ? 0u : 1u));
            if (ready) {
                check(body == (seen != m.version ? 1 : 0));
                seen = m.version;
            } else {
                check(body == -1);
            }
            break;
        }
        case 8: {   // the cell's own observers; a snapshot kept stays as it was
            check(*w.load() == m.value);
            check(w.version() == m.version);
            check(w.closed() == m.closed);
            check(*held == held_value);
            if (arg & 1) {
                held = w.load();
                held_value = m.value;
            }
            break;
        }
        case 9: {   // a copy of a receiver is a cursor of its own
            auto& other = rs->at[(arg >> 2) & 3];
            other = r;
            m.seen[(arg >> 2) & 3] = seen;
            check(other.version() == seen);
            break;
        }
        }
    }
    return 0;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent::cache with a weight function on one thread, under a manual
// clock for its time to live, driven by a sequence of operations read from
// the input: puts of values of any weight, replacements, erasures,
// get_or_compute, clears and the passing of time. After every operation the
// weight the cache reports must be the sum of the weights of the entries it
// holds, and at most the capacity; an entry the cache gives must be the
// value last put under its key. The weight under many threads is the unit
// tests' (tests/concurrent/cache_load.cpp).
//
// The input: the capacity and the time to live in two bytes, then
// operations of three bytes.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/concurrent/fuzz/cache_weight_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async/timer.h>
#include <sgcl/concurrent/cache.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <source_location>

namespace {
    using namespace sgcl;

    void check(bool ok, std::source_location at = std::source_location::current()) {
        if (!ok) {
            std::fprintf(stderr, "cache_weight_fuzz: check failed at line %u\n", (unsigned)at.line());
            __builtin_trap();
        }
    }

    using Cache = concurrent::cache<int, string>;
    constexpr int Keys = 32;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    async::manual_clock clock;
    clock.install();
    Cache::options o;
    o.weight = [](const int&, const string& v) { return v.size(); };
    o.ttl = (data[1] & 0x0f) ? Cache::duration(std::chrono::milliseconds((data[1] & 0x0f) * 10)) : Cache::duration::zero();
    o.sample = 1 + (data[1] >> 4) % 8;
    Cache c(data[0], o);
    int last[Keys];   // the length of the value last put under a key, its letter in the low bits
    for (int& l : last) {
        l = -1;
    }

    for (size_t i = 2; i + 2 < size; i += 3) {
        const uint8_t what = data[i];
        const int key = data[i + 1] % Keys;
        const uint8_t arg = data[i + 2];
        const size_t len = arg % 40;
        const char letter = (char)('a' + (arg >> 6));
        switch (what % 6) {
        case 0:
        case 1:
            c.put(key, string(len, letter));
            last[key] = (int)len << 2 | (arg >> 6);
            break;
        case 2:
            (void)c.erase(key);
            break;
        case 3: {
            string v = c.get_or_compute(key, [&] { return string(len, letter); });
            if (auto now = c.get(key)) {
                check(*now == v);
            }
            if (v.size() == len && (v.empty() || v[0] == letter)) {
                last[key] = (int)len << 2 | (arg >> 6);
            }
            break;
        }
        case 4:
            clock.advance(std::chrono::milliseconds(arg % 32));
            break;
        case 5:
            if (arg == 0) {
                c.clear();
            }
            break;
        }
        size_t sum = 0;
        for (int k = 0; k < Keys; ++k) {
            if (auto v = c.get(k)) {
                check(last[k] >= 0);
                check(v->size() == (size_t)(last[k] >> 2));
                check(v->empty() || (*v)[0] == (char)('a' + (last[k] & 3)));
                sum += v->size();
            }
        }
        // the gets above erased what was stale: the weight is the entries' now
        check(c.weight() == sum);
        check(c.weight() <= c.capacity());
    }
    clock.uninstall();
    return 0;
}

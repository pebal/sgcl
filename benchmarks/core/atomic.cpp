//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The operations of an atomic tracked word that store a value (DESIGN 1137):
// the value is taken by reference and read once, its store the one barrier.
// The word lies in a managed object, as a program's shared word does; the
// values are 8 objects taken in turn; no allocation in the loop but in the
// two cases of a new object.
//   atomic sgcl <op> [threads=1] [n=100000000]
//   store          a.store(p, release)
//   ref_store      atomic_ref(h->plain).store(p, release)
//   exchange       a.exchange(p, acq_rel), the old value dropped
//   cas_ok         a.compare_exchange_strong(x, y) then (y, x): each succeeds
//   cas_fail       a.compare_exchange_strong(e, p) against another value: each fails
//                  (and loads the word into e, which the next turn sets back)
//   handle_store   atomic<string>::store(s, release)
//   assign         h->plain = p, the plain assignment (control)
//   load           a.load(acquire) (control)
//   store_new      a.store(make_tracked<Node>(i), release): a new object stored from
//                  its unique_ptr, released on a tracked_ptr first (DESIGN 1377)
//   plain_new      h->plain = make_tracked<Node>(i): a new object released into a
//                  plain word, the untouched release (control of store_new)
//   mixed          every thread at 64 words shared by all: a store, an exchange and a
//                  compare-exchange from the value loaded, n / 3 rounds (the many
//                  threads of DESIGN 1122), with the main thread forcing full
//                  collections one after another until the workers end (Go: runtime.GC())
// Every thread runs n operations; ns/op is the wall time over n (per thread),
// cpu the process's CPU seconds.
#include <benchmarks/common.h>
#include <sgcl/core.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {
    using sgcl::tracked_ptr;

    struct Node {
        long v = 0;
    };

    struct Holder {
        sgcl::atomic<tracked_ptr<Node>> word;
        tracked_ptr<Node> plain;
        sgcl::atomic<sgcl::string> text;
        sgcl::array<sgcl::atomic<tracked_ptr<Node>>, 64> words;
    };

    constexpr int Targets = 8;

    // the sum keeps the loads; the asm keeps a loop whose result is unused
    SGCL_NOINLINE long run(const char* op, long n, const tracked_ptr<Holder>& h, int t) {
        sgcl::array<tracked_ptr<Node>, Targets> objs;
        sgcl::array<sgcl::string, Targets> texts;
        for (int i = 0; i < Targets; ++i) {
            objs[i] = sgcl::make_tracked<Node>(i);
            texts[i] = sgcl::string(std::string(16, char('a' + i)));
        }
        long sum = 0;
        if (!std::strcmp(op, "store")) {
            for (long i = 0; i < n; ++i) {
                h->word.store(objs[i % Targets], std::memory_order_release);
            }
        } else if (!std::strcmp(op, "ref_store")) {
            for (long i = 0; i < n; ++i) {
                sgcl::atomic_ref<tracked_ptr<Node>>(h->plain).store(objs[i % Targets], std::memory_order_release);
            }
        } else if (!std::strcmp(op, "exchange")) {
            for (long i = 0; i < n; ++i) {
                h->word.exchange(objs[i % Targets], std::memory_order_acq_rel);
            }
        } else if (!std::strcmp(op, "cas_ok")) {
            h->word.store(objs[0]);
            for (long i = 0; i < n; i += 2) {
                sum += h->word.compare_exchange_strong(objs[0], objs[1], std::memory_order_acq_rel);
                sum += h->word.compare_exchange_strong(objs[1], objs[0], std::memory_order_acq_rel);
            }
        } else if (!std::strcmp(op, "cas_fail")) {
            h->word.store(objs[0]);
            tracked_ptr<Node> e;
            for (long i = 0; i < n; ++i) {
                e = objs[1 + i % (Targets - 1)];
                sum += !h->word.compare_exchange_strong(e, objs[i % Targets], std::memory_order_acq_rel);
            }
        } else if (!std::strcmp(op, "handle_store")) {
            for (long i = 0; i < n; ++i) {
                h->text.store(texts[i % Targets], std::memory_order_release);
            }
        } else if (!std::strcmp(op, "assign")) {
            for (long i = 0; i < n; ++i) {
                h->plain = objs[i % Targets];
            }
        } else if (!std::strcmp(op, "store_new")) {
            for (long i = 0; i < n; ++i) {
                h->word.store(sgcl::make_tracked<Node>(i), std::memory_order_release);
            }
        } else if (!std::strcmp(op, "plain_new")) {
            for (long i = 0; i < n; ++i) {
                h->plain = sgcl::make_tracked<Node>(i);
            }
        } else if (!std::strcmp(op, "load")) {
            for (long i = 0; i < n; ++i) {
                sum += h->word.load(std::memory_order_acquire) != nullptr;
            }
        } else {   // mixed
            for (long i = 0; i < n; i += 3) {
                auto& w = h->words[(i + t * 7) % 64];
                w.store(objs[i % Targets], std::memory_order_release);
                tracked_ptr<Node> old = w.exchange(objs[(i + 1) % Targets], std::memory_order_acq_rel);
                sum += w.compare_exchange_strong(old, objs[(i + 2) % Targets], std::memory_order_acq_rel);
            }
        }
        asm volatile("" : : "r"(sum) : "memory");
        return sum;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "store";
    const char* ops[] = {"store", "ref_store", "exchange", "cas_ok", "cas_fail", "handle_store", "assign", "load", "store_new", "plain_new", "mixed"};
    bool known = false;
    for (const char* o : ops) {
        known = known || !std::strcmp(o, op);
    }
    if (!bench::has_variant(variant, {"sgcl"}) || !known) {
        std::fprintf(stderr, "usage: atomic sgcl <store|ref_store|exchange|cas_ok|cas_fail|handle_store|assign|load|store_new|plain_new|mixed> [threads] [n]\n");
        return 2;
    }
    int threads = argc > 3 ? std::atoi(argv[3]) : 1;
    long n = argc > 4 ? std::atol(argv[4]) : 100'000'000;
    if (threads < 1 || n < 3) {
        std::fprintf(stderr, "atomic: threads >= 1 and n >= 3\n");
        return 2;
    }
    tracked_ptr<Holder> h = sgcl::make_tracked<Holder>();
    h->word.store(sgcl::make_tracked<Node>());
    run(op, n / 100, h, 0);   // the warm-up: the measured path, a hundredth of the run
    std::vector<std::thread> ws;
    std::atomic<int> running{threads};
    long collections = 0;
    double cpu0 = bench::cpu_seconds();
    auto t0 = bench::Clock::now();
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t] {
            run(op, n, h, t);
            running.fetch_sub(1);
        });
    }
    if (!std::strcmp(op, "mixed")) {
        while (running.load() > 0) {
            sgcl::collector::force_collect(true);
            ++collections;
        }
    }
    for (auto& w : ws) {
        w.join();
    }
    double s = bench::seconds_since(t0);
    std::printf("%s op=%s threads=%d n=%ld ns/op=%.3f cpu=%.2fs collections=%ld\n", variant, op, threads, n, s * 1e9 / n, bench::cpu_seconds() - cpu0, collections);
}

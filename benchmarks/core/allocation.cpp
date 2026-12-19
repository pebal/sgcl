//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Allocation throughput per thread, n objects of one size on each thread,
// in one of two modes:
// - loop (slots 0, the default): each thread allocates in a loop and keeps
//   only the newest object, so every allocation also retires one (freed at
//   once by shared_ptr/unique_ptr, by the collector for SGCL). malloc cycles
//   between the same two blocks there, both in the cache: its best case.
// - slots (slots S > 0): each thread makes an array of S empty slots before
//   the timer starts, the threads start together, and every round fills the
//   slots in index order with new objects and then empties them in index
//   order (unique_ptr/shared_ptr free at once; SGCL's unique_ptr runs the
//   destructor and leaves the slot to the collector's sweep), until the
//   thread has allocated n objects; the last round may fill only part of the
//   array. Up to S objects live at once on each thread, as in a program
//   (65536 slots of 4096 bytes are 256 MB per thread).
//   allocation <sgcl|shared|unique> [threads=1] [size=32] [iterations=20000000] [slots=0]
// The size 131072 is sgcl's alone, in loop mode: a vector's buffer of that
// many bytes, a range of pages, the path of a block past a page's data;
// its iterations default to a 1024th.
// Two variants take a block of plain memory of `size` bytes, any size, in
// place of an object (DESIGN 1399): malloc, the system's allocator alone, and
// counted, sgcl::detail::counted_alloc and counted_free, the library's
// counted allocator over it: what the count costs a block taken and given
// back (the loop: a block taken and the one before it given back; slots: S
// blocks held and given back in turn). No Go equivalent: Go counts no memory
// outside its heap. Their iterations default to 20000000 up to 1 KB, a
// quarter up to 32 KB and a sixty-fourth past it.
//   allocation <malloc|counted> [threads=1] [size=64] [iterations] [slots=0]
// One variant times the heap's start (DESIGN 1643): the process's first
// managed object, which makes the heap and its tables, after the program
// has taken, written and freed a block of plain memory of `mb` megabytes
// (an input read and dropped; 0: none), which the system's allocator keeps
// for its next large requests. Prints the microseconds of that first
// make_tracked; the peak resident size is the run's (/usr/bin/time -l). No
// Go equivalent.
//   allocation start [mb=64]
// Prints nanoseconds per allocation (wall time of the slowest thread / n,
// the allocation and its free), the same for the fill loops alone (the
// slowest thread's summed fill time / n; the whole time in loop mode) and
// the process CPU time in seconds.
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core.h>
#include <sgcl/core/vector.h>
// The counted variant needs the counted allocator; a tree before it (DESIGN
// 1400) builds the rest, so that a measurement's side A at such a tip runs
// the object variants of this source
#if __has_include(<src/core/detail/counted_memory.h>)
#include <src/core/detail/counted_memory.h>
#define SGCL_BENCH_COUNTED 1
#else
#define SGCL_BENCH_COUNTED 0
#endif

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <utility>

template<size_t N>
struct Obj {
    char pad[N];
};

struct Result {
    double ns;        // per allocation, the allocation and its free
    double fill_ns;   // per allocation, the fill loops alone
};

template<class T>
Result run_sgcl(int threads, long n) {
    std::vector<std::thread> ws;
    auto t0 = bench::Clock::now();
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&] {
            sgcl::unique_ptr<T> keep;
            for (long i = 0; i < n; ++i) {
                keep = sgcl::make_tracked<T>();
            }
        });
    }
    for (auto& w : ws) {
        w.join();
    }
    double ns = bench::seconds_since(t0) * 1e9 / n;
    return {ns, ns};
}

// A buffer of `bytes` past a page's data, a range of pages
// (object_allocator.h), the object of the size 131072: a vector's buffer
// reserved and handed to the one the thread keeps, the one before it left
// to the collector. Its bytes are not zeroed (a type without pointer words)
Result run_sgcl_range(int threads, long n, size_t bytes) {
    std::vector<std::thread> ws;
    auto t0 = bench::Clock::now();
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([n, bytes] {
            sgcl::vector<char> keep;
            for (long i = 0; i < n; ++i) {
                sgcl::vector<char> v;
                v.reserve(bytes);
                keep = std::move(v);
            }
        });
    }
    for (auto& w : ws) {
        w.join();
    }
    double ns = bench::seconds_since(t0) * 1e9 / n;
    return {ns, ns};
}

template<class T>
Result run_shared(int threads, long n) {
    std::vector<std::thread> ws;
    auto t0 = bench::Clock::now();
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&] {
            std::shared_ptr<T> keep;
            for (long i = 0; i < n; ++i) {
                keep = std::make_shared<T>();
            }
        });
    }
    for (auto& w : ws) {
        w.join();
    }
    double ns = bench::seconds_since(t0) * 1e9 / n;
    return {ns, ns};
}

template<class T>
Result run_unique(int threads, long n) {
    std::vector<std::thread> ws;
    auto t0 = bench::Clock::now();
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&] {
            std::unique_ptr<T> keep;
            for (long i = 0; i < n; ++i) {
                keep = std::make_unique<T>();
            }
        });
    }
    for (auto& w : ws) {
        w.join();
    }
    double ns = bench::seconds_since(t0) * 1e9 / n;
    return {ns, ns};
}

// Slot mode for any of the three: Slots is the array type, made on each
// thread's stack inside its lambda (an sgcl handle never rides in a lambda
// copied into std::thread), make returns a new object for a slot
template<class Slots, class Make>
Result run_slots(int threads, long n, long slots, Make make) {
    std::vector<std::thread> ws;
    std::vector<double> fill(threads);
    std::atomic<int> ready = 0;
    std::atomic<bool> go = false;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([&, t] {
            Slots s(slots);
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            double f = 0;
            for (long done = 0; done < n;) {
                long k = std::min(slots, n - done);
                auto f0 = bench::Clock::now();
                for (long i = 0; i < k; ++i) {
                    s[i] = make();
                }
                f += bench::seconds_since(f0);
                for (long i = 0; i < k; ++i) {
                    s[i].reset();
                }
                done += k;
            }
            fill[t] = f;
        });
    }
    while (ready.load(std::memory_order_acquire) < threads) {
        std::this_thread::yield();
    }
    auto t0 = bench::Clock::now();
    go.store(true, std::memory_order_release);
    for (auto& w : ws) {
        w.join();
    }
    double ns = bench::seconds_since(t0) * 1e9 / n;
    return {ns, *std::max_element(fill.begin(), fill.end()) * 1e9 / n};
}

// A block of plain memory of the counted allocator or of the system's alone,
// given back by its destructor; its first byte written, so that the block is
// touched as a holder's would be
template<bool Counted>
class Block {
public:
    Block() noexcept = default;
    explicit Block(size_t bytes) noexcept
        : _p(take(bytes))
        , _bytes(bytes) {
        static_cast<volatile char*>(_p)[0] = 1;
    }
    Block(Block&& other) noexcept
        : _p(std::exchange(other._p, nullptr))
        , _bytes(other._bytes) {
    }
    Block& operator=(Block&& other) noexcept {
        if (this != &other) {
            reset();
            _p = std::exchange(other._p, nullptr);
            _bytes = other._bytes;
        }
        return *this;
    }
    ~Block() {
        reset();
    }
    void reset() noexcept {
        if (void* p = std::exchange(_p, nullptr)) {
#if SGCL_BENCH_COUNTED
            if constexpr (Counted) {
                sgcl::detail::counted_free(p, _bytes);
                return;
            }
#endif
            std::free(p);
        }
    }

private:
    static void* take(size_t bytes) noexcept {
#if SGCL_BENCH_COUNTED
        if constexpr (Counted) {
            return sgcl::detail::counted_alloc(bytes);
        }
#endif
        return std::malloc(bytes);
    }

    void* _p = nullptr;
    size_t _bytes = 0;
};

template<bool Counted>
Result run_blocks(int threads, long n, long slots, size_t bytes) {
    if (slots) {
        return run_slots<std::vector<Block<Counted>>>(threads, n, slots, [bytes] { return Block<Counted>(bytes); });
    }
    // Each thread times its own loop, which takes its constants by value: a
    // loop that read them through the main thread's frame shared that line
    // with whatever lay beside it and measured the sharing, not the count
    // (review of package 1400, F4). The figure is the median of the threads'
    // own, the slowest beside it
    std::vector<double> own(static_cast<size_t>(threads));
    std::atomic<int> ready = 0;
    std::atomic<bool> go = false;
    std::vector<std::thread> ws;
    for (int t = 0; t < threads; ++t) {
        ws.emplace_back([n, bytes, &ready, &go, out = &own[size_t(t)]] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            auto t0 = bench::Clock::now();
            Block<Counted> keep;
            for (long i = 0; i < n; ++i) {
                keep = Block<Counted>(bytes);
            }
            *out = bench::seconds_since(t0) * 1e9 / double(n);
        });
    }
    while (ready.load(std::memory_order_acquire) < threads) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);
    for (auto& w : ws) {
        w.join();
    }
    std::sort(own.begin(), own.end());
    return {own[own.size() / 2], own.back()};
}

template<class T>
Result run(const char* variant, int threads, long n, long slots) {
    if (!std::strcmp(variant, "sgcl")) {
        if (slots) return run_slots<sgcl::vector<sgcl::unique_ptr<T>>>(threads, n, slots, [] { return sgcl::make_tracked<T>(); });
        return run_sgcl<T>(threads, n);
    }
    if (!std::strcmp(variant, "shared")) {
        if (slots) return run_slots<std::vector<std::shared_ptr<T>>>(threads, n, slots, [] { return std::make_shared<T>(); });
        return run_shared<T>(threads, n);
    }
    if (slots) return run_slots<std::vector<std::unique_ptr<T>>>(threads, n, slots, [] { return std::make_unique<T>(); });
    return run_unique<T>(threads, n);
}

// The heap's start after a freed block of plain memory (the variant start)
int run_start(long mb) {
    const size_t bytes = size_t(mb) << 20;
    if (bytes) {
        auto block = static_cast<volatile char*>(std::malloc(bytes));
        if (!block) {
            std::fprintf(stderr, "start: no block of %ld MB\n", mb);
            return 1;
        }
        for (size_t i = 0; i < bytes; i += 4096) {   // every page written, as an input's would be
            block[i] = 1;
        }
        std::free(const_cast<char*>(block));
    }
    auto t0 = bench::Clock::now();
    auto first = sgcl::make_tracked<Obj<32>>();
    const double us = bench::seconds_since(t0) * 1e6;
    std::printf("start freed_mb=%ld start_us=%.1f object=%d\n", mb, us, first ? 1 : 0);
    return 0;
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!std::strcmp(variant, "start")) {
        return run_start(argc > 2 ? std::atol(argv[2]) : 64);
    }
    int threads = argc > 2 ? std::atoi(argv[2]) : 1;
    const bool blocks = bench::has_variant(variant, {"malloc", "counted"});
    int size = argc > 3 ? std::atoi(argv[3]) : blocks ? 64 : 32;
    long n = argc > 4 ? std::atol(argv[4]) : 20'000'000;
    long slots = argc > 5 ? std::atol(argv[5]) : 0;
    if (!bench::has_variant(variant, {"sgcl", "shared", "unique", "malloc", "counted"}) || threads < 1 || slots < 0
        || size < 1 || (!SGCL_BENCH_COUNTED && !std::strcmp(variant, "counted"))) {
        std::fprintf(stderr, "usage: allocation <sgcl|shared|unique> [threads] [size: 8|32|256|4096|131072 (sgcl, loop)] [iterations] [slots: 0 (loop)|1024|65536]\n"
                             "       allocation <malloc|counted> [threads] [size: bytes, 64 by default] [iterations] [slots]\n");
        return 2;
    }
    if (blocks) {
        if (argc <= 4) {
            n = size <= 1024 ? n : size <= 32768 ? n / 4 : n / 64;
        }
        bool counted = !std::strcmp(variant, "counted");
        Result r = counted ? run_blocks<true>(threads, n, slots, size_t(size)) : run_blocks<false>(threads, n, slots, size_t(size));
        if (slots) {
            std::printf("%s mode=slots slots=%ld threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs\n", variant, slots,
                        threads, size, r.ns, r.fill_ns, bench::cpu_seconds());
        } else {   // a thread's own ns, the median of the threads and the slowest
            std::printf("%s mode=loop slots=0 threads=%d size=%d ns/alloc=%.2f slowest_ns=%.2f cpu=%.2fs\n", variant, threads,
                        size, r.ns, r.fill_ns, bench::cpu_seconds());
        }
        return 0;
    }
    if (size == 131072) {   // the sgcl variant in loop mode alone: a range of pages
        if (std::strcmp(variant, "sgcl") || slots) {
            std::fprintf(stderr, "size 131072: the sgcl variant in loop mode alone\n");
            return 2;
        }
        Result r = run_sgcl_range(threads, argc > 4 ? n : n / 1024, 131072);
        std::printf("%s mode=loop slots=0 threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs\n", variant, threads, size,
                    r.ns, r.fill_ns, bench::cpu_seconds());
        return 0;
    }
    bench::GcLine gc;   // SGCL_BENCH_GC=1 and the sgcl variant: the collector's counters over the run, its CPU among them
    Result r = size == 8 ? run<Obj<8>>(variant, threads, n, slots)
             : size == 256 ? run<Obj<256>>(variant, threads, n / 4, slots)
             : size == 4096 ? run<Obj<4096>>(variant, threads, n / 16, slots)
             : run<Obj<32>>(variant, threads, n, slots);
    std::printf("%s mode=%s slots=%ld threads=%d size=%d ns/alloc=%.2f fill_ns=%.2f cpu=%.2fs\n",
                variant, slots ? "slots" : "loop", slots, threads, size, r.ns, r.fill_ns, bench::cpu_seconds());
    if (!std::strcmp(variant, "sgcl")) {
        gc.print("allocation", double(n) * threads);
    }
}

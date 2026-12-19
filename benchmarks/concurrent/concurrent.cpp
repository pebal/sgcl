//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The lock-free containers shared by every thread: concurrent::queue
// (Michael–Scott), concurrent::stack (Treiber), concurrent::sorted_map and
// concurrent::sorted_set (a skip list) and concurrent::map (a
// split-ordered list), against what C++ has without a collector and
// against Go and Java (benchmarks/go/concurrent,
// benchmarks/java/Concurrent.java: the same shapes, Java's
// ConcurrentLinkedQueue, ConcurrentLinkedDeque, ConcurrentSkipListMap,
// ConcurrentSkipListSet and ConcurrentHashMap). An element is an Item
// object of one long: what the containers hold in every language, a
// pointer to an object; the set holds the longs.
//   concurrent <queue|stack> <sgcl|mutex|shared> [threads=4] [mode=mixed] [n=200000]
//   concurrent <map|umap|set> <sgcl|mutex|rwlock> [threads=4] [keys=200000] [n=200000]
//   concurrent cow <sgcl|shared|rwlock> [threads=16] [n=2000000]
//   concurrent spsc sgcl [threads=2] [capacity=1024] [n=200000]   (one producer, one consumer: spsc_queue)
//   concurrent cache <sgcl|mutex> [threads=4] [capacity=10000] [n=1000000]   (an LRU cache over twice its capacity of keys, 90% gets; mutex: map and list under a mutex)
//   concurrent cacheweighted <sgcl|mutex> [threads=2 x the cores] [keys=1] [n=2000000]   (a cache with a weight
//                    function, every thread putting over `keys` keys at once: each put a replacement of the value and its
//                    weight under the entry's lock, per put; mutex: a std::map and the total weight under a std::mutex)
//   concurrent cacheload sgcl [threads=1] [capacity=10000] [n=2000000]   (co_await get_or_load(k, load) in one task, every call a hit of a full cache: per call)
//   concurrent cacheloadmiss sgcl [threads=1] [capacity=10000] [n=1000000]   (the same, every call a miss: a key never seen, the flight made, the load, the put evicting the oldest: per call)
//   concurrent bcast <sgcl|task> [subscribers=1] [capacity=1024] [n=1000000]   (one sender thread, the subscribers threads receiving every value; task: the subscribers as sgcl::tasks on the scheduler)
//   concurrent chan <sgcl|task|mutex> [threads=4] [capacity=64] [n=200000]   (task: the producers and consumers as sgcl::tasks on the scheduler)
//   concurrent counter <sgcl|atomic> [threads=8] [n=10000000]   (every thread adds 1 n times to one count: concurrent::counter, or a std::atomic<int64_t>'s fetch_add)
//   concurrent uiter sgcl [threads=4] [keys=100000] [calls=1000] [drain=20000]   (concurrent::map after its elements are erased: begin, empty, churn, iteration, the drain, clear, a wave, the longest erase of a chain)
//   concurrent wmap sgcl [threads=4] [objects=10000] [n=1000000]   (a weak map of live objects: half insertions, half lookups)
//   concurrent <wmap_churn|wset_churn> sgcl [threads=4] [window=1024] [n=1000000]   (every thread's window of live
//                    objects: an insertion, two lookups, an erasure by the object or through an iterator or the
//                    object left to die, per step)
//   concurrent <wmap_clear|wmap_sweep> sgcl 1 [n=1000000] [rounds=5]   (clear() of n live entries, sweep() of n dead
//                    ones: per entry, the best round)
//   concurrent build sgcl <smap|sset|umap|uset> [keys=1000] [rounds=1000]   (one thread builds a sorted_map, sorted_set,
//                    map or set from a range of `keys` distinct shuffled keys, `rounds` times: per element, the sort and the
//                    links of the build from a range; no Go or Java twin, neither has a build from a range)
// queue, stack: mixed, every thread pushes an item and pops one, n times
// over; pairs, half the threads push n items each, the other half pop n
// each. stack: the head at 8 line offsets in turn, n / 8 per thread at
// each (benchmarks/line_spread.h); ns/op is the median over the offsets,
// slow the mean of the slowest two. mutex: the std container of shared_ptr under a std::mutex, the
// classic answer without a collector; shared: the same lock-free
// algorithm on the standard library's atomic operations on shared_ptr
// (a lock inside), as far as they take it.
// map, umap, set: three phases, each timed on its own: insert, the
// threads insert `keys` disjoint keys; find, every thread looks up n
// random keys of those; mixed, every thread does n operations over twice
// the key range, 80% lookups, 10% insertions, 10% erasures. mutex: the
// std container (std::map, std::unordered_map of shared_ptr, std::set)
// under a std::mutex; rwlock: the same under a std::shared_mutex, the
// lookups as readers.
// cow: copy_on_write over an array of 64 longs; threads - 1 readers each
// take a snapshot and sum it n times, one writer replaces the value
// (a copy with one element changed) as fast as it can meanwhile. shared:
// std::shared_ptr<const array> with the atomic operations of <memory>;
// rwlock: the array under a std::shared_mutex, the readers as readers,
// the writer changing it in place.
// chan: a channel of the given capacity (0: a rendezvous) between
// threads / 2 producers, each sending n items, and threads / 2
// consumers; mutex: std::queue under a std::mutex with two condition
// variables, the classic bounded queue. Go: its channel; Java:
// ArrayBlockingQueue, SynchronousQueue for capacity 0.
// uiter: what a concurrent::map's begin() and empty() cost once the
// elements it held are erased (the buckets in use fall back as they go,
// and the dummies of the buckets given up leave with the operations that
// pass them, DESIGN 800, 864), beside the paths around them: the threads insert `keys`
// disjoint keys (insert) and erase them (erase); one thread then calls
// empty() (empty_first: the first call, in microseconds; empty: the calls
// after) and begin() `calls` times each, then churns the emptied map
// `calls` times (churn: an insertion into any bucket, its erasure and
// empty(), per round); the keys go in again and one thread walks the map
// (iterate, a step per element); the drain, one thread erasing begin()
// until empty() of a map of `drain` keys (per element); clear() of the
// refilled map (clear: per element; it lowers the buckets in use to the
// floor first and takes the dead dummies out as it goes); a wave, the
// threads filling a fresh map with `keys`, erasing seven eighths and
// filling it again, four times (wave: per insertion or erasure, the
// lowerings, the retirements and the regrowth amortized); and the longest
// single erase of a chain, one thread erasing the `keys` of a fresh map
// one by one (erase_max_ms: the longest erasure, in milliseconds, with the
// buckets in use before and after it, buckets_before and buckets_after:
// an erasure that lowers them writes one word, where DESIGN 800's shrink
// walked the list twice). Go: sync.Map, Range for begin and empty
// (stopped at the first element) and for the iteration; it never lowers
// its buckets, so wave is the price of following the elements down and
// no erase_max_ms.
// Prints nanoseconds per operation and the process CPU time.
#include <benchmarks/common.h>
#include <benchmarks/line_spread.h>
#include <benchmarks/placement.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/concurrent.h>

using namespace sgcl::async;

#include <array>
#include <atomic>
#include <condition_variable>
#include <latch>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <shared_mutex>
#include <stack>
#include <unordered_map>
#include <thread>
#include <vector>

namespace {
    struct Item {
        long value;
    };

    struct SgclQueue {
        sgcl::concurrent::queue<sgcl::tracked_ptr<Item>> q;
        void push(long v) {
            q.emplace(sgcl::make_tracked<Item>(v));
        }
        long pop() {
            auto p = q.try_pop();
            return p ? (*p)->value : -1;
        }
    };

    struct SgclStack {
        sgcl::concurrent::stack<sgcl::tracked_ptr<Item>> s;
        void push(long v) {
            s.emplace(sgcl::make_tracked<Item>(v));
        }
        long pop() {
            auto p = s.try_pop();
            return p ? (*p)->value : -1;
        }
    };

    struct SgclMap {
        sgcl::concurrent::sorted_map<long, sgcl::tracked_ptr<Item>> m;
        bool insert(long k) {
            return m.try_emplace(k, sgcl::make_tracked<Item>(k)).second;
        }
        long find(long k) {
            auto it = m.find(k);
            return it != m.end() ? it->second->value : -1;
        }
        bool erase(long k) {
            return m.erase(k) != 0;
        }
    };

    struct MutexQueue {
        std::queue<std::shared_ptr<Item>> q;
        std::mutex mutex;
        void push(long v) {
            auto p = std::make_shared<Item>(v);
            std::lock_guard lock(mutex);
            q.push(std::move(p));
        }
        long pop() {
            std::shared_ptr<Item> p;
            {
                std::lock_guard lock(mutex);
                if (q.empty()) {
                    return -1;
                }
                p = std::move(q.front());
                q.pop();
            }
            return p->value;
        }
    };

    struct MutexStack {
        std::stack<std::shared_ptr<Item>> s;
        std::mutex mutex;
        void push(long v) {
            auto p = std::make_shared<Item>(v);
            std::lock_guard lock(mutex);
            s.push(std::move(p));
        }
        long pop() {
            std::shared_ptr<Item> p;
            {
                std::lock_guard lock(mutex);
                if (s.empty()) {
                    return -1;
                }
                p = std::move(s.top());
                s.pop();
            }
            return p->value;
        }
    };

    // The Michael–Scott queue on shared_ptr: the head, the tail and every
    // link an atomic shared_ptr through the free functions of <memory>,
    // which the standard library implements with a lock. The element is
    // read before the head is swung, as the paper has it, since the node
    // may be freed by another consumer's release right after.
    struct SharedQueue {
        struct Node {
            std::shared_ptr<Node> next;
            std::unique_ptr<Item> item;
        };
        std::shared_ptr<Node> head = std::make_shared<Node>();
        std::shared_ptr<Node> tail = head;
        void push(long v) {
            auto n = std::make_shared<Node>();
            n->item = std::make_unique<Item>(v);
            for (;;) {
                auto t = std::atomic_load(&tail);
                auto next = std::atomic_load(&t->next);
                if (next) {
                    std::atomic_compare_exchange_weak(&tail, &t, next);
                    continue;
                }
                std::shared_ptr<Node> null;
                if (std::atomic_compare_exchange_weak(&t->next, &null, n)) {
                    std::atomic_compare_exchange_strong(&tail, &t, n);
                    return;
                }
            }
        }
        long pop() {
            for (;;) {
                auto h = std::atomic_load(&head);
                auto next = std::atomic_load(&h->next);
                if (!next) {
                    return -1;
                }
                auto t = std::atomic_load(&tail);
                if (h == t) {
                    std::atomic_compare_exchange_weak(&tail, &t, next);
                    continue;
                }
                long v = next->item->value;
                if (std::atomic_compare_exchange_weak(&head, &h, next)) {
                    return v;
                }
            }
        }
    };

    // the backoff of the SGCL stack, so that the algorithms are the same
    struct SharedStack {
        struct Node {
            std::shared_ptr<Node> next;
            std::unique_ptr<Item> item;
        };
        std::shared_ptr<Node> head;
        void push(long v) {
            auto n = std::make_shared<Node>();
            n->item = std::make_unique<Item>(v);
            n->next = std::atomic_load(&head);
            sgcl::detail::Backoff backoff;
            while (!std::atomic_compare_exchange_weak(&head, &n->next, n)) {
                backoff();
            }
        }
        long pop() {
            auto h = std::atomic_load(&head);
            sgcl::detail::Backoff backoff;
            while (h && !std::atomic_compare_exchange_weak(&head, &h, h->next)) {
                backoff();
            }
            return h ? h->item->value : -1;
        }
    };

    struct SgclUmap {
        sgcl::concurrent::map<long, sgcl::tracked_ptr<Item>> m;
        bool insert(long k) {
            return m.try_emplace(k, sgcl::make_tracked<Item>(k)).second;
        }
        long find(long k) {
            auto it = m.find(k);
            return it != m.end() ? it->second->value : -1;
        }
        bool erase(long k) {
            return m.erase(k) != 0;
        }
    };

    struct SgclSet {
        sgcl::concurrent::sorted_set<long> s;
        bool insert(long k) {
            return s.insert(k).second;
        }
        long find(long k) {
            return s.contains(k) ? k : -1;
        }
        bool erase(long k) {
            return s.erase(k) != 0;
        }
    };

    // the std container under a lock: M the container, Mutex the lock,
    // Reader the guard of a lookup (a shared_lock under a shared_mutex)
    template<class M, class Mutex, template<class> class Reader>
    struct Locked {
        M m;
        Mutex mutex;
        bool insert(long k) {
            if constexpr (requires { m.try_emplace(k, std::shared_ptr<Item>()); }) {
                auto p = std::make_shared<Item>(k);
                std::unique_lock lock(mutex);
                return m.try_emplace(k, std::move(p)).second;
            } else {
                std::unique_lock lock(mutex);
                return m.insert(k).second;
            }
        }
        long find(long k) {
            Reader<Mutex> lock(mutex);
            auto it = m.find(k);
            if (it == m.end()) {
                return -1;
            }
            if constexpr (requires { it->second; }) {
                return it->second->value;
            } else {
                return *it;
            }
        }
        bool erase(long k) {
            std::unique_lock lock(mutex);
            auto it = m.find(k);
            if (it == m.end()) {
                return false;
            }
            if constexpr (requires { it->second; }) {
                auto p = std::move(it->second);   // the Item released outside the lock
                m.erase(it);
                lock.unlock();
                return true;
            } else {
                m.erase(it);
                return true;
            }
        }
    };

    using Values = std::array<long, 64>;

    struct SgclCow {
        sgcl::concurrent::copy_on_write<Values> v;
        SgclCow() : v(Values{}) {}
        long read() {
            auto s = v.load();
            long sum = 0;
            for (long x : *s) {
                sum += x;
            }
            return sum;
        }
        void write(long i) {
            v.update([i](Values& a) { a[size_t(i % 64)] = (a[size_t(i % 64)] + 1) % 100; });
        }
    };

    struct SharedCow {
        std::shared_ptr<const Values> v = std::make_shared<const Values>();
        long read() {
            auto s = std::atomic_load(&v);
            long sum = 0;
            for (long x : *s) {
                sum += x;
            }
            return sum;
        }
        void write(long i) {
            auto old = std::atomic_load(&v);
            for (;;) {
                auto next = std::make_shared<Values>(*old);
                (*next)[size_t(i % 64)] = ((*next)[size_t(i % 64)] + 1) % 100;
                std::shared_ptr<const Values> desired = std::move(next);
                if (std::atomic_compare_exchange_strong(&v, &old, desired)) {
                    return;
                }
            }
        }
    };

    struct RwlockCow {
        Values v = {};
        std::shared_mutex mutex;
        long read() {
            std::shared_lock lock(mutex);
            long sum = 0;
            for (long x : v) {
                sum += x;
            }
            return sum;
        }
        void write(long i) {
            std::unique_lock lock(mutex);
            v[size_t(i % 64)] = (v[size_t(i % 64)] + 1) % 100;
        }
    };

    template<class C>
    void run_cow(int threads, long n) {
        C c;
        std::vector<std::thread> ws;
        sgcl::atomic<bool> stop = {false};
        sgcl::atomic<long> writes = {0};
        double write_time = 0;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads - 1; ++t) {
            ws.emplace_back([&] {
                long sum = 0;
                for (long i = 0; i < n; ++i) {
                    sum += c.read();
                }
                if (sum == -1) {
                    std::printf("?");
                }
            });
        }
        std::thread writer([&] {
            auto w0 = bench::Clock::now();
            long i = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                c.write(i++);
            }
            writes = i;
            write_time = bench::seconds_since(w0);
        });
        for (auto& w : ws) {
            w.join();
        }
        stop = true;
        writer.join();
        double wall = bench::seconds_since(t0);
        double reads = (double)n * (threads - 1);
        std::printf("cow threads=%d ns/read=%.1f ns/write=%.1f writes=%ld reads/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, wall * 1e9 / reads, writes ? write_time * 1e9 / (double)writes : 0.0, writes.load(), reads / wall, wall, bench::cpu_seconds());
    }

    struct SgclChan {
        sgcl::async::channel<sgcl::tracked_ptr<Item>> ch;
        explicit SgclChan(size_t cap, int = 1) : ch(cap) {}
        void send(long v) {
            ch.send(sgcl::make_tracked<Item>(v)).wait();
        }
        long receive() {
            auto p = ch.receive().wait();
            return p ? (*p)->value : -1;
        }
        void close() {
            ch.close();
        }
    };

    // the classic bounded queue: a mutex, a queue, a condition variable
    // for each side; capacity 0 taken as 1
    struct MutexChan {
        std::queue<std::shared_ptr<Item>> q;
        std::mutex mutex;
        std::condition_variable not_empty, not_full;
        size_t cap;
        bool closed = false;
        explicit MutexChan(size_t c, int = 1) : cap(c ? c : 1) {}
        void send(long v) {
            auto p = std::make_shared<Item>(v);
            std::unique_lock lock(mutex);
            not_full.wait(lock, [&] { return q.size() < cap; });
            q.push(std::move(p));
            not_empty.notify_one();
        }
        long receive() {
            std::shared_ptr<Item> p;
            {
                std::unique_lock lock(mutex);
                not_empty.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty()) {
                    return -1;
                }
                p = std::move(q.front());
                q.pop();
                not_full.notify_one();
            }
            return p->value;
        }
        void close() {
            std::lock_guard lock(mutex);
            closed = true;
            not_empty.notify_all();
        }
    };

    // The bounded lock-free queue in the channel's harness: producers push
    // (waiting when full), consumers pop (waiting when empty), a null item
    // per consumer as the end once the last producer is done
    struct BoundedQueueChan {
        sgcl::concurrent::bounded_queue<sgcl::tracked_ptr<Item>> q;
        int consumers;
        explicit BoundedQueueChan(size_t cap, int consumers = 1) : q(cap ? cap : 1), consumers(consumers) {}
        void send(long v) {
            q.push(sgcl::make_tracked<Item>(v));
        }
        long receive() {
            auto p = q.pop();
            return p ? p->value : -1;
        }
        void close() {
            for (int i = 0; i < consumers; ++i) {
                q.push(sgcl::tracked_ptr<Item>());
            }
        }
    };

    // The priority queues in the mixed harness (run_container): a push of
    // a pseudo-random priority and a pop of the least, per step
    inline long priority_of(long v) noexcept {
        return (long)((uint64_t)v * 0x9E3779B97F4A7C15ull >> 34);
    }

    struct SgclPriorityQueue {
        struct Less {
            bool operator()(const sgcl::tracked_ptr<Item>& a, const sgcl::tracked_ptr<Item>& b) const noexcept {
                return a->value < b->value;
            }
        };
        sgcl::concurrent::priority_queue<sgcl::tracked_ptr<Item>, Less> q;
        void push(long v) {
            q.push(sgcl::make_tracked<Item>(priority_of(v)));
        }
        long pop() {
            auto p = q.try_pop();
            return p ? (*p)->value : -1;
        }
    };

    struct MutexPriorityQueue {
        struct Greater {
            bool operator()(const std::shared_ptr<Item>& a, const std::shared_ptr<Item>& b) const noexcept {
                return a->value > b->value;   // std::priority_queue keeps the greatest on top: the least here
            }
        };
        std::priority_queue<std::shared_ptr<Item>, std::vector<std::shared_ptr<Item>>, Greater> q;
        std::mutex mutex;
        void push(long v) {
            auto p = std::make_shared<Item>(priority_of(v));
            std::lock_guard lock(mutex);
            q.push(std::move(p));
        }
        long pop() {
            std::lock_guard lock(mutex);
            if (q.empty()) {
                return -1;
            }
            auto v = q.top()->value;
            q.pop();
            return v;
        }
    };

    // intern: every thread interns n strings drawn from a pool of
    // `distinct` (the same few values over and over, as the names of a
    // program's fields are), the canonical string's object summed so that
    // nothing is optimized away; Go's unique.Make and Java's
    // String.intern are the counterparts. `length` pads every string with
    // 'x' to that many characters (0: as they are), so that a string past
    // the size classes, held in a buffer, is measured too
    void run_intern(int threads, long distinct, long n, long length) {
        std::vector<std::string> pool;
        for (long i = 0; i < distinct; ++i) {
            pool.push_back("key" + std::to_string(i) + "-value");
            if ((long)pool.back().size() < length) {
                pool.back().resize((size_t)length, 'x');
            }
        }
        std::vector<std::thread> ws;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                uint64_t x = 88172645463325252ull + (uint64_t)t;
                uintptr_t sum = 0;
                for (long i = 0; i < n; ++i) {
                    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                    sgcl::string s = sgcl::concurrent::intern<sgcl::string>::make(std::string_view(pool[x % distinct]));
                    sum += (uintptr_t)s.object();
                }
                if (sum == 1) {
                    std::printf("?");
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * threads;
        std::printf("intern threads=%d distinct=%ld length=%ld ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, distinct, length, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // wmap: a concurrent weak map keyed by `objects` live objects; every
    // thread does n operations on random ones, half insertions (a value
    // for an object, kept if the object has none) and half lookups;
    // Java's synchronized WeakHashMap is the counterpart (Go has none)
    void run_wmap(int threads, long objects, long n) {
        sgcl::vector<sgcl::tracked_ptr<Item>> pool;
        for (long i = 0; i < objects; ++i) {
            pool.push_back(sgcl::make_tracked<Item>(i));
        }
        sgcl::concurrent::weak_map<Item, long> m;
        std::vector<std::thread> ws;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                uint64_t x = 88172645463325252ull + (uint64_t)t;
                long sum = 0;
                for (long i = 0; i < n; ++i) {
                    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                    auto& object = pool[x % objects];
                    if (x & 1) {
                        sum += m.try_emplace(object, (long)i).second;
                    } else if (auto it = m.find(object); it != m.end()) {
                        sum += it->value;
                    }
                }
                if (sum == -1) {
                    std::printf("?");
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * threads;
        std::printf("wmap threads=%d objects=%ld ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, objects, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // wmap_churn, wset_churn: every thread keeps a window of `window` live
    // objects of its own; a step makes an object and enters it (a value
    // for it in the map, the object in the set), looks it up and looks up
    // an older one of the window, and lets the window's oldest go: erased
    // by the object one step in four, through the iterator of a lookup one
    // in four, and left to die with its entry in place the other two (the
    // inserting threads sweep those out). Insertion, lookup, both erasures,
    // the sweeps and the collector's work on the objects and their cells:
    // ns per step. Go's twin (benchmarks/go/concurrent): sync.Map keyed by
    // weak.Pointer, a cleanup per object deleting its entry
    template<bool Map>
    void run_wchurn(int threads, long window, long n) {
        using Table = std::conditional_t<Map, sgcl::concurrent::weak_map<Item, long>, sgcl::concurrent::weak_set<Item>>;
        Table m;
        std::vector<std::thread> ws;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                sgcl::vector<sgcl::tracked_ptr<Item>> ring((size_t)window);
                uint64_t x = 88172645463325252ull + (uint64_t)t;
                long sum = 0;
                for (long i = 0; i < n; ++i) {
                    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                    auto& slot = ring[(size_t)(i % window)];
                    if (slot) {
                        if ((i & 3) == 0) {
                            sum += (long)m.erase(slot);
                        } else if ((i & 3) == 1) {
                            if (auto it = m.find(slot); it != m.end()) {
                                m.erase(it);
                                ++sum;
                            }
                        }
                    }
                    slot = sgcl::make_tracked<Item>(i);
                    if constexpr (Map) {
                        sum += m.try_emplace(slot, i).second;
                        sum += m.find(slot) != m.end();
                    } else {
                        sum += m.insert(slot).second;
                        sum += m.contains(slot);
                    }
                    auto& older = ring[(size_t)(x % (uint64_t)window)];
                    if (older) {
                        sum += m.contains(older);
                    }
                }
                if (sum == -1) {
                    std::printf("?");
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * threads;
        std::printf("%s threads=%d window=%ld ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", Map ? "wmap_churn" : "wset_churn", threads, window, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    using WeakEntries = sgcl::concurrent::weak_map<Item, long>;

    // n entries of objects that live in `objects`
    void fill_weak(WeakEntries& m, long n, sgcl::vector<sgcl::tracked_ptr<Item>>& objects) {
        for (long i = 0; i < n; ++i) {
            objects.push_back(sgcl::make_tracked<Item>(i));
            m.try_emplace(objects.back(), i);
        }
    }

    // The same of objects held while they are entered (no insertion's
    // sweep takes an entry) and by nothing once this frame has returned
    SGCL_NOINLINE void fill_weak_dying(WeakEntries& m, long n) {
        sgcl::vector<sgcl::tracked_ptr<Item>> objects;
        fill_weak(m, n, objects);
    }

    // wmap_clear, wmap_sweep: one thread, `n` entries of a concurrent weak
    // map, `rounds` times, the best round: clear() of live entries, or
    // sweep() of entries whose objects a full collection found dead. Each
    // erases every node by its place in the table (the walk's erasure
    // through an iterator): ns per entry, the filling not timed
    void run_wclear(bool sweep, long n, int rounds) {
        double best = 1e18;
        for (int r = 0; r < rounds; ++r) {
            WeakEntries m;
            sgcl::vector<sgcl::tracked_ptr<Item>> objects;
            if (sweep) {
                fill_weak_dying(m, n);
                sgcl::collector::clear_stack();
                sgcl::collector::force_collect(true);
                sgcl::collector::force_collect(true);
            } else {
                fill_weak(m, n, objects);
            }
            auto t0 = bench::Clock::now();
            size_t erased = (size_t)n;
            if (sweep) {
                erased = m.sweep();
            } else {
                m.clear();
            }
            double s = bench::seconds_since(t0);
            if (erased + 16 < (size_t)n) {   // a stale word of the filling may keep the last objects
                std::fprintf(stderr, "FAILED: %zu of %ld entries erased\n", erased, n);
                std::exit(1);
            }
            best = std::min(best, s);
        }
        std::printf("%s n=%ld ns/op=%.1f\n", sweep ? "wmap_sweep" : "wmap_clear", n, best * 1e9 / (double)n);
    }

    template<class C>
    void run_chan(int threads, size_t cap, long n, const char* what = "chan") {
        int producers = std::max(1, threads / 2), consumers = std::max(1, threads / 2);
        C c(cap, consumers);
        std::vector<std::thread> ws;
        sgcl::atomic<int> done = {0};
        auto t0 = bench::Clock::now();
        for (int t = 0; t < producers; ++t) {
            ws.emplace_back([&] {
                for (long i = 0; i < n; ++i) {
                    c.send(i);
                }
                if (++done == producers) {
                    c.close();
                }
            });
        }
        for (int t = 0; t < consumers; ++t) {
            ws.emplace_back([&] {
                long sum = 0;
                for (;;) {
                    long v = c.receive();
                    if (v < 0) {
                        break;
                    }
                    sum += v;
                }
                if (sum == -1) {
                    std::printf("?");
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * producers;
        std::printf("%s threads=%d capacity=%zu ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, threads, cap, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // The channel between tasks: threads / 2 producer tasks and as many
    // consumer tasks on the scheduler, sending and receiving with co_await;
    // what Go's benchmark measures (goroutines), against its channel
    void run_chan_tasks(int threads, size_t cap, long n) {
        sgcl::async::channel<sgcl::tracked_ptr<Item>> ch(cap);
        int producers = std::max(1, threads / 2), consumers = std::max(1, threads / 2);
        sgcl::atomic<int> done = {0};
        auto producer = [](sgcl::async::channel<sgcl::tracked_ptr<Item>>& ch, long n, sgcl::atomic<int>& done, int producers) -> sgcl::async::task<> {
            for (long i = 0; i < n; ++i) {
                co_await ch.send(sgcl::make_tracked<Item>(i));
            }
            if (++done == producers) {
                ch.close();
            }
        };
        auto consumer = [](sgcl::async::channel<sgcl::tracked_ptr<Item>>& ch) -> sgcl::async::task<long> {
            long sum = 0;
            while (auto p = co_await ch.receive()) {
                sum += (*p)->value;
            }
            co_return sum;
        };
        sgcl::async::scheduler::workers();   // started before the clock
        auto t0 = bench::Clock::now();
        std::vector<sgcl::async::task<>> ps;
        std::vector<sgcl::async::task<long>> cs;
        for (int t = 0; t < producers; ++t) {
            ps.push_back(sgcl::async::spawn(producer(ch, n, done, producers)));
        }
        for (int t = 0; t < consumers; ++t) {
            cs.push_back(sgcl::async::spawn(consumer(ch)));
        }
        for (auto& p : ps) {
            p.wait();
        }
        long sum = 0;
        for (auto& c : cs) {
            sum += c.wait();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * producers;
        std::printf("chan threads=%d capacity=%zu ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", threads, cap, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), sum == (double)producers * n * (n - 1) / 2 ? "" : " (sum wrong)");
    }

    template<class M> using Exclusive = std::unique_lock<M>;
    template<class M> using Shared = std::shared_lock<M>;

    struct MutexMap {
        std::map<long, std::shared_ptr<Item>> m;
        std::mutex mutex;
        bool insert(long k) {
            auto p = std::make_shared<Item>(k);
            std::lock_guard lock(mutex);
            return m.try_emplace(k, std::move(p)).second;
        }
        long find(long k) {
            std::lock_guard lock(mutex);
            auto it = m.find(k);
            return it != m.end() ? it->second->value : -1;
        }
        bool erase(long k) {
            std::shared_ptr<Item> p;
            std::lock_guard lock(mutex);
            auto it = m.find(k);
            if (it == m.end()) {
                return false;
            }
            p = std::move(it->second);
            m.erase(it);
            return true;
        }
    };

    struct RwlockMap {
        std::map<long, std::shared_ptr<Item>> m;
        std::shared_mutex mutex;
        bool insert(long k) {
            auto p = std::make_shared<Item>(k);
            std::unique_lock lock(mutex);
            return m.try_emplace(k, std::move(p)).second;
        }
        long find(long k) {
            std::shared_lock lock(mutex);
            auto it = m.find(k);
            return it != m.end() ? it->second->value : -1;
        }
        bool erase(long k) {
            std::shared_ptr<Item> p;
            std::unique_lock lock(mutex);
            auto it = m.find(k);
            if (it == m.end()) {
                return false;
            }
            p = std::move(it->second);
            m.erase(it);
            return true;
        }
    };

    // queue and stack: the loops of benchmarks/lockfree_stack.cpp
    template<class C>
    void run_container(const char* what, int threads, const std::string& mode, long n, long prefill = 0) {
        C c;
        for (long i = 0; i < prefill; ++i) {   // a queue already holding elements (the priority queue's long regime)
            c.push(i);
        }
        std::vector<std::thread> ws;
        bool pairs = mode == "pairs";
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                long sum = 0;
                if (!pairs) {
                    for (long i = 0; i < n; ++i) {
                        c.push(i);
                        sum += c.pop();
                    }
                } else if (t % 2 == 0) {
                    for (long i = 0; i < n; ++i) {
                        c.push(i);
                    }
                } else {
                    for (long i = 0; i < n;) {
                        auto v = c.pop();
                        if (v >= 0) {
                            sum += v;
                            ++i;
                        } else {
                            std::this_thread::yield();
                        }
                    }
                }
                if (sum == -1) {
                    std::printf("?");
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = pairs ? (double)n * threads : 2.0 * n * threads;
        std::printf("%s threads=%d mode=%s prefill=%ld ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, threads, mode.c_str(), prefill, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // stack: the loops of run_container with the stack's head at
    // bench::spread_lines line offsets (benchmarks/line_spread.h): its
    // figure on the M2 Ultra depends on the line it lies on, and so on the
    // size of the environment (DESIGN 810). ns/op is the median over the
    // offsets, slow the mean of the slowest quarter.
    template<class C>
    void run_stack(int threads, const std::string& mode, long n) {
        bool pairs = mode == "pairs";
        auto r = bench::line_spread<C>(threads, n, pairs ? 1.0 : 2.0, [pairs](C& c, long m, int t) {
            long sum = 0;
            if (!pairs) {
                for (long i = 0; i < m; ++i) {
                    c.push(i);
                    sum += c.pop();
                }
            } else if (t % 2 == 0) {
                for (long i = 0; i < m; ++i) {
                    c.push(i);
                }
            } else {
                for (long i = 0; i < m;) {
                    auto v = c.pop();
                    if (v >= 0) {
                        sum += v;
                        ++i;
                    } else {
                        std::this_thread::yield();
                    }
                }
            }
            if (sum == -1) {
                std::printf("?");
            }
        });
        std::printf("stack threads=%d mode=%s prefill=0 lines=%d ns/op=%.1f slow=%.1f per_line=%s ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, mode.c_str(), bench::spread_lines, r.median, r.slow, r.per_line.c_str(), 1e9 / r.median, r.wall, bench::cpu_seconds());
    }

    template<class M>
    void run_map(const char* what, int threads, long keys, long n) {
        M m;
        std::vector<std::thread> ws;
        auto phase = [&](auto&& body) {
            auto t0 = bench::Clock::now();
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] { body(t); });
            }
            for (auto& w : ws) {
                w.join();
            }
            ws.clear();
            return bench::seconds_since(t0);
        };
        // insert: disjoint keys, interleaved between the threads
        double insert = phase([&](int t) {
            for (long k = t; k < keys; k += threads) {
                m.insert(k);
            }
        });
        // find: random keys of those, every one present
        double find = phase([&](int t) {
            std::mt19937_64 rng(1234 + t);
            long sum = 0;
            for (long i = 0; i < n; ++i) {
                sum += m.find(long(rng() % uint64_t(keys)));
            }
            if (sum == -1) {
                std::printf("?");
            }
        });
        // mixed: 80% lookups, 10% insertions, 10% erasures, over twice the range
        double mixed = phase([&](int t) {
            std::mt19937_64 rng(4321 + t);
            long sum = 0;
            for (long i = 0; i < n; ++i) {
                auto r = rng();
                long k = long((r >> 8) % uint64_t(2 * keys));
                auto op = r & 0xFF;
                if (op < 205) {
                    sum += m.find(k);
                } else if (op < 230) {
                    sum += m.insert(k);
                } else {
                    sum += m.erase(k);
                }
            }
            if (sum == -1) {
                std::printf("?");
            }
        });
        double ops = (double)n * threads;
        std::printf("%s threads=%d keys=%ld insert=%.1f find=%.1f mixed=%.1f wall=%.2fs cpu=%.2fs\n", what, threads, keys, insert * 1e9 / (double)keys, find * 1e9 / ops, mixed * 1e9 / ops, insert + find + mixed, bench::cpu_seconds());
    }
}

namespace {
    void run_uiter(int threads, long keys, long calls, long drain) {
        sgcl::concurrent::map<long, sgcl::tracked_ptr<Item>> m;
        std::vector<std::thread> ws;
        auto phase = [&](auto&& body) {
            auto t0 = bench::Clock::now();
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] { body(t); });
            }
            for (auto& w : ws) {
                w.join();
            }
            ws.clear();
            return bench::seconds_since(t0);
        };
        auto fill = [&](int t) {
            for (long k = t; k < keys; k += threads) {
                m.try_emplace(k, sgcl::make_tracked<Item>(k));
            }
        };
        double insert = phase(fill);
        double erase = phase([&](int t) {
            for (long k = t; k < keys; k += threads) {
                m.erase(k);
            }
        });
        long sink = 0;
        auto t0 = bench::Clock::now();
        sink += m.empty();
        double empty_first = bench::seconds_since(t0);
        t0 = bench::Clock::now();
        for (long i = 1; i < calls; ++i) {
            sink += m.empty();
        }
        double empty = bench::seconds_since(t0);
        t0 = bench::Clock::now();
        for (long i = 0; i < calls; ++i) {
            sink += m.begin() == m.end();
        }
        double begin = bench::seconds_since(t0);
        t0 = bench::Clock::now();
        for (long i = 0; i < calls; ++i) {
            const long k = keys + ((i * 2654435761L) & 0xFFFFF);   // any bucket: the hash of a long is the long
            m.try_emplace(k, sgcl::make_tracked<Item>(k));
            m.erase(k);
            sink += m.empty();
        }
        double churn = bench::seconds_since(t0);
        phase(fill);
        t0 = bench::Clock::now();
        long seen = 0;
        for (auto& e : m) {
            sink += e.second->value;
            ++seen;
        }
        double iterate = bench::seconds_since(t0);
        sgcl::concurrent::map<long, sgcl::tracked_ptr<Item>> d;
        for (long k = 0; k < drain; ++k) {
            d.try_emplace(k, sgcl::make_tracked<Item>(k));
        }
        t0 = bench::Clock::now();
        long drained = 0;
        while (!d.empty()) {
            d.erase(d.begin());
            ++drained;
        }
        double drained_s = bench::seconds_since(t0);
        t0 = bench::Clock::now();
        m.clear();   // the maps of the phases below are of `keys` too: one at a time in memory, so the peak is one map's, as before them
        double cleared = bench::seconds_since(t0);
        if (!m.empty()) {
            std::printf("? clear left %zu\n", m.size());
        }
        d.clear();
        sgcl::concurrent::map<long, sgcl::tracked_ptr<Item>> w;
        const long keep = keys / 8;
        long wave_ops = 0;
        t0 = bench::Clock::now();
        for (int round = 0; round < 4; ++round) {
            phase([&](int t) {
                for (long k = t; k < keys; k += threads) {
                    if (round == 0 || k >= keep) {
                        w.try_emplace(k, sgcl::make_tracked<Item>(k));
                    }
                }
            });
            phase([&](int t) {
                for (long k = keep + t; k < keys; k += threads) {
                    w.erase(k);
                }
            });
            wave_ops += (round == 0 ? keys : keys - keep) + (keys - keep);
        }
        double wave = bench::seconds_since(t0);
        if (w.size() != (size_t)keep) {
            std::printf("? wave left %zu\n", w.size());
        }
        w.clear();
        sgcl::concurrent::map<long, sgcl::tracked_ptr<Item>> s;
        for (long k = 0; k < keys; ++k) {
            s.try_emplace(k, sgcl::make_tracked<Item>(k));
        }
        double spike = 0;
        size_t buckets_before = s.bucket_count();
        size_t buckets_after = buckets_before;
        for (long k = 0; k < keys; ++k) {
            const size_t before = s.bucket_count();
            auto t1 = bench::Clock::now();
            s.erase(k);
            const double took = bench::seconds_since(t1);
            if (took > spike) {
                spike = took;
                buckets_before = before;
                buckets_after = s.bucket_count();
            }
        }
        if (sink == -1 || seen != keys || drained != drain) {
            std::printf("? seen=%ld drained=%ld\n", seen, drained);
        }
        std::printf("uiter threads=%d keys=%ld calls=%ld drain=%ld insert=%.1f erase=%.1f empty_first=%.1f empty=%.1f begin=%.1f churn=%.1f iterate=%.2f drain_per=%.1f clear=%.1f wave=%.1f erase_max_ms=%.3f buckets_before=%zu buckets_after=%zu wall=%.2fs cpu=%.2fs\n",
                    threads, keys, calls, drain, insert * 1e9 / (double)keys, erase * 1e9 / (double)keys, empty_first * 1e6,
                    calls > 1 ? empty * 1e9 / double(calls - 1) : 0.0, begin * 1e9 / (double)calls, churn * 1e9 / (double)calls, iterate * 1e9 / (double)keys,
                    drained_s * 1e9 / (double)(drain ? drain : 1), cleared * 1e9 / (double)keys, wave * 1e9 / (double)wave_ops, spike * 1e3, buckets_before, buckets_after,
                    insert + erase + empty_first + empty + begin + churn + iterate + drained_s + cleared + wave, bench::cpu_seconds());
    }

    // spsc: the single-producer single-consumer ring between one thread
    // and one, the same harness as the channel's with threads = 2
    struct SpscChan {
        sgcl::concurrent::spsc_queue<sgcl::tracked_ptr<Item>> q;
        explicit SpscChan(size_t cap, int = 1) : q(cap ? cap : 1) {}
        void send(long v) {
            q.push(sgcl::make_tracked<Item>(v));
        }
        long receive() {
            auto p = q.pop();
            return p ? p->value : -1;
        }
        void close() {
            q.push(sgcl::tracked_ptr<Item>());
        }
    };

    // cache: a bounded LRU cache read by every thread; sgcl: the
    // concurrent::cache (an approximated LRU, no shared write on a hit);
    // mutex: the classic C++ answer, std::unordered_map with a std::list
    // of the order under a std::mutex, exact LRU, every hit a write
    struct SgclCache {
        sgcl::concurrent::cache<long, sgcl::tracked_ptr<Item>> c;
        explicit SgclCache(size_t capacity) : c(capacity) {}
        bool get(long k) {
            auto v = c.get(k);
            return v.has_value();
        }
        void put(long k) {
            c.put(k, sgcl::make_tracked<Item>(k));
        }
    };

    struct MutexLru {
        std::list<std::pair<long, std::shared_ptr<Item>>> order;   // the front the most recent
        std::unordered_map<long, decltype(order)::iterator> index;
        std::mutex mutex;
        size_t capacity;
        explicit MutexLru(size_t capacity) : capacity(capacity) {}
        bool get(long k) {
            std::lock_guard lock(mutex);
            auto it = index.find(k);
            if (it == index.end()) {
                return false;
            }
            order.splice(order.begin(), order, it->second);
            return true;
        }
        void put(long k) {
            auto p = std::make_shared<Item>(k);
            std::lock_guard lock(mutex);
            if (auto it = index.find(k); it != index.end()) {
                it->second->second = std::move(p);
                order.splice(order.begin(), order, it->second);
                return;
            }
            order.emplace_front(k, std::move(p));
            index[k] = order.begin();
            if (index.size() > capacity) {
                index.erase(order.back().first);
                order.pop_back();
            }
        }
    };

    // Every thread does n operations over `range` keys (twice the
    // capacity: about half the gets hit), 90% gets and 10% puts
    template<class C>
    void run_cache(int threads, size_t capacity, long range, long n) {
        C c(capacity);
        for (long i = 0; i < (long)capacity; ++i) {
            c.put(i);
        }
        std::vector<std::thread> ws;
        std::atomic<long> hits = {0};
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                std::mt19937_64 rng(77 + t);
                long h = 0;
                for (long i = 0; i < n; ++i) {
                    auto r = rng();
                    long k = long((r >> 8) % uint64_t(range));
                    if ((r & 0xFF) < 230) {
                        h += c.get(k);
                    } else {
                        c.put(k);
                    }
                }
                hits += h;
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)n * threads;
        std::printf("cache threads=%d capacity=%zu ns/op=%.1f hits=%.0f%% ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, capacity, wall * 1e9 / ops, 100.0 * hits.load() / (0.9 * ops), ops / wall, wall, bench::cpu_seconds());
    }

    // cacheweighted: threads putting over a few keys of a weighted cache
    // at once, so that every put replaces under the entry's lock (RULES 7,
    // DESIGN 1122: more threads than cores)
    struct WeightedSgcl {
        sgcl::concurrent::cache<long, long> c;
        explicit WeightedSgcl(size_t capacity)
        : c(capacity, sgcl::concurrent::cache<long, long>::options{.weight = [](const long&, const long& v) { return size_t(1 + (v & 3)); }}) {
        }
        void put(long k, long v) {
            c.put(k, v);
        }
    };

    struct WeightedMutex {
        std::mutex m;
        std::map<long, long> values;
        size_t total = 0;
        explicit WeightedMutex(size_t) {
        }
        void put(long k, long v) {
            std::lock_guard g(m);
            auto [it, inserted] = values.try_emplace(k, v);
            if (!inserted) {
                total -= size_t(1 + (it->second & 3));
                it->second = v;
            }
            total += size_t(1 + (v & 3));
        }
    };

    template<class C>
    void run_cache_weighted(int threads, long keys, long n) {
        C c(1'000'000);
        std::vector<std::thread> ws;
        const long per = n / threads;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                for (long i = 0; i < per; ++i) {
                    c.put((i + t) % keys, i);
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)per * threads;
        std::printf("cacheweighted threads=%d keys=%ld ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", threads, keys, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // bcast: one thread sending n values into a broadcast, `subscribers`
    // threads each receiving them all with the blocking receive; ns per
    // value sent, and the share the subscribers received (a slow one is
    // lapped and loses values: a broadcast never waits for a reader)
    void run_bcast(int subscribers, size_t cap, long n) {
        sgcl::async::broadcast<long> b(cap);
        std::vector<std::thread> ws;
        std::atomic<long> received = {0};
        std::latch subscribed(subscribers);   // every subscription made before the first send: a subscription starts at the next value sent
        for (int t = 0; t < subscribers; ++t) {
            ws.emplace_back([&] {
                auto s = b.subscribe();
                subscribed.count_down();
                long got = 0;
                while (auto v = s.receive().wait()) {
                    got += *v >= 0;
                }
                received += got;
            });
        }
        subscribed.wait();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            b.send(i);
        }
        b.close();
        for (auto& w : ws) {
            w.join();
        }
        double wall = bench::seconds_since(t0);
        std::printf("bcast subscribers=%d capacity=%zu ns/op=%.1f received=%.0f%% ops/s=%.0f wall=%.2fs cpu=%.2fs\n", subscribers, cap, wall * 1e9 / n, 100.0 * received.load() / ((double)n * subscribers), n / wall, wall, bench::cpu_seconds());
    }

    // The broadcast with task subscribers: `subscribers` tasks on the
    // scheduler receiving every value with co_await, one thread sending;
    // what Go's benchmark measures (a goroutine per subscriber)
    void run_bcast_tasks(int subscribers, size_t cap, long n) {
        sgcl::async::broadcast<long> b(cap);
        std::latch subscribed(subscribers);
        auto reader = [](sgcl::async::broadcast<long>& b, std::latch& subscribed) -> sgcl::async::task<long> {
            auto s = b.subscribe();
            subscribed.count_down();
            long got = 0;
            while (auto v = co_await s.receive()) {
                got += *v >= 0;
            }
            co_return got;
        };
        sgcl::async::scheduler::workers();   // started before the clock
        std::vector<sgcl::async::task<long>> rs;
        for (int t = 0; t < subscribers; ++t) {
            rs.push_back(sgcl::async::spawn(reader(b, subscribed)));
        }
        subscribed.wait();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            b.send(i);
        }
        b.close();
        long received = 0;
        for (auto& r : rs) {
            received += r.wait();
        }
        double wall = bench::seconds_since(t0);
        std::printf("bcast subscribers=%d capacity=%zu ns/op=%.1f received=%.0f%% ops/s=%.0f wall=%.2fs cpu=%.2fs\n", subscribers, cap, wall * 1e9 / n, 100.0 * received / ((double)n * subscribers), n / wall, wall, bench::cpu_seconds());
    }
}

namespace {
    // cacheload: get_or_load's hit, co_awaited in a task (its frame made and
    // ended per call), over a cache that holds every key
    sgcl::async::task<long> cache_load_hits(sgcl::concurrent::cache<long, long>& c, long capacity, long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += co_await c.get_or_load(i % capacity, [] { return -1L; });
        }
        co_return s;
    }

    void run_cache_load(size_t capacity, long n) {
        sgcl::concurrent::cache<long, long> c(capacity);
        for (long i = 0; i < (long)capacity; ++i) {
            c.put(i, i);
        }
        (void)sgcl::async::spawn(cache_load_hits(c, (long)capacity, n / 10 + 1)).wait();   // warm: the frames' pages
        auto t0 = bench::Clock::now();
        long s = sgcl::async::spawn(cache_load_hits(c, (long)capacity, n)).wait();
        double wall = bench::seconds_since(t0);
        std::printf("cacheload capacity=%zu ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", capacity, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds(), s < 0 ? " (a miss)" : "");
        sgcl::async::scheduler::stop();
    }

    // cacheloadmiss: get_or_load's miss, co_awaited in a task: every key new
    // (the flight's table, the load, the put evicting the oldest)
    sgcl::async::task<long> cache_load_misses(sgcl::concurrent::cache<long, long>& c, long from, long n) {
        long s = 0;
        for (long i = 0; i < n; ++i) {
            s += co_await c.get_or_load(from + i, [i] { return i; });
        }
        co_return s;
    }

    void run_cache_load_miss(size_t capacity, long n) {
        sgcl::concurrent::cache<long, long> c(capacity);
        (void)sgcl::async::spawn(cache_load_misses(c, -(n / 10 + 1), n / 10 + 1)).wait();   // warm: the frames' pages, the cache full
        auto t0 = bench::Clock::now();
        long s = sgcl::async::spawn(cache_load_misses(c, 0, n)).wait();
        double wall = bench::seconds_since(t0);
        std::printf("cacheloadmiss capacity=%zu ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", capacity, wall * 1e9 / n, n / wall, wall, bench::cpu_seconds(),
                    s != n * (n - 1) / 2 ? " (a wrong value)" : "");
        sgcl::async::scheduler::stop();
    }

    // Every thread adds 1 n times to one count
    template<class Add, class Value>
    void run_counter(const char* v, int threads, long n, Add add, Value value) {
        std::vector<std::thread> ts;
        std::atomic<bool> go{false};
        for (int t = 0; t < threads; ++t) {
            ts.emplace_back([&] {
                while (!go.load(std::memory_order_acquire)) {
                }
                for (long i = 0; i < n; ++i) {
                    add();
                }
            });
        }
        auto t0 = bench::Clock::now();
        go.store(true, std::memory_order_release);
        for (auto& t : ts) {
            t.join();
        }
        double wall = bench::seconds_since(t0);
        double ops = (double)threads * n;
        std::printf("counter %s threads=%d ns/op=%.2f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", v, threads, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(),
                    value() == (int64_t)ops ? "" : " (count wrong)");
    }

    // build: a structure built from a range of `keys` distinct keys in a
    // shuffled order, `rounds` times on one thread, each build walked once
    // after it is timed to check its size (the walk outside the time)
    template<class M, class In>
    void run_build(const char* kind, const In& in, long keys, long rounds) {
        double built = 0;
        long wrong = 0;
        for (long r = 0; r < rounds; ++r) {
            auto t0 = bench::Clock::now();
            M m(in.begin(), in.end());
            built += bench::seconds_since(t0);
            long seen = 0;
            for (auto it = m.begin(); it != m.end(); ++it) {
                ++seen;
            }
            wrong += seen != keys;
        }
        double elements = (double)keys * (double)rounds;
        std::printf("build %s keys=%ld rounds=%ld ns/op=%.2f wall=%.2fs cpu=%.2fs%s\n", kind, keys, rounds, built * 1e9 / elements, built, bench::cpu_seconds(),
                    wrong ? " (a build of the wrong size)" : "");
    }
}

int main(int argc, char** argv) {
    std::string what = argc > 1 ? argv[1] : "";
    std::string v = argc > 2 ? argv[2] : "";
    int threads = argc > 3 ? std::atoi(argv[3]) : 4;
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (what == "map" || what == "umap" || what == "set") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "mutex", "rwlock"})) {
            std::fprintf(stderr, "usage: concurrent <map|umap|set> <sgcl|mutex|rwlock> [threads] [keys] [n]\n");
            return 2;
        }
        long keys = argc > 4 ? std::atol(argv[4]) : 200'000;
        long n = argc > 5 ? std::atol(argv[5]) : 200'000;
        if (what == "map") {
            if (v == "sgcl") {
                run_map<SgclMap>("map", threads, keys, n);
            } else if (v == "mutex") {
                run_map<MutexMap>("map", threads, keys, n);
            } else {
                run_map<RwlockMap>("map", threads, keys, n);
            }
        } else if (what == "umap") {
            if (v == "sgcl") {
                run_map<SgclUmap>("umap", threads, keys, n);
            } else if (v == "mutex") {
                run_map<Locked<std::unordered_map<long, std::shared_ptr<Item>>, std::mutex, Exclusive>>("umap", threads, keys, n);
            } else {
                run_map<Locked<std::unordered_map<long, std::shared_ptr<Item>>, std::shared_mutex, Shared>>("umap", threads, keys, n);
            }
        } else {
            if (v == "sgcl") {
                run_map<SgclSet>("set", threads, keys, n);
            } else if (v == "mutex") {
                run_map<Locked<std::set<long>, std::mutex, Exclusive>>("set", threads, keys, n);
            } else {
                run_map<Locked<std::set<long>, std::shared_mutex, Shared>>("set", threads, keys, n);
            }
        }
        return 0;
    }
    if (what == "uiter") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent uiter sgcl [threads] [keys] [calls] [drain]\n");
            return 2;
        }
        long keys = argc > 4 ? std::atol(argv[4]) : 100'000;
        long calls = argc > 5 ? std::atol(argv[5]) : 1000;
        long drain = argc > 6 ? std::atol(argv[6]) : 20'000;
        run_uiter(threads, keys, calls, drain);
        return 0;
    }
    if (what == "bqueue") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent bqueue sgcl [threads] [capacity] [n]\n");
            return 2;
        }
        size_t cap = argc > 4 ? (size_t)std::atol(argv[4]) : 64;
        long n = argc > 5 ? std::atol(argv[5]) : 200'000;
        run_chan<BoundedQueueChan>(threads, cap, n, "bqueue");
        return 0;
    }
    if (what == "pqueue") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "mutex"})) {
            std::fprintf(stderr, "usage: concurrent pqueue <sgcl|mutex> [threads] [n] [prefill]\n");
            return 2;
        }
        long n = argc > 4 ? std::atol(argv[4]) : 200'000;
        long prefill = argc > 5 ? std::atol(argv[5]) : 0;
        if (v == "sgcl") {
            run_container<SgclPriorityQueue>("pqueue", threads, "mixed", n, prefill);
        } else {
            run_container<MutexPriorityQueue>("pqueue", threads, "mixed", n, prefill);
        }
        return 0;
    }
    if (what == "intern") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent concurrent::intern sgcl [threads] [distinct] [n] [length]\n");
            return 2;
        }
        long distinct = argc > 4 ? std::atol(argv[4]) : 1000;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        long length = argc > 6 ? std::atol(argv[6]) : 0;
        run_intern(threads, distinct, n, length);
        return 0;
    }
    if (what == "wmap") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent wmap sgcl [threads] [objects] [n]\n");
            return 2;
        }
        long objects = argc > 4 ? std::atol(argv[4]) : 10'000;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        run_wmap(threads, objects, n);
        return 0;
    }
    if (what == "wmap_churn" || what == "wset_churn") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent <wmap_churn|wset_churn> sgcl [threads] [window] [n]\n");
            return 2;
        }
        long window = argc > 4 ? std::atol(argv[4]) : 1024;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        if (window < 1 || n < 1) {
            std::fprintf(stderr, "concurrent %s: the window and n are at least 1\n", what.c_str());
            return 2;
        }
        if (what == "wmap_churn") {
            run_wchurn<true>(threads, window, n);
        } else {
            run_wchurn<false>(threads, window, n);
        }
        return 0;
    }
    if (what == "wmap_clear" || what == "wmap_sweep") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent <wmap_clear|wmap_sweep> sgcl 1 [n] [rounds]\n");
            return 2;
        }
        long n = argc > 4 ? std::atol(argv[4]) : 1'000'000;
        int rounds = argc > 5 ? std::atoi(argv[5]) : 5;
        if (n < 1 || rounds < 1) {
            std::fprintf(stderr, "concurrent %s: n and the rounds are at least 1\n", what.c_str());
            return 2;
        }
        run_wclear(what == "wmap_sweep", n, rounds);
        return 0;
    }
    if (what == "chan") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "task", "mutex"})) {
            std::fprintf(stderr, "usage: concurrent chan <sgcl|task|mutex> [threads] [capacity] [n]\n");
            return 2;
        }
        size_t cap = argc > 4 ? (size_t)std::atol(argv[4]) : 64;
        long n = argc > 5 ? std::atol(argv[5]) : 200'000;
        if (v == "sgcl") {
            run_chan<SgclChan>(threads, cap, n);
        } else if (v == "task") {
            run_chan_tasks(threads, cap, n);
        } else {
            run_chan<MutexChan>(threads, cap, n);
        }
        return 0;
    }
    if (what == "spsc") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent spsc sgcl [threads=2] [capacity] [n]\n");
            return 2;
        }
        size_t cap = argc > 4 ? (size_t)std::atol(argv[4]) : 1024;
        long n = argc > 5 ? std::atol(argv[5]) : 200'000;
        run_chan<SpscChan>(2, cap, n, "spsc");
        return 0;
    }
    if (what == "build") {
        std::string kind = argc > 3 ? argv[3] : "";
        if (!bench::has_variant(v.c_str(), {"sgcl"}) || (kind != "smap" && kind != "sset" && kind != "umap" && kind != "uset")) {
            std::fprintf(stderr, "usage: concurrent build sgcl <smap|sset|umap|uset> [keys] [rounds]\n");
            return 2;
        }
        long keys = argc > 4 ? std::atol(argv[4]) : 1000;
        long rounds = argc > 5 ? std::atol(argv[5]) : 1000;
        std::vector<std::pair<long, long>> pairs;   // 0 .. keys - 1, each once, shuffled: distinct keys, as the case's name says
        std::vector<long> ids;
        for (long i = 0; i < keys; ++i) {
            pairs.emplace_back(i, i);
        }
        std::mt19937_64 rng(1377);
        std::shuffle(pairs.begin(), pairs.end(), rng);
        for (auto& [k, x] : pairs) {
            ids.push_back(k);
        }
        if (kind == "smap") {
            run_build<sgcl::concurrent::sorted_map<long, long>>("smap", pairs, keys, rounds);
        } else if (kind == "sset") {
            run_build<sgcl::concurrent::sorted_set<long>>("sset", ids, keys, rounds);
        } else if (kind == "umap") {
            run_build<sgcl::concurrent::map<long, long>>("umap", pairs, keys, rounds);
        } else {
            run_build<sgcl::concurrent::set<long>>("uset", ids, keys, rounds);
        }
        return 0;
    }
    if (what == "counter") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "atomic"})) {
            std::fprintf(stderr, "usage: concurrent counter <sgcl|atomic> [threads] [n]\n");
            return 2;
        }
        threads = argc > 3 ? std::atoi(argv[3]) : 8;
        long n = argc > 4 ? std::atol(argv[4]) : 10'000'000;
        if (v == "sgcl") {
            sgcl::concurrent::counter c;
            run_counter("sgcl", threads, n, [&c] { c.add(1); }, [&c] { return c.value(); });
        } else {
            std::atomic<int64_t> c{0};
            run_counter("atomic", threads, n, [&c] { c.fetch_add(1, std::memory_order_relaxed); }, [&c] { return c.load(); });
        }
        return 0;
    }
    if (what == "cache") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "mutex"})) {
            std::fprintf(stderr, "usage: concurrent cache <sgcl|mutex> [threads] [capacity] [n]\n");
            return 2;
        }
        size_t capacity = argc > 4 ? (size_t)std::atol(argv[4]) : 10'000;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        if (v == "sgcl") {
            run_cache<SgclCache>(threads, capacity, 2 * (long)capacity, n);
        } else {
            run_cache<MutexLru>(threads, capacity, 2 * (long)capacity, n);
        }
        return 0;
    }
    if (what == "cacheweighted") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "mutex"})) {
            std::fprintf(stderr, "usage: concurrent cacheweighted <sgcl|mutex> [threads] [keys] [n]\n");
            return 2;
        }
        if (argc <= 3) {
            unsigned c = std::thread::hardware_concurrency();
            threads = c ? int(2 * c) : 16;
        }
        long keys = argc > 4 && std::atol(argv[4]) > 0 ? std::atol(argv[4]) : 1;
        long n = argc > 5 ? std::atol(argv[5]) : 2'000'000;
        if (v == "sgcl") {
            run_cache_weighted<WeightedSgcl>(threads, keys, n);
        } else {
            run_cache_weighted<WeightedMutex>(threads, keys, n);
        }
        return 0;
    }
    if (what == "cacheloadmiss") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent cacheloadmiss sgcl [threads] [capacity] [n]\n");
            return 2;
        }
        size_t capacity = argc > 4 ? (size_t)std::atol(argv[4]) : 10'000;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        run_cache_load_miss(capacity, n);
        return 0;
    }
    if (what == "cacheload") {
        if (!bench::has_variant(v.c_str(), {"sgcl"})) {
            std::fprintf(stderr, "usage: concurrent cacheload sgcl [threads] [capacity] [n]\n");
            return 2;
        }
        size_t capacity = argc > 4 ? (size_t)std::atol(argv[4]) : 10'000;
        long n = argc > 5 ? std::atol(argv[5]) : 2'000'000;
        run_cache_load(capacity, n);
        return 0;
    }
    if (what == "bcast") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "task"})) {
            std::fprintf(stderr, "usage: concurrent bcast <sgcl|task> [subscribers] [capacity] [n]\n");
            return 2;
        }
        int subscribers = argc > 3 ? std::atoi(argv[3]) : 1;
        size_t cap = argc > 4 ? (size_t)std::atol(argv[4]) : 1024;
        long n = argc > 5 ? std::atol(argv[5]) : 1'000'000;
        if (v == "sgcl") {
            run_bcast(subscribers, cap, n);
        } else {
            run_bcast_tasks(subscribers, cap, n);
        }
        return 0;
    }
    if (what == "cow") {
        if (!bench::has_variant(v.c_str(), {"sgcl", "shared", "rwlock"})) {
            std::fprintf(stderr, "usage: concurrent cow <sgcl|shared|rwlock> [threads] [n]\n");
            return 2;
        }
        int t = argc > 3 ? std::atoi(argv[3]) : 16;
        long n = argc > 4 ? std::atol(argv[4]) : 2'000'000;
        if (v == "sgcl") {
            run_cow<SgclCow>(t, n);
        } else if (v == "shared") {
            run_cow<SharedCow>(t, n);
        } else {
            run_cow<RwlockCow>(t, n);
        }
        return 0;
    }
    std::string mode = argc > 4 ? argv[4] : "mixed";
    long n = argc > 5 ? std::atol(argv[5]) : 200'000;
    if ((what != "queue" && what != "stack") || !bench::has_variant(v.c_str(), {"sgcl", "mutex", "shared"})
        || (mode != "mixed" && mode != "pairs") || (mode == "pairs" && threads % 2)) {
        std::fprintf(stderr, "usage: concurrent <queue|stack> <sgcl|mutex|shared> [threads] [mixed|pairs (an even number of threads)] [n]\n"
                             "       concurrent map <sgcl|mutex|rwlock> [threads] [keys] [n]\n");
        return 2;
    }
    if (what == "queue") {
        if (v == "sgcl") {
            run_container<SgclQueue>("queue", threads, mode, n);
        } else if (v == "mutex") {
            run_container<MutexQueue>("queue", threads, mode, n);
        } else {
            run_container<SharedQueue>("queue", threads, mode, n);
        }
    } else {
        if (v == "sgcl") {
            run_stack<SgclStack>(threads, mode, n);
        } else if (v == "mutex") {
            run_stack<MutexStack>(threads, mode, n);
        } else {
            run_stack<SharedStack>(threads, mode, n);
        }
    }
    return 0;
}

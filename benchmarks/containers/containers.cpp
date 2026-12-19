//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The containers against their std counterparts: one case per process, so
// that the peak resident size belongs to that case alone.
//   containers <sgcl|std> <case> [n=1000000]
// cases: vector_push, vector_iterate, vector_ptr (tracked_ptr / shared_ptr
// elements), vector_copy_bytes (a copy of 4 KB of std::byte),
// vector_copy_int (of 1024 ints), vector_from_view (1024 ints from a
// transform view), deque_push, deque_iterate, deque_pop (n pushed at both
// ends in turn, then popped at both ends in turn: 2n operations),
// deque_window (a window of 1024 elements pushed at one end and popped at
// the other, towards the back for half the steps, towards the front for
// the rest), destroy_large_deque (n elements with a destructor, then
// destroyed), deque_garbage (deques of 1000 elements with a destructor
// in objects dropped as they are made: sgcl's are garbage whose sweep
// destroys the elements, std's are deleted at once), list_push, list_iterate,
// list_erase, forward_list_push, forward_list_erase (n pushed, every second
// erased after its predecessor), forward_list_clear (n pushed, then cleared),
// map_insert, map_find, map_iterate,
// set_insert, unordered_insert, unordered_find, unordered_erase,
// unordered_ptr; destroy_small_vector, destroy_small_list,
// destroy_small_deque, destroy_small_map, destroy_small_unordered (a
// container of 4 elements with a destructor made and destroyed n times),
// clear_small_vector, clear_small_list (4 elements added and cleared n
// times), destroy_large_list (n elements, then destroyed), destroy_vector_int
// (a vector of 16 ints made and destroyed n times), vector_resize (a
// vector of longs grown by resize, 1 to 32 elements a step, cleared past
// 4096: the zero fill into a buffer in cache), vector_resize16 (the same,
// 16 elements a step: 128 bytes), vector_resize_fresh (a new vector
// resized to 1 to 32 elements: the zero fill into a slot just handed
// out). Prints ns per operation, wall, CPU, the container's
// footprint (what it occupies once the garbage of building it is gone:
// pages of live managed objects after a full collection, or bytes in use
// by malloc) and the peak RSS of the process.
#include <benchmarks/common.h>
#include <sgcl/core.h>

#include <deque>
#include <forward_list>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <random>
#include <ranges>
#include <set>
#include <unordered_map>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

namespace {
    struct Node {
        long v;
    };

    struct SgclNode {
        long v;
        sgcl::tracked_ptr<SgclNode> next;
    };

    double peak_rss_mb() {
#if !defined(_WIN32)
        rusage ru;
        getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
        return ru.ru_maxrss / 1048576.0;
#else
        return ru.ru_maxrss / 1024.0;
#endif
#else
        return 0;
#endif
    }

    // The footprint: the difference between what is in use with the
    // container built and what was in use before it (keys and the like are
    // built before the mark). The std side asks malloc; the sgcl side
    // collects first, so that the garbage of building the container (old
    // buffers, replaced nodes) does not count.
    double malloc_in_use() {
#if defined(__APPLE__)
        malloc_statistics_t st;
        malloc_zone_statistics(nullptr, &st);
        return (double)st.size_in_use;
#elif defined(__GLIBC__)
        return (double)mallinfo2().uordblks;
#else
        return 0;
#endif
    }

    double managed_in_use() {
        sgcl::collector::force_collect(true);
        return (double)sgcl::detail::MemoryCounters::live_bytes();
    }

    double footprint_mark = 0;
    double footprint_mb = 0;
    double footprint_seconds = 0;   // spent measuring, taken out of the wall time
    bool sgcl_variant = true;

    void footprint_begin() {
        auto t0 = bench::Clock::now();
        footprint_mark = sgcl_variant ? managed_in_use() : malloc_in_use();
        footprint_seconds += bench::seconds_since(t0);
    }

    void footprint_end() {
        auto t0 = bench::Clock::now();
        footprint_mb = ((sgcl_variant ? managed_in_use() : malloc_in_use()) - footprint_mark) / 1048576.0;
        footprint_seconds += bench::seconds_since(t0);
    }

    std::vector<long> keys(long n) {
        std::vector<long> k(n);
        std::mt19937_64 rng(42);
        for (auto& x : k) {
            x = (long)(rng() >> 2);
        }
        return k;
    }

    template<class V>
    long run_vector_push(long n) {
        footprint_begin();
        V v;
        for (long i = 0; i < n; ++i) {
            v.push_back(i);
        }
        footprint_end();
        return v.size();
    }

    template<class V>
    long run_vector_iterate(long n) {
        footprint_begin();
        V v;
        for (long i = 0; i < n; ++i) {
            v.push_back(i);
        }
        long sum = 0;
        for (int r = 0; r < 20; ++r) {
            for (auto x : v) {
                sum += x;
            }
        }
        footprint_end();
        return sum;
    }

    template<class V, class P, class Make>
    long run_vector_ptr(long n, Make make) {
        footprint_begin();
        V v;
        for (long i = 0; i < n; ++i) {
            v.push_back(make(i));
        }
        long sum = 0;
        for (int r = 0; r < 5; ++r) {
            for (auto& p : v) {
                sum += p->v;
            }
            for (long i = 0; i + 1 < n; i += 2) {
                v[i] = v[i + 1];   // a pointer copy inside the buffer
            }
        }
        footprint_end();
        return sum;
    }

    // n vectors built from one: a copy (contiguous elements of the same
    // type), or from a view (element by element); the sum of an element
    // of each keeps the copies
    template<class V, class Src>
    long run_vector_copy(long n, const Src& src) {
        footprint_begin();
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            V v(src);
            sum += (long)v[(size_t)i % v.size()];
        }
        footprint_end();
        return sum;
    }

    template<class V>
    long run_vector_from_view(long n) {
        std::vector<int> src(1024);
        for (size_t i = 0; i < src.size(); ++i) {
            src[i] = (int)i;
        }
        footprint_begin();
        long sum = 0;
        auto view = src | std::views::transform([](int x) { return x * 3; });
        for (long i = 0; i < n; ++i) {
            if constexpr(std::is_constructible_v<V, decltype(view)>) {
                V v(view);
                sum += v[(size_t)i % v.size()];
            } else {
                V v;   // std::vector has no constructor from a range before C++23
                v.reserve(view.size());
                for (int x : view) {
                    v.push_back(x);
                }
                sum += v[(size_t)i % v.size()];
            }
        }
        footprint_end();
        return sum;
    }

    template<class D>
    long run_deque_push(long n) {
        footprint_begin();
        D d;
        for (long i = 0; i < n; ++i) {
            if (i & 1) {
                d.push_back(i);
            } else {
                d.push_front(i);
            }
        }
        footprint_end();
        return d.size();
    }

    template<class D>
    long run_deque_iterate(long n) {
        footprint_begin();
        D d;
        for (long i = 0; i < n; ++i) {
            d.push_back(i);
        }
        long sum = 0;
        for (int r = 0; r < 20; ++r) {
            for (auto x : d) {
                sum += x;
            }
        }
        footprint_end();
        return sum;
    }

    template<class L>
    long run_list_push(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_back(i);
        }
        footprint_end();
        return l.size();
    }

    template<class L>
    long run_list_iterate(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_back(i);
        }
        long sum = 0;
        for (int r = 0; r < 20; ++r) {
            for (auto x : l) {
                sum += x;
            }
        }
        footprint_end();
        return sum;
    }

    template<class L>
    long run_list_erase(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_back(i);
        }
        for (auto it = l.begin(); it != l.end();) {
            it = l.erase(it);
            if (it != l.end()) {
                ++it;
            }
        }
        footprint_end();
        return l.size();
    }

    // Every second element erased after its predecessor (an unlink, the
    // element destroyed, the node linked to itself: DESIGN 1511)
    template<class L>
    long run_forward_list_erase(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_front(i);
        }
        for (auto it = l.begin(); it != l.end(); ++it) {
            if (std::next(it) == l.end()) {
                break;
            }
            l.erase_after(it);
        }
        footprint_end();
        return std::distance(l.begin(), l.end());
    }

    // n elements, then cleared at once (each node released in one walk)
    template<class L>
    long run_forward_list_clear(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_front(i);
        }
        l.clear();
        footprint_end();
        return l.empty() ? 0 : 1;
    }

    template<class L>
    long run_forward_list_push(long n) {
        footprint_begin();
        L l;
        for (long i = 0; i < n; ++i) {
            l.push_front(i);
        }
        long sum = 0;
        for (auto x : l) {
            sum += x;
        }
        footprint_end();
        return sum;
    }

    template<class M>
    long run_map_insert(long n) {
        auto k = keys(n);
        footprint_begin();
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(k[i], i);
        }
        footprint_end();
        return m.size();
    }

    template<class M>
    long run_map_find(long n) {
        auto k = keys(n);
        footprint_begin();
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(k[i], i);
        }
        long hits = 0;
        for (int r = 0; r < 3; ++r) {
            for (long i = 0; i < n; ++i) {
                hits += m.find(k[i]) != m.end();
            }
        }
        footprint_end();
        return hits;
    }

    template<class M>
    long run_map_iterate(long n) {
        auto k = keys(n);
        footprint_begin();
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(k[i], i);
        }
        long sum = 0;
        for (int r = 0; r < 5; ++r) {
            for (auto& [key, value] : m) {
                sum += value;
            }
        }
        footprint_end();
        return sum;
    }

    template<class S>
    long run_set_insert(long n) {
        auto k = keys(n);
        footprint_begin();
        S s;
        for (long i = 0; i < n; ++i) {
            s.insert(k[i]);
        }
        footprint_end();
        return s.size();
    }

    template<class M>
    long run_unordered_erase(long n) {
        auto k = keys(n);
        footprint_begin();
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(k[i], i);
        }
        for (long i = 0; i < n; i += 2) {
            m.erase(k[i]);
        }
        footprint_end();
        return m.size();
    }

    template<class M, class P, class Make>
    long run_unordered_ptr(long n, Make make) {
        auto k = keys(n);
        footprint_begin();
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(k[i], make(i));
        }
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            sum += m.find(k[i])->second->v;
        }
        footprint_end();
        return sum;
    }

    // An element with a destructor of its own (the destruction of
    // containers: DESIGN 584)
    long dtor_sum = 0;

    struct Dtor {
        long v;

        Dtor(long x) noexcept
        : v(x) {
        }

        Dtor(const Dtor&) = default;
        Dtor& operator=(const Dtor&) = default;

        ~Dtor() {
            dtor_sum += v;
        }
    };

    template<class C>
    long run_destroy_small(long n) {
        for (long i = 0; i < n; ++i) {
            C c;
            for (long j = 0; j < 4; ++j) {
                c.emplace_back(i + j);
            }
        }
        return dtor_sum;
    }

    template<class M>
    long run_destroy_small_map(long n) {
        for (long i = 0; i < n; ++i) {
            M m;
            for (long j = 0; j < 4; ++j) {
                m.emplace(j, i + j);
            }
        }
        return dtor_sum;
    }

    template<class C>
    long run_clear_small(long n) {
        C c;
        for (long i = 0; i < n; ++i) {
            for (long j = 0; j < 4; ++j) {
                c.emplace_back(i + j);
            }
            c.clear();
        }
        return dtor_sum;
    }

    template<class C>
    long run_destroy_large(long n) {
        {
            C c;
            for (long i = 0; i < n; ++i) {
                c.emplace_back(i);
            }
        }
        return dtor_sum;
    }

    template<class V>
    long run_destroy_vector_int(long n) {
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            V v(16);
            sum += (long)v.size();
        }
        return sum;
    }

    // A tenth of the steps run first and are not counted (their time goes
    // with the footprint's): the path warmed up before it is timed
    template<class F>
    long warmed(long n, F&& f) {
        auto t0 = bench::Clock::now();
        long sum = f(n / 10);
        footprint_seconds += bench::seconds_since(t0);
        return sum + f(n);
    }

    // Pushed at both ends in turn, then popped at both ends in turn
    template<class D>
    long deque_pop_steps(long n) {
        D d;
        for (long i = 0; i < n; ++i) {
            if (i & 1) {
                d.push_back(i);
            } else {
                d.push_front(i);
            }
        }
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            if (i & 1) {
                sum += d.back();
                d.pop_back();
            } else {
                sum += d.front();
                d.pop_front();
            }
        }
        return sum;
    }

    template<class D>
    long run_deque_pop(long n) {
        return warmed(n, [](long n) { return deque_pop_steps<D>(n); });
    }

    // A window of 1024 elements travelling through the deque: pushed at
    // the back and popped at the front for half the steps (a queue), the
    // other way round for the rest
    template<class D>
    long deque_window_steps(long n) {
        D d;
        long sum = 0;
        for (long i = 0; i < n / 2; ++i) {
            d.push_back(i);
            if (d.size() > 1024) {
                sum += d.front();
                d.pop_front();
            }
        }
        for (long i = 0; i < n / 2; ++i) {
            d.push_front(i);
            if (d.size() > 1024) {
                sum += d.back();
                d.pop_back();
            }
        }
        return sum + (long)d.size();
    }

    template<class D>
    long run_deque_window(long n) {
        return warmed(n, [](long n) { return deque_window_steps<D>(n); });
    }

    template<class D>
    struct Held {
        D d;
    };

    // Deques of 1000 elements with a destructor, each in an object dropped
    // once it is filled: an sgcl object is garbage, its deque destroyed by
    // the sweep (the last ones by the collection at the end), a std one is
    // deleted at once
    template<class D>
    long deque_garbage_steps(long n) {
        for (long i = 0; i < n / 1000; ++i) {
            if constexpr(std::is_same_v<D, sgcl::deque<Dtor>>) {
                sgcl::tracked_ptr<Held<D>> h = sgcl::make_tracked<Held<D>>();
                for (long j = 0; j < 1000; ++j) {
                    h->d.emplace_back(i + j);
                }
            } else {
                auto h = std::make_unique<Held<D>>();
                for (long j = 0; j < 1000; ++j) {
                    h->d.emplace_back(i + j);
                }
            }
        }
        if constexpr(std::is_same_v<D, sgcl::deque<Dtor>>) {
            sgcl::collector::force_collect(true);
        }
        return dtor_sum;
    }

    template<class D>
    long run_deque_garbage(long n) {
        return warmed(n, [](long n) { return deque_garbage_steps<D>(n); });
    }

    // Steps of k elements, k drawn from a fixed sequence of 1..32 (or 16
    // for all), the vector cleared once past 4096 elements so that its
    // buffer stays in cache: what resize's zero fill costs in place
    template<class V>
    long vector_resize_steps(long n, bool fixed) {
        V v;
        v.reserve(4096 + 32);
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            size_t k = fixed ? 16 : size_t(1 + (i * 7 + (i >> 5)) % 32);
            v.resize(v.size() + k);
            sum += (long)v[v.size() - 1];
            if (v.size() > 4096) {
                v.clear();
            }
        }
        return sum + (long)v.size();
    }

    template<class V>
    long run_vector_resize(long n, bool fixed) {
        return warmed(n, [fixed](long n) { return vector_resize_steps<V>(n, fixed); });
    }

    // A new vector resized to 1..32 elements each step: the zero fill into
    // a slot the allocator has just handed out
    template<class V>
    long vector_resize_fresh_steps(long n) {
        long sum = 0;
        for (long i = 0; i < n; ++i) {
            V v;
            v.resize(size_t(1 + (i * 7 + (i >> 5)) % 32));
            sum += (long)v.size() + (long)v[0];
        }
        return sum;
    }

    template<class V>
    long run_vector_resize_fresh(long n) {
        return warmed(n, [](long n) { return vector_resize_fresh_steps<V>(n); });
    }

    // Operations counted per case: the loop that the case is about.
    long ops_of(const std::string& c, long n) {
        if (c == "vector_iterate" || c == "deque_iterate" || c == "list_iterate") return n * 20;
        if (c == "vector_ptr") return n * 5;
        if (c == "deque_pop") return n * 2;
        if (c == "map_find") return n * 3;
        if (c == "map_iterate") return n * 5;
        if (c == "list_erase") return n;
        if (c == "unordered_erase") return n / 2;
        if (c == "unordered_ptr") return n * 2;
        return n;
    }
}

int main(int argc, char** argv) {
    std::string variant = argc > 1 ? argv[1] : "sgcl";
    std::string c = argc > 2 ? argv[2] : "vector_push";
    long n = argc > 3 ? std::atol(argv[3]) : 1'000'000;
    bool sg = variant == "sgcl";
    sgcl_variant = sg;
    auto t0 = bench::Clock::now();
    long result = 0;
    auto make_tracked = [](long i) { auto p = sgcl::make_tracked<Node>(); p->v = i; return p; };
    auto make_shared = [](long i) { auto p = std::make_shared<Node>(); p->v = i; return p; };
#define PICK(S, D) (sg ? (S) : (D))
    if (c == "vector_push") result = PICK(run_vector_push<sgcl::vector<long>>(n), run_vector_push<std::vector<long>>(n));
    else if (c == "vector_iterate") result = PICK(run_vector_iterate<sgcl::vector<long>>(n), run_vector_iterate<std::vector<long>>(n));
    else if (c == "vector_ptr") result = PICK((run_vector_ptr<sgcl::vector<sgcl::tracked_ptr<Node>>, sgcl::tracked_ptr<Node>>(n, make_tracked)),
                                              (run_vector_ptr<std::vector<std::shared_ptr<Node>>, std::shared_ptr<Node>>(n, make_shared)));
    else if (c == "vector_copy_bytes") {
        std::vector<unsigned char> bytes(4096);
        for (size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = (unsigned char)(i * 131);
        }
        if (sg) {
            sgcl::vector<unsigned char> src(bytes.begin(), bytes.end());
            result = run_vector_copy<sgcl::vector<unsigned char>>(n, src);
        } else {
            result = run_vector_copy<std::vector<unsigned char>>(n, bytes);
        }
    } else if (c == "vector_copy_int") {
        std::vector<int> ints(1024);
        for (size_t i = 0; i < ints.size(); ++i) {
            ints[i] = (int)i;
        }
        if (sg) {
            sgcl::vector<int> src(ints.begin(), ints.end());
            result = run_vector_copy<sgcl::vector<int>>(n, src);
        } else {
            result = run_vector_copy<std::vector<int>>(n, ints);
        }
    }
    else if (c == "vector_from_view") result = PICK(run_vector_from_view<sgcl::vector<int>>(n), run_vector_from_view<std::vector<int>>(n));
    else if (c == "deque_push") result = PICK(run_deque_push<sgcl::deque<long>>(n), run_deque_push<std::deque<long>>(n));
    else if (c == "deque_iterate") result = PICK(run_deque_iterate<sgcl::deque<long>>(n), run_deque_iterate<std::deque<long>>(n));
    else if (c == "deque_pop") result = PICK(run_deque_pop<sgcl::deque<long>>(n), run_deque_pop<std::deque<long>>(n));
    else if (c == "deque_window") result = PICK(run_deque_window<sgcl::deque<long>>(n), run_deque_window<std::deque<long>>(n));
    else if (c == "list_push") result = PICK(run_list_push<sgcl::list<long>>(n), run_list_push<std::list<long>>(n));
    else if (c == "list_iterate") result = PICK(run_list_iterate<sgcl::list<long>>(n), run_list_iterate<std::list<long>>(n));
    else if (c == "list_erase") result = PICK(run_list_erase<sgcl::list<long>>(n), run_list_erase<std::list<long>>(n));
    else if (c == "forward_list_erase") result = PICK(run_forward_list_erase<sgcl::forward_list<long>>(n), run_forward_list_erase<std::forward_list<long>>(n));
    else if (c == "forward_list_clear") result = PICK(run_forward_list_clear<sgcl::forward_list<long>>(n), run_forward_list_clear<std::forward_list<long>>(n));
    else if (c == "forward_list_push") result = PICK(run_forward_list_push<sgcl::forward_list<long>>(n), run_forward_list_push<std::forward_list<long>>(n));
    else if (c == "map_insert") result = PICK((run_map_insert<sgcl::sorted_map<long, long>>(n)), (run_map_insert<std::map<long, long>>(n)));
    else if (c == "map_find") result = PICK((run_map_find<sgcl::sorted_map<long, long>>(n)), (run_map_find<std::map<long, long>>(n)));
    else if (c == "map_iterate") result = PICK((run_map_iterate<sgcl::sorted_map<long, long>>(n)), (run_map_iterate<std::map<long, long>>(n)));
    else if (c == "set_insert") result = PICK(run_set_insert<sgcl::sorted_set<long>>(n), run_set_insert<std::set<long>>(n));
    else if (c == "unordered_insert") result = PICK((run_map_insert<sgcl::map<long, long>>(n)), (run_map_insert<std::unordered_map<long, long>>(n)));
    else if (c == "unordered_find") result = PICK((run_map_find<sgcl::map<long, long>>(n)), (run_map_find<std::unordered_map<long, long>>(n)));
    else if (c == "unordered_erase") result = PICK((run_unordered_erase<sgcl::map<long, long>>(n)), (run_unordered_erase<std::unordered_map<long, long>>(n)));
    else if (c == "unordered_ptr") result = PICK((run_unordered_ptr<sgcl::map<long, sgcl::tracked_ptr<Node>>, sgcl::tracked_ptr<Node>>(n, make_tracked)),
                                                 (run_unordered_ptr<std::unordered_map<long, std::shared_ptr<Node>>, std::shared_ptr<Node>>(n, make_shared)));
    else if (c == "destroy_small_vector") result = PICK(run_destroy_small<sgcl::vector<Dtor>>(n), run_destroy_small<std::vector<Dtor>>(n));
    else if (c == "destroy_small_list") result = PICK(run_destroy_small<sgcl::list<Dtor>>(n), run_destroy_small<std::list<Dtor>>(n));
    else if (c == "destroy_small_deque") result = PICK(run_destroy_small<sgcl::deque<Dtor>>(n), run_destroy_small<std::deque<Dtor>>(n));
    else if (c == "destroy_small_map") result = PICK((run_destroy_small_map<sgcl::sorted_map<long, Dtor>>(n)), (run_destroy_small_map<std::map<long, Dtor>>(n)));
    else if (c == "destroy_small_unordered") result = PICK((run_destroy_small_map<sgcl::map<long, Dtor>>(n)), (run_destroy_small_map<std::unordered_map<long, Dtor>>(n)));
    else if (c == "clear_small_vector") result = PICK(run_clear_small<sgcl::vector<Dtor>>(n), run_clear_small<std::vector<Dtor>>(n));
    else if (c == "clear_small_list") result = PICK(run_clear_small<sgcl::list<Dtor>>(n), run_clear_small<std::list<Dtor>>(n));
    else if (c == "destroy_large_list") result = PICK(run_destroy_large<sgcl::list<Dtor>>(n), run_destroy_large<std::list<Dtor>>(n));
    else if (c == "destroy_large_deque") result = PICK(run_destroy_large<sgcl::deque<Dtor>>(n), run_destroy_large<std::deque<Dtor>>(n));
    else if (c == "deque_garbage") result = PICK(run_deque_garbage<sgcl::deque<Dtor>>(n), run_deque_garbage<std::deque<Dtor>>(n));
    else if (c == "destroy_vector_int") result = PICK(run_destroy_vector_int<sgcl::vector<int>>(n), run_destroy_vector_int<std::vector<int>>(n));
    else if (c == "vector_resize") result = PICK(run_vector_resize<sgcl::vector<long>>(n, false), run_vector_resize<std::vector<long>>(n, false));
    else if (c == "vector_resize16") result = PICK(run_vector_resize<sgcl::vector<long>>(n, true), run_vector_resize<std::vector<long>>(n, true));
    else if (c == "vector_resize_fresh") result = PICK(run_vector_resize_fresh<sgcl::vector<long>>(n), run_vector_resize_fresh<std::vector<long>>(n));
#undef PICK
    else {
        std::fprintf(stderr, "unknown case %s\n", c.c_str());
        return 2;
    }
    double wall = bench::seconds_since(t0) - footprint_seconds;
    std::printf("%s %s n=%ld ns/op=%.2f wall=%.3fs cpu=%.3fs footprint=%.1fMB rss=%.0fMB (result %ld)\n", variant.c_str(), c.c_str(), n, wall * 1e9 / ops_of(c, n), wall, bench::cpu_seconds(), footprint_mb, peak_rss_mb(), result);
}

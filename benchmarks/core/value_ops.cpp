//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a walk that keeps an element across the program's code pays in
// detail::ValueOps (DESIGN 1511), each form against the one it replaces, in
// one program: the base's tables have none of these forms, so the pairs are
// within the new build.
//   value_ops sgcl <op> [n=1000] [count] [writers=cores]
//   (n 0, an empty map, for sorted, sorted_plain, records, records_plain)
//
//   sorted        for_each_entry_in(EntryOrder::sorted) over a hash map<string,
//                 int64_t> of n entries, keys "k" and seven digits: each
//                 entry's node held, held_in asked before the entry is given
//                 (Go: the keys of a map[string]int64 sorted, then each value
//                 read; benchmarks/go/value_ops)
//   sorted_plain  the same map by EntryOrder::sorted_plain: the places
//                 gathered and sorted, the base's form
//   records       sorted over a hash map<string, record> (a record of an
//                 integer, a string and a vector of three integers), each
//                 record's integer read
//   records_plain the same by sorted_plain
//   held_list     for_each_held over a list<int64_t> of n: each node's word
//                 kept in a slot, held_in asked, the element read (a kept
//                 element: a walk's open element taken and given back)
//   raw_list      for_each over the same list: each element read at its place
//   held_map      for_each_held_entry over a sorted_map<int64_t, int64_t> of
//                 n, as held_list
//   raw_map       for_each_entry_in(unsorted) over the same map
//   append        n strings read into a vector<string> in place: stage(n)
//                 once (the count known), each element filled where it lies
//                 and moved in by append before the next starts
//   append_one    the same with stage(1) for each element (the count not
//                 known: a staged block an element)
//   push          the same strings added by take of n staged at once (the
//                 form of a container that is not in place)
//   concurrent_held  a concurrent::sorted_set<int64_t> of about n elements that
//                 as many writer threads as the machine has cores (or the
//                 fifth argument says; 0 for none) change all
//                 the while (an insert or an erase of a key in [0, 2n) each
//                 step), walked by for_each_held with held_in asked of each
//                 element (DESIGN 1122; Go: sync.Map.Range under the same
//                 writers, benchmarks/go/value_ops)
//   concurrent_calls the same set walked by for_each, each element read inside
//                 the set's own iteration (the base's form)
//   hashed_held, hashed_calls  the same over a concurrent::set<int64_t> (a
//                 hashed set, as Go's sync.Map is)
// DESIGN 1562, the walks with a test of the caller's (a test that counts),
// each against the walk with no test on a build whose table has no checked
// entry (side A of a measurement of the tip):
//   sorted_checked, records_checked  sorted and records by
//                 for_each_entry_checked
//   own_tmap, own_hmap  for_each_entry_in(unsorted) over a sorted_map and a
//                 hash map<string, int64_t> of n: the map's own iteration (ns
//                 an entry; the control, no test)
//   own_tmap_checked, own_hmap_checked  the same by for_each_entry_checked:
//                 each node held, held_in asked, the test after each entry
//   bytes_two, bytes_checked  a program's own block of 1000 bytes read where
//                 it lies n times a walk: its count() and byte_data(), a test
//                 after each (the tip's form), or byte_data_checked (its data()
//                 and size(), a test after each) (ns a read); the test a
//                 function the walk calls through a pointer on both sides, as
//                 a format's own test of its open values is a call
//   span_two, span_checked  the same over a type of family::bytes: its
//                 as_span() and one test by byte_data_checked
// DESIGN 1563, the checked forms of a sequence's and a set's entries, the
// table and the test read through volatile words, each element given to a
// function the walk calls through its pointer:
//   list_each, list_checked  for_each over a list<int64_t> of n (the
//                 control), and the walk with the test after each element:
//                 for_each_checked (each node held, held_in asked), on side A
//                 for_each whose callback calls the test (a caller of the tip)
//   vector_each, vector_checked  the same over a vector<int64_t>: by index,
//                 the count read again
//   take_own, take_own_checked  take of n staged integers into a program's
//                 own sequence (its clear and push_back its code), and
//                 take_checked with the test after each element added (on
//                 side A take and one test after it)
// DESIGN 1568, read_elements with the test after the program's code:
//   read_vector   n integers read into a vector<int64_t> (in place, the
//                 control: no test asked of core)
//   read_own      the same into a program's own sequence with a clear and a
//                 push_back of no result (in place, no test)
//   read_apart    into a program's own whose push_back returns a new
//                 container: built apart, core's test after its constructor
//                 and after the assignment (side A: in place, no test)
//   read_range    into a program's own made by its constructor from two
//                 iterators: gathered first, the test after the constructor
//                 and the assignment (side A: the same, no test)
//                 (ns an element; the reader's test a count, as a reader's)
//
// Prints nanoseconds per walk (sorted, records) or per element (the rest):
//   value_ops sgcl sorted 1000 ns/op=...
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/sorted_set.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    using namespace sgcl;
    using detail::EntryOrder;
    using detail::ValueOps;

    struct record {
        int64_t id = 0;
        string name;
        vector<int64_t> parts;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("parts", parts);
        }
    };

    std::string key_of(long i) {
        char b[16];
        std::snprintf(b, sizeof b, "k%07ld", (i * 7919) % 10000000);
        return b;
    }

    volatile int64_t sink;

    template<class F>
    double time_ns(long count, F&& f) {
        f();   // warmed up
        auto t0 = std::chrono::steady_clock::now();
        for (long r = 0; r < count; ++r) {
            f();
        }
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / double(count);
    }

    template<class M>
    double sorted_walk(const M& m, EntryOrder order, long count) {
        const ValueOps* o = detail::value_ops<M>();
        return time_ns(count, [&] {
            int64_t sum = 0;
            o->for_each_entry_in(&m, &sum, [](void* ctx, std::string_view k, const void* v) {
                if constexpr (std::is_same_v<typename M::mapped_type, int64_t>) {
                    *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(v) + int64_t(k.size());
                } else {
                    *static_cast<int64_t*>(ctx) += static_cast<const record*>(v)->id + int64_t(k.size());
                }
                return true;
            }, order);
            sink = sum;
        });
    }

    // A walk's open element: the word kept in a slot of the walk's own
    // (here a frame's), held_in asked when it comes back, the element read
    struct Kept {
        tracked_ptr<const void> word;
        const void* container = nullptr;
        const ValueOps* ops = nullptr;
        int64_t sum = 0;
    };

    template<class C>
    double held_walk(const C& c, long count, long n) {
        const ValueOps* o = detail::value_ops<C>();
        Kept k{tracked_ptr<const void>(), &c, o, 0};
        return time_ns(count, [&] {
            k.sum = 0;
            if (o->for_each_held) {
                o->for_each_held(&c, &k, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
                    auto& x = *static_cast<Kept*>(ctx);
                    x.word = owner;
                    if (x.ops->held_in(x.container, x.word.get())) {
                        x.sum += *static_cast<const int64_t*>(e);
                    }
                    return true;
                });
            } else {
                o->for_each_held_entry(&c, &k, [](void* ctx, const void*, const void* v, const tracked_ptr<const void>& owner) {
                    auto& x = *static_cast<Kept*>(ctx);
                    x.word = owner;
                    if (x.ops->held_in(x.container, x.word.get())) {
                        x.sum += *static_cast<const int64_t*>(v);
                    }
                    return true;
                });
            }
            sink = k.sum;
        }) / double(n);
    }

    double raw_list(const list<int64_t>& l, long count, long n) {
        const ValueOps* o = detail::value_ops<list<int64_t>>();
        return time_ns(count, [&] {
            int64_t sum = 0;
            o->for_each(&l, &sum, [](void* ctx, const void* e) {
                *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(e);
                return true;
            });
            sink = sum;
        }) / double(n);
    }

    double raw_map(const sorted_map<int64_t, int64_t>& m, long count, long n) {
        const ValueOps* o = detail::value_ops<sorted_map<int64_t, int64_t>>();
        return time_ns(count, [&] {
            int64_t sum = 0;
            o->for_each_entry_in(&m, &sum, [](void* ctx, std::string_view, const void* v) {
                *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(v);
                return true;
            }, EntryOrder::unsorted);
            sink = sum;
        }) / double(n);
    }

    // Whether the table has the checked entries (DESIGN 1562): side A of a
    // measurement against the tip has none, and walks with no test there
    template<class O>
    concept Checked = requires(const O& o) {
        o.for_each_entry_checked;
        o.byte_data_checked;
    };

    int64_t checks = 0;

    // Whether the table has the checked forms of DESIGN 1563
    template<class O>
    concept CheckedEach = requires(const O& o) {
        o.for_each_checked;
        o.take_checked;
    };

    bool count_check(void* c);

    // The walk's test as a format calls its own: a function it does not
    // inline, through a word the compiler cannot see into
    bool (*volatile test_word)(void*) = &count_check;

    // An element added to the sum, by a function the walk calls through its
    // pointer
    SGCL_NOINLINE bool add_element(void* ctx, const void* e) {
        *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(e);
        return true;
    }

    // The same as the checked walk calls it since DESIGN 1568, with the node
    // core holds the element by (null where it holds none)
    SGCL_NOINLINE bool add_element_node(void* ctx, const void* e, const void*) {
        *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(e);
        return true;
    }

    // for_each with no test (test false), or with the test after each
    // element: for_each_checked where the table has it, else for_each whose
    // callback calls the test after the element (a caller of the tip's
    // table); the table and the test read through volatile words, as a
    // caller that meets the type at run time reads them
    template<class C, class O = ValueOps>
    double each_walk(const C& c, bool test, long count, long n) {
        const O* volatile table = detail::value_ops<C>();
        const O* o = table;
        bool (*const t)(void*) = test_word;
        struct Both {
            int64_t sum;
            bool (*t)(void*);
        };
        return time_ns(count, [&] {
            Both b{0, t};
            if (!test) {
                o->for_each(&c, &b.sum, &add_element);
            } else {
                bool done = false;
                if constexpr (requires { o->for_each_checked(&c, &b.sum, &add_element_node, t, &checks); }) {
                    o->for_each_checked(&c, &b.sum, &add_element_node, t, &checks);   // DESIGN 1568: with the node
                    done = true;
                } else if constexpr (CheckedEach<O>) {
                    o->for_each_checked(&c, &b.sum, &add_element, t, &checks);
                    done = true;
                }
                if (!done) {
                    o->for_each(&c, &b, [](void* x, const void* e) {
                        auto& w = *static_cast<Both*>(x);
                        return add_element(&w.sum, e) && w.t(&checks);
                    });
                }
            }
            sink = b.sum + checks;
        }) / double(n);
    }

    // A program's own sequence of integers: its clear and push_back its code
    struct own_seq {
        using value_type = int64_t;
        std::vector<int64_t> v;

        auto begin() const {
            return v.begin();
        }
        auto end() const {
            return v.end();
        }
        size_t size() const {
            return v.size();
        }
        void clear() {
            v.clear();
        }
        void push_back(int64_t x) {
            v.push_back(x);
        }
    };

    // take of n staged integers, or take_checked with a test that counts
    template<class O = ValueOps>
    double take_walk(bool test, long count, long n) {
        const O* volatile table = detail::value_ops<own_seq>();
        const O* o = table;
        bool (*const t)(void*) = test_word;
        tracked_ptr<const void> owner;
        int64_t* staged = static_cast<int64_t*>(o->stage(size_t(n), owner));
        for (long i = 0; i < n; ++i) {
            staged[i] = i;
        }
        own_seq c;
        c.v.reserve(size_t(n));
        return time_ns(count, [&] {
            bool done = false;
            if constexpr (CheckedEach<O>) {
                if (test) {
                    o->take_checked(&c, staged, size_t(n), &checks, t);
                    done = true;
                }
            }
            if (!done) {
                o->take(&c, staged, size_t(n));
                if (test) {
                    t(&checks);   // the tip's caller: one test after the take
                }
            }
            sink = int64_t(c.v.size()) + checks;
        }) / double(n);
    }

    bool count_check(void* c) {
        ++*static_cast<int64_t*>(c);
        return true;
    }

    std::vector<int64_t> apart_store;

    // A program's own sequence whose add returns a new container (read
    // built apart since DESIGN 1568), and one made by its constructor from
    // two iterators (read gathered)
    struct own_apart {
        using value_type = int64_t;
        // the elements in a store of the run's: an add appends to it when
        // this value is its whole length, so a value-returning add costs
        // what an in-place one does (the measured cost is core's, not a copy)
        std::vector<int64_t>* store = &apart_store;
        size_t length = 0;

        const int64_t* begin() const {
            return store->data();
        }
        const int64_t* end() const {
            return store->data() + length;
        }
        size_t size() const {
            return length;
        }
        void clear() {
            length = 0;
        }
        own_apart push_back(int64_t x) const {
            store->resize(length);
            store->push_back(x);
            return own_apart{store, length + 1};
        }
    };
    struct own_range {
        using value_type = int64_t;
        std::vector<int64_t> v;

        own_range() = default;
        template<class It>
        own_range(It a, It b) : v(a, b) {
        }
        auto begin() const {
            return v.begin();
        }
        auto end() const {
            return v.end();
        }
        size_t size() const {
            return v.size();
        }
    };

    // A reader's feed: n integers, the reader's own test of the program's
    // code a count (as json's typed reader counts its calls)
    struct feed {
        int64_t checks = 0;
        long i = 0;
        long n = 0;
    };
    SGCL_NOINLINE bool feed_more(void* c) {
        const feed& f = *static_cast<const feed*>(c);
        return f.i < f.n;
    }
    SGCL_NOINLINE bool feed_read(void* c, void* e) {
        *static_cast<int64_t*>(e) = static_cast<feed*>(c)->i++;
        return true;
    }
    SGCL_NOINLINE bool feed_check(void* c) {
        ++static_cast<feed*>(c)->checks;
        return true;
    }

    // read_elements of n integers into C: with the test where the table
    // takes one (DESIGN 1568), else without (the tip's)
    template<class C, class O = ValueOps>
    double read_walk(long count, long n) {
        const O* volatile table = detail::value_ops<C>();
        const O* o = table;
        C c;
        return time_ns(count, [&] {
            feed f{0, 0, n};
            if constexpr (requires { o->read_elements(&c, &f, &feed_more, &feed_read, &feed_check); }) {
                o->read_elements(&c, &f, &feed_more, &feed_read, &feed_check);
            } else {
                o->read_elements(&c, &f, &feed_more, &feed_read);
            }
            sink = int64_t(c.size()) + f.checks;
        }) / double(n);
    }

    template<class M>
    bool sum_entry(void* ctx, std::string_view k, const void* v) {
        if constexpr (std::is_same_v<typename M::mapped_type, int64_t>) {
            *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(v) + int64_t(k.size());
        } else {
            *static_cast<int64_t*>(ctx) += static_cast<const record*>(v)->id + int64_t(k.size());
        }
        return true;
    }

    // The same as the checked walk calls it since DESIGN 1568, with the node
    template<class M>
    bool sum_entry_node(void* ctx, std::string_view k, const void* v, const void*) {
        return sum_entry<M>(ctx, k, v);
    }

    // A walk in the order asked, with a test that counts where the table
    // has the checked entry
    template<class M, class O = ValueOps>
    double checked_walk(const M& m, EntryOrder order, long count, long per, bool test = true) {
        const O* o = detail::value_ops<M>();
        return time_ns(count, [&] {
            int64_t sum = 0;
            bool done = false;
            if constexpr (requires { o->for_each_entry_checked(&m, &sum, &sum_entry_node<M>, order, &count_check, &checks); }) {
                if (test) {
                    o->for_each_entry_checked(&m, &sum, &sum_entry_node<M>, order, &count_check, &checks);   // DESIGN 1568: with the node
                    done = true;
                }
            } else if constexpr (Checked<O>) {
                if (test) {
                    o->for_each_entry_checked(&m, &sum, &sum_entry<M>, order, &count_check, &checks);
                    done = true;
                }
            }
            if (!done) {
                o->for_each_entry_in(&m, &sum, &sum_entry<M>, order);
            }
            sink = sum + checks;
        }) / double(std::max(per, 1L));
    }

    // A program's own block of bytes (its data() and size() its code)
    struct own_bytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;
        std::vector<std::byte> v;

        std::byte* begin() {
            return v.data();
        }
        std::byte* end() {
            return v.data() + v.size();
        }
        const std::byte* begin() const {
            return v.data();
        }
        const std::byte* end() const {
            return v.data() + v.size();
        }
        std::byte* data() {
            return v.data();
        }
        const std::byte* data() const {
            return v.data();
        }
        size_t size() const {
            return v.size();
        }
        void resize(size_t n) {
            v.resize(n);
        }
        void push_back(std::byte b) {
            v.push_back(b);
        }
        void clear() {
            v.clear();
        }
    };

    // The same giving its bytes in one call (family::bytes)
    struct span_bytes : own_bytes {
        using families = sgcl::families<family::bytes>;

        span<const std::byte> as_span() const {
            return span<const std::byte>(v.data(), v.size());
        }
    };

    // n reads of the block where it lies: the tip's form (two calls of the
    // table, a test after each) or the checked entry
    template<class B, class O = ValueOps>
    double bytes_read(bool checked, long count, long n) {
        B b;
        b.v.resize(1000, std::byte{7});
        // the table read through a volatile word, as a caller that meets the
        // type at run time reads it: the compiler sees none of its entries
        const O* volatile table = detail::value_ops<B>();
        const O* o = table;
        bool (*const test)(void*) = test_word;
        return time_ns(count, [&] {
            int64_t sum = 0;
            for (long i = 0; i < n; ++i) {
                size_t k = 0;
                const std::byte* d = nullptr;
                if constexpr (Checked<O>) {
                    if (checked) {
                        d = o->byte_data_checked(&b, &k, &checks, test);
                    }
                }
                if (!d) {
                    k = o->count(&b);
                    test(&checks);
                    d = o->byte_data(&b);
                    test(&checks);
                }
                sum += int64_t(k) + int64_t(d[k / 2]);
            }
            sink = sum + checks;
        }) / double(n);
    }

    // n strings into a vector<string>: staged at once and appended one at
    // a time (form 0), one staged and appended at a time (1), or n staged
    // and taken at once (2)
    double fill(int form, long count, long n) {
        const ValueOps* o = detail::value_ops<vector<string>>();
        const string text("a value of a few words");
        return time_ns(count, [&] {
            vector<string> v;
            tracked_ptr<const void> owner;
            if (form == 0) {
                auto* s = static_cast<string*>(o->stage(size_t(n), owner));
                for (long i = 0; i < n; ++i) {
                    s[i] = text;
                    o->append(&v, s + i);
                }
            } else if (form == 1) {
                for (long i = 0; i < n; ++i) {
                    void* s = o->stage(1, owner);
                    *static_cast<string*>(s) = text;
                    o->append(&v, s);
                }
            } else {
                auto* s = static_cast<string*>(o->stage(size_t(n), owner));
                for (long i = 0; i < n; ++i) {
                    s[i] = text;
                }
                o->take(&v, s, size_t(n));
            }
            sink = int64_t(v.size());
        }) / double(n);
    }

    // A concurrent sorted set under writers on every core, walked held or by
    // calls; ns an element walked
    template<class Set>
    double concurrent_walk(bool held, long count, long n, unsigned w) {
        Set set;   // on this frame, which outlives the writers (joined below)
        for (long i = 0; i < n; ++i) {
            set.insert(int64_t(2 * i));
        }
        std::atomic<bool> stop{false};
        std::vector<std::thread> writers;
        for (unsigned t = 0; t < w; ++t) {
            writers.emplace_back([&set, &stop, t, n] {
                uint64_t x = 0x9e3779b97f4a7c15ull * (t + 1);
                while (!stop.load(std::memory_order_relaxed)) {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    const int64_t k = int64_t(x % uint64_t(2 * n));
                    if (x & 1024) {
                        set.insert(k);
                    } else {
                        set.erase(k);
                    }
                }
            });
        }
        const ValueOps* o = detail::value_ops<Set>();
        double ns = time_ns(count, [&] {
            int64_t sum = 0;
            if (held) {
                Kept k{tracked_ptr<const void>(), &set, o, 0};
                o->for_each_held(&set, &k, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
                    auto& x = *static_cast<Kept*>(ctx);
                    x.word = owner;
                    if (x.ops->held_in(x.container, x.word.get())) {
                        x.sum += *static_cast<const int64_t*>(e) + 1;
                    }
                    return true;
                });
                sum = k.sum;
            } else {
                o->for_each(&set, &sum, [](void* ctx, const void* e) {
                    *static_cast<int64_t*>(ctx) += *static_cast<const int64_t*>(e) + 1;
                    return true;
                });
            }
            sink = sum;
        });
        stop.store(true);
        for (auto& t : writers) {
            t.join();
        }
        return ns / double(n);
    }

    bool known(const char* op) {
        for (const char* k : {"sorted", "sorted_plain", "records", "records_plain", "held_list", "raw_list", "held_map", "raw_map", "append", "append_one", "push", "concurrent_held", "concurrent_calls", "hashed_held", "hashed_calls",
                              "sorted_checked", "records_checked", "own_tmap", "own_hmap", "own_tmap_checked", "own_hmap_checked", "bytes_two", "bytes_checked", "span_two", "span_checked",
                              "list_each", "list_checked", "vector_each", "vector_checked", "take_own", "take_own_checked",
                              "read_vector", "read_own", "read_apart", "read_range"}) {
            if (!std::strcmp(op, k)) {
                return true;
            }
        }
        return false;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "sorted";
    const long n = argc > 3 ? std::atol(argv[3]) : 1000;
    // a walk of an empty map (sorted, sorted_plain, records) is a case of
    // its own: what a walk costs before its first entry
    const bool walk_of_map = !std::strncmp(op, "sorted", 6) || !std::strncmp(op, "records", 7);
    if (std::strcmp(variant, "sgcl") || !known(op) || n < (walk_of_map ? 0 : 1)) {
        std::fprintf(stderr, "usage: value_ops sgcl <sorted|sorted_plain|records|records_plain|held_list|raw_list|held_map|raw_map|append|append_one|push|concurrent_held|concurrent_calls|hashed_held|hashed_calls|sorted_checked|records_checked|own_tmap|own_hmap|own_tmap_checked|own_hmap_checked|bytes_two|bytes_checked|span_two|span_checked|list_each|list_checked|vector_each|vector_checked|take_own|take_own_checked|read_vector|read_own|read_apart|read_range> [n] [count] [writers]\n");
        return 2;
    }
    const long count = argc > 4 ? std::atol(argv[4]) : std::max(1L, 20'000'000L / (std::max(n, 1L) * 20));
    double ns = 0;
    if (!std::strcmp(op, "sorted_checked") || !std::strcmp(op, "records_checked")) {
        if (op[0] == 's') {
            map<string, int64_t> m;
            for (long i = 0; i < n; ++i) {
                m.emplace(string(key_of(i)), int64_t(i));
            }
            ns = checked_walk(m, EntryOrder::sorted, count, 1);
        } else {
            map<string, record> m;
            for (long i = 0; i < n; ++i) {
                m.emplace(string(key_of(i)), record{int64_t(i), string("name"), vector<int64_t>{1, 2, 3}});
            }
            ns = checked_walk(m, EntryOrder::sorted, count, 1);
        }
    } else if (!std::strncmp(op, "own_tmap", 8)) {
        sorted_map<string, int64_t> m;
        for (long i = 0; i < n; ++i) {
            m.emplace(string(key_of(i)), int64_t(i));
        }
        ns = checked_walk(m, EntryOrder::unsorted, count, n, std::strlen(op) > 8);
    } else if (!std::strncmp(op, "own_hmap", 8)) {
        map<string, int64_t> m;
        for (long i = 0; i < n; ++i) {
            m.emplace(string(key_of(i)), int64_t(i));
        }
        ns = checked_walk(m, EntryOrder::unsorted, count, n, std::strlen(op) > 8);
    } else if (!std::strncmp(op, "bytes_", 6)) {
        ns = bytes_read<own_bytes>(!std::strcmp(op, "bytes_checked"), count, n);
    } else if (!std::strncmp(op, "span_", 5)) {
        ns = bytes_read<span_bytes>(!std::strcmp(op, "span_checked"), count, n);
    } else if (!std::strncmp(op, "sorted", 6)) {
        map<string, int64_t> m;
        for (long i = 0; i < n; ++i) {
            m.emplace(string(key_of(i)), int64_t(i));
        }
        if (size_t(m.size()) != size_t(n)) {
            std::fprintf(stderr, "value_ops: the keys are not distinct\n");
            return 1;
        }
        ns = sorted_walk(m, !std::strcmp(op, "sorted") ? EntryOrder::sorted : EntryOrder::sorted_plain, count);
    } else if (!std::strncmp(op, "records", 7)) {
        map<string, record> m;
        for (long i = 0; i < n; ++i) {
            m.emplace(string(key_of(i)), record{int64_t(i), string("name"), vector<int64_t>{1, 2, 3}});
        }
        ns = sorted_walk(m, !std::strcmp(op, "records") ? EntryOrder::sorted : EntryOrder::sorted_plain, count);
    } else if (!std::strcmp(op, "list_each") || !std::strcmp(op, "list_checked")) {
        list<int64_t> l;
        for (long i = 0; i < n; ++i) {
            l.push_back(i);
        }
        ns = each_walk(l, op[5] == 'c', count, n);
    } else if (!std::strcmp(op, "vector_each") || !std::strcmp(op, "vector_checked")) {
        vector<int64_t> v;
        for (long i = 0; i < n; ++i) {
            v.push_back(i);
        }
        ns = each_walk(v, op[7] == 'c', count, n);
    } else if (!std::strncmp(op, "take_own", 8)) {
        ns = take_walk(std::strlen(op) > 8, count, n);
    } else if (!std::strcmp(op, "read_vector")) {
        ns = read_walk<vector<int64_t>>(count, n);
    } else if (!std::strcmp(op, "read_own")) {
        ns = read_walk<own_seq>(count, n);
    } else if (!std::strcmp(op, "read_apart")) {
        ns = read_walk<own_apart>(count, n);
    } else if (!std::strcmp(op, "read_range")) {
        ns = read_walk<own_range>(count, n);
    } else if (!std::strcmp(op, "held_list") || !std::strcmp(op, "raw_list")) {
        list<int64_t> l;
        for (long i = 0; i < n; ++i) {
            l.push_back(i);
        }
        ns = op[0] == 'h' ? held_walk(l, count, n) : raw_list(l, count, n);
    } else if (!std::strcmp(op, "held_map") || !std::strcmp(op, "raw_map")) {
        sorted_map<int64_t, int64_t> m;
        for (long i = 0; i < n; ++i) {
            m.emplace(int64_t(i), int64_t(i));
        }
        ns = op[0] == 'h' ? held_walk(m, count, n) : raw_map(m, count, n);
    } else if (!std::strncmp(op, "concurrent_", 11)) {
        const unsigned writers = argc > 5 ? unsigned(std::atol(argv[5])) : bench::hardware_threads();
        ns = concurrent_walk<concurrent::sorted_set<int64_t>>(!std::strcmp(op, "concurrent_held"), count, n, writers);
    } else if (!std::strncmp(op, "hashed_", 7)) {
        const unsigned writers = argc > 5 ? unsigned(std::atol(argv[5])) : bench::hardware_threads();
        ns = concurrent_walk<concurrent::set<int64_t>>(!std::strcmp(op, "hashed_held"), count, n, writers);
    } else {
        ns = fill(!std::strcmp(op, "append") ? 0 : !std::strcmp(op, "append_one") ? 1 : 2, count, n);
    }
    std::printf("%s op=%s n=%ld ns/op=%.2f\n", variant, op, n, ns);
    return 0;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The checked forms of a sequence's and a set's entries in core's table
// (DESIGN 1563): detail::ValueOps::for_each_checked, every element to fn with
// the caller's test after each fn, and ValueOps::take_checked, take of a
// program's own container with the test after each of the program's calls.
// Each element carries a canary its destructor overwrites, so that a
// destroyed element given to fn is counted, never read as a live one.
//
// The base 17b7a5f28 has neither member: there, each test walks as a caller
// of the base would, for_each with its test after each fn, and take with its
// test after it, and is red where the base has the defect the member mends:
// the library's list, forward_list and hashed set step from the node fn
// erased (a list stops there, a hashed set reads its table after a rehash),
// a vector's walk steps a raw pointer across a growth or a clear its fn made
// (a destroyed element given; std::vector's freed buffer read, in a process
// of its own), and a program's push_back that destroys the holder is followed
// by core's next push_back. On ab71f32d0, which has take_checked, a program's
// container built by push_front or by its constructor is still assigned, and
// every push_front run, after the holder went (TakeBuiltApartStopsWhereTheHolderWent).
// On 31190bd08 a program's default constructor that drops the holder at
// n = 0 is still followed by core's assignment, and the destructor of the
// container core moved into the target runs after the last test, so the take
// answers true with the holder gone. A container built by push_back with no
// clear is red on 17b7a5f28 (every push_back run and the assignment after
// the holder went) and green for its adds on ab71f32d0. The tests of a stop,
// a throw, a lying size and a program's clear guard the members' contract,
// green on the base as well.
// The immutable containers' version form is tests/immutable/value_ops_checked.cpp.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <list>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using sgcl::detail::ElementFn;
using sgcl::detail::ValueOps;

namespace value_ops_checked_ranges_test {
    // the walk's test, as detail::CheckFn spells it (the base has no such name)
    using CheckFn = bool (*)(void* ctx);

    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    // an element whose destructor overwrites its canary
    struct ce {
        int64_t v = 0;
        uint64_t pad[3] = {};
        uint64_t mark = Alive;

        ce() = default;
        ce(int64_t x) : v(x) {}
        ce(const ce& o) : v(o.v) {}
        ce& operator=(const ce& o) {
            v = o.v;
            return *this;
        }
        ~ce() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }
        friend bool operator==(const ce& a, const ce& b) {
            return a.v == b.v;
        }
        friend auto operator<=>(const ce& a, const ce& b) {
            return a.v <=> b.v;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }

        bool alive() const {
            return *static_cast<const volatile uint64_t*>(&mark) == Alive;
        }
    };

    struct ce_hash {
        size_t operator()(const ce& e) const noexcept {
            return size_t(e.v) * 0x9e3779b97f4a7c15ull;
        }
    };

    struct ce_eq {
        bool operator()(const ce& a, const ce& b) const noexcept {
            return a.v == b.v;
        }
    };

    // A test that counts its calls and says no, or throws, at call `at`
    struct Counter {
        int calls = 0;
        int at = 0;   // 0: never
        bool throws = false;

        static bool call(void* c) {
            auto& x = *static_cast<Counter*>(c);
            ++x.calls;
            if (x.calls == x.at) {
                if (x.throws) {
                    throw std::runtime_error("the walk's test");
                }
                return false;
            }
            return true;
        }
    };

    // Whether the table has the two members (the base has neither)
    template<class O>
    constexpr bool HasChecked = requires(const O* p) {
        p->for_each_checked;
        p->take_checked;
    };

    // The checked walk through the table, or on the base, which has no such
    // member, for_each with the test after each fn, as a caller there walks
    template<class O>
    bool each_checked(const O* o, const void* c, void* ctx, ElementFn fn, CheckFn check, void* check_ctx) {
        if constexpr (requires(const O* p) { p->for_each_checked; }) {
            struct One {
                void* ctx;
                ElementFn fn;
            };
            One w{ctx, fn};
            return o->for_each_checked(c, &w, [](void* x, const void* e, const void*) {
                auto& v = *static_cast<One*>(x);
                return v.fn(v.ctx, e);
            }, check, check_ctx);
        } else {
            struct Both {
                void* ctx;
                ElementFn fn;
                CheckFn check;
                void* check_ctx;
            };
            Both b{ctx, fn, check, check_ctx};
            return o->for_each(c, &b, [](void* x, const void* e) {
                auto& w = *static_cast<Both*>(x);
                return w.fn(w.ctx, e) && w.check(w.check_ctx);
            });
        }
    }

    // take of the table with the test, or on the base take, then the test
    template<class O>
    bool take_with_test(const O* o, void* c, void* staged, size_t n, void* ctx, CheckFn check) {
        if constexpr (requires(const O* p) { p->take_checked; }) {
            return o->take_checked(c, staged, n, ctx, check);
        } else {
            o->take(c, staged, n);
            return check(ctx);
        }
    }

    // What fn does at the element at position `at` of the walk's order
    enum class Act { none, erase_self, erase_next, erase_all, grow };

    // An element's value and whether it is alive: a ce's canary; std's
    // containers hold integers (core walks a std container of plain
    // elements only), which have none
    template<class E>
    int64_t val(const E& e) {
        if constexpr (std::is_same_v<E, ce>) {
            return e.v;
        } else {
            return int64_t(e);
        }
    }

    template<class E>
    bool live(const E& e) {
        if constexpr (std::is_same_v<E, ce>) {
            return e.alive();
        } else {
            return true;
        }
    }

    template<class C>
    using Elem = std::ranges::range_value_t<C>;

    template<class C>
    void erase_value(C& c, int64_t v) {
        if constexpr (requires { c.erase_after(c.before_begin()); }) {
            for (auto prev = c.before_begin(); std::next(prev) != c.end(); ++prev) {
                if (val(*std::next(prev)) == v) {
                    c.erase_after(prev);
                    return;
                }
            }
        } else if constexpr (requires { typename C::key_type; }) {
            c.erase(ce(v));
        } else if constexpr (requires { c.erase(c.begin()); }) {
            for (auto it = c.begin(); it != c.end(); ++it) {
                if (val(*it) == v) {
                    c.erase(it);
                    return;
                }
            }
        }
    }

    template<class C>
    void add_value(C& c, int64_t v) {
        using E = Elem<C>;
        if constexpr (requires { c.push_back(E(v)); }) {
            c.push_back(E(v));
        } else if constexpr (requires { c.push_front(E(v)); }) {
            c.push_front(E(v));
        } else {
            c.insert(E(v));
        }
    }

    template<class C>
    C filled(int n) {
        C c;
        for (int64_t k = 0; k < n; ++k) {
            add_value(c, k);
        }
        return c;
    }

    // The order a walk with no change gives
    template<class C>
    std::vector<int64_t> order_of(const C& c) {
        std::vector<int64_t> r;
        for (const auto& e : c) {
            r.push_back(val(e));
        }
        return r;
    }

    template<class C>
    struct WalkState {
        C* c = nullptr;
        Act act = Act::none;
        size_t at = 2;
        std::vector<int64_t> order;
        size_t seen = 0;   // fn's calls
        int dead = 0;
        std::vector<int64_t> given;
    };

    template<class C>
    bool fn(void* x, const void* e) {
        auto& r = *static_cast<WalkState<C>*>(x);
        const auto& el = *static_cast<const Elem<C>*>(e);
        const size_t pos = r.seen++;
        if (!live(el)) {
            ++r.dead;
            return true;
        }
        const int64_t v = val(el);
        r.given.push_back(v);
        if (pos == r.at) {
            switch (r.act) {
                case Act::none:
                    break;
                case Act::erase_self:
                    erase_value(*r.c, v);   // el is destroyed here: nothing of it read after
                    break;
                case Act::erase_next:
                    erase_value(*r.c, r.order[r.at + 1]);
                    break;
                case Act::erase_all:
                    r.c->clear();
                    break;
                case Act::grow:
                    for (int64_t k = 1000; k < 1400; ++k) {
                        add_value(*r.c, k);   // a vector grows, a hashed set rehashes
                    }
                    break;
            }
        }
        return true;
    }

    template<class C>
    WalkState<C> walk(C& c, Act act, Counter& t) {
        WalkState<C> r;
        r.c = &c;
        r.act = act;
        r.order = order_of(c);
        EXPECT_TRUE(each_checked(detail::value_ops<C>(), &c, &r, &fn<C>, &Counter::call, &t));
        return r;
    }

    template<class T>
    std::vector<T> without(std::vector<T> v, size_t i) {
        v.erase(v.begin() + std::ptrdiff_t(i));
        return v;
    }

    template<class T>
    std::vector<T> first(const std::vector<T>& v, size_t n) {
        return std::vector<T>(v.begin(), v.begin() + std::ptrdiff_t(n));
    }

    // A node container of the library, held: the element fn stands on
    // erased by fn, the next one, every one, a growth; no destroyed element
    // given, every element the program left given once in the walk's order,
    // none added given, one test after each fn; 4 elements (the frame of 4),
    // 6 (the frame of 16) and 40 (the big form)
    template<class C>
    void node_container(const char* name) {
        for (int n : {4, 6, 40}) {
            for (Act act : {Act::erase_self, Act::erase_next, Act::erase_all, Act::grow}) {
                C c = filled<C>(n);
                Counter t;
                const WalkState<C> r = walk(c, act, t);
                EXPECT_EQ(r.dead, 0) << name << " n=" << n << " act " << int(act);
                EXPECT_EQ(size_t(t.calls), r.seen) << name;   // one test after each fn
                std::vector<int64_t> expect = r.order;
                if (act == Act::erase_next) {
                    expect = without(r.order, r.at + 1);
                } else if (act == Act::erase_all) {
                    expect = first(r.order, r.at + 1);
                }
                EXPECT_EQ(r.given, expect) << name << " n=" << n << " act " << int(act);
            }
        }
    }

    // A random-access container of the library or of std, by index with its
    // count read again: an appended element given, a growth that moved the
    // buffer read where the elements are, a clear ending the walk, an
    // element erased at the index moving the next under it (that one not
    // given: the index form's stated limit)
    template<class C>
    void indexed_container(const char* name) {
        for (int n : {4, 40}) {
            for (Act act : {Act::erase_self, Act::erase_all, Act::grow}) {
                C c = filled<C>(n);
                Counter t;
                const WalkState<C> r = walk(c, act, t);
                EXPECT_EQ(r.dead, 0) << name << " n=" << n << " act " << int(act);
                EXPECT_EQ(size_t(t.calls), r.seen) << name;
                std::vector<int64_t> expect = r.order;
                if (act == Act::erase_self) {
                    expect = without(r.order, r.at + 1);
                } else if (act == Act::erase_all) {
                    expect = first(r.order, r.at + 1);
                } else {
                    for (int64_t k = 1000; k < 1400; ++k) {
                        expect.push_back(k);
                    }
                }
                EXPECT_EQ(r.given, expect) << name << " n=" << n << " act " << int(act);
            }
        }
    }

    // A walk that may read freed memory on the base runs in a process of its own
    template<class F>
    void apart(F f) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(([&f] {
                        f();
                        std::fflush(stdout);
                        std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                    }()),
                    ::testing::ExitedWithCode(0), "");
    }

    // A program's own sequence: its begin(), size(), clear() and push_back()
    // are the program's code; its size() may lie, and its push_back may
    // clear it, destroy its holder or throw at a given call
    struct own_seq {
        using value_type = ce;

        std::vector<ce> items;
        size_t says = SIZE_MAX;   // SIZE_MAX: the truth
        int pushes = 0;
        int clear_at = 0;         // 0: never
        int destroy_at = 0;
        int throw_at = 0;
        bool* holder_gone = nullptr;
        int pushes_after_gone = 0;

        auto begin() const { return items.begin(); }
        auto end() const { return items.end(); }
        size_t size() const { return says == SIZE_MAX ? items.size() : says; }
        void clear() { items.clear(); }

        void push_back(ce v) {
            ++pushes;
            if (holder_gone && *holder_gone) {
                ++pushes_after_gone;   // core's push_back into a container whose holder is gone
            }
            if (pushes == throw_at) {
                throw std::runtime_error("the program's push_back");
            }
            items.push_back(std::move(v));
            if (pushes == clear_at) {
                items.clear();
            }
            if (pushes == destroy_at && holder_gone) {
                *holder_gone = true;   // what a program's code that drops the container's holder leaves
            }
        }
    };

    // What the program's containers built apart share with the test: the
    // holder gone at the program's add (or constructor) `drop_at`, in the
    // program's default constructor, or in the destructor of the container
    // core moved into the target; the adds and the assignments of the target
    // core made after it went
    struct TakeWatch {
        bool gone = false;
        int drop_at = 0;
        bool drop_in_default = false;
        bool drop_in_donor = false;
        int adds = 0;
        int adds_after_gone = 0;
        int assigned_after_gone = 0;
        const void* target = nullptr;

        void add() {
            if (gone) {
                ++adds_after_gone;   // core's add after the holder went
            }
            if (++adds == drop_at) {
                gone = true;   // what a program's code that drops the container's holder leaves
            }
        }
        void assigned(const void* to) {
            if (gone && to == target) {
                ++assigned_after_gone;   // core's assignment of a container whose holder went
            }
        }
        static bool test(void* c) {
            return !static_cast<TakeWatch*>(c)->gone;
        }
    };

    // set for one take of a test, null again after it
    TakeWatch* watch = nullptr;

    // A program's container core assigns: the assignment counted against
    // the watch; its default constructor, and the destructor of the one
    // moved into the target, may drop the holder
    template<class D>
    struct watched {
        std::vector<ce> items;
        bool donor = false;   // moved into the watch's target

        watched() {
            if (watch && watch->drop_in_default) {
                watch->gone = true;   // the program's default constructor drops the holder
            }
        }
        watched(const watched&) = default;
        watched(watched&&) = default;
        ~watched() {
            if (donor && watch && watch->drop_in_donor) {
                watch->gone = true;   // the destructor of what core moved into the target drops the holder
            }
        }
        watched& operator=(const watched& o) {
            if (watch) {
                watch->assigned(this);
            }
            items = o.items;
            return *this;
        }
        watched& operator=(watched&& o) {
            if (watch) {
                watch->assigned(this);
                if (static_cast<const void*>(this) == watch->target) {
                    o.donor = true;
                }
            }
            items = std::move(o.items);
            return *this;
        }
        auto begin() const { return items.begin(); }
        auto end() const { return items.end(); }
        size_t size() const { return items.size(); }
    };

    // push_back and no clear: core builds it apart, then assigns it
    struct own_noclear : watched<own_noclear> {
        using value_type = ce;
        void push_back(ce v) {
            items.push_back(std::move(v));
            if (watch) {
                watch->add();
            }
        }
    };

    // clear, and a push_back that gives a new container: added in place,
    // core would assign the target right after the program's push_back, so
    // core builds it apart too
    struct own_vpush : watched<own_vpush> {
        using value_type = ce;
        void clear() { items.clear(); }
        own_vpush push_back(ce&& v) const {
            own_vpush r;
            r.items = items;
            r.items.push_back(std::move(v));
            if (watch) {
                watch->add();
            }
            return r;
        }
    };

    // a persistent list: push_front gives a new list
    struct own_plist : watched<own_plist> {
        using value_type = ce;
        own_plist push_front(ce&& v) const {
            own_plist r;
            r.items.reserve(items.size() + 1);
            r.items.push_back(std::move(v));
            r.items.insert(r.items.end(), items.begin(), items.end());
            if (watch) {
                watch->add();
            }
            return r;
        }
    };

    // a range made by its constructor from two iterators
    struct own_built : watched<own_built> {
        using value_type = ce;
        own_built() = default;
        template<class It>
        own_built(It a, It b) {
            for (; a != b; ++a) {
                items.push_back(*a);
            }
            if (watch) {
                watch->add();
            }
        }
    };

    // The test of a caller whose holder may go: no once it went
    struct HolderTest {
        bool gone = false;
        int calls = 0;

        static bool call(void* c) {
            auto& x = *static_cast<HolderTest*>(c);
            ++x.calls;
            return !x.gone;
        }
    };

    // The walk with a null test, or on the base for_each
    template<class O, class C>
    bool each_null_test(const O* o, C& c, WalkState<C>& r) {
        if constexpr (HasChecked<O>) {
            return each_checked(o, &c, &r, &fn<C>, nullptr, nullptr);
        } else {
            return o->for_each(&c, &r, &fn<C>);
        }
    }

    template<class O>
    void table_members() {
        if constexpr (HasChecked<O>) {
            // through pointers of the dependent type: the base compiles the discarded branch's names
            const O* l = detail::value_ops<list<ce>>();
            const O* v = detail::value_ops<vector<ce>>();
            const O* s = detail::value_ops<own_seq>();
            const O* a = detail::value_ops<std::array<int64_t, 3>>();
            const O* sv = detail::value_ops<std::vector<int64_t>>();
            EXPECT_NE(l->for_each_checked, nullptr);
            EXPECT_NE(v->for_each_checked, nullptr);
            EXPECT_NE(s->for_each_checked, nullptr);
            EXPECT_EQ(a->for_each_checked, nullptr);
            EXPECT_NE(s->take_checked, nullptr);
            EXPECT_EQ(l->take_checked, nullptr);
            EXPECT_EQ(sv->take_checked, nullptr);
        } else {
            ADD_FAILURE() << "the table has no checked for_each and take (the base)";
        }
    }

    // n staged elements 0 .. n - 1, the block kept by owner
    ce* staged_of(const ValueOps* o, size_t n, tracked_ptr<const void>& owner) {
        ce* s = static_cast<ce*>(o->stage(n, owner));
        for (size_t i = 0; i < n; ++i) {
            s[i] = ce(int64_t(i));
        }
        return s;
    }
}

using namespace value_ops_checked_ranges_test;

TEST(ValueOpsCheckedRanges, ListHeld) {
    apart([] { node_container<list<ce>>("list"); });
}

TEST(ValueOpsCheckedRanges, ForwardListHeld) {
    apart([] { node_container<forward_list<ce>>("forward_list"); });
}

TEST(ValueOpsCheckedRanges, HashedSetHeld) {
    apart([] { node_container<set<ce, ce_hash, ce_eq>>("set"); });
}

TEST(ValueOpsCheckedRanges, SortedSetHeld) {
    apart([] { node_container<sorted_set<ce>>("sorted_set"); });
}

TEST(ValueOpsCheckedRanges, OrderedSetHeld) {
    apart([] { node_container<ordered_set<ce, ce_hash, ce_eq>>("ordered_set"); });
}

TEST(ValueOpsCheckedRanges, VectorByIndex) {
    apart([] { indexed_container<vector<ce>>("vector"); });
}

TEST(ValueOpsCheckedRanges, DequeByIndex) {
    apart([] { indexed_container<deque<ce>>("deque"); });
}

// std::vector of integers (core walks std's containers of plain elements
// alone): a growth frees the buffer the base's walk still reads, which then
// stops at the count it began with
TEST(ValueOpsCheckedRanges, StdVectorByIndex) {
    apart([] { indexed_container<std::vector<int64_t>>("std::vector"); });
    apart([] { indexed_container<std::deque<int64_t>>("std::deque"); });
}

// The test says no: the walk ends there, false, fn called that many times;
// the test throws: the exception leaves the walk, the container as it was,
// and what the held form kept goes with the frame. A program's own range has
// two tests before its first element, after its begin() and its end()
// (DESIGN 1624)
TEST(ValueOpsCheckedRanges, TestStopsAndThrows) {
    auto each = []<class C>(const char* name, int before = 0) {
        for (int n : {3, 6, 40}) {
            C c = filled<C>(n);
            WalkState<C> r;
            r.c = &c;
            Counter stop{.at = before + 2};
            EXPECT_FALSE(each_checked(detail::value_ops<C>(), &c, &r, &fn<C>, &Counter::call, &stop)) << name;
            EXPECT_EQ(r.seen, 2u) << name;
            WalkState<C> q;
            q.c = &c;
            Counter thrower{.at = before + 3, .throws = true};
            EXPECT_THROW(each_checked(detail::value_ops<C>(), &c, &q, &fn<C>, &Counter::call, &thrower), std::runtime_error) << name;
            EXPECT_EQ(q.seen, 3u) << name;
            EXPECT_EQ(order_of(c).size(), size_t(n)) << name;
        }
    };
    each.template operator()<list<ce>>("list");
    each.template operator()<forward_list<ce>>("forward_list");
    each.template operator()<set<ce, ce_hash, ce_eq>>("set");
    each.template operator()<vector<ce>>("vector");
    each.template operator()<std::list<int64_t>>("std::list");
    each.template operator()<own_seq>("own_seq", 2);
}

// std's node containers and a program's own range go on their own
// iteration, the test after each fn, and of the program's range after its
// begin() and its end() too (DESIGN 1624); a program's size() is never read by
// the walk, so a lying one changes nothing: 1, 20, 2^40, 2^62 said of 5
TEST(ValueOpsCheckedRanges, OwnIterationAndLyingSize) {
    std::list<int64_t> sl = filled<std::list<int64_t>>(5);
    Counter t;
    const WalkState<std::list<int64_t>> r = walk(sl, Act::none, t);
    EXPECT_EQ(r.given, (std::vector<int64_t>{0, 1, 2, 3, 4}));
    EXPECT_EQ(t.calls, 5);
    for (size_t says : {size_t(1), size_t(20), size_t(1) << 40, size_t(1) << 62}) {
        own_seq s = filled<own_seq>(5);
        s.says = says;
        Counter u;
        const WalkState<own_seq> q = walk(s, Act::none, u);
        EXPECT_EQ(q.given, (std::vector<int64_t>{0, 1, 2, 3, 4})) << says;
        EXPECT_EQ(u.calls, 2 + 5) << says;
    }
}

// No test: the walk of for_each, the null test passing every element
TEST(ValueOpsCheckedRanges, NullTestIsForEach) {
    list<ce> c = filled<list<ce>>(6);
    WalkState<list<ce>> r;
    r.c = &c;
    EXPECT_TRUE(each_null_test(detail::value_ops<list<ce>>(), c, r));
    EXPECT_EQ(r.given, order_of(c));
}

// take of a program's own container: the test after its clear and after
// each element added. A push_back that destroys the holder: the test says no
// before core's next push_back, which never comes; the elements not added
// stay staged
TEST(ValueOpsCheckedRanges, TakeStopsWhereTheHolderWent) {
    const ValueOps* o = detail::value_ops<own_seq>();
    for (size_t n : {size_t(1), size_t(3), size_t(40)}) {
        for (int at = 1; at <= int(n); at += (n > 3 ? 13 : 1)) {
            own_seq c;
            HolderTest t;
            c.holder_gone = &t.gone;
            c.destroy_at = at;
            tracked_ptr<const void> owner;
            ce* s = staged_of(o, n, owner);
            EXPECT_FALSE(take_with_test(o, &c, s, n, &t, &HolderTest::call)) << n << " at " << at;
            EXPECT_EQ(c.pushes_after_gone, 0) << n << " at " << at;
            EXPECT_EQ(c.pushes, at);
            EXPECT_EQ(t.calls, at + 1);   // after the clear, after each element added
            EXPECT_EQ(c.items.size(), size_t(at));
            for (size_t i = size_t(at); i < n; ++i) {
                EXPECT_EQ(s[i].v, int64_t(i));   // not taken: still staged
            }
        }
    }
}

namespace value_ops_checked_ranges_test {
    // How a program's container is built apart, which says which staged
    // elements a stop leaves staged
    enum class Built { push_back, push_front, constructor };

    // One take of a container core builds apart, the holder dropped at the
    // program's add `drop_at` (0: never) or as `w` says; the container held
    // 77 before it. After a stop, the elements not added are still staged,
    // alive and as they were
    template<class C>
    TakeWatch take_built_apart(size_t n, int drop_at, C& c, bool& result, Built how, TakeWatch w = {}) {
        const ValueOps* o = detail::value_ops<C>();
        c.items.assign(1, ce(77));
        w.drop_at = drop_at;
        w.target = &c;
        tracked_ptr<const void> owner;
        ce* s = staged_of(o, n, owner);
        watch = &w;
        result = take_with_test(o, &c, s, n, &w, &TakeWatch::test);
        watch = nullptr;
        if (!result && how != Built::constructor) {
            const size_t added = size_t(w.adds);
            const size_t from = how == Built::push_back ? added : 0;
            const size_t to = how == Built::push_back ? n : n - std::min(added, n);
            for (size_t i = from; i < to; ++i) {
                EXPECT_TRUE(s[i].alive() && s[i].v == int64_t(i)) << "staged " << i << " of " << n;
            }
        }
        return w;
    }
}

// take of a program's container core builds apart and then assigns: by its
// push_back where it has no clear, by its push_front giving a new container,
// by its constructor from two iterators. The test after each of the
// program's calls and before the assignment: a holder dropped by the
// program's code is followed by no add and no assignment, the container as
// it was (77), the elements not added still staged; so too a container with
// clear whose push_back gives a new container, which core also builds apart. A default constructor
// that drops the holder (n = 0) is followed by no assignment, and a
// destructor of the container core moved into the target that drops it makes
// the take answer false: the test after the last of the program's code. On
// ab71f32d0 push_back is right for the adds (green there, red on 17b7a5f28),
// push_front runs every add and assigns after the holder went, the
// constructor assigns after it went; on 31190bd08 the default constructor's
// drop is followed by the assignment and the destructor's by true, and the
// container with clear whose push_back gives a new one is assigned right
// after the push_back that dropped the holder
TEST(ValueOpsCheckedRanges, TakeBuiltApartStopsWhereTheHolderWent) {
    auto stops = []<class C>(const char* name, Built how) {
        const bool one_call = how == Built::constructor;
        for (size_t n : {size_t(1), size_t(3), size_t(40)}) {
            const int last = one_call ? 1 : int(n);
            for (int at = 1; at <= last; at += (n > 3 ? 13 : 1)) {
                C c;
                bool r = true;
                const TakeWatch w = take_built_apart(n, at, c, r, how);
                EXPECT_FALSE(r) << name << " " << n << " at " << at;
                EXPECT_EQ(w.adds_after_gone, 0) << name << " " << n << " at " << at;
                EXPECT_EQ(w.assigned_after_gone, 0) << name << " " << n << " at " << at;
                EXPECT_EQ(w.adds, at) << name << " " << n << " at " << at;
                EXPECT_EQ(order_of(c), (std::vector<int64_t>{77})) << name << " " << n << " at " << at;
            }
            // the holder never goes: every element, in the staged order
            C c;
            bool r = false;
            const TakeWatch w = take_built_apart(n, 0, c, r, how);
            EXPECT_TRUE(r) << name << " " << n;
            EXPECT_EQ(w.adds, one_call ? 1 : int(n)) << name << " " << n;
            std::vector<int64_t> all(n);
            for (size_t i = 0; i < n; ++i) {
                all[i] = int64_t(i);
            }
            EXPECT_EQ(order_of(c), all) << name << " " << n;
        }
        // zero elements: the container built empty and assigned
        C c;
        bool r = false;
        take_built_apart(0, 0, c, r, how);
        EXPECT_TRUE(r) << name;
        EXPECT_TRUE(order_of(c).empty()) << name;
        // the program's default constructor drops the holder (n = 0; the
        // constructor arm builds by its two-iterator constructor alone): no
        // assignment after it, the container as it was
        if (how != Built::constructor) {
            C d;
            bool rd = true;
            const TakeWatch wd = take_built_apart(0, 0, d, rd, how, TakeWatch{.drop_in_default = true});
            EXPECT_EQ(rd, !wd.gone) << name << " default constructor";
            EXPECT_EQ(wd.assigned_after_gone, 0) << name << " default constructor";
            if (wd.gone) {
                EXPECT_EQ(order_of(d), (std::vector<int64_t>{77})) << name << " default constructor";
            }
        }
        // the destructor of the container core moved into the target drops
        // the holder: the take answers false, the test standing after it
        for (size_t n : {size_t(0), size_t(3)}) {
            C e;
            bool re = true;
            const TakeWatch we = take_built_apart(n, 0, e, re, how, TakeWatch{.drop_in_donor = true});
            if (n > 0) {
                EXPECT_TRUE(we.gone) << name << " " << n << " destructor";   // core assigned the target from a container of its own
            }
            EXPECT_FALSE(re && we.gone) << name << " " << n << " destructor: true with the holder gone";
        }
    };
    stops.template operator()<own_noclear>("push_back, no clear", Built::push_back);
    stops.template operator()<own_vpush>("clear, push_back giving a new container", Built::push_back);
    stops.template operator()<own_plist>("push_front", Built::push_front);
    stops.template operator()<own_built>("constructor", Built::constructor);
}

// A push_back that clears its container: the take goes on, the test after
// each call; the container is what the program's code left: the elements
// added after its clear
TEST(ValueOpsCheckedRanges, TakeAcrossAProgramsClear) {
    const ValueOps* o = detail::value_ops<own_seq>();
    own_seq c;
    c.items.push_back(ce(77));
    c.clear_at = 3;
    tracked_ptr<const void> owner;
    ce* s = staged_of(o, 6, owner);
    Counter t;
    EXPECT_TRUE(take_with_test(o, &c, s, 6, &t, &Counter::call));
    EXPECT_EQ(order_of(c), (std::vector<int64_t>{3, 4, 5}));
    if (HasChecked<ValueOps>) {
        EXPECT_EQ(t.calls, 7);   // the clear, six elements
    }
}

// A push_back that throws: the exception leaves the take, the elements
// before it in the container, the rest staged; no test after the throw
TEST(ValueOpsCheckedRanges, TakeThrows) {
    const ValueOps* o = detail::value_ops<own_seq>();
    own_seq c;
    c.throw_at = 3;
    tracked_ptr<const void> owner;
    ce* s = staged_of(o, 6, owner);
    Counter t;
    EXPECT_THROW(take_with_test(o, &c, s, 6, &t, &Counter::call), std::runtime_error);
    EXPECT_EQ(order_of(c), (std::vector<int64_t>{0, 1}));
    for (size_t i = 3; i < 6; ++i) {
        EXPECT_EQ(s[i].v, int64_t(i));
    }
    if (HasChecked<ValueOps>) {
        EXPECT_EQ(t.calls, 3);   // the clear, two elements
    }
    // the test says no at once: nothing added
    own_seq d;
    d.items.push_back(ce(9));
    Counter no{.at = 1};
    s = staged_of(o, 4, owner);
    EXPECT_FALSE(take_with_test(o, &d, s, 4, &no, &Counter::call));
    if (HasChecked<ValueOps>) {
        EXPECT_EQ(d.items.size(), 0u);   // cleared, then the test
        EXPECT_EQ(d.pushes, 0);
    }
    // zero elements: cleared, one test
    own_seq e;
    e.items.push_back(ce(9));
    Counter one;
    EXPECT_TRUE(take_with_test(o, &e, nullptr, 0, &one, &Counter::call));
    EXPECT_EQ(e.items.size(), 0u);
    EXPECT_EQ(one.calls, 1);
}

// The checked walk of a node container past the 16 elements of its frame
// (_each_held_big, DESIGN 1563): each node's word in a library vector (8
// bytes an element) and the element's place
// in plain memory of the call (8 bytes an element, freed before it returns;
// metered by tests_encoding's ValueOpsPlainMemory.EachCheckedPerElement).
// Measured 10.7 managed bytes
// an element (Debug, n = 4096 and 16384): the vector's buffer of n words,
// 32 KB and its header at 4096, takes one 64 KB page, three at 16384
// (65 536 and 196 608 bytes in one allocation each); the same list doubled,
// 2n words, takes 131 072 and 327 680 bytes, 16.0 bytes an element (the
// review's probe, request 5845). The bound of 12, peak and allocated, lies
// between the two, so a doubled list fails
TEST(ValueOpsCheckedRanges, EachCheckedMemoryPerElement) {
    auto gen = [](size_t n) {
        list<int64_t> c;
        for (size_t i = 0; i < n; ++i) {
            c.push_back(int64_t(i));
        }
        return c;
    };
    auto f = [](const list<int64_t>& c) {
        size_t count = 0;
        Counter t;
        each_checked(detail::value_ops<list<int64_t>>(), &c, &count, [](void* ctx, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, &Counter::call, &t);
        return count;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4096, .peak_per_unit = 12, .allocated_per_unit = 12,
                                                           .which = memory_linearity::memory::managed});
}

// The table: the two members at its end; a sequence's and a set's checked
// walk set, a fixed array's not; take_checked only for a program's own
// container (the library's and std's add without the program's code)
TEST(ValueOpsCheckedRanges, TableMembers) {
    table_members<ValueOps>();
}

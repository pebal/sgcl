//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Core's change of DESIGN 1566, 1571, 1587 (package 1568): the checked walks
// (detail::ValueOps::for_each_checked, for_each_entry_checked) give each
// element with the node they hold it by, the word for_each_held gives, null
// where the form holds none; the table's marks concurrent and
// read_calls_program; read_elements with the reader's test in its five
// forms (in place, built apart where the add gives a new container, built
// apart with no clear, gathered and built by push_front or by the
// constructor from two iterators), the holder dropped at every call of the
// program's code; and the compile-time refusal of a single-pass sequence,
// set and map, through the concepts it asks, both ways. Each value carries a
// canary its destructor overwrites, so that a destroyed value given back is
// counted, never read as a live one.
#include <tests/types.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/range.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace sgcl;
using sgcl::detail::EntryOrder;
using sgcl::detail::ValueOps;

namespace value_ops_node_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    // a value whose destructor overwrites its canary
    struct cv {
        int64_t v = 0;
        uint64_t mark = Alive;

        cv() = default;
        cv(int64_t x) : v(x) {}
        cv(const cv& o) : v(o.v) {}
        cv& operator=(const cv& o) {
            v = o.v;
            return *this;
        }
        ~cv() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }
        bool operator<(const cv& o) const noexcept {
            return v < o.v;
        }
        bool operator==(const cv& o) const noexcept {
            return v == o.v;
        }
        bool alive() const {
            return *static_cast<const volatile uint64_t*>(&mark) == Alive;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct cv_hash {
        size_t operator()(const cv& c) const noexcept {
            return size_t(c.v) * 0x9E3779B97F4A7C15ull;
        }
    };

    bool pass(void*) {
        return true;
    }

    // the nodes and the values a checked walk gives, in its order
    struct given {
        std::vector<const void*> nodes;
        std::vector<int64_t> values;
    };

    template<class C>
    given checked_elements(const C& c, bool test) {
        given g;
        detail::value_ops<C>()->for_each_checked(&c, &g, [](void* ctx, const void* e, const void* node) {
            auto& out = *static_cast<given*>(ctx);
            out.nodes.push_back(node);
            out.values.push_back(static_cast<const cv*>(e)->v);
            return true;
        }, test ? &pass : nullptr, nullptr);
        return g;
    }

    template<class M>
    given checked_entries(const M& m, EntryOrder order, bool test) {
        given g;
        detail::value_ops<M>()->for_each_entry_checked(&m, &g, [](void* ctx, std::string_view, const void* v, const void* node) {
            auto& out = *static_cast<given*>(ctx);
            out.nodes.push_back(node);
            out.values.push_back(static_cast<const cv*>(v)->v);
            return true;
        }, order, test ? &pass : nullptr, nullptr);
        return g;
    }

    // the node words for_each_held (a map: for_each_held_entry) gives, in the
    // container's own order
    template<class C>
    std::vector<const void*> held_words(const C& c) {
        std::vector<const void*> out;
        const ValueOps* o = detail::value_ops<C>();
        if (o->for_each_held) {
            o->for_each_held(&c, &out, [](void* ctx, const void*, const tracked_ptr<const void>& node) {
                static_cast<std::vector<const void*>*>(ctx)->push_back(node.get());
                return true;
            });
        } else {
            o->for_each_held_entry(&c, &out, [](void* ctx, const void*, const void*, const tracked_ptr<const void>& node) {
                static_cast<std::vector<const void*>*>(ctx)->push_back(node.get());
                return true;
            });
        }
        return out;
    }

    template<class C>
    C made(int n) {
        C c;
        for (int64_t i = 0; i < n; ++i) {
            if constexpr (requires { c.push_back(cv(i)); }) {
                c.push_back(cv(i));
            } else if constexpr (requires { typename C::mapped_type; }) {
                c.insert_or_assign(string(std::to_string(1000 + i)), cv(i));
            } else {
                c.insert(cv(i));
            }
        }
        return c;
    }

    std::vector<const void*> sorted(std::vector<const void*> v) {
        std::sort(v.begin(), v.end());
        return v;
    }
}

using namespace value_ops_node_test;

// The node a checked walk gives with each element is the word for_each_held
// gives for it: in the own order the same sequence, in a map's key order the
// same words; small containers (the frame's form) and past 16 (the big
// form) alike
TEST(ValueOpsNode, NodeIsForEachHeldsWord) {
    auto elements = []<class C>(const char* name) {
        for (int n : {5, 40}) {
            const C c = made<C>(n);
            const given g = checked_elements(c, true);
            EXPECT_EQ(g.nodes, held_words(c)) << name << " " << n;
            EXPECT_EQ(g.nodes.size(), size_t(n)) << name;
            for (const void* p : g.nodes) {
                EXPECT_NE(p, nullptr) << name;
            }
        }
    };
    elements.operator()<list<cv>>("list");
    elements.operator()<sorted_set<cv>>("sorted_set");
    elements.operator()<set<cv, cv_hash>>("set");

    auto entries = []<class M>(const char* name) {
        for (int n : {5, 40}) {
            const M m = made<M>(n);
            const given own = checked_entries(m, EntryOrder::unsorted, true);
            EXPECT_EQ(own.nodes, held_words(m)) << name << " " << n;
            const given keyed = checked_entries(m, EntryOrder::sorted, true);
            EXPECT_EQ(sorted(keyed.nodes), sorted(held_words(m))) << name << " " << n;
            EXPECT_EQ(keyed.nodes.size(), size_t(n)) << name;
        }
    };
    entries.operator()<sorted_map<string, cv>>("sorted_map");
    entries.operator()<map<string, cv>>("map");
}

// Null where the form holds no node: a walk with no test (core's own
// iteration), a vector's elements, a map's key order that finds or copies
// (std's map, found again by its keys)
TEST(ValueOpsNode, NullWhereTheFormHoldsNone) {
    const list<cv> l = made<list<cv>>(6);
    for (const void* p : checked_elements(l, false).nodes) {
        EXPECT_EQ(p, nullptr);
    }
    const vector<cv> v = made<vector<cv>>(6);
    const given gv = checked_elements(v, true);
    EXPECT_EQ(gv.nodes.size(), 6u);
    for (const void* p : gv.nodes) {
        EXPECT_EQ(p, nullptr);
    }
    const sorted_map<string, cv> m = made<sorted_map<string, cv>>(6);
    for (const void* p : checked_entries(m, EntryOrder::unsorted, false).nodes) {
        EXPECT_EQ(p, nullptr);
    }
    // a hashed map's key order, held: the same code with no test, its node
    // given (value_ops.h's comments of OpenEntryFn and for_each_entry_checked)
    const map<string, cv> hm = made<map<string, cv>>(6);
    const given gk = checked_entries(hm, EntryOrder::sorted, false);
    EXPECT_EQ(gk.nodes.size(), 6u);
    for (const void* p : gk.nodes) {
        EXPECT_NE(p, nullptr);
    }
    std::map<std::string, int64_t> sm{{"a", 1}, {"b", 2}};
    int seen = 0;
    using std_map = std::map<std::string, int64_t>;
    const bool all = detail::value_ops<std_map>()->for_each_entry_checked(&sm, &seen, [](void* ctx, std::string_view, const void*, const void* node) {
        EXPECT_EQ(node, nullptr);
        ++*static_cast<int*>(ctx);
        return true;
    }, EntryOrder::sorted, &pass, nullptr);
    EXPECT_TRUE(all);
    EXPECT_EQ(seen, 2);
}

// The node keeps the erased element's memory for the call: held_in of the
// container answers false once the program's code erased the element under
// the walk's callback (true before), the element's canary reads destroyed
// through the place given, and the walk goes on to the others
TEST(ValueOpsNode, HeldInFalseAfterAnErase) {
    struct run {
        void* c = nullptr;
        const ValueOps* o = nullptr;
        void (*erase)(void* c, int64_t v) = nullptr;
        int64_t victim = 3;
        int before = 0;
        int after = 0;
        int destroyed = 0;
        std::vector<int64_t> values;
    };
    auto check = [](run& r, const void* e, const void* node) {
        const cv& x = *static_cast<const cv*>(e);
        r.values.push_back(x.v);
        if (x.v != r.victim) {
            return true;
        }
        r.before += r.o->held_in(r.c, node);
        r.erase(r.c, x.v);
        r.after += r.o->held_in(r.c, node);
        r.destroyed += !x.alive();
        return true;
    };
    auto elements = [&]<class C>(const char* name) {
        C c = made<C>(8);
        run r{&c, detail::value_ops<C>(), [](void* p, int64_t v) {
            C& x = *static_cast<C*>(p);
            if constexpr (requires { x.remove(cv(v)); }) {
                x.remove(cv(v));
            } else {
                x.erase(cv(v));
            }
        }};
        struct ctx {
            run* r;
            decltype(check)* f;
        } k{&r, &check};
        EXPECT_TRUE(r.o->for_each_checked(&c, &k, [](void* p, const void* e, const void* node) {
            auto& x = *static_cast<ctx*>(p);
            return (*x.f)(*x.r, e, node);
        }, &pass, nullptr)) << name;
        EXPECT_EQ(r.before, 1) << name;
        EXPECT_EQ(r.after, 0) << name;
        EXPECT_EQ(r.destroyed, 1) << name;
        EXPECT_EQ(r.values.size(), 8u) << name;
        EXPECT_EQ(c.size(), 7u) << name;
    };
    elements.operator()<list<cv>>("list");
    elements.operator()<sorted_set<cv>>("sorted_set");
    elements.operator()<set<cv, cv_hash>>("set");

    auto entries = [&]<class M>(const char* name) {
        for (EntryOrder order : {EntryOrder::unsorted, EntryOrder::sorted}) {
            M m = made<M>(8);
            run r{&m, detail::value_ops<M>(), [](void* p, int64_t v) {
                static_cast<M*>(p)->erase(string(std::to_string(1000 + v)));
            }};
            struct ctx {
                run* r;
                decltype(check)* f;
            } k{&r, &check};
            EXPECT_TRUE(r.o->for_each_entry_checked(&m, &k, [](void* p, std::string_view, const void* v, const void* node) {
                auto& x = *static_cast<ctx*>(p);
                return (*x.f)(*x.r, v, node);
            }, order, &pass, nullptr)) << name;
            EXPECT_EQ(r.before, 1) << name;
            EXPECT_EQ(r.after, 0) << name;
            EXPECT_EQ(r.destroyed, 1) << name;
            EXPECT_EQ(r.values.size(), 8u) << name;
            EXPECT_EQ(m.size(), 7u) << name;
        }
    };
    entries.operator()<sorted_map<string, cv>>("sorted_map");
    entries.operator()<map<string, cv>>("map");
}

namespace value_ops_node_test {
    struct plain_rec {
        int64_t a = 0;
        bool operator<(const plain_rec& o) const noexcept {
            return a < o.a;
        }
        bool operator==(const plain_rec& o) const noexcept {
            return a == o.a;
        }
        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    struct rec_hash {
        size_t operator()(const plain_rec& r) const noexcept {
            return size_t(r.a);
        }
    };

    struct int_hash {
        size_t operator()(int64_t x) const noexcept {
            return size_t(x) * 31;
        }
    };

    struct int_less {
        bool operator()(int64_t a, int64_t b) const noexcept {
            return a > b;
        }
    };

    // a program's own sequence: its iteration its code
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

    template<class T>
    struct program_alloc : std::allocator<T> {
        using value_type = T;
        program_alloc() = default;
        template<class U>
        program_alloc(const program_alloc<U>&) noexcept {}
        template<class U>
        struct rebind {
            using other = program_alloc<U>;
        };
    };
}

// The marks of the table (DESIGN 1568): read_calls_program leaves out a
// set's and a map's order, hash and equality (no read runs them), which
// calls_program counts; a program's container, a std container under a
// program's allocator and a record with code of its own read the program's
// code; concurrent is the concurrent containers' alone (those are in
// tests/concurrent/value_ops_holds.cpp)
TEST(ValueOpsNode, ConcurrentAndReadCallsProgramMarks) {
    EXPECT_FALSE((detail::value_ops<set<int64_t, int_hash>>()->read_calls_program));
    EXPECT_TRUE((detail::value_ops<set<int64_t, int_hash>>()->calls_program));
    EXPECT_FALSE((detail::value_ops<sorted_set<int64_t, int_less>>()->read_calls_program));
    EXPECT_TRUE((detail::value_ops<sorted_set<int64_t, int_less>>()->calls_program));
    EXPECT_FALSE((detail::value_ops<std::set<int64_t, int_less>>()->read_calls_program));
    EXPECT_TRUE((detail::value_ops<std::set<int64_t, int_less>>()->calls_program));
    EXPECT_FALSE((detail::value_ops<map<string, int64_t>>()->read_calls_program));
    EXPECT_FALSE((detail::value_ops<vector<int64_t>>()->read_calls_program));
    EXPECT_FALSE((detail::value_ops<string>()->read_calls_program));
    EXPECT_TRUE((detail::value_ops<own_seq>()->read_calls_program));
    EXPECT_TRUE((detail::value_ops<std::vector<int64_t, program_alloc<int64_t>>>()->read_calls_program));
    // a record's reading is its own calls_program; a set of it under the
    // program's hash reads what the record reads
    const bool rec = detail::value_ops<plain_rec>()->read_calls_program;
    EXPECT_EQ(rec, detail::value_ops<plain_rec>()->calls_program);
    EXPECT_EQ((detail::value_ops<set<plain_rec, rec_hash>>()->read_calls_program), rec);
    EXPECT_EQ((detail::value_ops<sorted_set<plain_rec>>()->read_calls_program), rec);
    EXPECT_TRUE((detail::value_ops<set<plain_rec, rec_hash>>()->calls_program));
    for (const ValueOps* o : {detail::value_ops<list<int64_t>>(), detail::value_ops<set<int64_t>>(), detail::value_ops<sorted_set<int64_t>>(),
                              detail::value_ops<map<string, int64_t>>(), detail::value_ops<sorted_map<string, int64_t>>(), detail::value_ops<vector<int64_t>>()}) {
        EXPECT_FALSE(o->concurrent);
    }
}

// read_elements in its five forms (DESIGN 1568), each a program's own
// container that marks itself dead in its destructor and counts an operation
// asked of it once dead; the holder (an optional in a managed object, reset)
// dropped at every call of the program's code, the reader's more() and test
// throwing once it is gone, as the readers' tests do
namespace value_ops_node_test {
    struct state {
        int calls = 0;
        int fire_at = 0;
        int throw_at = 0;
        bool armed = false;
        int fired = 0;
        int dead = 0;
        bool gone = false;
        void* holder = nullptr;
        void (*drop)(void*) = nullptr;
    };
    state st;

    struct thrown : std::runtime_error {
        thrown() : std::runtime_error("the program's code threw") {}
    };

    struct gone_error : std::logic_error {
        gone_error() : std::logic_error("the holder is gone") {}
    };

    void program_code() {
        ++st.calls;
        if (st.armed && st.calls == st.throw_at) {
            st.armed = false;
            throw thrown();
        }
        if (st.armed && st.calls == st.fire_at) {
            st.armed = false;
            ++st.fired;
            st.gone = true;
            st.drop(st.holder);
        }
    }

    struct marked {
        uint64_t magic = Alive;
        marked() = default;
        marked(const marked&) = default;
        marked& operator=(const marked&) = default;
        ~marked() {
            *static_cast<volatile uint64_t*>(&magic) = Destroyed;
        }
        bool alive() const noexcept {
            if (*static_cast<const volatile uint64_t*>(&magic) != Alive) {
                ++st.dead;
                return false;
            }
            return true;
        }
    };

    template<class D>
    struct base : marked {
        using value_type = int64_t;
        sgcl::vector<int64_t> items;

        base() {
            program_code();
        }
        base(const base& o) : marked(), items(o.alive() ? o.items : sgcl::vector<int64_t>()) {
            program_code();
        }
        base& operator=(const base& o) {
            if (alive() && o.alive()) {
                items = o.items;
                program_code();
            }
            return *this;
        }
        size_t size() const {
            return alive() ? items.size() : 0;
        }
        const int64_t* begin() const {
            return alive() ? items.data() : nullptr;
        }
        const int64_t* end() const {
            return alive() ? items.data() + items.size() : nullptr;
        }
    };

    // in place: a clear and an add of no result
    struct in_place : base<in_place> {
        void clear() {
            if (alive()) {
                items.clear();
                program_code();
            }
        }
        void push_back(int64_t&& e) {
            if (alive()) {
                items.push_back(e);
                program_code();
            }
        }
    };

    // built apart (a2): a clear and a push_back that gives the new container
    struct apart_push : base<apart_push> {
        void clear() {
            if (alive()) {
                items.clear();
                program_code();
            }
        }
        apart_push push_back(int64_t&& e) const {
            apart_push n;
            if (alive()) {
                n.items = items;
                n.items.push_back(e);
                program_code();
            }
            return n;
        }
    };

    // built apart (a2): a set with a clear and an insert that gives the new
    // set
    struct apart_insert : base<apart_insert> {
        using key_type = int64_t;
        void clear() {
            if (alive()) {
                items.clear();
                program_code();
            }
        }
        apart_insert insert(int64_t&& e) const {
            apart_insert n;
            if (alive()) {
                n.items = items;
                n.items.push_back(e);
                program_code();
            }
            return n;
        }
    };

    // built apart with no clear: an add of no result
    struct no_clear : base<no_clear> {
        void push_back(int64_t&& e) {
            if (alive()) {
                items.push_back(e);
                program_code();
            }
        }
    };

    // gathered, built by push_front, which gives the new container
    struct by_front : base<by_front> {
        by_front push_front(int64_t&& e) const {
            by_front n;
            if (alive()) {
                n.items.push_back(e);
                for (int64_t x : items) {
                    n.items.push_back(x);
                }
                program_code();
            }
            return n;
        }
    };

    // gathered, built by its constructor from two iterators
    struct by_range : base<by_range> {
        by_range() = default;
        template<class It>
        by_range(It first, It last) : base<by_range>() {
            for (; first != last; ++first) {
                items.push_back(*first);
            }
            program_code();
        }
    };

    template<class C>
    struct box {
        std::optional<C> c;
    };

    struct feed {
        int64_t i = 0;
        int64_t n = 0;
        int checks = 0;
        int say_no_at = 0;   // the test's call that answers false (0: none)
        int mores = 0;
    };

    bool more(void* ctx) {
        auto& f = *static_cast<feed*>(ctx);
        ++f.mores;
        if (st.gone) {
            throw gone_error();
        }
        return f.i < f.n;
    }

    bool read(void* ctx, void* value) {
        *static_cast<int64_t*>(value) = static_cast<feed*>(ctx)->i++;
        return true;
    }

    bool test(void* ctx) {
        auto& f = *static_cast<feed*>(ctx);
        ++f.checks;
        if (st.gone) {
            throw gone_error();
        }
        return f.checks != f.say_no_at;
    }

    struct outcome {
        bool ok = false;
        bool gone_thrown = false;
        bool add_thrown = false;
        int fired = 0;
        int dead = 0;
        int calls = 0;
        int checks = 0;
        bool alive = false;
        std::vector<int64_t> items;
    };

    template<class C>
    outcome run(int fire_at, int throw_at, int64_t n, int say_no_at = 0, bool with_test = true) {
        outcome o;
        tracked_ptr<box<C>> b = make_tracked<box<C>>();
        b->c.emplace();
        b->c->items.push_back(70);   // what the target held before
        b->c->items.push_back(80);
        st = state{};
        st.holder = b.get();
        st.drop = [](void* h) {
            static_cast<box<C>*>(h)->c.reset();
        };
        st.fire_at = fire_at;
        st.throw_at = throw_at;
        st.armed = fire_at || throw_at;
        feed f{0, n, 0, say_no_at, 0};
        try {
            o.ok = detail::value_ops<C>()->read_elements(&*b->c, &f, &more, &read, with_test ? &test : nullptr);
        } catch (const gone_error&) {
            o.gone_thrown = true;
        } catch (const thrown&) {
            o.add_thrown = true;
        }
        st.armed = false;
        o.fired = st.fired;
        o.dead = st.dead;
        o.calls = st.calls;
        o.checks = f.checks;
        o.alive = b->c.has_value();
        if (o.alive) {
            o.items.assign(b->c->items.begin(), b->c->items.end());
        }
        return o;
    }

    const std::vector<int64_t> Before = {70, 80};
    const std::vector<int64_t> Read = {0, 1, 2, 3};

    // every moment the holder can be dropped at: none of the program's
    // containers asked an operation once dead, and the reader told (its
    // more() or its test threw, or core answered false); where core touches
    // nothing after the program's last call (the form with no clear, whose
    // assignment ends it), the reader's own test after the call tells it
    template<class C>
    int every_moment(const char* name, bool last_untold = false) {
        const outcome clean = run<C>(0, 0, 4);
        EXPECT_TRUE(clean.ok) << name;
        EXPECT_EQ(clean.items, Read) << name;
        EXPECT_EQ(clean.dead, 0) << name;
        EXPECT_GT(clean.calls, 0) << name;
        for (int k = 1; k <= clean.calls; ++k) {
            const outcome o = run<C>(k, 0, 4);
            EXPECT_EQ(o.fired, 1) << name << " at " << k;
            EXPECT_EQ(o.dead, 0) << name << " at " << k << ": an operation asked of the dropped container";
            EXPECT_TRUE(o.gone_thrown || !o.ok || (last_untold && k == clean.calls)) << name << " at " << k;
            EXPECT_FALSE(o.alive) << name;
        }
        return clean.calls;
    }
}

TEST(ValueOpsNode, ReadElementsHolderDroppedAtEveryCall) {
    int moments = 0;
    moments += every_moment<in_place>("in place");
    moments += every_moment<apart_push>("built apart, push_back");
    moments += every_moment<apart_insert>("built apart, insert");
    moments += every_moment<no_clear>("built apart, no clear", true);
    moments += every_moment<by_front>("gathered, push_front");
    moments += every_moment<by_range>("gathered, two iterators");
    EXPECT_GT(moments, 6 * 4);
}

// The forms that need a test call it (built apart where the add gives a new
// container, gathered); the in-place and the no-clear forms never do, a more()
// following each call of the program's code there
TEST(ValueOpsNode, ReadElementsTestsWhereNoMoreFollows) {
    EXPECT_EQ(run<in_place>(0, 0, 4).checks, 0);
    EXPECT_EQ(run<no_clear>(0, 0, 4).checks, 0);
    EXPECT_GT(run<apart_push>(0, 0, 4).checks, 0);
    EXPECT_GT(run<apart_insert>(0, 0, 4).checks, 0);
    EXPECT_GT(run<by_front>(0, 0, 4).checks, 0);
    EXPECT_GT(run<by_range>(0, 0, 4).checks, 0);
    // with no test given, the same results, nothing asked of a null test
    EXPECT_EQ(run<apart_push>(0, 0, 4, 0, false).items, Read);
    EXPECT_EQ(run<by_front>(0, 0, 4, 0, false).items, Read);
    EXPECT_EQ(run<by_range>(0, 0, 4, 0, false).items, Read);
}

// A test that says no at its first call: core answers false at once, the
// target left as the program's code left it (built apart: never assigned);
// at its last call (after the assignment) false with the elements in
TEST(ValueOpsNode, ReadElementsTestSaysNo) {
    auto form = []<class C>(const char* name) {
        const outcome first = run<C>(0, 0, 4, 1);
        EXPECT_FALSE(first.ok) << name;
        EXPECT_EQ(first.items, Before) << name;
        EXPECT_EQ(first.dead, 0) << name;
        const int last = run<C>(0, 0, 4).checks;
        const outcome at_last = run<C>(0, 0, 4, last);
        EXPECT_FALSE(at_last.ok) << name;
        EXPECT_EQ(at_last.items, Read) << name;
    };
    form.operator()<apart_push>("built apart, push_back");
    form.operator()<apart_insert>("built apart, insert");
    form.operator()<by_front>("gathered, push_front");
    form.operator()<by_range>("gathered, two iterators");
}

// The program's code throws at each of its calls: the exception comes
// through, nothing asked of a dead container; a container built apart or
// gathered leaves the target as it was
TEST(ValueOpsNode, ReadElementsAddThrows) {
    auto form = []<class C>(const char* name, bool apart) {
        const int calls = run<C>(0, 0, 4).calls;
        for (int k = 1; k <= calls; ++k) {
            const outcome o = run<C>(0, k, 4);
            EXPECT_TRUE(o.add_thrown) << name << " at " << k;
            EXPECT_EQ(o.dead, 0) << name << " at " << k;
            EXPECT_TRUE(o.alive) << name;
            if (apart && k < calls) {
                EXPECT_EQ(o.items, Before) << name << " at " << k;   // the last call is the target's own assignment
            }
        }
    };
    form.operator()<in_place>("in place", false);
    form.operator()<apart_push>("built apart, push_back", true);
    form.operator()<apart_insert>("built apart, insert", true);
    form.operator()<no_clear>("built apart, no clear", true);
    form.operator()<by_front>("gathered, push_front", true);
    form.operator()<by_range>("gathered, two iterators", true);
}

// Zero elements: every form leaves the target empty and answers true
TEST(ValueOpsNode, ReadElementsZeroElements) {
    EXPECT_TRUE(run<in_place>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<apart_push>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<apart_insert>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<no_clear>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<by_front>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<by_range>(0, 0, 0).items.empty());
    EXPECT_TRUE(run<by_range>(0, 0, 0).ok);
    EXPECT_TRUE(run<apart_push>(0, 0, 0).ok);
}

// The compile-time refusal of a single-pass sequence, set and map (DESIGN
// 1571, 1587): a container of the program's whose iterator models
// std::input_iterator and not std::forward_iterator fails the concept its
// kind's static_assert asks (which names the type in the compiler's note);
// the same container over a forward iterator passes, and so does a type of
// another kind
namespace value_ops_node_test {
    template<class V>
    struct one_pass {
        using iterator_concept = std::input_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type = V;
        using difference_type = std::ptrdiff_t;
        using pointer = const V*;
        using reference = const V&;

        const V* p = nullptr;
        const V& operator*() const {
            return *p;
        }
        one_pass& operator++() {
            ++p;
            return *this;
        }
        void operator++(int) {
            ++p;
        }
        friend bool operator==(const one_pass& a, const one_pass& b) noexcept {
            return a.p == b.p;
        }
    };

    static_assert(std::input_iterator<one_pass<int64_t>> && !std::forward_iterator<one_pass<int64_t>>);

    template<class It, class V>
    struct seq_of {
        using value_type = V;
        It begin() const {
            return {};
        }
        It end() const {
            return {};
        }
        size_t size() const {
            return 0;
        }
        void push_back(V) {}
        void clear() {}
    };

    template<class It, class V>
    struct set_of {
        using key_type = V;
        using value_type = V;
        It begin() const {
            return {};
        }
        It end() const {
            return {};
        }
        size_t size() const {
            return 0;
        }
        void insert(V) {}
        void clear() {}
    };

    using entry = std::pair<const std::string, int64_t>;

    template<class It>
    struct map_of {
        using key_type = std::string;
        using mapped_type = int64_t;
        using value_type = entry;
        It begin() const {
            return {};
        }
        It end() const {
            return {};
        }
        size_t size() const {
            return 0;
        }
        int64_t& operator[](const std::string&);
    };

    // a container whose begin() const (the walks' iterator) is another than
    // its begin(): the refusal asks the const one (DESIGN 1568)
    template<class ConstIt, class It, class V>
    struct split_seq {
        using value_type = V;
        ConstIt begin() const {
            return {};
        }
        ConstIt end() const {
            return {};
        }
        It begin() {
            return {};
        }
        It end() {
            return {};
        }
        size_t size() const {
            return 0;
        }
        void push_back(V) {}
        void clear() {}
    };

    template<class ConstIt, class It, class V>
    struct split_set {
        using key_type = V;
        using value_type = V;
        ConstIt begin() const {
            return {};
        }
        ConstIt end() const {
            return {};
        }
        It begin() {
            return {};
        }
        It end() {
            return {};
        }
        size_t size() const {
            return 0;
        }
        void insert(V) {}
        void clear() {}
    };

    template<class ConstIt, class It>
    struct split_map {
        using key_type = std::string;
        using mapped_type = int64_t;
        using value_type = entry;
        ConstIt begin() const {
            return {};
        }
        ConstIt end() const {
            return {};
        }
        It begin() {
            return {};
        }
        It end() {
            return {};
        }
        size_t size() const {
            return 0;
        }
        int64_t& operator[](const std::string&);
    };

    using single_seq = seq_of<one_pass<int64_t>, int64_t>;
    using multi_seq = seq_of<const int64_t*, int64_t>;
    using single_set = set_of<one_pass<int64_t>, int64_t>;
    using multi_set = set_of<const int64_t*, int64_t>;
    using single_map = map_of<one_pass<entry>>;
    using multi_map = map_of<const entry*>;

    static_assert(sgcl::detail::IsSequence<single_seq> && sgcl::detail::IsSet<single_set> && sgcl::detail::IsMap<single_map>);
    static_assert(!sgcl::detail::MultiPassSequence<single_seq>);
    static_assert(sgcl::detail::MultiPassSequence<multi_seq>);
    static_assert(!sgcl::detail::MultiPassSequence<sgcl::range<one_pass<int64_t>>>);
    static_assert(!sgcl::detail::MultiPassSet<single_set>);
    static_assert(sgcl::detail::MultiPassSet<multi_set>);
    static_assert(!sgcl::detail::MultiPassMap<single_map>);
    static_assert(sgcl::detail::MultiPassMap<multi_map>);
    // each condition names its kind: a type of another kind passes it
    static_assert(sgcl::detail::MultiPassSequence<single_set> && sgcl::detail::MultiPassSequence<single_map>);
    static_assert(sgcl::detail::MultiPassSet<single_seq> && sgcl::detail::MultiPassSet<single_map>);
    static_assert(sgcl::detail::MultiPassMap<single_seq> && sgcl::detail::MultiPassMap<single_set>);
    static_assert(sgcl::detail::MultiPassSequence<vector<int64_t>> && sgcl::detail::MultiPassSet<set<int64_t>> && sgcl::detail::MultiPassMap<map<string, int64_t>>);
    // the iterator asked is const T's, the one the walks use: single-pass
    // there and multi-pass in begin() is refused, the reverse passes
    using const_single_seq = split_seq<one_pass<int64_t>, int64_t*, int64_t>;
    using const_multi_seq = split_seq<const int64_t*, one_pass<int64_t>, int64_t>;
    using const_single_set = split_set<one_pass<int64_t>, int64_t*, int64_t>;
    using const_multi_set = split_set<const int64_t*, one_pass<int64_t>, int64_t>;
    using const_single_map = split_map<one_pass<entry>, entry*>;
    using const_multi_map = split_map<const entry*, one_pass<entry>>;
    static_assert(std::forward_iterator<std::ranges::iterator_t<const_single_seq>> && !std::forward_iterator<std::ranges::iterator_t<const const_single_seq>>);
    static_assert(!std::forward_iterator<std::ranges::iterator_t<const_multi_seq>> && std::forward_iterator<std::ranges::iterator_t<const const_multi_seq>>);
    static_assert(sgcl::detail::IsSequence<const_single_seq> && sgcl::detail::IsSet<const_single_set> && sgcl::detail::IsMap<const_single_map>);
    static_assert(sgcl::detail::IsSequence<const_multi_seq> && sgcl::detail::IsSet<const_multi_set> && sgcl::detail::IsMap<const_multi_map>);
    static_assert(!sgcl::detail::MultiPassSequence<const_single_seq>);
    static_assert(sgcl::detail::MultiPassSequence<const_multi_seq>);
    static_assert(!sgcl::detail::MultiPassSet<const_single_set>);
    static_assert(sgcl::detail::MultiPassSet<const_multi_set>);
    static_assert(!sgcl::detail::MultiPassMap<const_single_map>);
    static_assert(sgcl::detail::MultiPassMap<const_multi_map>);
}

TEST(ValueOpsNode, SinglePassRefusedAtCompileTime) {
    // the properties are the static_asserts above, checked when this file
    // compiles; the table of a multi-pass container of each kind is made
    EXPECT_NE(detail::value_ops<multi_seq>(), nullptr);
    EXPECT_NE(detail::value_ops<multi_set>(), nullptr);
    EXPECT_NE(detail::value_ops<const_multi_seq>(), nullptr);
    EXPECT_FALSE(sgcl::detail::MultiPassSet<single_set>);
}

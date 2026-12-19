//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bounds of diff_fields where what a value leads to is made anew at each
// call (DESIGN 1657, round 1): by a getter (one that returns a reference to a
// place it fills gives a value as the others do), by a value form, by a range that gives its elements by
// value; standing at every place an object can hold a value, and at the top
// of the values. An object n others are compared with holds it, and the texts,
// the getters' calls and the changes stay within the page's bounds at n and
// 4n. What the bounds cost small values: the getters' calls counted, and a
// class whose members have no offsets by its type, which keeps nothing more
// than another. And maps, lists and sets of the program's own whose iterators
// give what is gone with their step (round 2).
#include <tests/encoding/diff_bound.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/passing_map.h>
#include <tests/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/list.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/variant.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/json.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace {
    using namespace diff_bound;

    size_t calls = 0, most_calls = SIZE_MAX;

    void called() {
        if (++calls > most_calls) {
            throw std::runtime_error("more calls than the bound");
        }
    }

    struct big {
        vector<int32_t> e;

        void describe(field_list& f) {
            f.add("e", e);
        }
    };
    using big_ptr = tracked_ptr<big>;

    big_ptr anew(const big_ptr& of) {
        called();
        big_ptr b = make_tracked<big>();
        if (of) {
            b->e = of->e;
        }
        return b;
    }

    // Read by the views below
    struct wrap {
        big_ptr to;
        mutable big_ptr filled;

        friend bool operator==(const wrap& a, const wrap& b) noexcept {
            return a.to == b.to;
        }
        friend bool operator<(const wrap& a, const wrap& b) noexcept {
            return std::less<const big*>()(a.to.get(), b.to.get());
        }
    };

    // Its one element an object made at each step
    struct fresh {
        using value_type = big_ptr;

        struct iterator {
            using value_type = big_ptr;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const fresh* of = nullptr;
            bool end = true;

            const big_ptr operator*() const {
                return anew(of->to);
            }
            iterator& operator++() {
                end = true;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                end = true;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.end == b.end;
            }
        };

        big_ptr to;

        iterator begin() const {
            return iterator{this, !to};
        }
        iterator end() const {
            return iterator{this, true};
        }
        size_t size() const {
            return to ? 1 : 0;
        }
        void push_back(const big_ptr& p) {
            to = p;
        }
        void clear() {
            to = nullptr;
        }
    };

    // A map of the program's own without find: in the keys' order core gives
    // copies of its entries, destroyed when the walk ends
    struct own_map {
        using key_type = string;
        using mapped_type = wrap;
        using value_type = pair<string, wrap>;
        using const_iterator = const value_type*;

        vector<value_type> v;

        const_iterator begin() const {
            return v.data();
        }
        const_iterator end() const {
            return v.data() + v.size();
        }
        size_t size() const {
            return v.size();
        }
        wrap& operator[](const string& k) {
            for (value_type& e : v) {
                if (e.first == k) {
                    return e.second;
                }
            }
            v.push_back(value_type{k, wrap{}});
            return v.back().second;
        }
        void clear() {
            v.clear();
        }
    };

    // A value held at each kind of place
    struct holder {
        tracked_ptr<holder> ahead;
        wrap rec;
        pair<wrap, int32_t> two;
        tuple<int32_t, wrap, int32_t> three;
        variant<int32_t, wrap> one_of;
        optional<wrap> maybe;
        vector<wrap> some;
        std::array<wrap, 1> fixed;
        list<wrap> nodes;
        map<string, wrap> keyed;
        sorted_map<string, wrap> sorted;
        sorted_set<wrap> held;
        own_map own;
        vector<vector<wrap>> nested;
        fresh range;
        tracked_ptr<wrap> object;

        void describe(field_list& f) {
            f.add("ahead", ahead);
            f.add("rec", rec);
            f.add("two", two);
            f.add("three", three);
            f.add("one_of", one_of);
            f.add("maybe", maybe);
            f.add("some", some);
            f.add("fixed", fixed);
            f.add("nodes", nodes);
            f.add("keyed", keyed);
            f.add("sorted", sorted);
            f.add("held", held);
            f.add("own", own);
            f.add("nested", nested);
            f.add("range", range);
            f.add("object", object);
        }
    };
    using holder_ptr = tracked_ptr<holder>;

    struct place {
        const char* name;
        void (*put)(holder& h, const wrap& w);
    };

    const place places[] = {
        {"a field", [](holder& h, const wrap& w) { h.rec = w; }},
        {"a pair", [](holder& h, const wrap& w) { h.two = {w, 1}; }},
        {"a tuple", [](holder& h, const wrap& w) { h.three = {1, w, 2}; }},
        {"a variant", [](holder& h, const wrap& w) { h.one_of = w; }},
        {"an optional", [](holder& h, const wrap& w) { h.maybe = w; }},
        {"a vector", [](holder& h, const wrap& w) { h.some.push_back(w); }},
        {"a fixed array", [](holder& h, const wrap& w) { h.fixed[0] = w; }},
        {"a list", [](holder& h, const wrap& w) { h.nodes.push_back(w); }},
        {"a map", [](holder& h, const wrap& w) { h.keyed.insert_or_assign(string("k"), w); }},
        {"a sorted map", [](holder& h, const wrap& w) { h.sorted.insert_or_assign(string("k"), w); }},
        {"a set", [](holder& h, const wrap& w) { h.held.insert(w); }},
        {"a map of the program's", [](holder& h, const wrap& w) { h.own[string("k")] = w; }},
        {"a vector in a vector", [](holder& h, const wrap& w) { h.nested.push_back(vector<wrap>{w}); }},
        {"an object", [](holder& h, const wrap& w) {
             h.object = make_tracked<wrap>();
             *h.object = w;
         }},
    };

    struct way {
        const char* name;
        mapper_view<wrap> view;
    };

    vector<way> ways() {
        vector<way> w;
        w.push_back({"a getter", mapper_view<wrap>({{"big", [](const wrap& x) { return anew(x.to); }}})});
        w.push_back({"a getter by reference", mapper_view<wrap>({{"big", [](const wrap& x) -> const big_ptr& {
                                                                      x.filled = anew(x.to);
                                                                      return x.filled;
                                                                  }}})});
        w.push_back({"a getter of a record", mapper_view<wrap>({{"big", [](const wrap& x) {
                                                                     vector<big_ptr> v;
                                                                     v.push_back(anew(x.to));
                                                                     return v;
                                                                 }}})});
        w.push_back({"a value form", mapper_view<wrap>([](const wrap& x) { return anew(x.to); })});
        return w;
    }

    big_ptr large(size_t m) {
        big_ptr b = make_tracked<big>();
        for (size_t i = 0; i < m; ++i) {
            b->e.push_back(int32_t(1000 + i));
        }
        return b;
    }

    struct result {
        size_t changes = 0;
        size_t texts = 0;
        size_t longest = 0;
        size_t calls = 0;
    };

    template<class T>
    result result_of(const T& a, const T& b, const mapper_view<wrap>& view, size_t most) {
        calls = 0;
        most_calls = most;
        result r;
        for (const field_change& c : diff_fields(a, b, view)) {
            ++r.changes;
            r.texts += c.before.size() + c.after.size();
            r.longest = std::max({r.longest, size_t(c.before.size()), size_t(c.after.size())});
        }
        r.calls = calls;
        most_calls = SIZE_MAX;
        return r;
    }

    // The texts' bound (the page's): what a side's objects are written in
    // once, and what the first text that asks a getter wrote; as much again
    // and 65536, and a text; a line for each of the n; and the numbers of
    // those changes that are of one number each
    constexpr size_t M = 1000, Text = 6 * M + 60;
    size_t most_texts(size_t n, size_t changes = 0) {
        return 2 * (Text + Text) + 65536 + Text + 200 * n + 12 * (changes > n ? changes : 0);
    }
    // The objects' fields (an object of these has 16, some with fields of
    // their own) and numbers, twice and 65536
    size_t most_changes(size_t n) {
        return 2 * (2 * M + 50 * n) + 65536;
    }
}

// One object of before, with a value at one of its places, against n of after
// without it, and turned
TEST(DiffBoundGiven, AtEveryPlaceAnObjectHolds) {
    const big_ptr b = large(M);
    size_t forms = 0;
    for (const way& w : ways()) {
        for (const place& p : places) {
            for (const size_t n : {size_t(100), size_t(400)}) {
                const holder_ptr x = make_tracked<holder>();
                p.put(*x, wrap{b, nullptr});
                vector<holder_ptr> one, many;
                for (size_t i = 0; i < n; ++i) {
                    one.push_back(x);
                    many.push_back(make_tracked<holder>());
                }
                for (const bool turned : {false, true}) {
                    result r;
                    ASSERT_NO_THROW(r = result_of(turned ? many : one, turned ? one : many, w.view, 40 * n + 400)) << w.name << " at " << p.name << ", n " << n;
                    EXPECT_GE(r.changes, n) << w.name << " at " << p.name;
                    EXPECT_GE(r.texts, 4 * M) << w.name << " at " << p.name;   // (it is written once, or each of its numbers)
                    EXPECT_LE(r.changes, most_changes(n)) << w.name << " at " << p.name << ", n " << n << ", turned " << turned;
                    EXPECT_LE(r.texts, most_texts(n, r.changes)) << w.name << " at " << p.name << ", n " << n << ", turned " << turned << ", the longest " << r.longest;
                }
            }
            ++forms;
        }
    }
    EXPECT_EQ(forms, 4 * std::size(places));
}

// A range whose iterator makes the object of each step
TEST(DiffBoundGiven, ElementsARangeMakes) {
    const mapper_view<wrap> none({{"to", &wrap::to}});
    const big_ptr b = large(M);
    for (const size_t n : {size_t(100), size_t(400)}) {
        const holder_ptr x = make_tracked<holder>();
        x->range.to = b;
        vector<holder_ptr> one, many;
        for (size_t i = 0; i < n; ++i) {
            one.push_back(x);
            many.push_back(make_tracked<holder>());
        }
        for (const bool turned : {false, true}) {
            result r;
            ASSERT_NO_THROW(r = result_of(turned ? many : one, turned ? one : many, none, 40 * n + 400)) << n;
            EXPECT_GE(r.changes, n);
            EXPECT_LE(r.texts, most_texts(n)) << n << ", turned " << turned;
        }
    }
}

namespace {
    // Containers of texts a value form of the call reads, each in an
    // optional: the walks keep copies of their elements, a map's in the order
    // of its keys' texts ("10" before "2"), not its own
    struct texts {
        optional<vector<std::string>> vec;
        optional<list<std::string>> nodes;
        optional<map<int32_t, std::string>> keyed;
        optional<sorted_map<int32_t, std::string>> sorted;
        optional<std::list<std::string>> std_nodes;
        optional<std::set<std::string>> std_held;
        optional<std::map<int32_t, std::string>> std_sorted;
        optional<std::unordered_map<int32_t, std::string>> std_keyed;
        optional<list<std::pair<int32_t, std::string>>> pairs;

        void describe(field_list& f) {
            f.add("vec", vec);
            f.add("nodes", nodes);
            f.add("keyed", keyed);
            f.add("sorted", sorted);
            f.add("std_nodes", std_nodes);
            f.add("std_held", std_held);
            f.add("std_sorted", std_sorted);
            f.add("std_keyed", std_keyed);
            f.add("pairs", pairs);
        }
    };

    template<class C>
    C texts_of(size_t n) {
        C c;
        for (int32_t i = 0; i < int32_t(n); ++i) {
            if constexpr (requires { typename C::mapped_type; }) {
                c.insert_or_assign(i, std::to_string(i));
            } else if constexpr (std::is_same_v<C, std::set<std::string>>) {
                c.insert(std::to_string(i));
            } else if constexpr (std::is_same_v<typename C::value_type, std::pair<int32_t, std::string>>) {
                c.push_back({i, std::to_string(i)});
            } else {
                c.push_back(std::to_string(i));
            }
        }
        return c;
    }

    template<class C>
    void texts_under_a_form(const char* name, optional<C> texts::*at) {
        // an object of 1 000 numbers for each of 12 elements; their first one
        // tells the element
        const mapper_view<std::string> form([](const std::string& i) {
            called();
            big_ptr b = make_tracked<big>();
            b->e.resize(M, 1000);
            b->e[0] = 5000 + std::stoi(i);
            return b;
        });
        for (const size_t n : {size_t(20), size_t(80)}) {
            const tracked_ptr<texts> x = make_tracked<texts>();
            ((*x).*at).emplace(texts_of<C>(12));
            vector<tracked_ptr<texts>> one, many;
            for (size_t i = 0; i < n; ++i) {
                one.push_back(x);
                many.push_back(make_tracked<texts>());
            }
            const std::string whole = text(debug_string((*x).*at, form));
            calls = 0;
            size_t sum = 0;
            const auto d = diff_fields(one, many, form);
            ASSERT_EQ(d.size(), n) << name;
            // whole while it may be, the elements under their own keys; then
            // an object of it at a time by the change that wrote it
            EXPECT_EQ(text(d[0].before), whole) << name;
            EXPECT_EQ(text(d[1].before), whole) << name;
            EXPECT_NE(text(d[n - 1].before).find("#(/"), std::string::npos) << name;
            for (const field_change& c : d) {
                sum += c.before.size();
            }
            EXPECT_LE(sum, 2 * (2 * 12 * Text) + 65536 + 12 * Text + 400 * n) << name << ", n " << n;
            EXPECT_LE(calls, 4u * 12) << name << ", n " << n;
        }
    }
}

// Elements a value form reads, kept as copies
TEST(DiffBoundGiven, TextsAValueFormMakesObjectsOf) {
    texts_under_a_form("a vector", &texts::vec);
    texts_under_a_form("a list", &texts::nodes);
    texts_under_a_form("a map", &texts::keyed);
    texts_under_a_form("a sorted map", &texts::sorted);
    texts_under_a_form("a std::list", &texts::std_nodes);
    texts_under_a_form("a std::set", &texts::std_held);
    texts_under_a_form("a std::map", &texts::std_sorted);
    texts_under_a_form("a std::unordered_map", &texts::std_keyed);
    texts_under_a_form("a list of pairs", &texts::pairs);
}

// The object lies on a cycle of its own, the pointer that closes it before
// the place: it is met again many times before anything is given
TEST(DiffBoundGiven, MetAgainBeforeAnythingIsGiven) {
    const big_ptr b = large(M);
    for (const way& w : ways()) {
        for (const size_t n : {size_t(100), size_t(400)}) {
            const holder_ptr x = make_tracked<holder>();
            x->ahead = x;
            x->two = {wrap{b, nullptr}, 1};
            holder_ptr y = make_tracked<holder>();
            const holder_ptr chain = y;
            for (size_t i = 1; i < n; ++i) {
                y->ahead = make_tracked<holder>();
                y = y->ahead;
            }
            for (const bool turned : {false, true}) {
                result r;
                ASSERT_NO_THROW(r = result_of(turned ? chain : x, turned ? x : chain, w.view, 40 * n + 400)) << w.name << ", n " << n;
                // (paths of n steps are no text)
                EXPECT_LE(r.texts, most_texts(n)) << w.name << ", n " << n << ", turned " << turned;
            }
        }
    }
}

// The values themselves hold it, once each: n texts of objects nobody else
// writes, n times what one is. And one value that is the whole of one side
TEST(DiffBoundGiven, AtTheTopOfTheValues) {
    for (const way& w : ways()) {
        for (const size_t n : {size_t(20), size_t(80)}) {
            vector<wrap> a, none;
            for (size_t i = 0; i < n; ++i) {
                a.push_back(wrap{large(M), nullptr});
            }
            const result r = result_of(a, none, w.view, 4 * n + 4);
            EXPECT_EQ(r.changes, n);
            EXPECT_GE(r.texts, n * 4 * M);
            EXPECT_LE(r.texts, n * (Text + 20)) << w.name;
        }
        const tracked_ptr<wrap> one = make_tracked<wrap>(), null;
        one->to = large(M);
        const result r = result_of(one, null, w.view, 4);
        EXPECT_EQ(r.changes, 1u);
        EXPECT_LE(r.texts, Text + 20) << w.name;
    }
}

// One object in n pairs of before, each with a text of its own: the pairs are
// met once each, the object is not gone through at all, and every change
// writes a pair whole
TEST(DiffBoundGiven, InTheChangesOfManyPairs) {
    for (const way& w : ways()) {
        for (const size_t n : {size_t(100), size_t(400)}) {
            const holder_ptr x = make_tracked<holder>(), y = make_tracked<holder>();
            x->rec = wrap{large(M), nullptr};
            vector<pair<holder_ptr, string>> one, many;
            size_t own = 0;
            for (size_t i = 0; i < n; ++i) {
                one.push_back({x, string(std::string(400, 'a') + std::to_string(i))});
                many.push_back({y, string("b")});
                own += one[i].second.size();
            }
            for (const bool turned : {false, true}) {
                const result r = result_of(turned ? many : one, turned ? one : many, w.view, 40 * n + 400);
                EXPECT_EQ(r.changes, n);
                // the texts of the pairs' own are written a first time each,
                // and let as many characters more be written again
                EXPECT_LE(r.texts, most_texts(n) + 2 * own) << w.name << ", n " << n << ", turned " << turned;
            }
        }
    }
}

namespace {
    // An object whose getter makes the next one, left of them, where it has
    // none of its own
    struct deep {
        int32_t left = 0;
        int32_t last = 0;
        tracked_ptr<deep> next;

        void describe(field_list& f) {
            f.add("left", left);
            f.add("last", last);
            f.add("next", next);
        }
    };
    using deep_ptr = tracked_ptr<deep>;

    deep_ptr deep_of(int32_t left, int32_t last = 0) {
        deep_ptr d = make_tracked<deep>();
        d->left = left;
        d->last = left ? 0 : last;
        return d;
    }
}

// Objects made anew by objects made anew, n of them below an object that n
// are compared with, each of which leads to one chain of n: the first pair
// goes through one generation of them, the others through one more that is
// kept, not through one each for every level of it
TEST(DiffBoundGiven, MadeAnewBelowOneMadeAnew) {
    const mapper_view<deep> view({{"left", &deep::left}, {"last", &deep::last}, {"next", [](const deep& d) {
                                                                                     called();
                                                                                     return d.next || !d.left ? d.next : deep_of(d.left - 1);
                                                                                 }}});
    for (const int32_t last : {0, 1}) {
        for (const size_t n : {size_t(500), size_t(2000)}) {
            vector<deep_ptr> one, many;
            const deep_ptr x = deep_of(int32_t(n));
            const deep_ptr chain = deep_of(int32_t(n) - 1);
            deep_ptr at = chain;
            for (int32_t i = int32_t(n) - 2; i >= 0; --i) {
                at->next = deep_of(i, last);
                at = at->next;
            }
            for (size_t i = 0; i < n; ++i) {
                one.push_back(x);
                many.push_back(deep_of(int32_t(n)));
                many[i]->next = chain;
            }
            for (const bool turned : {false, true}) {
                calls = 0;
                most_calls = 20 * n;
                size_t changes = 0;
                ASSERT_NO_THROW(changes = diff_fields(turned ? many : one, turned ? one : many, view).size()) << n << ", turned " << turned;
                std::printf("made anew below one made anew, n %zu: %zu calls, %zu changes\n", n, calls, changes);
                EXPECT_EQ(changes == 0, last == 0);
                most_calls = SIZE_MAX;
            }
        }
    }
}

namespace {
    struct member {
        string name;
        tracked_ptr<member> boss;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("boss", boss);
        }
    };
    using member_ptr = tracked_ptr<member>;

    struct pass {
        tracked_ptr<member> of;

        void describe(field_list& f) {
            f.add("of", of);
        }
    };

    struct grade {
        int32_t step = 0;

        void describe(field_list& f) {
            f.add("step", step);
        }
    };

    member_ptr member_of(const std::string& name, const member_ptr& boss) {
        member_ptr m = make_tracked<member>();
        m->name = string(name);
        m->boss = boss;
        return m;
    }
}

// Twenty members, each his own boss but the last two, who share one in
// before; and one boss for all against ten: a getter runs twice a pair gone
// through, once for each object of it, and never again for what was read
// before an object was met again
TEST(DiffBoundGiven, GettersCallsOfASmallValue) {
    const mapper_view<member> objects({{"name", &member::name}, {"pass", [](const member& m) {
                                                                     called();
                                                                     const tracked_ptr<pass> p = make_tracked<pass>();
                                                                     p->of = m.boss;
                                                                     return p;
                                                                 }}});
    const mapper_view<member> numbers({{"name", &member::name}, {"boss", &member::boss}, {"grade", [](const member&) {
                                                                                              called();
                                                                                              return grade{1};
                                                                                          }}});
    constexpr int N = 20;
    const auto team = [](bool ten, bool other) {
        vector<member_ptr> bosses, who;
        for (int i = 0; i < (ten ? 10 : N); ++i) {
            bosses.push_back(member_of("boss" + std::to_string(ten ? 0 : std::min(i, N - 2)), nullptr));
        }
        for (int i = 0; i < N; ++i) {
            who.push_back(member_of("member" + std::to_string(i), bosses[ten ? (other ? i % 10 : 0) : other ? i : std::min(i, N - 2)]));
        }
        return who;
    };
    for (const bool ten : {false, true}) {
        const vector<member_ptr> a = team(ten, false), b = team(ten, true);
        const size_t pairs = size_t(N + (ten ? 10 : N));
        for (const bool numbers_alone : {false, true}) {
            calls = 0;
            EXPECT_TRUE(diff_fields(a, b, numbers_alone ? numbers : objects).empty());
            std::printf("%s, a getter of %s: %zu calls for %zu pairs of objects\n", ten ? "one boss against ten" : "the last two of one boss", numbers_alone ? "a record of numbers" : "an object",
                        calls, pairs);
            // the sizes ask a getter of a record once more for an object met
            // again, the pair's, but a pointer's never
            EXPECT_LE(calls, 2 * pairs + (numbers_alone ? pairs - N : 0));
        }
    }
}

namespace {
    struct flat_base {};

    struct virtual_base {
        virtual ~virtual_base() = default;
    };

    template<class Base>
    struct linked : Base {
        int32_t v = 0;
        tracked_ptr<linked> next, side;
    };

    // The plain memory one diff_fields takes over lists of such a class, its
    // members named by pointers: one list against n equal ones, or n against
    // none
    template<class Base>
    size_t memory_of_links(bool texts, size_t n, size_t length) {
        using T = linked<Base>;
        const mapper_view<T> view{{"v", &T::v}, {"next", &T::next}, {"side", &T::side}};
        const auto list = [&](int32_t from) {
            tracked_ptr<T> at;
            for (size_t i = 0; i < length; ++i) {
                const tracked_ptr<T> x = make_tracked<T>();
                x->v = from + int32_t(i);
                x->next = at;
                at = x;
            }
            return at;
        };
        vector<tracked_ptr<T>> a, b;
        const tracked_ptr<T> one = list(0);
        for (size_t i = 0; i < n; ++i) {
            a.push_back(texts ? list(int32_t(i)) : one);
            if (!texts) {
                b.push_back(list(0));
            }
        }
        EXPECT_EQ(diff_fields(a, b, view).size(), texts ? n : 0);   // (what the process makes once)
        memory_meter m;
        const size_t changes = diff_fields(a, b, view).size();
        m.stop();
        EXPECT_EQ(changes, texts ? n : 0);
        return m.unmanaged().allocated_bytes;
    }
}

// A member a pointer names, of a class with virtual functions, has no offset
// fixed by its type and is asked for by a call; it is the object's own all the
// same, so nothing is kept of it: the memory is that of the class without one.
// Round 1 kept the place of each: 2.15 and 1.27 times as much
TEST(DiffBoundGiven, MembersOfAClassWithVirtualFunctions) {
    if (!memory_meter::unmanaged_counted() || !memory_meter::bounds_checked) {
        GTEST_SKIP() << "plain memory is not counted in this build";
    }
    for (const bool texts : {false, true}) {
        const size_t n = texts ? 2000 : 50, length = texts ? 10 : 200;
        const size_t plain = memory_of_links<flat_base>(texts, n, length), other = memory_of_links<virtual_base>(texts, n, length);
        std::printf("%s: %zu bytes, %zu of the class with a virtual destructor\n", texts ? "lists against none" : "one list against equal ones", plain, other);
        EXPECT_GT(plain, 100'000u);
        EXPECT_LE(other, plain + plain / 20);
    }
}

namespace {
    using passing::entries;
    using passing::program_map;

    struct peg {
        int32_t v = 0;
        tracked_ptr<peg> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };
    using peg_ptr = tracked_ptr<peg>;

    // A record of pointers, and what no description tells of it
    struct pegs {
        peg_ptr l, r;
        int32_t own = 0;

        void describe(field_list& f) {
            f.add("l", l);
            f.add("r", r);
        }
        bool operator==(const pegs&) const = default;
    };

    template<class M>
    struct keeper {
        int32_t id = 0;
        M m;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    peg_ptr peg_of(int32_t v, const peg_ptr& next = nullptr) {
        peg_ptr p = make_tracked<peg>();
        p->v = v;
        p->next = next;
        return p;
    }

    template<class V>
    V entry_of(int32_t i) {
        if constexpr (std::is_same_v<V, int32_t>) {
            return i;
        } else if constexpr (std::is_same_v<V, string>) {
            return string("a text longer than a string keeps in itself, " + std::to_string(i));
        } else if constexpr (std::is_same_v<V, peg_ptr>) {
            return i == 1 ? nullptr : peg_of(i, peg_of(i + 10));
        } else if constexpr (std::is_same_v<V, pegs>) {
            return pegs{peg_of(i), i == 1 ? nullptr : peg_of(i + 10), i + 20};
        } else if constexpr (std::is_same_v<V, vector<peg_ptr>>) {
            return vector<peg_ptr>{peg_of(i), peg_of(i + 10)};
        } else if constexpr (requires { typename V::mapped_type; }) {
            V m;   // each other one empty
            for (int32_t k = 0; k < i % 2 * 3; ++k) {
                m[string("in" + std::to_string(5 - k))] = entry_of<typename V::mapped_type>(i + k);
            }
            return m;
        } else {
            return V{entry_of<typename V::value_type>(i)};
        }
    }

    // How many neighbours of keeper_of's are one value
    int32_t equal_neighbours = 1;

    template<class M>
    struct values_of {
        using type = typename M::value_type;
    };

    template<class M>
    requires requires { typename M::mapped_type; }
    struct values_of<M> {
        using type = typename M::mapped_type;
    };

    // Its keys in no order of theirs; other: one value another
    template<class M>
    tracked_ptr<keeper<M>> keeper_of(int32_t entries, int32_t other = -1) {
        using V = typename values_of<M>::type;
        const tracked_ptr<keeper<M>> k = make_tracked<keeper<M>>();
        V value{};
        int32_t last = -1;
        for (int32_t i = entries; i-- > 0;) {
            const int32_t now = i == other ? i + 100 : i / equal_neighbours;
            if (now != last) {
                value = entry_of<V>(now);
                last = now;
            }
            if constexpr (requires { typename M::mapped_type; }) {
                const string key("k" + std::to_string(i));
                if constexpr (requires { k->m.insert_or_assign(key, value); }) {
                    k->m.insert_or_assign(key, value);
                } else {
                    k->m[key] = value;
                }
            } else if constexpr (requires { typename M::key_type; }) {
                k->m.insert(value);
            } else {
                k->m.push_back(value);
            }
        }
        return k;
    }

    // What a call gave, or that it threw
    template<class F>
    std::string told(F&& f) {
        try {
            return f();
        } catch (const std::logic_error& e) {
            return "threw: " + std::string(e.what()).substr(0, 12);
        }
    }

    std::string changes_of(const vector<field_change>& changes) {
        std::string s;
        for (const field_change& c : changes) {
            s += text(c.path) + ": " + text(c.before) + " -> " + text(c.after) + "\n";
        }
        return s;
    }

    // Everything the tools say of two of such maps, and of many holding one
    template<class M, class... View>
    std::vector<std::pair<std::string, std::string>> all_of(const View&... view) {
        using keeper_ptr = tracked_ptr<keeper<M>>;
        std::vector<std::pair<std::string, std::string>> all;
        const auto add = [&all](std::string what, auto&& f) {
            all.emplace_back(std::move(what), told(f));
        };
        for (const int32_t n : {0, 1, 2, 3, 20}) {
            const std::string of = std::to_string(n) + " entries: ";
            const keeper_ptr one = keeper_of<M>(n), same = keeper_of<M>(n), other = keeper_of<M>(n, n / 2), more = keeper_of<M>(n + 1);
            const vector<keeper_ptr> ones{one, same, one, same}, none, others{same, other, same, more};
            add(of + "the text", [&] { return text(debug_string(one, view...)); });
            add(of + "the hash", [&] { return std::to_string(deep_hash(one, view...) == deep_hash(same, view...)); });
            if constexpr (sizeof...(View) == 0) {
                add(of + "the copy", [&] { return text(debug_string(clone(one))); });
                add(of + "as JSON", [&] { return text(json::stringify(one).value()); });
                add(of + "as CBOR", [&] {
                    const auto bytes = cbor::encode(one);
                    return std::string(reinterpret_cast<const char*>(bytes.value().data()), bytes.value().size());
                });
                add(of + "the constraints", [&] { return std::to_string(validate(ones).size()); });
            }
            add(of + "equal", [&] { return std::to_string(deep_equal(one, same, view...)) + changes_of(diff_fields(one, same, view...)); });
            add(of + "one value another", [&] { return std::to_string(deep_equal(one, other, view...)) + changes_of(diff_fields(one, other, view...)); });
            add(of + "turned", [&] { return std::to_string(deep_equal(other, one, view...)) + changes_of(diff_fields(other, one, view...)); });
            add(of + "one more", [&] { return std::to_string(deep_equal(one, more, view...)) + changes_of(diff_fields(one, more, view...)); });
            add(of + "one fewer", [&] { return std::to_string(deep_equal(more, one, view...)) + changes_of(diff_fields(more, one, view...)); });
            add(of + "four against none", [&] { return changes_of(diff_fields(ones, none, view...)); });
            add(of + "none against four", [&] { return changes_of(diff_fields(none, ones, view...)); });
            add(of + "four against four", [&] { return std::to_string(deep_equal(ones, others, view...)) + changes_of(diff_fields(ones, others, view...)); });
            add(of + "four of one", [&] { return std::to_string(deep_equal(ones, vector<keeper_ptr>{one, one, one, one}, view...)); });
        }
        return all;
    }

    // As the map whose entries have places of their own has it
    template<class Own, class M, entries Given, class... View>
    void as_the_own(const char* values, bool by_places, bool throws, const View&... view) {
        size_t threw = 0, compared = 0;
        const auto own = all_of<Own>(view...);
        sgcl::encoding::detail::graph_walks_by_places = by_places;
        const auto given = all_of<M>(view...);
        sgcl::encoding::detail::graph_walks_by_places = false;
        ASSERT_EQ(own.size(), given.size());
        for (size_t i = 0; i < own.size(); ++i) {
            ++compared;
            if (given[i].second.starts_with("threw")) {
                ++threw;
                EXPECT_TRUE(throws) << values << ", " << passing::name_of(Given) << ", " << own[i].first;
                EXPECT_EQ(given[i].second, "threw: a graph walk");
            } else {
                EXPECT_EQ(own[i].second, given[i].second) << values << ", " << passing::name_of(Given) << ", " << own[i].first << (by_places ? ", by places" : "");
            }
        }
        EXPECT_EQ(threw != 0, throws) << values << ", " << passing::name_of(Given);
        EXPECT_GT(compared, 50u);
    }

    template<class V, class... View>
    void in_every_way(const char* values, bool copies, const View&... view) {
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::by_value, false>, entries::by_value>(values, false, false, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::in_iterator, false>, entries::in_iterator>(values, false, false, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::made_anew, false>, entries::made_anew>(values, false, false, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::own, false>, entries::own>(values, true, false, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::by_value, false>, entries::by_value>(values, true, !copies, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::in_iterator, false>, entries::in_iterator>(values, true, !copies, view...);
        as_the_own<program_map<V, entries::own, false>, program_map<V, entries::made_anew, false>, entries::made_anew>(values, true, !copies, view...);
        // with find core gives each entry alone, never all of them at once
        as_the_own<program_map<V, entries::own, true>, program_map<V, entries::own, true>, entries::own>(values, false, false, view...);
        as_the_own<program_map<V, entries::own, true>, program_map<V, entries::by_value, true>, entries::by_value>(values, false, !copies, view...);
        as_the_own<program_map<V, entries::own, true>, program_map<V, entries::in_iterator, true>, entries::in_iterator>(values, false, !copies, view...);
        as_the_own<program_map<V, entries::own, true>, program_map<V, entries::by_value, true>, entries::by_value>(values, true, !copies, view...);
    }

    template<class V>
    void in_lists_and_sets(const char* values, bool copies) {
        for (const bool places : {false, true}) {
            if constexpr (!std::is_scalar_v<V>) {   // (core compiles no walk of scalars given by value)
                as_the_own<passing::program_list<V, entries::own>, passing::program_list<V, entries::by_value>, entries::by_value>(values, places, false);
                as_the_own<passing::program_set<V, entries::own>, passing::program_set<V, entries::by_value>, entries::by_value>(values, places, false);
            }
            as_the_own<passing::program_list<V, entries::own>, passing::program_list<V, entries::in_iterator>, entries::in_iterator>(values, places, !copies);
            as_the_own<passing::program_list<V, entries::own>, passing::program_list<V, entries::made_anew>, entries::made_anew>(values, places, !copies);
            as_the_own<passing::program_set<V, entries::own>, passing::program_set<V, entries::in_iterator>, entries::in_iterator>(values, places, !copies);
        }
    }
}

// Maps of the program's own whose iterators give entries that are gone with
// the step: every tool says what it says of the same entries in places of the
// map's own. Where no copy of them can be had (records, past the thread's
// stack and in a map with find) a std::logic_error, and never a read of them
TEST(DiffBoundGiven, MapsWhoseEntriesHaveNoPlace) {
    in_every_way<int32_t>("numbers", true);
    in_every_way<string>("texts", true);
    in_every_way<peg_ptr>("pointers", true);
    in_every_way<optional<int32_t>>("optional numbers", true);
    in_every_way<pegs>("records of pointers", false);
    in_every_way<vector<peg_ptr>>("vectors of pointers", false);
    in_every_way<optional<pegs>>("optional records", false);
}

namespace {
    // A chain of objects each of which leads to the next through a map of
    // the program's own that gives its entries by value: of pointers, or of
    // records of one
    template<bool Records>
    struct ring {
        struct next {
            tracked_ptr<ring> to;

            void describe(field_list& f) {
                f.add("to", to);
            }
        };

        int32_t v = 0;
        program_map<std::conditional_t<Records, next, tracked_ptr<ring>>, entries::by_value> m;

        void describe(field_list& f) {
            f.add("v", v).min(0);
            f.add("m", m);
        }
    };

    template<bool Records>
    tracked_ptr<ring<Records>> chain_of_maps(size_t n, int32_t last) {
        tracked_ptr<ring<Records>> at;
        for (size_t i = 0; i < n; ++i) {
            const tracked_ptr<ring<Records>> x = make_tracked<ring<Records>>();
            x->v = i ? 0 : last;
            if (at) {
                if constexpr (Records) {
                    x->m["k"].to = at;
                } else {
                    x->m["k"] = at;
                }
            }
            at = x;
        }
        return at;
    }

    // The tools over two chains of n that differ in their last objects, and
    // over a chain and its equal, on a thread of 128 KB
    template<bool Records>
    void on_a_small_stack(size_t n, bool throws) {
        const auto a = chain_of_maps<Records>(n, 0), b = chain_of_maps<Records>(n, 0), c = chain_of_maps<Records>(n, -1);
        const std::pair<const char*, std::function<bool()>> tools[] = {
            {"deep_equal", [&] { return deep_equal(a, b) && !deep_equal(a, c); }},
            {"deep_hash", [&] { return deep_hash(a) == deep_hash(b); }},
            {"diff_fields", [&] { return diff_fields(a, b).empty() && diff_fields(a, c).size() == 1; }},
            {"debug_string", [&] { return debug_string(a) == debug_string(b) && debug_string(a) != debug_string(c); }},
            {"clone", [&] { return clone(a)->v == 0; }},
            {"validate", [&] { return validate(a).empty() && validate(c).size() == 1; }}};
        for (const auto& [name, tool] : tools) {
            std::string what;
            small_stack::on_stack([&] {
                try {
                    EXPECT_TRUE(tool()) << name;
                } catch (const std::logic_error& e) {
                    what = e.what();
                }
            }, 128 * 1024);
            // (deep_equal and clone put the objects they meet off, so their
            // calls do not nest by the chain)
            const bool refused = throws && std::string(name) != "deep_equal" && std::string(name) != "clone";
            EXPECT_EQ(what.starts_with("a graph walk: a container whose iterator"), refused) << name << ", " << n << " objects: " << what;
            EXPECT_EQ(what.empty(), !refused) << name << ", " << n << " objects: " << what;
        }
    }
}

// Past what the thread's stack walks by calls the walks keep what they are to
// read: an entry's object, or nothing that can be kept, and a std::logic_error
TEST(DiffBoundGiven, MapsWhoseEntriesHaveNoPlacePastTheStack) {
    on_a_small_stack<false>(3, false);
    on_a_small_stack<false>(20'000, false);
    on_a_small_stack<true>(3, false);   // (by calls in a Debug build's frames too)
    on_a_small_stack<true>(20'000, true);
}

// And lists and sets that do, the by-value ones by the copies core makes of
// them (DESIGN 1624); an iterator that gives its own place has none of those
TEST(DiffBoundGiven, ElementsThatHaveNoPlace) {
    in_lists_and_sets<int32_t>("numbers", true);
    in_lists_and_sets<string>("texts", true);
    in_lists_and_sets<peg_ptr>("pointers", true);
    in_lists_and_sets<pegs>("records of pointers", false);
    in_lists_and_sets<vector<peg_ptr>>("vectors of pointers", false);
    // maps in a list, at one address each step, some of them empty
    using own = program_map<string, entries::own>;
    using given = program_map<string, entries::by_value>;
    for (const bool places : {false, true}) {
        as_the_own<passing::program_list<own, entries::own>, passing::program_list<given, entries::by_value>, entries::by_value>("maps of texts", places, false);
        as_the_own<program_map<own, entries::own>, program_map<given, entries::by_value>, entries::by_value>("maps of maps of texts", places, places);
    }
}

namespace {
    // Over containers that keep each value once, with equal neighbours by two
    // and all of them equal: what the tools say of the same elements, each at
    // a place of its own
    template<class Own, class M, class... View>
    void as_with_places(const char* values, const View&... view) {
        for (const int32_t n : {2, 100}) {
            equal_neighbours = n;
            for (const bool places : {false, true}) {
                as_the_own<Own, M, entries::interned>(values, places, false, view...);
            }
        }
        equal_neighbours = 1;
    }

    // Own and Interned: the container over a type of element
    template<template<class> class Own, template<class> class Interned>
    void equal_ones_at_one_place() {
        as_with_places<Own<int32_t>, Interned<int32_t>>("numbers");
        as_with_places<Own<string>, Interned<string>>("texts");
        as_with_places<Own<peg_ptr>, Interned<peg_ptr>>("pointers");
        as_with_places<Own<pegs>, Interned<pegs>>("records of pointers");
        as_with_places<Own<vector<peg_ptr>>, Interned<vector<peg_ptr>>>("vectors of pointers");
        const mapper_view<pegs> record({{"l", &pegs::l}, {"r", [](const pegs& p) { return p.r; }}, {"own", [](const pegs& p) { return p.own; }}});
        as_with_places<Own<pegs>, Interned<pegs>>("records read by getters", record);
        const mapper_view<string> texts([](const string& s) { return int32_t(s.size()) + s[s.size() - 1]; });
        as_with_places<Own<string>, Interned<string>>("texts read by a form", texts);
    }

    template<class V>
    using own_list_of = passing::program_list<V, entries::own>;
    template<class V>
    using own_set_of = passing::program_set<V, entries::own>;
    template<class V>
    using own_map_of = program_map<V, entries::own>;
    template<class V>
    using own_found_map_of = program_map<V, entries::own, true>;
    template<class V>
    using interned_list_of = passing::interned_list<V>;
    template<class V>
    using interned_random_list_of = passing::interned_list<V, true>;
    template<class V>
    using interned_map_of = passing::interned_map<V>;
    template<class V>
    using interned_found_map_of = passing::interned_map<V, true>;
}

// Two elements at one place are no sign that the place is the iterator's: a
// table of values with an index an element gives its equal neighbours at one,
// which lasts. Round 2 refused them (records), or read them apart
TEST(DiffBoundGiven, ListsWhoseEqualElementsHaveOnePlace) {
    equal_ones_at_one_place<own_list_of, interned_list_of>();
}

// The same read by index; the copy filled in place wrote over its own
// elements, all of them made at one place
TEST(DiffBoundGiven, ListsReadByIndexWhoseEqualElementsHaveOnePlace) {
    static_assert(std::ranges::random_access_range<const interned_random_list_of<pegs>>);
    equal_ones_at_one_place<own_list_of, interned_random_list_of>();
}

TEST(DiffBoundGiven, SetsWhoseEqualElementsHaveOnePlace) {
    equal_ones_at_one_place<own_set_of, passing::interned_set>();
}

TEST(DiffBoundGiven, MapsWhoseEqualValuesHaveOnePlace) {
    equal_ones_at_one_place<own_map_of, interned_map_of>();
}

TEST(DiffBoundGiven, MapsWithFindWhoseEqualValuesHaveOnePlace) {
    equal_ones_at_one_place<own_found_map_of, interned_found_map_of>();
}

// What a getter that makes its object anew gives is kept by the place it is
// asked at, from the second text on (round 1): at equal elements of one place
// that is one object, written once and marked, where the first text has two
TEST(DiffBoundGiven, AnObjectMadeAnewAtEqualElementsOfOnePlace) {
    const mapper_view<pegs> view({{"own", &pegs::own}, {"anew", [](const pegs& p) { return peg_of(p.own); }}});
    using list = passing::interned_list<pegs>;
    const tracked_ptr<keeper<list>> one = make_tracked<keeper<list>>();
    const pegs e{nullptr, nullptr, 7};
    one->m.push_back(e);
    one->m.push_back(e);
    const tracked_ptr<keeper<list>> other = clone(one);
    other->m.clear();
    other->m.push_back(e);
    other->m.push_back(e);
    EXPECT_TRUE(deep_equal(one, other, view));
    EXPECT_TRUE(diff_fields(one, other, view).empty());
    const vector<tracked_ptr<keeper<list>>> both{one, other}, none;
    const char* const first = "{id: 0, m: [{own: 7, anew: {v: 7, next: null}}, {own: 7, anew: {v: 7, next: null}}]}";
    const char* const second = "{id: 0, m: [{own: 7, anew: #1={v: 7, next: null}}, {own: 7, anew: #1#}]}";
    EXPECT_EQ(text(debug_string(one, view)), first);
    const vector<field_change> changes = diff_fields(both, none, view);
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(text(changes[0].before), first);
    EXPECT_EQ(text(changes[1].before), second);
}

// And under views whose getters read what no description tells, make objects
// anew and give the entries' own
TEST(DiffBoundGiven, MapsWhoseEntriesHaveNoPlaceUnderViews) {
    const mapper_view<pegs> record({{"l", &pegs::l}, {"r", [](const pegs& p) { return p.r; }}, {"own", [](const pegs& p) { return p.own; }}, {"anew", [](const pegs& p) { return peg_of(p.own, p.l); }}});
    in_every_way<pegs>("records read by getters", false, record);
    const mapper_view<pegs> form([](const pegs& p) { return vector<peg_ptr>{p.l, peg_of(p.own)}; });
    in_every_way<pegs>("records read by a form", false, form);
    const mapper_view<peg> object({{"v", &peg::v}, {"next", [](const peg& p) { return p.next ? peg_of(p.next->v + 1) : nullptr; }}});
    in_every_way<pegs>("records of objects read by getters", false, object);
    in_every_way<peg_ptr>("pointers to objects read by getters", true, object);
    const mapper_view<string> texts([](const string& s) { return peg_of(int32_t(s.size())); });
    in_every_way<string>("texts read by a form", true, texts);
}

namespace {
    struct stopped {};

    size_t iterators = 0;   // alive: a walk's two, its place and its end

    struct counted_iterator {
        counted_iterator() {
            ++iterators;
        }
        counted_iterator(const counted_iterator&) {
            ++iterators;
        }
        counted_iterator& operator=(const counted_iterator&) = default;
        ~counted_iterator() {
            --iterators;
        }
    };

    // At which operations of its containers' iterations the program's code acts
    enum class acts {
        everywhere,
        tested,   // at a begin() or an end(), which a walk's test follows
        asked     // at a dereference while two iterations or more are alive: graph_places' two
    };

    // What it does at the n-th of them since it was told to, given the
    // container
    struct act_at {
        size_t at = 0, n = 0;
        acts when = acts::everywhere;
        std::function<void(const void*)> what;
        bool fired = false;

        void operation(char of, const void* container) {
            const bool here = when == acts::everywhere || (when == acts::tested ? of == 'b' || of == 'e' : of == '*' && iterators >= 4);
            if (what && here && ++n == at) {
                fired = true;
                what(container);
            }
        }
    } acting;

    size_t read_dead = 0;

    constexpr uint32_t Alive = 0x5ca1ab1e;

    // Says whether it is read after its end
    struct life {
        volatile uint32_t state = Alive;   // (volatile: the store of a destructor is kept)

        life() = default;
        life(const life&) {}
        life& operator=(const life&) {
            return *this;
        }
        ~life() {
            state = 0;
        }
        void read() const {
            read_dead += state != Alive;
        }
    };

    // passing_map.h's list and map with every operation told of
    template<class Of>
    struct acting_step {
        using inner = typename Of::const_iterator;
        using value_type = typename inner::value_type;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;
        using reference = typename inner::reference;

        inner i;
        const void* of = nullptr;
        counted_iterator alive{};

        reference operator*() const {
            acting.operation('*', of);
            return *i;
        }
        const value_type* operator->() const {
            return &**this;
        }
        acting_step& operator++() {
            acting.operation('+', of);
            ++i;
            return *this;
        }
        acting_step operator++(int) {
            acting_step t = *this;
            ++*this;
            return t;
        }
        friend bool operator==(const acting_step& a, const acting_step& b) {
            return a.i == b.i;
        }
    };

    template<class Of>
    struct acting_on : Of {
        using const_iterator = acting_step<Of>;

        life alive;

        // The iterator made first: the code may end the container
        const_iterator begin() const {
            alive.read();
            const const_iterator i{Of::begin(), this};
            acting.operation('b', this);
            return i;
        }
        const_iterator end() const {
            alive.read();
            const const_iterator i{Of::end(), this};
            acting.operation('e', this);
            return i;
        }
        const_iterator find(const string& k) const requires requires(const Of& o) { o.find(k); } {
            return const_iterator{Of::find(k), this};
        }
    };

    // A record whose getter says whether it is read after its end
    struct living {
        int32_t v = 0;
        life alive;
        set<int32_t> s;   // more than 8: kept by deep_equal where it has a place

        living() = default;
        explicit living(int32_t i)
            : v(i) {
            for (int32_t k = 0; k < 10; ++k) {
                s.insert(i + k);
            }
        }

        int32_t value() const {
            alive.read();
            return v;
        }
        void describe(field_list& f) {
            f.add("v", v);
            f.add("s", s);
        }
    };

    template<class C>
    struct held {
        C c;

        void describe(field_list& f) {
            f.add("c", c);
        }
    };

    // The containers in a vector's elements, which the program's code empties
    template<class C>
    struct shelf {
        vector<held<C>> all;

        void describe(field_list& f) {
            f.add("all", all);
        }
    };

    template<class C>
    vector<tracked_ptr<shelf<C>>> shelves(int32_t last) {
        vector<tracked_ptr<shelf<C>>> r;
        for (int32_t i = 0; i < 3; ++i) {
            const tracked_ptr<shelf<C>> x = make_tracked<shelf<C>>();
            for (int32_t k = 0; k < 2; ++k) {
                held<C> h;
                for (int32_t e = 0; e < 2; ++e) {
                    const living value(i == 2 && k == 1 && e == 1 ? last : e);
                    if constexpr (requires { typename C::mapped_type; }) {
                        h.c[string("k" + std::to_string(e))] = value;
                    } else {
                        h.c.push_back(value);
                    }
                }
                x->all.push_back(h);
            }
            r.push_back(x);
        }
        return r;
    }

    // At each operation in turn of the container's iteration, in each tool
    // and in each question of where its elements lie: what the code throws
    // reaches the caller, a change of what holds the container is told by a
    // std::logic_error, and the next call answers right
    template<class C>
    void at_every_operation(const char* of, bool places, bool throws) {
        using shelf_ptrs = vector<tracked_ptr<shelf<C>>>;
        const mapper_view<living> view({{"v", [](const living& l) { return l.value(); }}, {"s", &living::s}, {"anew", [](const living& l) { return peg_of(l.value()); }}});
        using tool = std::function<std::string(const shelf_ptrs&, const shelf_ptrs&)>;
        const shelf_ptrs none;
        struct asked {
            const char* name;
            int32_t last;   // b's last value: 1, a's
            bool both;      // b is walked too
            bool tests;     // a walk's test follows each begin() and end(): not in cbor's writing (its page's limit, DESIGN 1624)
            tool f;
        };
        const asked tools[] = {
            {"deep_equal", 1, true, true, [&](const shelf_ptrs& a, const shelf_ptrs& b) { return std::to_string(deep_equal(a, b, view)); }},
            {"deep_equal, no view", 1, true, true, [&](const shelf_ptrs& a, const shelf_ptrs& b) { return std::to_string(deep_equal(a, b)); }},
            {"deep_hash", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return std::to_string(deep_hash(a, view)); }},
            {"debug_string", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return text(debug_string(a, view)); }},
            {"diff_fields", 9, true, true, [&](const shelf_ptrs& a, const shelf_ptrs& b) { return changes_of(diff_fields(a, b, view)); }},
            {"diff_fields against none", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return changes_of(diff_fields(a, none, view)); }},
            {"diff_fields of none", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return changes_of(diff_fields(none, a, view)); }},
            {"clone", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return std::to_string(clone(a).size()); }},
            {"validate", 1, false, true, [&](const shelf_ptrs& a, const shelf_ptrs&) { return std::to_string(validate(a).size()); }},
            {"cbor", 1, false, false, [&](const shelf_ptrs& a, const shelf_ptrs&) { return std::to_string(cbor::encode(a).value().size()); }}};
        sgcl::encoding::detail::graph_walks_by_places = places;
        size_t asked_there = 0, told_there = 0;
        for (const auto& [name, last, both, tests, f] : tools) {
            const shelf_ptrs a = shelves<C>(1), b = shelves<C>(last);
            const std::string right = f(a, b);
            struct way_of {
                const char* name;
                acts when;
                int empties;   // 0: throws; else a's shelf, b's
            };
            for (const auto& [way_name, when, way] : {way_of{"throws", acts::everywhere, 0}, way_of{"empties a's", acts::tested, 1}, way_of{"empties b's", acts::tested, 2},
                     way_of{"empties a's where asked", acts::asked, 1}, way_of{"empties b's where asked", acts::asked, 2}}) {
                if (throws != (way == 0) || (when == acts::tested && !tests)) {
                    continue;
                }
                size_t told = 0, asked_at = 0;
                for (size_t at = 1;; ++at) {
                    const shelf_ptrs x = way ? shelves<C>(1) : a, y = way ? shelves<C>(last) : b;
                    const std::string of_this = std::string(of) + ", " + name + ", " + way_name + ", operation " + std::to_string(at) + (places ? ", by places" : "");
                    acting = act_at{};
                    acting.at = at;
                    acting.when = when;
                    acting.what = [&](const void* container) {
                        if (way == 0) {
                            throw stopped();
                        }
                        auto& all = (way == 1 ? x : y)[1]->all;
                        if (when == acts::asked) {
                            if constexpr (requires { typename C::mapped_type; }) {
                                if (std::ranges::any_of(all, [&](const held<C>& h) { return &h.c == container; })) {
                                    return;   // core reads the key the dereference gave: a map that ends in it is the program's defect
                                }
                            }
                            ++asked_at;
                        }
                        all.clear();
                    };
                    bool caught = false;
                    read_dead = 0;
                    try {
                        (void)f(x, y);
                    } catch (const stopped&) {
                        caught = true;
                    } catch (const std::logic_error&) {
                        caught = way != 0;
                    }
                    const bool fired = acting.fired;
                    acting = act_at{};
                    EXPECT_EQ(read_dead, 0u) << of_this;
                    told += caught;
                    if (!fired) {
                        EXPECT_FALSE(caught) << of_this;
                        break;
                    }
                    if (way == 0) {
                        EXPECT_TRUE(caught) << of_this;
                    }
                    ASSERT_EQ(f(a, b), right) << of_this;
                    ASSERT_LT(at, 100'000u);
                }
                // (a tool that reads one value alone never walks b's)
                if (when == acts::asked) {
                    asked_there += asked_at;
                    told_there += told;
                } else {
                    EXPECT_TRUE(told || (way == 2 && !both)) << of << ", " << name << ", " << way_name;
                }
            }
        }
        sgcl::encoding::detail::graph_walks_by_places = false;
        if (!throws) {
            EXPECT_GT(asked_there, 0u) << of;
            EXPECT_GT(told_there, 0u) << of;
        }
    }

    void at_every_operation(bool throws) {
        for (const bool places : {false, true}) {
            at_every_operation<acting_on<passing::program_list<living, entries::own>>>("a list", places, throws);
            at_every_operation<acting_on<program_map<living, entries::own>>>("a map", places, throws);
            at_every_operation<acting_on<program_map<living, entries::own, true>>>("a map with find", places, throws);
        }
    }
}

// Where the elements of a container of the program's own lie is asked by its
// iteration, the program's code, in the middle of a walk (GraphViews::kept):
// what that code throws reaches the caller. Round 2 asked in a noexcept
// function, and the process ended
TEST(DiffBoundGiven, AnIterationThatThrows) {
    at_every_operation(true);
}

// And where that code ends the container, or the one compared with it, the
// open values' test says so before either is read again: after each
// dereference of the asking too, which core's walk does not test once its
// callback ends it. Nothing is read after its end
TEST(DiffBoundGiven, AnIterationThatEndsWhatHoldsIt) {
    at_every_operation(false);
}

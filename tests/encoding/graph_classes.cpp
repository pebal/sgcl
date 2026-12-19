//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The classes of objects deep_equal and diff_fields turn to where comparing
// pair by pair costs more than the objects (GraphClasses; DESIGN 1656): their
// answers over values the knots of graph_knots.h have not, their check when
// hashes meet, one parting for a whole diff, their memory, a small stack. The
// work over the shapes that brought them stands in graph_knots.cpp
#include <sgcl/encoding/detail/graph.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/common.h>
#include <tests/encoding/graph_knots.h>
#include <tests/types.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace graph_classes_tests {
    using namespace sgcl;
    using namespace sgcl::encoding;

    struct woven;

    // What a getter makes anew at each call: an object no walk met before,
    // which leads to one
    struct ring {
        set<tracked_ptr<woven>> to;

        void describe(field_list& f) {
            f.add("to", to);
        }
    };

    // A key whose text two keys have: the entries of one text are compared
    // in their order
    struct half {
        int i = 0;

        auto operator<=>(const half&) const = default;

        string to_text() const {
            return string(std::to_string(i / 2));
        }
        static optional<half> from_text(const string& s) {
            return half{2 * std::stoi(std::string(s.as_string_view()))};
        }

        struct hash {
            size_t operator()(const half& h) const noexcept {
                return size_t(h.i) * 0x9E3779B97F4A7C15ull;
            }
        };
    };

    // Objects that lead to others of them in each way whose equality is a
    // rule of its own: in a set, in a map, two under one text, by a pointer
    struct woven {
        int v = 0;
        double x = 0;
        set<tracked_ptr<woven>> s;
        map<half, tracked_ptr<woven>, half::hash> m;
        tracked_ptr<woven> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("x", x);
            f.add("s", s);
            f.add("m", m);
            f.add("next", next);
        }
    };

    using wovens = vector<tracked_ptr<woven>>;

    // n objects of two links in a set each, at random, some with two under
    // one key's text and a pointer; a few of other numbers, NaN and the two noughts
    // among them. turn: one object's two under a text in the other order.
    // room: the maps' capacity, by which the same entries come in another
    // order, what lies between the two of one text too
    wovens weave(size_t n, unsigned seed, size_t turn = SIZE_MAX, size_t other = SIZE_MAX, size_t room = 0) {
        std::mt19937 r(seed);
        wovens a;
        for (size_t i = 0; i < n; ++i) {
            a.push_back(make_tracked<woven>());
        }
        std::mt19937 lie(r());
        std::shuffle(a.begin(), a.end(), lie);   // the sets' order is their addresses'
        for (size_t i = 0; i < n; ++i) {
            woven& w = *a[i];
            const unsigned k = r();
            w.v = k % 16 == 0;
            w.x = (k >> 4) % 8 == 0 ? std::numeric_limits<double>::quiet_NaN() : (k >> 7) % 2 ? 0.0 : -0.0;
            for (int j = 0; j < 2; ++j) {
                w.s.insert(a[r() % n]);
            }
            if ((k >> 8) % 2) {
                const tracked_ptr<woven>& p = a[r() % n];
                const tracked_ptr<woven>& q = a[r() % n];
                w.m.reserve(room);
                w.m[half{2}] = i == turn ? q : p;
                w.m[half{3}] = i == turn ? p : q;
                for (int e = 0; e < 4; ++e) {   // others, which of them by the object
                    w.m[half{4 + 2 * ((int(seed) * 31 + int(i) * 5 + e * 7) % 50)}] = p;
                }
            }
            if ((k >> 9) % 4 == 0) {
                w.next = a[r() % n];
            }
            if (i == other) {
                w.v ^= 1;
            }
        }
        return a;
    }

    // The largest relation no difference refutes, by classes, told apart from
    // the library's: every object's value by its links' classes, until no
    // more classes
    class truth {
    public:
        truth(const wovens& a, const wovens& b) {
            for (const wovens* g : {&a, &b}) {
                for (const auto& x : *g) {
                    _of[x.get()] = 0;
                }
            }
            for (size_t had = 0;;) {
                std::map<std::vector<size_t>, size_t> classes;
                std::map<const woven*, size_t> next;
                for (const auto& [x, c] : _of) {
                    std::vector<size_t> k;
                    for (const auto& e : x->s) {
                        k.push_back(_of[e.get()]);
                    }
                    std::sort(k.begin(), k.end());
                    k.insert(k.begin(), {size_t(x->v), size_t(x->x != x->x), x->s.size(), x->next ? _of[x->next.get()] + 1 : 0});
                    std::map<size_t, std::vector<size_t>> texts;   // the entries of one in the map's order
                    for (const auto& [key, e] : x->m) {
                        texts[size_t(key.i / 2)].push_back(_of[e.get()]);
                    }
                    for (const auto& [text, of] : texts) {
                        k.push_back(text);
                        k.insert(k.end(), of.begin(), of.end());
                    }
                    next[x] = classes.emplace(k, classes.size()).first->second;
                }
                _of = next;
                if (classes.size() == had) {
                    return;
                }
                had = classes.size();
            }
        }

        bool same(const tracked_ptr<woven>& x, const tracked_ptr<woven>& y) const {
            return _of.at(x.get()) == _of.at(y.get());
        }

    private:
        std::map<const woven*, size_t> _of;
    };

    // Whether every answer about the first few of two graphs is the model's:
    // each pair of them alone, and the changes of all in one diff
    std::string wrong(const wovens& a, const wovens& b, const mapper_view<woven>& view) {
        const truth t(a, b);
        vector<pair<tracked_ptr<woven>, int>> x, y;
        std::string expected, got;
        for (size_t i = 0; i < std::min(a.size(), size_t(6)); ++i) {
            const bool same = deep_equal(a[i], b[i], view);
            if (same != t.same(a[i], b[i])) {
                return "deep_equal of " + std::to_string(i) + ": " + std::to_string(same);
            }
            x.push_back({a[i], int(i)});
            y.push_back({b[i], int(i)});
            if (!same) {
                expected += "/" + std::to_string(i) + "\n";
            }
        }
        for (const field_change& c : diff_fields(x, y, view)) {
            got += std::string(c.path.as_string_view()) + "\n";
        }
        return got == expected ? "" : "diff_fields:\n" + got + "deep_equal:\n" + expected;
    }

    // The hashes of the classes and of large sets' elements cut to so many
    // bits, while one lives
    struct few_bits {
        explicit few_bits(unsigned n) {
            sgcl::encoding::detail::graph_class_hash_bits = n;
        }
        ~few_bits() {
            sgcl::encoding::detail::graph_class_hash_bits = 64;
        }
    };
}

// Random graphs against the model: a hash map's entries of one text in their
// order (the other graph's maps of another capacity), NaN, both noughts,
// pointers and sets; a graph and itself with its objects in other places, one
// entry turned, one number changed. The same
// where a getter gives each set's objects in a new object at every call, by
// which no two calls meet one object
TEST(GraphClasses, EveryAnswerIsTheModels) {
    using namespace graph_classes_tests;
    const mapper_view<woven> plain({{"v", &woven::v}, {"x", &woven::x}, {"s", &woven::s}, {"m", &woven::m}, {"next", &woven::next}});
    const mapper_view<woven> anew({{"v", &woven::v}, {"x", &woven::x}, {"s", [](const woven& w) {
                                        tracked_ptr<ring> r = make_tracked<ring>();
                                        r->to = w.s;
                                        return r;
                                    }},
                                   {"m", &woven::m}, {"next", &woven::next}});
    size_t equal = 0, unequal = 0, by_order = 0;
    std::mt19937 rnd(1656);
    for (unsigned round = 0; round < 120; ++round) {
        const size_t n = 8 + rnd() % 90;
        const size_t at = rnd() % n;
        const wovens a = weave(n, round);
        for (const int kind : {0, 1, 2}) {
            const wovens b = weave(n, round, kind == 1 ? at : SIZE_MAX, kind == 2 ? at : SIZE_MAX, round % 2 ? 500 : 0);
            for (const bool places : {false, true}) {
                sgcl::encoding::detail::graph_walks_by_places = places;
                const std::string by_pointers = wrong(a, b, plain), by_new = wrong(a, b, anew);
                sgcl::encoding::detail::graph_walks_by_places = false;
                ASSERT_EQ(by_pointers, "") << round << " " << kind << " " << places;
                ASSERT_EQ(by_new, "") << round << " " << kind << " " << places;
            }
            const bool same = truth(a, b).same(a[0], b[0]);
            (same ? equal : unequal) += 1;
            by_order += kind == 1 && !same;
        }
    }
    EXPECT_GT(equal, 120u);
    EXPECT_GT(unequal, 40u);
    EXPECT_GT(by_order, 10u);
}

// Classes whose hashes meet: every class is checked, one object of it against
// the others, so with a few bits of the hashes left, or none, the answers
// stay
TEST(GraphClasses, HashesThatMeetChangeNoAnswer) {
    using namespace graph_classes_tests;
    const mapper_view<woven> view({{"v", &woven::v}, {"x", &woven::x}, {"s", &woven::s}, {"m", &woven::m}, {"next", &woven::next}});
    for (const unsigned bits : {0u, 1u, 4u, 8u}) {
        const few_bits cut(bits);
        std::mt19937 rnd(bits);
        for (unsigned round = 0; round < 60; ++round) {
            const size_t n = 8 + rnd() % 60, at = rnd() % n;
            const wovens a = weave(n, round), same = weave(n, round), b = weave(n, round, SIZE_MAX, at);
            ASSERT_EQ(wrong(a, same, view), "") << bits << " " << round;
            ASSERT_EQ(wrong(a, b, view), "") << bits << " " << round;
        }
        // and the knots, sets of values among them
        for (int round = 0; round < 60; ++round) {
            uint8_t data[400];
            for (uint8_t& x : data) {
                x = uint8_t(rnd());
                x &= rnd() % 3 ? 0x0f : 0xff;
            }
            data[0] = uint8_t(rnd());   // twins as often
            const graph_knots::made m = graph_knots::build(graph_knots::bytes{data, sizeof data});
            ASSERT_EQ(graph_knots::diff_is_wrong(m.d, m.other), "") << bits << " " << round;
            ASSERT_EQ(graph_knots::diff_is_wrong(m.d, clone(m.other)), "") << bits << " " << round;
        }
    }
}

namespace graph_classes_tests {
    // Objects in a ring: n of them, and one more, are pairs past the bound of
    // a comparison by pairs, and equal. last: the last one's number
    tracked_ptr<woven> ring_of(size_t n, int last = 0) {
        wovens w;
        for (size_t i = 0; i < n; ++i) {
            w.push_back(make_tracked<woven>());
        }
        for (size_t i = 0; i < n; ++i) {
            w[i]->next = w[(i + 1) % n];
        }
        w[n - 1]->v = last;
        return w[0];
    }

    // A key one text of which all the even ones have
    struct even {
        int i = 0;

        auto operator<=>(const even&) const = default;

        string to_text() const {
            return i % 2 ? string(std::to_string(i)) : string("even");
        }
        static optional<even> from_text(const string&) {
            return even{};
        }
    };

    // Five entries of one text, others between them: the value is their order
    using orders = sorted_map<even, int>;

    struct by_order {
        bool down = false;

        bool operator()(const orders& x, const orders& y) const noexcept {
            auto less = [](const orders& p, const orders& q) {
                return std::lexicographical_compare(p.begin(), p.end(), q.begin(), q.end(), [](const auto& s, const auto& t) { return s.second < t.second; });
            };
            return down ? less(y, x) : less(x, y);
        }
    };
}

// The elements by value of a large set, n that hash alike: no object's class
// tells two apart, so each is compared with the others of its hash, past
// every bound, and no hash stands for an answer. The elements are maps whose
// five entries of one text are in n orders (one hash, before the entries of a
// text were numbered), and the hook makes them one again
TEST(GraphClasses, ElementsOfOneHashAreCompared) {
    using namespace graph_classes_tests;
    for (const unsigned bits : {64u, 2u, 0u}) {
        const few_bits cut(bits);
        for (const int n : {10, 40, 80, 119}) {
            auto fill = [n](bool down, bool other) {
                sorted_set<orders, by_order> s{by_order{down}};
                std::vector<int> order{1, 2, 3, 4, 5};
                for (int i = 0; i < 120; ++i, std::next_permutation(order.begin(), order.end())) {
                    if (i < n - 1 || i == (other ? n : n - 1)) {
                        orders m;
                        for (int k = 0; k < 5; ++k) {
                            m[even{2 * k}] = order[size_t(k)];
                            m[even{2 * k + 1}] = 0;
                        }
                        s.insert(m);
                    }
                }
                return s;
            };
            const auto a = fill(false, false), b = fill(true, true), same = fill(true, false);
            EXPECT_FALSE(deep_equal(a, b)) << bits << " " << n;
            EXPECT_TRUE(deep_equal(a, same)) << bits << " " << n;
            EXPECT_EQ(diff_fields(a, b).size(), 1u) << bits << " " << n;
            EXPECT_EQ(diff_fields(a, same).size(), 0u) << bits << " " << n;
            EXPECT_EQ(deep_hash(a), deep_hash(same)) << bits << " " << n;
        }
    }
}

// The harness's sets of values (graph_knots_fuzz), from random bytes: their
// hash maps of another capacity, two keys of one text in them, the elements'
// hashes cut
TEST(GraphClasses, SetsOfValuesFromBytes) {
    using namespace graph_classes_tests;
    std::mt19937 rnd(7);
    for (const unsigned bits : {64u, 0u, 2u}) {
        const few_bits cut(bits);
        size_t equal = 0;
        for (int round = 0; round < 600; ++round) {
            uint8_t data[512];
            for (uint8_t& d : data) {
                d = uint8_t(rnd());
            }
            data[0] |= 1;   // two rings beside them
            graph_knots::bytes in{data, sizeof data};
            const graph_knots::plains a = build_plains(in, false), same = build_plains(in, true);
            in.changed = 2 + rnd() % 64;
            in.by = uint8_t(1u << rnd() % 8);
            const graph_knots::plains other = build_plains(in, true);
            for (const auto* b : {&same, &other}) {
                bool is = false;
                ASSERT_EQ(plains_are_wrong(a, *b, is), "") << bits << " " << round;
                equal += is;
            }
        }
        EXPECT_GT(equal, 200u);
        EXPECT_LT(equal, 1000u);
    }
}

// What joins the hashes is keyed as the leaves are: a bool's hash, a null's
// mixed with a tag, is not what the same steps without a key give, so that no
// elements of one hash can be made outside the process
TEST(GraphClasses, EveryStepOfTheHashIsKeyed) {
    auto unkeyed = [](uint64_t a, uint64_t b) {
        uint64_t z = a * 0x9E3779B97F4A7C15ull + b;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return size_t(z ^ (z >> 31));
    };
    const size_t yes = sgcl::encoding::deep_hash(true), no = sgcl::encoding::deep_hash(false);
    EXPECT_NE(yes, unkeyed(1, 1));
    EXPECT_NE(no, unkeyed(1, 0));
    EXPECT_NE(yes, no);
    const sgcl::vector<bool> one{true};
    EXPECT_NE(sgcl::encoding::deep_hash(one), unkeyed(11, yes));
}

// Two hash maps of one content, filled alike, one with more room: the two
// entries of one text stand next to each other in one and apart in the other.
// They are equal, alone and where the comparison turns to classes, and hash
// alike
TEST(GraphClasses, EntriesOfOneTextApart) {
    using namespace graph_classes_tests;
    size_t met = 0;
    std::mt19937 r(1);
    auto order = [](const woven& w) {
        std::vector<int> o;
        for (const auto& [k, e] : w.m) {
            o.push_back(k.i);
        }
        return o;
    };
    for (int round = 0; round < 4000 && met < 5; ++round) {
        std::vector<int> keys{0, 1};
        for (int i = 0; i < 6; ++i) {
            keys.push_back(2 + 2 * int(r() % 100'000));
        }
        auto map_of = [&](size_t room) {
            const tracked_ptr<woven> w = make_tracked<woven>();
            w->m.reserve(room);
            for (const int k : keys) {
                w->m.insert({half{k}, nullptr});
            }
            w->m[half{0}] = make_tracked<woven>();   // the two told apart
            return w;
        };
        const tracked_ptr<woven> x = map_of(0), y = map_of(500);
        const auto in_x = order(*x), in_y = order(*y);
        auto apart = [](const std::vector<int>& o) {
            return (std::find(o.begin(), o.end(), 1) - o.begin()) - (std::find(o.begin(), o.end(), 0) - o.begin());
        };
        if ((apart(in_x) > 0) != (apart(in_y) > 0) || (std::abs(apart(in_x)) == 1) == (std::abs(apart(in_y)) == 1)) {
            continue;
        }
        ++met;
        map<half, int, half::hash> p, q;   // the same without an object
        q.reserve(500);
        for (const int k : keys) {
            p[half{k}] = q[half{k}] = k;
        }
        ASSERT_TRUE(deep_equal(x, y));
        EXPECT_EQ(deep_hash(x), deep_hash(y));
        EXPECT_EQ(deep_hash(p), deep_hash(q));
        using value = pair<tracked_ptr<woven>, vector<pair<tracked_ptr<woven>, map<half, int, half::hash>>>>;
        const value a{ring_of(40), {{x, p}}}, b{ring_of(41), {{y, q}}};
        for (const bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            EXPECT_TRUE(deep_equal(a, b)) << places;
            EXPECT_EQ(diff_fields(a, b).size(), 0u) << places;
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
        // such a map in every object of two rings, so in their classes
        auto ring_with = [&](size_t n, const tracked_ptr<woven>& w) {
            const tracked_ptr<woven> first = ring_of(n);
            tracked_ptr<woven> at = first;
            do {
                at->m.reserve(w == y ? 500 : 0);
                for (const int k : keys) {
                    at->m[half{k}] = first->next;
                }
                at = at->next;
            } while (at != first);
            return first;
        };
        EXPECT_TRUE(deep_equal(ring_with(40, x), ring_with(41, y)));
    }
    EXPECT_EQ(met, 5u);
}

// k objects of one hash and n that are equal: the k are parted from one
// another at once, and the others are not asked again for each of them. And
// objects whose hashes say nothing, in a chain to one that differs, so that
// each is told from the others only once the one after it is: what is asked
// again is the one before the last parted, not all. Objects read, at n and 4n
TEST(GraphClasses, OnlyChangedClassesAreAskedAgain) {
    using namespace graph_classes_tests;
    static size_t count, most;
    struct value {
        tracked_ptr<woven> ring, chain;
        vector<tracked_ptr<woven>> kinds;

        void describe(field_list& f) {
            f.add("kinds", kinds);
            f.add("chain", chain);
            f.add("ring", ring);
        }
    };
    const mapper_view<woven> view({{"v", [](const woven& w) {
                                        if (++count > most) {
                                            throw std::runtime_error("more objects read than the bound");
                                        }
                                        return w.v;
                                    }},
                                   {"x", &woven::x},
                                   {"next", &woven::next}});
    for (const size_t n : {size_t(400), size_t(1600)}) {
        const size_t k = n == 400 ? 20 : 40;
        for (const bool chained : {false, true}) {
            auto make = [&](size_t ring) {
                value v;
                v.ring = ring_of(chained ? ring - n + 64 : ring);
                if (chained) {
                    for (size_t i = 0; i < n; ++i) {
                        const tracked_ptr<woven> w = make_tracked<woven>();
                        w->next = v.chain;
                        v.chain = w;
                    }
                } else {
                    for (size_t i = 0; i < k; ++i) {
                        v.kinds.push_back(make_tracked<woven>());
                        v.kinds[i]->x = double(i + 1);
                    }
                }
                return v;
            };
            const value a = make(n), b = make(n + 1);
            const few_bits cut(0);
            const size_t objects = chained ? 2 * n + 129 : 2 * n + 1 + 2 * k;
            most = graph_knots::most_reads_of(objects, objects) + 4 * k * k;
            count = 0;
            bool same = false;
            EXPECT_NO_THROW(same = deep_equal(a, b, view)) << n << " " << chained;
            EXPECT_TRUE(same) << n << " " << chained;
        }
    }
    most = SIZE_MAX;
}

namespace graph_classes_tests {
    struct number {
        int v = 0;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // A range of the program's whose iterator gives its elements by value: no
    // place of theirs outlives a step
    struct numbers {
        vector<number> v;

        using value_type = number;

        struct iterator {
            using value_type = number;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const number* p = nullptr;

            const number operator*() const {
                return *p;
            }
            iterator& operator++() {
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++p;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };

        numbers() = default;
        template<class It>
        numbers(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }

        iterator begin() const {
            return iterator{v.data()};
        }
        iterator end() const {
            return iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const number& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    struct holder;

    // What a form or a getter makes anew for a number: an object that leads
    // on, and back
    struct made_anew {
        int v = 0;
        tracked_ptr<holder> to;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("to", to);
        }
    };

    // Numbers in each place a walk reads them at: their own, the library's
    // copy of it, a temporary's
    struct holder {
        std::list<int> l;
        std::set<int> s;
        std::map<std::string, int> m;
        std::vector<std::optional<int>> o;
        list<int> own;
        set<int> hashed;
        numbers given;
        int one = 0;
        tracked_ptr<holder> next;

        static constexpr size_t Numbers = 2 + 2 + 2 + 1 + 2 + 2 + 2 + 1;

        void describe(field_list& f) {
            f.add("next", next);
        }
    };

    vector<tracked_ptr<holder>> holders(size_t n, int first) {
        vector<tracked_ptr<holder>> h;
        for (size_t i = 0; i < n; ++i) {
            h.push_back(make_tracked<holder>());
        }
        for (size_t i = 0; i < n; ++i) {
            holder& x = *h[i];
            x.l = {1, 2};
            x.s = {3, 4};
            x.m = {{"a", 5}, {"b", 6}};
            x.o = {std::optional<int>(7), std::nullopt};
            x.own.push_back(8);
            x.own.push_back(9);
            x.hashed = {10, 11};
            x.given.v = {number{12}, number{i ? 13 : first}};
            x.one = 14;
            x.next = h[(i + 1) % n];
        }
        return h;
    }
}

// Objects that forms and getters make anew at each call: the reading into
// classes asks each once, at the place it stands for, and the comparisons
// after it are given the same objects. Counted: a call a number, by calls and
// by places. And the answers, where rings of them are past the bound and their
// hashes say nothing
TEST(GraphClasses, AGetterIsAskedOnceForTheClasses) {
    using namespace graph_classes_tests;
    static size_t calls;
    const mapper_view<int> anew([](const int& n) {
        ++calls;
        const tracked_ptr<made_anew> r = make_tracked<made_anew>();
        r->v = n;
        return r;
    });
    const mapper_view<number> from([](const number& n) {
        ++calls;
        const tracked_ptr<made_anew> r = make_tracked<made_anew>();
        r->v = n.v;
        return r;
    });
    const mapper_view<holder> view({{"l", &holder::l, anew}, {"s", &holder::s, anew}, {"m", &holder::m, anew}, {"o", &holder::o, anew},
                                    {"own", &holder::own, anew}, {"hashed", &holder::hashed, anew}, {"given", &holder::given, from},
                                    {"one", [](const holder& h) {
                                         ++calls;
                                         const tracked_ptr<made_anew> r = make_tracked<made_anew>();
                                         r->v = h.one;
                                         r->to = h.next;
                                         return r;
                                     }},
                                    {"next", &holder::next}});
    const auto a = holders(20, 13), b = holders(21, 13), c = holders(21, 15);
    using type = tracked_ptr<holder>;
    for (const bool places : {false, true}) {
        sgcl::encoding::detail::graph_walks_by_places = places;
        for (const auto* other : {&b, &c}) {
            sgcl::encoding::detail::GraphEqual e;
            e.lasting(&a[0], &(*other)[0], sgcl::detail::value_ops<type>());
            e.views.use(sgcl::encoding::detail::MapperAccess::call(view));
            calls = 0;
            e.part();
            EXPECT_EQ(calls, 41 * holder::Numbers) << places;
            EXPECT_EQ(e.same(&a[0], &(*other)[0], sgcl::detail::value_ops<type>()), other == &b) << places;
            EXPECT_EQ(calls, 41 * holder::Numbers) << places;
        }
        for (const unsigned bits : {64u, 0u}) {
            const few_bits cut(bits);
            EXPECT_TRUE(deep_equal(a[0], b[0], view)) << places << " " << bits;
            EXPECT_FALSE(deep_equal(a[0], c[0], view)) << places << " " << bits;
        }
        sgcl::encoding::detail::graph_walks_by_places = false;
    }
}

namespace graph_classes_tests {
    // Objects of a ring, each number of which a view, a value form or a range
    // of the program's gives in an object made at each call
    struct spoke;

    // (a range whose iterator makes the one object it gives)
    struct maker {
        int v = 0;

        using value_type = tracked_ptr<made_anew>;

        struct iterator {
            using value_type = tracked_ptr<made_anew>;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const maker* of = nullptr;

            const tracked_ptr<made_anew> operator*() const {
                ++made;
                const tracked_ptr<made_anew> m = make_tracked<made_anew>();
                m->v = of->v;
                return m;
            }
            iterator& operator++() {
                of = nullptr;
                return *this;
            }
            iterator operator++(int) {
                return iterator{std::exchange(of, nullptr)};
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.of == b.of;
            }
        };

        iterator begin() const {
            return iterator{this};
        }
        iterator end() const {
            return iterator{};
        }
        size_t size() const {
            return 1;
        }
        void push_back(const tracked_ptr<made_anew>&) {}
        void clear() {}

        static inline size_t made = 0;
    };

    struct spoke {
        number n;
        maker m;
        tracked_ptr<spoke> next;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("next", next);
        }
    };

    tracked_ptr<spoke> wheel(size_t n, int last = 0) {
        vector<tracked_ptr<spoke>> w;
        for (size_t i = 0; i < n; ++i) {
            w.push_back(make_tracked<spoke>());
        }
        for (size_t i = 0; i < n; ++i) {
            w[i]->next = w[(i + 1) % n];
        }
        w[n - 1]->n.v = w[n - 1]->m.v = last;
        return w[0];
    }
}

// Two rings of n and n + 1 objects, each with a number given in an object made
// at each call: every pair of the rings brings two objects of its own, so the
// pairs never pass the objects met, and n * (n + 1) of them were compared. The
// calls now: two for each pair until 256 objects were met again, n + 256 of
// them, and once for each object then; diff_fields' own pairs and the
// comparison it asks, as many. At n and 4n
TEST(GraphClasses, ObjectsMadeAtEachCallDoNotHideThePairs) {
    using namespace graph_classes_tests;
    size_t& calls = maker::made;
    auto anew = [&calls](int v) {
        ++calls;
        const tracked_ptr<made_anew> m = make_tracked<made_anew>();
        m->v = v;
        return m;
    };
    const mapper_view<number> form([anew](const number& n) { return anew(n.v); });
    const std::pair<const char*, mapper_view<spoke>> views[] = {
        {"a getter", {{"n", [anew](const spoke& s) { return anew(s.n.v); }}, {"next", &spoke::next}}},
        {"a getter, after the pointer", {{"next", &spoke::next}, {"n", [anew](const spoke& s) { return anew(s.n.v); }}}},
        {"a getter of a list", {{"n", [anew](const spoke& s) { return vector<tracked_ptr<made_anew>>{anew(s.n.v)}; }}, {"next", &spoke::next}}},
        {"a value form", {{"n", &spoke::n, form}, {"next", &spoke::next}}},
        {"a range", {{"m", &spoke::m}, {"next", &spoke::next}}},
    };
    for (const auto& [name, view] : views) {
        for (const size_t n : {size_t(100), size_t(400), size_t(1600)}) {
            const auto a = wheel(n), b = wheel(n + 1), c = wheel(n + 1, 1);
            const size_t most = 2 * (n + 256) + (2 * n + 1) + (2 * n + 1) / 2;
            auto asked = [&](const auto& f) {
                calls = 0;
                f();
                return calls;
            };
            EXPECT_LE(asked([&] { EXPECT_TRUE(deep_equal(a, b, view)); }), most) << name << " " << n;
            EXPECT_LE(asked([&] { EXPECT_FALSE(deep_equal(a, c, view)); }), most) << name << " " << n;
            EXPECT_LE(asked([&] { EXPECT_TRUE(diff_fields(a, b, view).empty()); }), 2 * most) << name << " " << n;
        }
    }
}

// Rings of n and of 2n whose pointers a getter gives, the ring's own objects:
// 2n pairs, below three an object, but the first ring's objects are met again
// n times. The comparison begins again at n + 256 pairs, once, and asks each
// object's getter once from there on: 2 * (n + 256) + 3n calls, for 4n, and
// from 4 096 pairs those of the first ring's reading, an object for 32 pairs
TEST(GraphClasses, OwnObjectsOfGettersBeginAgainOnce) {
    using namespace graph_classes_tests;
    size_t calls = 0;
    const mapper_view<spoke> view({{"n", [](const spoke& s) { return s.n.v; }}, {"next", [&calls](const spoke& s) { ++calls; return s.next; }}});
    for (const size_t n : {size_t(100), size_t(1000), size_t(4000)}) {
        const auto a = wheel(n), b = wheel(2 * n);
        calls = 0;
        EXPECT_TRUE(deep_equal(a, b, view));
        EXPECT_LE(calls, n < 256 ? 4 * n : 2 * (n + 256) + 3 * n + (n > 3840 ? (n + 256) / 32 : 0)) << n;
    }
}

namespace graph_classes_tests {
    // An object with a number, and its like in a set: a ring of one each, or a
    // tree of four
    struct bead {
        int v = 0;
        set<tracked_ptr<bead>> to;
        tracked_ptr<bead> none;
        bool twin = false;   // told to the getter alone

        void describe(field_list& f) {
            f.add("v", v);
            f.add("to", to);
            f.add("none", none);
        }
    };

    vector<tracked_ptr<bead>> beads(size_t n, bool tree) {
        vector<tracked_ptr<bead>> b;
        for (size_t i = 0; i < n; ++i) {
            b.push_back(make_tracked<bead>());
        }
        for (size_t i = 0; i < n; ++i) {
            if (!tree) {
                b[i]->to.insert(b[(i + 1) % n]);
                continue;
            }
            b[i]->v = 4 * i + 1 < n ? 0 : int(i);
            for (size_t j = 4 * i + 1; j < std::min(4 * i + 5, n); ++j) {
                b[i]->to.insert(b[j]);
            }
        }
        return b;
    }
}

// The same in the candidates of a set that fail: a set of a quarter of a
// ring's objects, or of all, against as many of another, all of one hash,
// where one object of each ring differs, so that a wrong candidate is found out
// only there. Each compares up to n pairs, each of them beside new objects the
// getter made, which lead to others: one, or a few, in one of the values the
// same given each time, so that a new one is met again itself. Getter calls,
// two a pair: the pairs come to 4 for each of the 2n objects over those that
// meet an object the first time, or the second where the new ones are met
// twice, and 512 more (with twenty the pairs that stand are past the objects
// of one value before); then the hashes read an object 5 times, and the
// comparison begun again once. Measured at most 37 n; with no bound on the candidates' pairs
// 333 n of 1 600, and where an object met twice counts as one met often 3 193 n
// at some orders (the elements' are their addresses', so more than one is
// tried); with the first value's objects alone counted the twenty do not end
TEST(GraphClasses, ObjectsMadeInFailedCandidatesDoNotHideThePairs) {
    using namespace graph_classes_tests;
    for (const size_t times : {size_t(1), size_t(2), size_t(20)}) {
        size_t calls = 0;
        const mapper_view<bead> view({{"v", [&calls, times](const bead& b) {
                                           ++calls;
                                           vector<tracked_ptr<made_anew>> r;
                                           for (size_t i = 0; i < times; ++i) {
                                               if (i && b.twin) {
                                                   r.push_back(r[0]);
                                                   continue;
                                               }
                                               const tracked_ptr<made_anew> m = make_tracked<made_anew>();
                                               m->v = b.v;
                                               m->to = make_tracked<holder>();
                                               r.push_back(m);
                                           }
                                           return r;
                                       }},
                                      {"to", &bead::to}});
        for (const size_t n : {size_t(100), size_t(400), size_t(1600)}) {
            for (int round = 0; round < (times == 20 ? 4 : 8) && n * times < 10'000; ++round) {
                const auto a = beads(n, false), b = beads(n, false);
                a[n - 1]->v = b[n - 1]->v = 1;
                set<tracked_ptr<bead>> x, y;
                for (size_t i = 0; i < n; ++i) {
                    (round & 2 ? a[i] : b[i])->twin = true;
                    if (round % 2 || i < n / 4) {
                        x.insert(a[i]);
                        y.insert(b[i]);
                    }
                }
                calls = 0;
                EXPECT_TRUE(deep_equal(x, y, view)) << n << " " << times;
                EXPECT_LE(calls, 2 * ((8 + 2 * std::min(times, size_t(2))) * n + 512) + 5 * 2 * n + 2 * n) << n << " " << times;
            }
        }
    }
}

namespace graph_classes_tests {
    // What a getter gives a bead in the one value and in the twin's: at each of
    // a list's places which new object stands there. The objects are equal all
    // of them, so the lists are too
    using places = std::function<std::vector<int>(bool twin)>;

    // The most getter calls of so many comparisons of two sets of all the objects of
    // two rings of n, one object of each ring different
    size_t calls_of_two_rings(size_t n, int rounds, const places& at, bool diff, size_t stop = SIZE_MAX) {
        size_t calls = 0, most = 0;
        const mapper_view<bead> view({{"v", [&](const bead& b) {
                                           if (++calls > stop) {
                                               throw std::runtime_error("stopped");
                                           }
                                           vector<tracked_ptr<made_anew>> objects, r;
                                           for (const int i : at(b.twin)) {
                                               while (objects.size() <= size_t(i)) {
                                                   const tracked_ptr<made_anew> m = make_tracked<made_anew>();
                                                   m->v = b.v;
                                                   m->to = make_tracked<holder>();
                                                   objects.push_back(m);
                                               }
                                               r.push_back(objects[size_t(i)]);
                                           }
                                           return r;
                                       }},
                                      {"to", &bead::to}});
        for (int round = 0; round < rounds; ++round) {
            const auto a = beads(n, false), b = beads(n, false);
            a[n - 1]->v = b[n - 1]->v = 1;
            set<tracked_ptr<bead>> x, y;
            for (size_t i = 0; i < n; ++i) {
                (round % 2 ? a[i] : b[i])->twin = true;
                x.insert(a[i]);
                y.insert(b[i]);
            }
            calls = 0;
            if (diff) {
                EXPECT_TRUE(diff_fields(x, y, view).empty()) << n;
            } else {
                EXPECT_TRUE(deep_equal(x, y, view)) << n;
            }
            most = std::max(most, calls);
        }
        return most;
    }

    // The bound of those calls where a bead's list of either value has d
    // objects. One reading of the first value meets 1 + 2d objects a bead (it,
    // and each of the list's with the one it leads to), and 40 pairs for each
    // are the most before the comparison begins again, or 5120; two beads with
    // the same v open 1 + 2d pairs at the least, so there are 40 n of those, at
    // two calls each, and 2n with the ring's other one. Beside them the hashes
    // of the sets' elements, 5 readings of an object of either value, the
    // reading, and what is asked once at each place of both after
    size_t most_calls(size_t n, size_t d) {
        return 2 * (std::max(40 * n, 5120 / (1 + 2 * d)) + 2 * n) + 10 * n + n + 2 * n;
    }
}

namespace graph_classes_tests {
    // New objects at 2k places of which the first k are one object in the one
    // value and the last k in the other, so that both meet a new one k times:
    // past 14 times the counting of the objects met says nothing; and d objects
    // at 32 places another way at each call
    void expect_pairs_bound(bool diff) {
        for (const int k : {1, 2, 16, 20, 24, 300}) {
            const places ends = [k](bool twin) {
                std::vector<int> r;
                int next = 1;
                for (int i = 0; i < 2 * k; ++i) {
                    r.push_back((i < k) != twin ? 0 : next++);
                }
                return r;
            };
            for (const size_t n : {size_t(100), size_t(400)}) {
                if (n * size_t(k) <= 30'000) {
                    const size_t bound = most_calls(n, size_t(k) + 1);
                    EXPECT_LE(calls_of_two_rings(n, n == 100 ? 8 : 2, ends, diff, 2 * bound), bound) << n << " " << k;
                }
            }
        }
        std::mt19937 random(1656);
        for (const int d : {1, 3, 8, 17, 32}) {
            const places other = [d, &random](bool) {
                std::vector<int> r;
                for (int i = 0; i < 32; ++i) {
                    r.push_back(i < d ? i : int(random() % unsigned(d)));
                }
                std::shuffle(r.begin(), r.end(), random);
                return r;
            };
            const size_t bound = most_calls(200, size_t(d));
            EXPECT_LE(calls_of_two_rings(200, 4, other, diff, 2 * bound), bound) << d;
        }
    }
}

// Whatever objects the getter gives, and however often each, the pairs of two
// sets stay below one bound (without it 199 n calls at 100 and 3 195 n at 1 600
// where the elements' order, their addresses', has them all tried)
TEST(GraphClasses, PairsAreBoundWhateverAGetterGives) {
    graph_classes_tests::expect_pairs_bound(false);
}

// And those of diff_fields' sets, the same comparison for the whole call
TEST(GraphClasses, PairsOfADiffsSetsAreBoundWhateverAGetterGives) {
    graph_classes_tests::expect_pairs_bound(true);
}

// The pairs diff_fields compares itself, field by field, under such getters:
// two rings of n and n + 1 plain pointers. Every object of the first value met
// again counts there, the ring's or a new one, so the objects are parted at 256
// of them, 287 before they are counted: two calls a pair until then, two
// readings of both values for the classes and what is compared by them
TEST(GraphClasses, PairsOfFieldsAreBoundWhateverAGetterGives) {
    using namespace graph_classes_tests;
    for (const int k : {1, 2, 16, 24, 300}) {
        size_t calls = 0;
        const mapper_view<spoke> view({{"n", [&calls, k](const spoke& s) {
                                            ++calls;
                                            vector<tracked_ptr<made_anew>> r;
                                            tracked_ptr<made_anew> one;
                                            for (int i = 0; i < 2 * k; ++i) {
                                                const bool same = (i < k) != (s.m.v != 0);
                                                tracked_ptr<made_anew> m = one;
                                                if (!same || !one) {
                                                    m = make_tracked<made_anew>();
                                                    m->v = s.n.v;
                                                    m->to = make_tracked<holder>();
                                                }
                                                if (same) {
                                                    one = m;
                                                }
                                                r.push_back(m);
                                            }
                                            return r;
                                        }},
                                       {"next", &spoke::next}});
        for (const size_t n : {size_t(100), size_t(400), size_t(1600)}) {
            if (n * size_t(k) > 40'000) {
                continue;
            }
            for (const bool twin : {false, true}) {
                const auto a = wheel(n), b = wheel(n + 1);
                tracked_ptr<spoke> s = twin ? a : b;
                for (size_t i = 0; i < n + !twin; ++i, s = s->next) {
                    s->m.v = 1;
                }
                calls = 0;
                EXPECT_TRUE(diff_fields(a, b, view).empty()) << n << " " << k;
                EXPECT_LE(calls, 2 * (n + 288) + 2 * (2 * n + 1)) << n << " " << k;
            }
        }
    }
}

// What the getter throws leaves the call wherever it comes, in the reading of
// the first value alone too
TEST(GraphClasses, WhatAGetterThrowsLeavesThePairsBound) {
    using namespace graph_classes_tests;
    const places ends = [](bool twin) {
        std::vector<int> r;
        for (int i = 0; i < 32; ++i) {
            r.push_back((i < 16) != twin ? 0 : i + 1);
        }
        return r;
    };
    for (const bool diff : {false, true}) {
        const size_t most = calls_of_two_rings(100, 4, ends, diff);
        for (size_t stop = 1; stop < 1000; stop += 61) {
            EXPECT_THROW(calls_of_two_rings(100, 1, ends, diff, stop), std::runtime_error) << stop;
        }
        for (size_t stop = 1000; stop < most; stop += 211) {   // (a comparison may end before, by the elements' order)
            try {
                calls_of_two_rings(100, 1, ends, diff, stop);
            } catch (const std::runtime_error& e) {
                EXPECT_STREQ(e.what(), "stopped");
            }
        }
    }
}

// The memory of that comparison, a bead of either value: 40 pairs for each of
// the 33 objects of the first value, 24 bytes a slot of a table 3/8 to 3/4 full
// with the one before it beside it, and both objects of each held, in a vector
// that doubles. The order of the elements' addresses decides when the
// comparison begins again, so eight are compared, one after the other, for the
// peak of the worst; measured 35 to 129 KB, and 0.65 to 0.93 MB allocated by
// the eight (2.2 and 3.4 MB without the bound, the peak growing 16 times where
// n grows 4)
TEST(GraphClasses, MemoryOfThePairsAGetterHides) {
    using namespace graph_classes_tests;
    struct two_sets {
        set<tracked_ptr<bead>> x, y;
    };
    auto make = [](size_t n) {
        vector<two_sets> all;
        for (int i = 0; i < 8; ++i) {
            two_sets s;
            const auto a = beads(n, false), b = beads(n, false);
            a[n - 1]->v = b[n - 1]->v = 1;
            for (size_t j = 0; j < n; ++j) {
                b[j]->twin = true;
                s.x.insert(a[j]);
                s.y.insert(b[j]);
            }
            all.push_back(s);
        }
        return all;
    };
    auto compare = [](const vector<two_sets>& all, const mapper_view<bead>& view) {
        bool same = true;
        for (const two_sets& s : all) {
            same &= deep_equal(s.x, s.y, view);
        }
        return same;
    };
    const mapper_view<bead> view({{"v", [](const bead& b) {
                                       vector<tracked_ptr<made_anew>> r;
                                       tracked_ptr<made_anew> one;
                                       for (int i = 0; i < 32; ++i) {
                                           const bool same = (i < 16) != b.twin;
                                           if (same && one) {
                                               r.push_back(one);
                                               continue;
                                           }
                                           const tracked_ptr<made_anew> m = make_tracked<made_anew>();
                                           m->v = b.v;
                                           m->to = make_tracked<holder>();
                                           r.push_back(m);
                                           if (same) {
                                               one = m;
                                           }
                                       }
                                       return r;
                                   }},
                                  {"to", &bead::to}});
    EXPECT_MEMORY_LINEAR(make, [&](const vector<two_sets>& all) { return compare(all, view); },
                         memory_linearity::Options{.n = 100, .max_ratio = 40, .peak_per_unit = 250'000, .allocated_per_unit = 2'000'000, .which = memory_linearity::memory::unmanaged, .repeats = 1});
}

// Two equal trees of sets of four, where an element is tried with several
// candidates, under a getter that gives a pointer (a null one): the objects
// met again are the candidates', and the comparison does not begin again.
// Two rings of n and 2n, of objects met again in pairs that stand, do
TEST(GraphClasses, CandidatesTriedDoNotBeginTheComparisonAgain) {
    using namespace graph_classes_tests;
    const mapper_view<bead> view({{"v", &bead::v}, {"to", &bead::to}, {"none", [](const bead& b) { return b.none; }}});
    auto begun_again = [&](const tracked_ptr<bead>& a, const tracked_ptr<bead>& b) {
        sgcl::encoding::detail::GraphEqual e;
        e.views.use(sgcl::encoding::detail::MapperAccess::call(view));
        EXPECT_TRUE(e.same(&a, &b, sgcl::detail::value_ops<tracked_ptr<bead>>()));
        return e.views.given != nullptr;
    };
    for (const size_t n : {size_t(341), size_t(1000)}) {   // (the pairs come to 2.7 an object of 3 at 1 365, by the addresses)
        for (const bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            EXPECT_FALSE(begun_again(beads(n, true)[0], beads(n, true)[0])) << n << " " << places;
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
    }
    EXPECT_TRUE(begun_again(beads(600, false)[0], beads(1200, false)[0]));
}

// A getter that makes a whole ring anew at each call, of n and of n + 1: their
// pairs are past the bound again once the objects are in classes, and the
// answer is theirs all the same, not their hashes', which the hook makes one
TEST(GraphClasses, RingsAGetterMakesAreCompared) {
    using namespace graph_classes_tests;
    static size_t calls;
    const mapper_view<woven> view({{"next", [](const woven& w) {
                                        if (w.next || !w.x) {
                                            return w.next;
                                        }
                                        ++calls;
                                        return ring_of(size_t(w.x), w.v);
                                    }},
                                   {"v", [](const woven& w) { return w.x ? 0 : w.v; }}});
    auto of = [](double n, int last) {
        const tracked_ptr<woven> w = make_tracked<woven>();
        w->x = n;
        w->v = last;
        return w;
    };
    for (const unsigned bits : {64u, 0u}) {
        const few_bits cut(bits);
        const auto a = of(40, 0), b = of(41, 0), c = of(41, 1);
        calls = 0;
        EXPECT_TRUE(deep_equal(a, b, view)) << bits;
        EXPECT_EQ(calls, 4u) << bits;   // by pairs, and for the classes
        EXPECT_FALSE(deep_equal(a, c, view)) << bits;
        // many comparisons of one call, as diff_fields makes them (not itself:
        // it would write a ring that is another at each step)
        using value = tracked_ptr<woven>;
        const vector<value> x{a, a, a}, y{b, c, b};
        sgcl::encoding::detail::GraphEqual e;
        e.lasting(&x, &y, sgcl::detail::value_ops<vector<value>>());
        e.views.use(sgcl::encoding::detail::MapperAccess::call(view));
        for (size_t i = 0; i < x.size(); ++i) {
            EXPECT_EQ(e.same(&x[i], &y[i], sgcl::detail::value_ops<value>()), i != 1) << bits << " " << i;
        }
        // values that a getter of the walk outside gave, which the classes of
        // the whole do not know: in classes of their own
        const value r = ring_of(40), q = ring_of(41), o = ring_of(41, 1);
        EXPECT_TRUE(e.same(&r, &q, sgcl::detail::value_ops<value>())) << bits;
        EXPECT_FALSE(e.same(&r, &o, sgcl::detail::value_ops<value>())) << bits;
        EXPECT_TRUE(e.same(&x[2], &y[2], sgcl::detail::value_ops<value>())) << bits;
    }
}

// n sets over one graph in cycles, one object of which differs: diff_fields
// parts the objects once, for all that both values reach, and each set is
// then compared by its elements' classes. Objects read by the whole diff's
// comparisons at n and at 4n, against their bound, the fields' 2 elements each
TEST(GraphClasses, ADiffPartsOnce) {
    using namespace graph_classes_tests;
    static size_t count, most;
    const mapper_view<woven> view({{"v", [](const woven& w) {
                                        if (++count > most) {
                                            throw std::runtime_error("more objects read than the bound");
                                        }
                                        return w.v;
                                    }},
                                   {"s", &woven::s}});
    size_t had = 0;
    for (const size_t n : {size_t(100), size_t(400)}) {
        const wovens a = weave(n, 5), b = weave(n, 5, SIZE_MAX, n - 1);
        vector<set<tracked_ptr<woven>>> x, y;
        for (size_t i = 0; i < n; ++i) {
            x.push_back({a[i], a[(i + 7) % n]});
            y.push_back({b[i], b[(i + 7) % n]});
        }
        sgcl::encoding::detail::GraphEqual e;
        using type = vector<set<tracked_ptr<woven>>>;
        e.lasting(&x, &y, sgcl::detail::value_ops<type>());
        e.views.use(sgcl::encoding::detail::MapperAccess::call(view));
        count = 0;
        most = graph_knots::most_reads_of(2 * n, 2 * n);
        size_t differ = 0;
        for (size_t i = 0; i < n; ++i) {
            differ += !e.same(&x[i], &y[i], sgcl::detail::value_ops<set<tracked_ptr<woven>>>());
        }
        EXPECT_GT(differ, 0u);
        if (had) {
            EXPECT_LE(count, 5 * had + 512);
        }
        had = count;
        most = SIZE_MAX;
        EXPECT_EQ(diff_fields(x, y, view).size(), differ);
    }
}

// An object both values reach, and one that only the first reaches in a class
// the second has no object of
TEST(GraphClasses, ObjectsOfBothValues) {
    using namespace graph_classes_tests;
    for (unsigned seed = 0; seed < 60; ++seed) {
        const wovens g = weave(40, seed), h = weave(40, seed), other = weave(40, seed, SIZE_MAX, seed % 40);
        // two values over one graph, and each into the other's
        vector<set<tracked_ptr<woven>>> x, y;
        for (size_t i = 0; i < 8; ++i) {
            x.push_back({g[i], h[i + 8]});
            y.push_back({i % 3 ? h[i] : other[i], g[i + 8]});
        }
        std::string expected, got;
        for (size_t i = 0; i < x.size(); ++i) {
            if (!deep_equal(x[i], y[i])) {
                expected += "/" + std::to_string(i) + "\n";
            }
        }
        for (const field_change& c : diff_fields(x, y)) {
            got += std::string(c.path.as_string_view()) + "\n";
        }
        ASSERT_EQ(got, expected) << seed;
        ASSERT_EQ(deep_equal(x, y), expected.empty()) << seed;
        const truth t(g, other), u(g, h);
        for (size_t i = 0; i < x.size(); ++i) {
            if (i % 3) {
                ASSERT_TRUE(deep_equal(x[i], y[i])) << seed;   // h is g's twin
            } else if (t.same(g[i], other[i])) {
                ASSERT_TRUE(deep_equal(x[i], y[i])) << seed;
            }
        }
    }
}

// The program's code that changes the objects once they are read, so that the
// comparison meets others than were parted: a ring without a class against one
// that has them passes the bound again, and the call ends
TEST(GraphClasses, ObjectsChangedPastTheBound) {
    using namespace graph_classes_tests;
    const tracked_ptr<woven> a = ring_of(40), b = ring_of(41, 1);
    a->v = 0;
    size_t made = 0;
    const mapper_view<woven> view({{"next", &woven::next}, {"v", [&](const woven& w) {
                                        if (w.v) {   // b's last, so read last of all
                                            a->next = ring_of(40);
                                            ++made;
                                        }
                                        return 0;
                                    }}});
    std::string what;
    try {
        (void)deep_equal(a, b, view);
    } catch (const std::logic_error& e) {
        what = e.what();
    }
    EXPECT_GT(made, 0u);
    EXPECT_EQ(what, "deep_equal: the values were changed by the program's code while they were compared");
}

namespace graph_classes_tests {
    // Two graphs of n objects of links in a set each, at random, the last
    // one's number apart
    struct two_graphs {
        wovens a, b;
    };

    two_graphs linked(size_t n, size_t links) {
        two_graphs g;
        for (wovens* w : {&g.a, &g.b}) {
            std::mt19937 r(7);
            for (size_t i = 0; i < n; ++i) {
                w->push_back(make_tracked<woven>());
            }
            for (const auto& x : *w) {
                while (x->s.size() < links) {
                    x->s.insert((*w)[r() % n]);
                }
            }
        }
        g.b[n - 1]->v = 1;
        return g;
    }
}

// The memory of a call that turns to classes, the pairs before it and the
// objects held included, for each object of two graphs of n: with 2 links an
// object, and with 34, so that 32 links more are told apart. Two objects a
// unit: the pairs opened first, at most 3.75 an object, 24 bytes a slot of a
// table 3/8 to 3/4 full (90 to 240 bytes), or the classes after them, 32 bytes
// a node, 56 an object for its parting and its place in the table, 28 a link,
// each vector up to twice that as it grows, and the elements of the sets in
// whose matches others lie; measured a unit, at most: 1 283 with 2 links and
// 3 758 with 34, which the order of the objects' addresses in a set moves
TEST(GraphClasses, MemoryByTheObjectAndTheLink) {
    using namespace graph_classes_tests;
    auto f = [](const two_graphs& g) { return deep_equal(g.a[0], g.b[0]); };
    EXPECT_MEMORY_LINEAR([](size_t n) { return linked(n, 2); }, f,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 1700, .allocated_per_unit = 2800, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return linked(n, 34); }, f,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 4500, .allocated_per_unit = 14000, .which = memory_linearity::memory::unmanaged});
}

// The memory a link where each object leads to all the others, so that every
// pair opened lies in the match of the one before: the elements of all those
// sets are held at once, 40 bytes each (both sets' places, what is taken, the
// hashes), in vectors that double, and then the classes' 28 bytes a link,
// doubled too; measured 39 a link
TEST(GraphClasses, MemoryOfNestedMatchesByTheLink) {
    using namespace graph_classes_tests;
    auto whole = [](size_t links) {
        two_graphs g;
        const size_t n = size_t(std::sqrt(double(links / 2)));
        for (wovens* w : {&g.a, &g.b}) {
            for (size_t i = 0; i < n; ++i) {
                w->push_back(make_tracked<woven>());
            }
            for (const auto& x : *w) {
                for (const auto& y : *w) {
                    x->s.insert(y);
                }
            }
        }
        return g;
    };
    auto f = [](const two_graphs& g) { return deep_equal(g.a[0], g.b[0]); };
    EXPECT_MEMORY_LINEAR(whole, f,
                         memory_linearity::Options{.n = 2 * 100 * 100, .peak_per_unit = 60, .allocated_per_unit = 150, .which = memory_linearity::memory::unmanaged});
}

namespace graph_classes_tests {
    template<class C>
    struct numbered {
        tracked_ptr<woven> ring;
        C numbers;

        void describe(field_list& f) {
            f.add("ring", ring);
            f.add("numbers", numbers);
        }
    };

    template<class C>
    void memory_of_forms(double peak, double allocated) {
        const mapper_view<int> half([](const int& n) { return n / 2; });
        const mapper_view<numbered<C>> view({{"ring", &numbered<C>::ring}, {"numbers", &numbered<C>::numbers, half}});
        auto make = [](size_t n) {
            std::pair<numbered<C>, numbered<C>> v;
            v.first.ring = ring_of(40);
            v.second.ring = ring_of(41);
            for (size_t i = 0; i < n; ++i) {
                v.first.numbers.push_back(int(i));
                v.second.numbers.push_back(int(i));
            }
            return v;
        };
        EXPECT_MEMORY_LINEAR(make, [&](const auto& v) { return deep_equal(v.first, v.second, view); },
                             memory_linearity::Options{.n = 12'500, .peak_per_unit = peak, .allocated_per_unit = allocated, .which = memory_linearity::memory::unmanaged});
    }
}

// The memory of what forms gave, kept from the parting on: n numbers of a
// vector, and of a list, whose elements have no place a form can be asked at
// twice, so are copied once, beside two rings that turn the call. A unit is
// two values: each a slot of 32 bytes in a table at most three quarters full
// (85 bytes where it has just grown, 43 of the one before beside them: n is
// such a place), the value given and its place among the objects held, and for
// the list the element's copy and its place; measured 348 and 416 a unit
TEST(GraphClasses, MemoryOfWhatFormsGave) {
    using namespace graph_classes_tests;
    memory_of_forms<vector<int>>(450, 650);
    memory_of_forms<std::list<int>>(550, 1000);
}

// The memory of deep_hash over a map whose keys' texts are the program's, by
// the entry: 32 bytes and 8 to 16 of a table, both sized once from the map's
// count, and its characters in a buffer that doubles, until the map is hashed;
// measured 58 an entry, of 10.5 of the table
TEST(GraphClasses, MemoryOfAMapsKeyTexts) {
    auto map_of = [](size_t n) {
        map<graph_knots::label, int, graph_knots::label::hash> m;
        for (size_t i = 0; i < n; ++i) {
            m[graph_knots::label{int(2 * i)}] = 1;
        }
        return m;
    };
    EXPECT_MEMORY_LINEAR(map_of, [](const auto& m) { return sgcl::encoding::deep_hash(m); },
                         memory_linearity::Options{.n = 12'500, .peak_per_unit = 90, .allocated_per_unit = 110, .which = memory_linearity::memory::unmanaged});
}

namespace graph_classes_tests {
    // A map of the program's, whose size no tool asks
    struct own_map {
        using key_type = half;
        using mapped_type = map<half, int, half::hash>;
        using value_type = std::pair<const half, mapped_type>;

        sorted_map<half, mapped_type> m;

        auto begin() const {
            return m.begin();
        }
        auto end() const {
            return m.end();
        }
        auto begin() {
            return m.begin();
        }
        auto end() {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        void clear() {
            m.clear();
        }
        mapped_type& operator[](const half& k) {
            return m[k];
        }
        auto find(const half& k) const {
            return m.find(k);
        }
        auto find(const half& k) {
            return m.find(k);
        }
    };
}

// And of maps in a map of the program's, by the inner map, of 17 entries each,
// so that each has a table: the outer one's entries grow between them, and
// where the buffer grew by what each inner map needs, every one of them copied
// it whole (168 KB an inner map at 10 000, 1 684 MB in all). Measured 330
// allocated and 95 held a map: its table, and the outer map's entries
TEST(GraphClasses, MemoryOfNestedMapsKeyTexts) {
    using namespace graph_classes_tests;
    auto maps_in_one = [](size_t n) {
        own_map m;
        for (size_t i = 0; i < n; ++i) {
            auto& inner = m[half{int(2 * i)}];
            for (int k = 0; k < 17; ++k) {
                inner[half{2 * k}] = k;
            }
        }
        return m;
    };
    EXPECT_MEMORY_LINEAR(maps_in_one, [](const auto& m) { return sgcl::encoding::deep_hash(m); },
                         memory_linearity::Options{.n = 2'500, .peak_per_unit = 200, .allocated_per_unit = 400, .which = memory_linearity::memory::unmanaged});
}

// Of maps of a few such keys nothing is allocated, a map: their texts lie in
// the hash itself, numbered there (before, 2.2 allocations a map of these and
// 816 bytes)
TEST(GraphClasses, SmallMapsKeyTextsAllocateNothing) {
    auto maps_of = [](size_t n) {
        vector<map<graph_knots::label, int, graph_knots::label::hash>> v;
        for (size_t i = 0; i < n; ++i) {
            v.emplace_back();
            for (int k = 0; k < 1 + int(i % 16); ++k) {
                v.back()[graph_knots::label{2 * k}] = k;
            }
        }
        return v;
    };
    EXPECT_MEMORY_LINEAR(maps_of, [](const auto& v) { return sgcl::encoding::deep_hash(v); },
                         memory_linearity::Options{.n = 5'000, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged});
}

// A chain of sets as deep as it has objects, each leading back to the first:
// read, parted and checked on a small stack
TEST(GraphClasses, ADeepGraphOnASmallStack) {
    using namespace graph_classes_tests;
    auto chain = [](size_t n, int last) {
        wovens w;
        for (size_t i = 0; i < n; ++i) {
            w.push_back(make_tracked<woven>());
        }
        for (size_t i = 0; i < n; ++i) {
            w[i]->s.insert(w[0]);
            w[i]->s.insert(w[(i + 1) % n]);
            w[i]->s.insert(w[(i + 2) % n]);
        }
        w[n - 1]->v = last;
        return w;
    };
    const size_t n = 20'000;
    const wovens a = chain(n, 1), same = chain(n, 1), b = chain(n, 2);
    bool answers[2] = {false, true};
    small_stack::on_stack([&] {
        answers[0] = deep_equal(a[0], same[0]);
        answers[1] = deep_equal(a[0], b[0]);
    }, small_stack::SanitizerFactor * 128 * 1024);
    EXPECT_TRUE(answers[0]);
    EXPECT_FALSE(answers[1]);
}

// The objects a table of pairs holds, as the walk weighs them: never more than
// there are, and at least three quarters; of one pair's two perhaps one, as
// they share a bit of the 64 at one order of addresses in 64 (the walk weighs
// from 256 pairs)
TEST(GraphClasses, ObjectsOfAPairTable) {
    for (const size_t n : {size_t(1), size_t(50), size_t(1000), size_t(20'000)}) {
        std::vector<int> x(n), y(n);
        for (const size_t each : {size_t(1), size_t(4)}) {
            sgcl::encoding::detail::GraphPairTable t;
            for (size_t i = 0; i < n; ++i) {
                for (size_t j = 0; j < each; ++j) {
                    bool fresh;
                    (void)t.emplace(&x[i], &y[(i + j) % n], 0, 0, fresh);
                }
            }
            EXPECT_LE(t.objects(), 2 * n) << n;
            EXPECT_GE(t.objects() * 4, n == 1 ? 4 : 2 * n * 3) << n;
        }
    }
    // The same wherever the two values' objects lie: addresses of the test's
    // own with nothing behind them, two runs of objects at one distance, the
    // second beginning at each of 400 pages of 64 KB past the first's. With
    // one multiplication for a hash the runs fell on one another at some (at
    // 127 pages, 1 000 objects 96 bytes apart: 0.29 of them counted)
    for (const size_t apart : {size_t(16), size_t(32), size_t(48), size_t(64), size_t(96)}) {
        for (const size_t n : {size_t(300), size_t(1000), size_t(4000)}) {
            for (size_t page = 1; page <= 400; ++page) {
                const uintptr_t x = 0x100000000, y = x + 65536 * (n * apart / 65536 + page);
                sgcl::encoding::detail::GraphPairTable t;
                for (size_t i = 0; i < n; ++i) {
                    bool fresh;
                    (void)t.emplace(reinterpret_cast<const void*>(x + i * apart), reinterpret_cast<const void*>(y + i * apart), 0, 0, fresh);
                }
                ASSERT_LE(t.objects(), 2 * n) << n << " objects " << apart << " apart, page " << page;
                ASSERT_GE(t.objects() * 4, 2 * n * 3) << n << " objects " << apart << " apart, page " << page;
            }
        }
    }
}

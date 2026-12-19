//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// diff_fields' two texts of a change (DESIGN 1655): debug_string's text of
// the value, marks and all, numbered from #1 in each; the characters of the
// objects the texts of one side write again bounded (65536 more than those
// written a first time), a reference to the earlier change past it; and the
// work of one call linear in the objects, the comparisons of values compared
// whole (a set, a pair, a tuple) included. On 5423c4ce3 a text had no marks:
// an object was written at every way that led to it, 2^n characters for n
// objects of two pointers each to the next, and a pair of objects was
// compared again by every field that reached it.
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/common.h>
#include <tests/types.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/graph.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace diff_texts {
    using sgcl::mapper_view;
    using sgcl::vector;

    struct node {
        int32_t n = 0;
        tracked_ptr<node> l, r;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("l", l);
            f.add("r", r);
        }
    };
    using ptr = tracked_ptr<node>;

    template<class T>
    struct values {
        vector<T> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    ptr made(int n, ptr l = {}, ptr r = {}) {
        ptr x = make_tracked<node>();
        x->n = n;
        x->l = l;
        x->r = r;
        return x;
    }

    // n objects, each leading to the next by l, and by r too where twice
    ptr chain(int n, bool twice = false) {
        ptr at;
        for (int i = 0; i < n; ++i) {
            at = made(i, at, twice ? at : ptr());
        }
        return at;
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // what a view's getter counts: the objects read
    long reads = 0;

    mapper_view<node> counting() {
        return mapper_view<node>({{"n", [](const node& x) { ++reads; return x.n; }}, {"l", &node::l}, {"r", &node::r}});
    }

    struct work {
        size_t changes = 0;
        size_t characters = 0;
        long objects = 0;
    };

    template<class T>
    work work_of(const T& a, const T& b) {
        const auto view = counting();
        reads = 0;
        work w;
        for (const auto& c : diff_fields(a, b, view)) {
            ++w.changes;
            w.characters += c.before.size() + c.after.size();
        }
        w.objects = reads;
        return w;
    }

    // Every element's text against debug_string of it: added (after) and
    // taken out (before), both ways of the walk, with a view and without
    template<class T>
    void as_debug_string(const vector<T>& v) {
        const values<T> none, all{v};
        const mapper_view<node> doubled({{"n", [](const node& x) { return x.n * 2; }}, {"r", &node::r}, {"l", &node::l}});
        for (bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            const auto added = diff_fields(none, all);
            const auto taken = diff_fields(all, none);
            const auto viewed = diff_fields(none, all, doubled);
            ASSERT_EQ(added.size(), v.size());
            ASSERT_EQ(taken.size(), v.size());
            ASSERT_EQ(viewed.size(), v.size());
            for (size_t i = 0; i < v.size(); ++i) {
                EXPECT_EQ(text(added[i].before), "(none)");
                EXPECT_EQ(text(added[i].after), text(debug_string(v[i])));
                EXPECT_EQ(text(taken[i].before), text(debug_string(v[i])));
                EXPECT_EQ(text(taken[i].after), "(none)");
                EXPECT_EQ(text(viewed[i].after), text(debug_string(v[i], doubled)));
            }
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
    }
}

TEST(DiffTexts, MarksNumberedInEachText) {
    using namespace diff_texts;
    const ptr shared = made(1);
    const ptr ring = made(2);
    ring->l = ring;
    const values<ptr> a{{ptr(), ptr(), ptr()}};
    const values<ptr> b{{made(0, shared, shared), ring, made(3, shared, ring)}};
    const auto d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 3u);
    EXPECT_EQ(text(d[0].before), "null");
    EXPECT_EQ(text(d[0].after), "{n: 0, l: #1={n: 1, l: null, r: null}, r: #1#}");
    EXPECT_EQ(text(d[1].after), "#1={n: 2, l: #1#, r: null}");
    // an object met once in a text has no mark there
    EXPECT_EQ(text(d[2].after), "{n: 3, l: {n: 1, l: null, r: null}, r: #1={n: 2, l: #1#, r: null}}");
}

TEST(DiffTexts, AreDebugStrings) {
    using namespace diff_texts;
    const ptr shared = made(1, made(5));
    ptr ring = made(2);
    ring->l = made(3, ring, shared);
    as_debug_string(vector<ptr>{shared, ring, ptr(), chain(6, true), shared});
    as_debug_string(vector<node>{*shared, *ring, *chain(4, true)});
    as_debug_string(vector<set<ptr>>{set<ptr>{ring}, set<ptr>{}, set<ptr>{shared}});
    as_debug_string(vector<map<string, ptr>>{{{"a", shared}, {"b", shared}}, {{"c", ring}}});
    as_debug_string(vector<std::pair<ptr, ptr>>{{shared, ring}, {shared, shared}});
    as_debug_string(vector<optional<ptr>>{shared, nullopt, ring});
    as_debug_string(vector<vector<ptr>>{{shared, shared}, {ring, ring->l}});
    using either = variant<int32_t, ptr>;
    as_debug_string(vector<either>{either(int32_t(4)), either(ring)});
    as_debug_string(vector<int32_t>{1, 2, 3});
}

// A set is compared, and written, whole: both its texts
TEST(DiffTexts, BothTextsOfASet) {
    using namespace diff_texts;
    const ptr leaf = made(9);
    const values<set<ptr>> a{{set<ptr>{made(1, leaf, leaf)}}};
    const values<set<ptr>> b{{set<ptr>{made(2, leaf, leaf)}}};
    const auto d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(text(d[0].before), "[{n: 1, l: #1={n: 9, l: null, r: null}, r: #1#}]");
    EXPECT_EQ(text(d[0].after), "[{n: 2, l: #1={n: 9, l: null, r: null}, r: #1#}]");
}

// n and 4n: characters and objects read at most 5 times (4, and the digits
// of the numbers), where 2^n or n^2 gives 16 and more
TEST(DiffTexts, LinearInASharedGraph) {
    using namespace diff_texts;
    auto at = [](int n) {
        const values<ptr> a;
        const values<ptr> b{{chain(n, true)}};
        return work_of(a, b);
    };
    // 20 objects first: 462 characters, 20 971 504 before DESIGN 1655
    const work small = at(20);
    ASSERT_LE(small.characters, 20u * 40);
    const work x = at(250), y = at(1000);
    EXPECT_EQ(x.objects, 2 * 250);   // counted, then written
    EXPECT_EQ(y.objects, 2 * 1000);
    EXPECT_LE(y.characters, 5 * x.characters);
}

TEST(DiffTexts, LinearOverManyChanges) {
    using namespace diff_texts;
    auto at = [](int n) {
        values<ptr> a, b;
        for (int i = 0; i < n; ++i) {
            a.v.push_back(made(i));
            b.v.push_back(made(-1 - i));
        }
        return work_of(a, b);
    };
    const work x = at(250), y = at(1000);
    EXPECT_EQ(x.changes, 250u);
    EXPECT_EQ(y.changes, 1000u);
    EXPECT_EQ(y.objects, 4 * x.objects);
    EXPECT_LE(y.characters, 5 * x.characters);
}

// One object of many objects, or of one long text, under n changed fields:
// the first texts whole, then references; the sum at most twice what is
// written a first time, the 65536 characters, and the references (a path
// of at most 128 characters and 4 signs each)
namespace diff_texts {
    struct book {
        string t;

        void describe(field_list& f) {
            f.add("t", t);
        }
    };

    template<class T>
    void bounded(const tracked_ptr<T>& big, int n) {
        values<tracked_ptr<T>> a, b;
        for (int i = 0; i < n; ++i) {
            a.v.push_back(nullptr);
            b.v.push_back(big);
        }
        const std::string whole = text(debug_string(big));
        for (bool added : {true, false}) {
            const auto d = added ? diff_fields(a, b) : diff_fields(b, a);
            ASSERT_EQ(d.size(), size_t(n));
            size_t sum = 0, wholes = 0;
            for (const auto& c : d) {
                const std::string t = text(added ? c.after : c.before);
                sum += t.size();
                if (t == whole) {
                    ++wholes;
                } else {
                    EXPECT_EQ(t, "#(/v/0)#") << text(c.path);   // the first change, where it is whole
                }
            }
            EXPECT_EQ(text(added ? d[0].after : d[0].before), whole);
            EXPECT_EQ(wholes, std::min(size_t(n), 1 + (65536 + whole.size()) / whole.size()));
            EXPECT_LE(sum, 2 * whole.size() + 65536 + size_t(n) * 132);
        }
    }
}

TEST(DiffTexts, ReferencesPastTheBound) {
    using namespace diff_texts;
    bounded(chain(400), 400);
    const tracked_ptr<book> b = make_tracked<book>();
    b->t = string(std::string(100'000, 'x'));
    bounded(b, 300);
    b->t = "short";
    bounded(b, 300);   // under the bound: whole in each, as debug_string has it

    // the count past the bound does not go into what is written by
    // references: 400 objects under 400 and 1600 fields
    auto at = [](int n) {
        values<ptr> x, y;
        const ptr big = chain(400);
        for (int i = 0; i < n; ++i) {
            x.v.push_back(nullptr);
            y.v.push_back(big);
        }
        return work_of(x, y);
    };
    const work x = at(400), y = at(1600);
    EXPECT_EQ(x.objects, y.objects);
}

// The two sides apart: before's texts refer to befores, after's to afters
TEST(DiffTexts, ReferencesOfEachSide) {
    using namespace diff_texts;
    const tracked_ptr<book> x = make_tracked<book>(), y = make_tracked<book>();
    x->t = string(std::string(70'000, 'x'));
    y->t = string(std::string(70'000, 'y'));
    using P = std::pair<tracked_ptr<book>, int32_t>;
    values<P> a, b;
    for (int i = 0; i < 5; ++i) {
        a.v.push_back(P(i ? x : nullptr, i));
        b.v.push_back(P(i > 1 ? y : nullptr, i));
    }
    b.v[0].second = 7;
    const auto d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 5u);
    const std::string bx = "{t: \"" + std::string(70'000, 'x') + "\"}", by = "{t: \"" + std::string(70'000, 'y') + "\"}";
    EXPECT_EQ(text(d[1].before), "(" + bx + ", 1)");
    EXPECT_EQ(text(d[2].before), "(" + bx + ", 2)");   // written again once: within the bound
    EXPECT_EQ(text(d[3].before), "(#(/v/1)#, 3)");
    EXPECT_EQ(text(d[4].before), "(#(/v/1)#, 4)");
    EXPECT_EQ(text(d[2].after), "(" + by + ", 2)");
    EXPECT_EQ(text(d[3].after), "(" + by + ", 3)");
    EXPECT_EQ(text(d[4].after), "(#(/v/2)#, 4)");
}

// A change far down: its path is longer than the 128 characters a reference
// takes, which names it by its place among the changes
TEST(DiffTexts, AReferenceToALongPath) {
    using namespace diff_texts;
    ptr x = made(0), y = made(0);
    ptr a = x, b = y;
    for (int i = 0; i < 100; ++i) {
        a->l = made(0);
        b->l = made(0);
        a = a->l;
        b = b->l;
    }
    const ptr big = chain(3000);
    b->l = big;
    b->r = big;
    a = x, b = y;
    for (int i = 0; i < 6; ++i, a = a->l, b = b->l) {
        b->r = big;
    }
    const auto d = diff_fields(values<ptr>{{x}}, values<ptr>{{y}});
    ASSERT_EQ(d.size(), 8u);
    EXPECT_EQ(text(d[0].after), text(debug_string(big)));
    EXPECT_GT(d[0].path.size(), 200u);
    EXPECT_EQ(text(d.back().after), "#(change 0)#");
}

// A value compared whole (a set, a pair) that reaches objects another one
// reached: each pair of objects compared once a call, whatever the answer
TEST(DiffTexts, ObjectsComparedOnceACall) {
    using namespace diff_texts;
    auto equal_at = [](int n) {
        const ptr x = chain(n), y = chain(n);
        values<set<ptr>> a, b;
        values<std::pair<ptr, ptr>> c, e;
        for (int i = 0; i < n; ++i) {
            a.v.push_back(set<ptr>{x});
            b.v.push_back(set<ptr>{y});
            c.v.push_back({made(1), x});
            e.v.push_back({made(1), y});
        }
        const work s = work_of(a, b), p = work_of(c, e);
        EXPECT_EQ(s.changes + p.changes, 0u);
        return s.objects + p.objects;
    };
    EXPECT_EQ(equal_at(100), 600);   // 2 x 100, and 2 x 100 for the pair with 2 x 100 of its own; n^2 before
    EXPECT_EQ(equal_at(400), 2400);
    // a difference behind them all, or beside them: the texts are bounded
    // apart (ReferencesPastTheBound), so what grows with n is the comparison
    auto unequal_at = [](int n, bool beside) {
        const ptr x = chain(800), y = chain(800);
        ptr last = y;
        while (last->l) {
            last = last->l;
        }
        last->n = beside ? last->n : -1;
        values<std::pair<ptr, ptr>> c, e;
        for (int i = 0; i < n; ++i) {
            c.v.push_back({made(1), x});
            e.v.push_back({made(beside ? 2 : 1), y});
        }
        return work_of(c, e).objects;
    };
    for (bool beside : {false, true}) {
        // 800 more fields read the few objects of their own (compared 2,
        // each side's counted and written 4) and, a side, at most two again:
        // the count that finds the bound passed, and begins anew; not the
        // 800 they share
        EXPECT_LE(unequal_at(1000, beside) - unequal_at(200, beside), 800 * 10) << beside;
    }
}

// Sets of many elements are matched by their elements' hashes: an object
// that n of them share is hashed once a call, by deep_equal and diff_fields
TEST(DiffTexts, ObjectsHashedOnceACall) {
    using namespace diff_texts;
    auto reads_at = [](int n, bool diff) {
        const ptr x = chain(n), y = chain(n);
        values<set<ptr>> a, b;
        for (int i = 0; i < n; ++i) {
            set<ptr> s, t;
            for (int k = 0; k < 20; ++k) {
                s.insert(made(k, x));
                t.insert(made(k, y));
            }
            a.v.push_back(s);
            b.v.push_back(t);
        }
        const auto view = counting();
        reads = 0;
        EXPECT_TRUE(diff ? diff_fields(a, b, view).empty() : deep_equal(a, b, view));
        return reads;
    };
    for (bool diff : {false, true}) {
        // 40 objects a set of their own read twice (hashed, compared), and
        // the 2 x n shared hashed and compared once: 4 n; n^2 before
        EXPECT_LE(reads_at(50, diff), 50 * 84) << diff;
        EXPECT_LE(reads_at(200, diff), 200 * 84) << diff;
    }
}

// What a comparison settled is kept for the next, and nothing else: a pair
// taken as equal while another is still open above it (a cycle) is not
TEST(DiffTexts, ADifferenceBehindABackEdge) {
    using namespace diff_texts;
    // top -> mid -> top, and top -> end where the difference lies: mid's
    // pair is compared equal under top's, before end's is reached
    auto ring = [](int end) {
        const ptr top = made(1), mid = made(2);
        mid->l = top;
        top->l = made(end);
        top->r = mid;
        return top;
    };
    const ptr x = ring(5), y = ring(6);
    using P = std::pair<ptr, int32_t>;
    for (bool turned : {false, true}) {
        if (turned) {
            std::swap(x->l, x->r);
            std::swap(y->l, y->r);
        }
        const ptr mx = turned ? x->l : x->r, my = turned ? y->l : y->r;
        const values<P> a{{P(x, 0), P(mx, 0), P(x, 0), P(mx, 0)}}, b{{P(y, 0), P(my, 0), P(y, 0), P(my, 0)}};
        EXPECT_EQ(diff_fields(a, b).size(), 4u);
        const values<set<ptr>> s{{set<ptr>{x}, set<ptr>{mx}}}, t{{set<ptr>{y}, set<ptr>{my}}};
        EXPECT_EQ(diff_fields(s, t).size(), 2u);
    }
}

// The same over graphs at random, against deep_equal of each value alone:
// objects by twos, the second a copy whose numbers and edges differ rarely
TEST(DiffTexts, EachAnswerIsDeepEquals) {
    using namespace diff_texts;
    std::mt19937 rng(1655);
    int equal = 0, unequal = 0;
    for (int round = 0; round < 3000; ++round) {
        const int n = 2 + int(rng() % 7);
        std::vector<int> links(size_t(n) * 2), numbers(size_t(n), 0);
        for (int& l : links) {
            l = int(rng() % unsigned(n + 1)) - 1;
        }
        auto graph = [&](int changed, int other) {
            vector<ptr> all;
            for (int i = 0; i < n; ++i) {
                all.push_back(made(i == changed ? 1 : 0));
            }
            for (int i = 0; i < 2 * n; ++i) {
                const int to = i == other ? int(rng() % unsigned(n + 1)) - 1 : links[size_t(i)];
                (i % 2 ? all[size_t(i / 2)]->r : all[size_t(i / 2)]->l) = to < 0 ? ptr() : all[size_t(to)];
            }
            return all;
        };
        const vector<ptr> x = graph(-1, -1);
        const vector<ptr> y = graph(rng() % 2 ? int(rng() % unsigned(n)) : -1, rng() % 3 ? -1 : int(rng() % unsigned(2 * n)));
        auto each = [&](auto of) {
            using T = decltype(of(x, 0, 0));
            values<T> a, b;
            for (int i = 0; i < 6; ++i) {
                const size_t p = rng() % size_t(n), q = rng() % size_t(n);
                a.v.push_back(of(x, p, q));
                b.v.push_back(of(y, p, q));
            }
            std::vector<std::string> want, got;
            for (size_t i = 0; i < a.v.size(); ++i) {
                if (deep_equal(a.v[i], b.v[i])) {
                    ++equal;
                } else {
                    ++unequal;
                    want.push_back("/v/" + std::to_string(i));
                }
            }
            for (const auto& c : diff_fields(a, b)) {
                got.push_back(text(c.path));
            }
            EXPECT_EQ(got, want) << "round " << round;
        };
        each([](const vector<ptr>& v, size_t p, size_t q) { return std::pair<ptr, ptr>(v[p], v[q]); });
        each([](const vector<ptr>& v, size_t p, size_t q) { return set<ptr>{v[p], v[q]}; });
        each([](const vector<ptr>& v, size_t p, size_t q) { return std::pair<set<ptr>, ptr>(set<ptr>{v[p], v[q]}, v[q]); });
    }
    EXPECT_GT(equal, 10'000);
    EXPECT_GT(unequal, 10'000);
}

// An object whose text is all another's counts one all the same: a chain
// under the form "the next object" is walked again by each change that
// reaches it only while the sum stands. Each of the objects once and at most
// 65 536 again, each by the count and by the text: 2 * (65 536 + 2 * n)
// getters run, and the null at the end of each of the n texts
TEST(DiffTexts, AnObjectThatIsAllAnothers) {
    using namespace diff_texts;
    static size_t runs;
    const mapper_view<node> next([](const node& x) {
        ++runs;
        return x.l;
    });
    for (const int n : {100, 400}) {
        ptr at;
        for (int i = 0; i < n; ++i) {
            const ptr x = made(i);
            x->l = at;
            at = x;
        }
        values<ptr> none, all;
        for (int i = 0; i < n; ++i) {
            none.v.push_back({});
            all.v.push_back(at);
        }
        runs = 0;
        EXPECT_EQ(diff_fields(none, all, next).size(), size_t(n));
        EXPECT_LE(runs, 2 * (65'536 + 3 * size_t(n)));
    }
}

// A ring of 20 000 objects written on 128 KB of stack
TEST(DiffTexts, ARingOnASmallStack) {
    using namespace diff_texts;
    size_t size = 0;
    small_stack::on_stack([&] {
        const ptr first = made(0);
        ptr at = first;
        for (int i = 1; i < 20'000; ++i) {
            at->l = made(i);
            at = at->l;
        }
        at->l = first;
        const values<ptr> a, b{{first}};
        const auto d = diff_fields(a, b);
        size = d.size() == 1 && d[0].after == debug_string(first) ? d[0].after.size() : 0;
    }, 128 * 1024);
    EXPECT_GT(size, 20'000u * 20);
}

// The memory of a call over n objects of two pointers each to the next,
// against debug_string of the same value in the same run. An object takes
// more than there: a frame of its own in the walk (at most 112 bytes, in
// blocks doubled: 224), its place in the table of the objects written (4
// bytes a slot, at least three eighths full: 11, and the smaller tables
// before it together as much: below 24), what it holds there (24 bytes, in a
// vector doubled, all its blocks together: 72), and the change's string
// beside the text (at most 40 characters an object here): 360 bytes
TEST(DiffTexts, MemoryOfASharedGraph) {
    using namespace diff_texts;
    const values<ptr> none;
    auto f = [&](const values<ptr>& b) { return size_t(diff_fields(none, b)[0].after.size()); };
    // 20 objects first: 20 MB of characters before DESIGN 1655
    ASSERT_LE(f(values<ptr>{{chain(20, true)}}), 20u * 40);
    if (!memory_meter::managed_counted || !memory_meter::bounds_checked) {
        GTEST_SKIP() << "managed bytes are counted in Debug builds only";
    }
    auto text_of_objects = [](int n) {
        const values<ptr> b{{chain(n, true)}};
        size_t s = debug_string(b).size();   // what a process makes once
        memory_meter m;
        s += debug_string(b).size();
        m.stop();
        memory_linearity::keep(&s);
        return double(m.managed().allocated_bytes + m.unmanaged().allocated_bytes);
    };
    const double control = (text_of_objects(4000) - text_of_objects(1000)) / 3000;
    std::printf("debug_string of objects of two pointers: %.1f B an object\n", control);
    EXPECT_MEMORY_LINEAR([](size_t n) { return values<ptr>{{chain(int(n), true)}}; }, f,
                         memory_linearity::Options{.peak_per_unit = control + 360, .allocated_per_unit = control + 360});
}

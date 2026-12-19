//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// variant: std::variant's interface, the tracked pointers kept apart from
// the data, so that the collector keeps following them.
#include <tests/types.h>

#include <compare>
#include <string>
#include <variant>

namespace {
    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        inline static sgcl::atomic<int> alive = {0};
    };

    struct Pair {
        tracked_ptr<Node> node;
        int count;
    };

    using Value = variant<int, tracked_ptr<Node>, weak_ptr<Node>, Pair, double, std::string>;

    // A managed object holding a variant next to some data: what
    // std::variant would get wrong, the pointer sharing its word with the
    // ints of other objects
    struct Holder {
        Value value;
        tracked_ptr<Holder> next;
    };
}

TEST(Variant_Tests, TheAlternativesAreLaidOutApart) {
    using V = variant<int, tracked_ptr<Node>, weak_ptr<Node>>;
    static_assert(sizeof(V) == 16);         // one pointer word, the int, the index
    static_assert(variant_size_v<Value> == 6);
    static_assert(std::variant_size_v<Value> == 6);
    static_assert(std::is_same_v<variant_alternative_t<1, Value>, tracked_ptr<Node>>);
    static_assert(std::is_same_v<std::variant_alternative_t<3, const Value>, const Pair>);
    static_assert(detail::MayContainTracked<V>::value);
    V a = 1;
    V b = make_tracked<Node>(2);
    V c = weak_ptr<Node>(get<1>(b));
    // the pointer alternatives share one word, at another offset than the int
    auto offset = [](const auto& v, const void* p) { return (const char*)p - (const char*)&v; };
    EXPECT_EQ(offset(b, get_if<1>(&b)), offset(c, get_if<2>(&c)));
    EXPECT_NE(offset(a, get_if<0>(&a)), offset(b, get_if<1>(&b)));
}

TEST(Variant_Tests, TheInterfaceOfStdVariant) {
    Value v;
    EXPECT_EQ(v.index(), 0u);
    EXPECT_TRUE(holds_alternative<int>(v));
    EXPECT_EQ(get<int>(v), 0);
    v = 2.5;
    EXPECT_EQ(v.index(), 4u);
    EXPECT_EQ(get<double>(v), 2.5);
    v = "text";                             // the converting constructor picks the string
    EXPECT_TRUE(holds_alternative<std::string>(v));
    EXPECT_EQ(get<5>(v), "text");
    v.emplace<Pair>(make_tracked<Node>(1), 7);
    EXPECT_EQ(get<Pair>(v).node->value, 1);
    EXPECT_EQ(get<Pair>(v).count, 7);
    EXPECT_EQ(get_if<Pair>(&v)->count, 7);
    EXPECT_EQ(get_if<int>(&v), nullptr);
    EXPECT_THROW(get<int>(v), bad_variant_access);
    Value in_place(std::in_place_index<0>, 3);
    EXPECT_EQ(get<0>(in_place), 3);
    Value list(std::in_place_type<std::string>, {'a', 'b'});
    EXPECT_EQ(get<std::string>(list), "ab");
    Value copy = v;
    EXPECT_EQ(get<Pair>(copy).node, get<Pair>(v).node);
    Value moved = std::move(copy);
    EXPECT_EQ(get<Pair>(moved).count, 7);
    moved = in_place;
    EXPECT_EQ(get<int>(moved), 3);
    swap(moved, v);
    EXPECT_TRUE(holds_alternative<Pair>(moved));
    EXPECT_EQ(get<int>(v), 3);
    EXPECT_FALSE(v.valueless_by_exception());
    auto described = visit([](const auto& x) -> std::string {
        using T = std::remove_cvref_t<decltype(x)>;
        if constexpr(std::is_same_v<T, int>) {
            return "int " + std::to_string(x);
        } else if constexpr(std::is_same_v<T, Pair>) {
            return "pair " + std::to_string(x.count);
        } else {
            return "other";
        }
    }, v);
    EXPECT_EQ(described, "int 3");
    EXPECT_EQ(visit<int>([](const auto& x, const auto& y) { return (int)sizeof(x) + (int)sizeof(y); }, v, moved), (int)sizeof(int) + (int)sizeof(Pair));
}

TEST(Variant_Tests, ComparisonsAndHash) {
    using V = variant<int, tracked_ptr<Node>, std::string>;
    V a = 1;
    V b = 2;
    V c = make_tracked<Node>(3);
    V d = c;
    EXPECT_TRUE(a == a && a != b && a < b && b > a && a <= a && b >= a);
    EXPECT_TRUE(c == d && a < c && (a <=> c) == std::strong_ordering::less);
    EXPECT_TRUE((a <=> b) == std::strong_ordering::less && (c <=> d) == std::strong_ordering::equal);
    EXPECT_NE(std::hash<V>()(a), std::hash<V>()(b));
    EXPECT_EQ(std::hash<V>()(c), std::hash<V>()(d));
    map<V, int> counts;
    counts[a] = 1;
    counts[c] = 2;
    EXPECT_EQ(counts[d], 2);
}

TEST(Variant_Tests, ThePointerAlternativeIsFollowedNextToInts) {
    settle_heap();
    const int before = Node::alive.load();
    constexpr int Count = 2000;
    tracked_ptr<Holder> list;
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr holder = make_tracked<Holder>();
            // every other holder an int, so that the data alternative is
            // seen in the same type's objects; the ints big enough to look
            // like nothing in the heap
            if (i % 2) {
                holder->value = 0x10000 + i;
            } else {
                holder->value = make_tracked<Node>(i);
            }
            holder->next = list;
            list = holder;
        }
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + Count / 2);
    int seen = 0;
    off_frame([&] {                         // the walk leaves pointers into the holders in its frame
        for (auto h = list; h; h = h->next) {
            if (auto p = get_if<tracked_ptr<Node>>(&h->value)) {
                EXPECT_EQ((*p)->value % 2, 0);
                ++seen;
            }
        }
    });
    EXPECT_EQ(seen, Count / 2);
    list = nullptr;
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

TEST(Variant_Tests, ThePairAlternativeIsFollowedAndTheWeakOneIsNot) {
    settle_heap();
    const int before = Node::alive.load();
    tracked_ptr<Holder> pair, weak;
    off_frame([&] {
        pair = make_tracked<Holder>();
        weak = make_tracked<Holder>();
        pair->value = Pair{make_tracked<Node>(1), 0x20000};
        weak->value = weak_ptr<Node>(tracked_ptr(make_tracked<Node>(2)));
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    off_frame([&] {                         // the reads in a frame of their own: what they spill is cleared
        EXPECT_EQ(get<Pair>(pair->value).node->value, 1);
        EXPECT_TRUE(get<weak_ptr<Node>>(weak->value).expired());
        pair->value = 5;                    // the pointer alternative destroyed: the Node goes
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

TEST(Variant_Tests, InsideTheContainers) {
    settle_heap();
    const int before = Node::alive.load();
    vector<Value> values;
    sorted_map<int, Value> by_key;
    off_frame([&] {
        for (int i = 0; i < 100; ++i) {
            values.push_back(i % 2 ? Value(0x30000 + i) : Value(make_tracked<Node>(i)));
            by_key[i] = i % 2 ? Value(std::string("s")) : Value(make_tracked<Node>(i));
        }
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 100);
    off_frame([&] {                         // the nodes the reads reach: off this frame
        for (int i = 0; i < 100; i += 2) {
            EXPECT_EQ(get<tracked_ptr<Node>>(values[i])->value, i);
            EXPECT_EQ(get<tracked_ptr<Node>>(by_key[i])->value, i);
        }
    });
    values.clear();
    by_key.clear();
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

namespace {
    struct Throws {
        Throws() = default;
        Throws(int) { throw 1; }
        Throws(const Throws&) = default;
        Throws& operator=(const Throws&) = default;
        Throws(Throws&&) noexcept = default;
        Throws& operator=(Throws&&) noexcept = default;
    };
}

namespace {
    // A visitor with one result type per alternative: what the plain visit
    // rejects and visit<R> converts
    struct Mixed {
        int operator()(int x) const { return x; }
        double operator()(double x) const { return x; }
    };

    struct Sum {
        auto operator()(auto x, auto y) const { return x + y; }   // int + double is a double: not one type
    };

    struct SumAsDouble {
        double operator()(auto x, auto y) const { return (double)(x + y); }
    };

    struct OnlyInt {                      // not invocable on the double alternative (an int alone would take a double by conversion)
        int operator()(int x) const { return x; }
        int operator()(double) const = delete;
    };

    struct Member {
        int f() const { return value; }
        int value;
    };

    // Whether a call is well-formed (a requires-expression tells only
    // inside a template)
    template<class F, class... Vs>
    constexpr bool can_visit = requires(F f, Vs... vs) { visit(f, vs...); };

    template<class R, class F, class... Vs>
    constexpr bool can_visit_as = requires(F f, Vs... vs) { visit<R>(f, vs...); };

    template<class T, class V>
    constexpr bool can_hold = requires(const V& v) { holds_alternative<T>(v); };
}

TEST(Variant_Tests, VisitReturnsOneTypeForEveryAlternativeOrIsGivenIt) {
    using V = variant<int, double>;
    static_assert(!can_visit<Mixed, V&>);              // int for one alternative, double for the other: ill-formed
    static_assert(can_visit_as<double, Mixed, V&>);       // the result type given: each converts to it
    static_assert(!can_visit<Sum, V&, V&>);       // over two variants: every combination
    static_assert(can_visit<SumAsDouble, V&, V&>);
    static_assert(!can_visit<int (Member::*)() const, V&>);              // not invocable on an int
    static_assert(!can_visit<OnlyInt, V&>);                                // nor, for a later alternative, on a double: false, not an error
    V v = 2;
    EXPECT_EQ(visit<double>(Mixed(), v), 2.0);
    v = 2.5;
    EXPECT_EQ(visit<double>(Mixed(), v), 2.5);
    V w = 3;
    EXPECT_EQ(visit(SumAsDouble(), v, w), 5.5);
    EXPECT_EQ(visit<int>(Sum(), v, w), 5);
    // a pointer to member: the visitor goes through std::invoke
    variant<Member> m(Member{4});
    EXPECT_EQ(visit(&Member::f, m), 4);
    EXPECT_EQ(visit<long>(&Member::f, m), 4);
    EXPECT_EQ(visit(&Member::value, m), 4);
    visit(&Member::value, m) = 5;                                          // the result a reference, as std::invoke's
    EXPECT_EQ(get<0>(m).value, 5);
}

TEST(Variant_Tests, HoldsAlternativeIsIllFormedForADuplicateAlternative) {
    static_assert(!can_hold<int, variant<int, int>>);   // as with std: not one alternative
    static_assert(!can_hold<long, variant<int, double>>);
    static_assert(can_hold<int, variant<int, double>>);
    variant<int, int> v(std::in_place_index<1>, 3);                        // the duplicates reachable by index
    EXPECT_EQ(v.index(), 1u);
    EXPECT_EQ(get<1>(v), 3);
}

TEST(Variant_Tests, ValuelessAfterAThrowingEmplace) {
    variant<tracked_ptr<Node>, Throws> v = make_tracked<Node>(1);
    EXPECT_THROW(v.emplace<Throws>(1), int);
    EXPECT_TRUE(v.valueless_by_exception());
    EXPECT_EQ(v.index(), variant_npos);
    EXPECT_THROW(visit([](auto&) {}, v), bad_variant_access);
    v = make_tracked<Node>(2);
    EXPECT_EQ(get<0>(v)->value, 2);
}

// The empty alternative is the library's own type, not std::monostate
// (DESIGN 1075): empty and trivial, equal to itself, hashed to one constant,
// and every operation of the variant over it as std's over std::monostate
TEST(Variant_Tests, TheEmptyAlternativeIsTheLibrarysOwn) {
    static_assert(!std::is_same_v<monostate, std::monostate>);
    static_assert(sizeof(monostate) == 1 && std::is_empty_v<monostate> && std::is_aggregate_v<monostate>);
    static_assert(std::is_trivially_copyable_v<monostate> && std::is_trivially_default_constructible_v<monostate>);
    static_assert(std::is_same_v<std::compare_three_way_result_t<monostate>, std::strong_ordering>);
    static_assert(monostate{} == monostate{} && (monostate{} <=> monostate{}) == std::strong_ordering::equal);
    static_assert(noexcept(monostate{} == monostate{}) && noexcept(std::hash<monostate>()(monostate{})));
    using V = variant<monostate, int, tracked_ptr<Node>>;
    static_assert(std::is_nothrow_default_constructible_v<V>);
    // the same layout as with std's: both empty, both in the data storage
    static_assert(sizeof(V) == sizeof(variant<std::monostate, int, tracked_ptr<Node>>));
    // std::monostate names no alternative of V, and stays an ordinary
    // alternative of a variant that lists it: both directions
    static_assert(can_hold<monostate, V> && !can_hold<std::monostate, V>);
    static_assert(can_hold<std::monostate, variant<std::monostate, int>> && !can_hold<monostate, variant<std::monostate, int>>);

    settle_heap();
    const int before = Node::alive.load();
    off_frame([&] {
        V v;
        EXPECT_EQ(v.index(), 0u);
        EXPECT_TRUE(holds_alternative<monostate>(v));
        EXPECT_EQ(get<0>(v), monostate{});
        EXPECT_EQ(get<monostate>(v), monostate{});
        EXPECT_NE(get_if<monostate>(&v), nullptr);
        EXPECT_EQ(get_if<int>(&v), nullptr);
        EXPECT_THROW(get<int>(v), bad_variant_access);
        EXPECT_TRUE(visit([](const auto& x) { return std::is_same_v<std::remove_cvref_t<decltype(x)>, monostate>; }, v));

        V empty;
        V three = 3;
        V node = make_tracked<Node>(1);
        EXPECT_TRUE(v == empty && !(v != empty) && !(v < empty) && v <= empty && !(v > empty) && v >= empty);
        EXPECT_TRUE(v != three && v < three && v < node && three > v && node >= v);
        EXPECT_EQ(v <=> empty, std::strong_ordering::equal);
        EXPECT_EQ(v <=> three, std::strong_ordering::less);
        EXPECT_EQ(std::hash<V>()(v), std::hash<V>()(empty));
        EXPECT_NE(std::hash<V>()(v), std::hash<V>()(three));
        using Key = variant<monostate, int>;
        map<Key, int> counts;
        counts[monostate{}] = 1;
        counts[7] = 2;
        EXPECT_EQ(counts[Key()], 1);
        EXPECT_EQ(counts.size(), 2u);

        three.emplace<monostate>();
        EXPECT_EQ(three, empty);
        V moved = std::move(v);             // a moved-from variant still holds it
        EXPECT_TRUE(holds_alternative<monostate>(v) && holds_alternative<monostate>(moved));

        using Std = std::variant<monostate, int>;   // with std's variant too
        Std s;
        EXPECT_EQ(s.index(), 0u);
        EXPECT_EQ(std::hash<Std>()(s), std::hash<Std>()(Std()));
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

// Back to the empty alternative from the pointer: the Node is let go of. The
// variant lies in a managed object the test's frame holds, so the Node lives
// on through it alone; the counts are taken in this frame, which never held
// the Node, before and after the assignment
TEST(Variant_Tests, TheEmptyAlternativeLetsThePointersObjectGo) {
    struct Box {
        variant<monostate, int, tracked_ptr<Node>> v;
    };
    settle_heap();
    const int before = Node::alive.load();
    tracked_ptr<Box> box;
    off_frame([&] {
        box = make_tracked<Box>();
        box->v = make_tracked<Node>(1);
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);   // held by the variant alone
    off_frame([&] {
        box->v = monostate{};
        EXPECT_TRUE(holds_alternative<monostate>(box->v));
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

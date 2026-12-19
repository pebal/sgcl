//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The container half of C++23 (DESIGN 528) at its boundaries (DESIGN 408):
// the range constructors (from_range; untagged for the concurrent ones,
// which have only that form) of every container of core, immutable and
// concurrent, from sources of every kind (sized and
// random access, sized and not common, unsized, single-pass, tuples), and
// insert_range, append_range, prepend_range, assign_range, push_range at
// the front, the middle and the end, empty, past the capacity, and with an
// element that throws. The expected elements follow from the order each
// container keeps (std's for its counterpart).
#include <tests/ranges23/common.h>
#include <tests/throwing.h>
#include <sgcl/concurrent.h>
#include <sgcl/immutable.h>

using namespace r23;

namespace {
    using vi = std::vector<int>;

    // The sources: a vector (sized, contiguous), iota | take (sized, not
    // common), a filter (unsized, forward), a generator (single pass)
    auto sized_not_common(int n) {
        return std::views::iota(0) | std::views::take(n);
    }

    auto unsized(int n) {
        return std::views::iota(0, n) | std::views::filter([](int) { return true; });
    }

    // F1: the range constructor takes a range whose end is a sentinel
    // (it forwarded to the two-iterator constructor, which does not); its
    // one spelling is from_range (DESIGN 1021, 1025)
    template<class C>
    void check_sequence_sources() {
        EXPECT_EQ(values(C(from_range, sized_not_common(3))), (vi{0, 1, 2}));
        EXPECT_EQ(values(C(from_range, unsized(3))), (vi{0, 1, 2}));
        EXPECT_EQ(values(C(from_range, numbers(3))), (vi{0, 1, 2}));
        EXPECT_EQ(values(C(from_range, vi{4, 5})), (vi{4, 5}));
        EXPECT_EQ(values(C(from_range, vi())), vi());
        EXPECT_EQ(values(C(from_range, sized_not_common(2))), (vi{0, 1}));
        EXPECT_EQ(values(C(from_range, numbers(2))), (vi{0, 1}));
        static_assert(std::is_constructible_v<C, from_range_t, sgcl::generator<int>>);
        // the untagged form is gone, explicit or not
        static_assert(!std::is_constructible_v<C, sgcl::generator<int>>);
        static_assert(!std::is_constructible_v<C, vi>);
    }
}

TEST(Ranges23Containers, SequencesTakeEveryKindOfRange) {
    check_sequence_sources<sgcl::vector<int>>();
    check_sequence_sources<sgcl::deque<int>>();
    check_sequence_sources<sgcl::list<int>>();
    check_sequence_sources<sgcl::forward_list<int>>();
    check_sequence_sources<sgcl::dynamic_array<int>>();
    check_sequence_sources<sgcl::immutable::list<int>>();
    check_sequence_sources<sgcl::immutable::vector<int>>();
}

TEST(Ranges23Containers, VectorRangeMembers) {
    sgcl::vector<int> v;
    v.append_range(vi());
    EXPECT_TRUE(v.empty());
    v.append_range(vi{1, 2});
    v.append_range(sized_not_common(2));
    v.append_range(numbers(2));
    EXPECT_EQ(values(v), (vi{1, 2, 0, 1, 0, 1}));
    // at the front, the middle and the end; past the capacity and within it
    sgcl::vector<int> w{1, 2, 3};
    auto it = w.insert_range(w.begin() + 1, vi{8, 9});
    EXPECT_EQ(it - w.begin(), 1);
    EXPECT_EQ(values(w), (vi{1, 8, 9, 2, 3}));
    w.reserve(20);
    it = w.insert_range(w.begin(), unsized(2));
    EXPECT_EQ(it, w.begin());
    EXPECT_EQ(values(w), (vi{0, 1, 1, 8, 9, 2, 3}));
    it = w.insert_range(w.end(), numbers(1));
    EXPECT_EQ(it, w.end() - 1);
    it = w.insert_range(w.begin() + 2, vi());
    EXPECT_EQ(it, w.begin() + 2);
    EXPECT_EQ(values(w), (vi{0, 1, 1, 8, 9, 2, 3, 0}));
    // assign: fewer, more, from a single pass
    w.assign_range(vi{5});
    EXPECT_EQ(values(w), (vi{5}));
    w.assign_range(sized_not_common(30));
    EXPECT_EQ(w.size(), 30u);
    EXPECT_EQ(w[29], 29);
    w.assign_range(numbers(2));
    EXPECT_EQ(values(w), (vi{0, 1}));
    w.assign_range(vi());
    EXPECT_TRUE(w.empty());
    sgcl::vector<std::string> strings(from_range, std::vector<const char*>{"a", "b"});
    EXPECT_EQ(strings[1], "b");
}

TEST(Ranges23Containers, DequeAndListRangeMembers) {
    sgcl::deque<int> d{1, 2};
    d.prepend_range(vi{8, 9});
    d.append_range(numbers(2));
    EXPECT_EQ(values(d), (vi{8, 9, 1, 2, 0, 1}));
    auto it = d.insert_range(d.begin() + 2, sized_not_common(2));
    EXPECT_EQ(it - d.begin(), 2);
    EXPECT_EQ(values(d), (vi{8, 9, 0, 1, 1, 2, 0, 1}));
    // at the front from a forward-only range: pushed and turned in place
    d.prepend_range(unsized(3));
    EXPECT_EQ(values(d), (vi{0, 1, 2, 8, 9, 0, 1, 1, 2, 0, 1}));
    d.assign_range(vi{4});
    EXPECT_EQ(values(d), (vi{4}));
    d.prepend_range(vi());
    EXPECT_EQ(values(d), (vi{4}));

    sgcl::list<int> l;
    l.prepend_range(vi());
    EXPECT_TRUE(l.empty());
    l.append_range(vi{1, 2});
    l.prepend_range(numbers(2));
    EXPECT_EQ(values(l), (vi{0, 1, 1, 2}));
    auto li = l.insert_range(std::next(l.begin(), 2), vi{7});
    EXPECT_EQ(*li, 7);
    li = l.insert_range(l.begin(), vi());
    EXPECT_EQ(li, l.begin());
    l.assign_range(sized_not_common(3));
    EXPECT_EQ(values(l), (vi{0, 1, 2}));

    sgcl::forward_list<int> f;
    f.prepend_range(vi{3, 4});
    f.prepend_range(numbers(2));
    EXPECT_EQ(values(f), (vi{0, 1, 3, 4}));
    auto fi = f.insert_range_after(f.begin(), vi{9, 9});
    EXPECT_EQ(std::distance(f.begin(), fi), 2);
    EXPECT_EQ(values(f), (vi{0, 9, 9, 1, 3, 4}));
    fi = f.insert_range_after(f.before_begin(), vi());
    EXPECT_EQ(fi, f.before_begin());
    f.assign_range(unsized(2));
    EXPECT_EQ(values(f), (vi{0, 1}));
}

TEST(Ranges23Containers, MapsAndSetsFromRanges) {
    vi keys{2, 1, 2};
    std::vector<std::string> names{"b", "a", "x"};
    // tuples of two (a zip) and pairs; the first of equal keys kept, as an
    // insert of each in turn keeps it
    sgcl::map<int, std::string> m(from_range, views::zip(keys, names));
    EXPECT_EQ(m.size(), 2u);
    EXPECT_EQ(m.at(2), "b");
    sgcl::sorted_map<int, std::string> sm(from_range, views::zip(keys, names));
    EXPECT_EQ(values(sm), (std::vector<std::tuple<int, std::string>>{{1, "a"}, {2, "b"}}));
    sgcl::ordered_map<int, std::string> om(from_range, views::zip(keys, names));
    EXPECT_EQ(om.begin()->first, 2);
    sgcl::flat_map<int, std::string> fm(from_range, views::zip(keys, names));
    EXPECT_EQ(fm.size(), 2u);
    EXPECT_EQ(fm.at(2), "b");
    sgcl::multimap<int, std::string> mm(from_range, views::zip(keys, names));
    EXPECT_EQ(mm.size(), 3u);
    sgcl::sorted_multimap<int, std::string> smm(from_range, views::zip(keys, names));
    EXPECT_EQ(smm.count(2), 2u);
    // insert_range: an empty one, a sentinel, a single pass
    sm.insert_range(std::vector<std::pair<int, std::string>>());
    sm.insert_range(views::zip(sized_not_common(4), names));
    EXPECT_EQ(sm.size(), 3u);
    EXPECT_EQ(sm.at(0), "b");
    m.insert_range(views::zip(numbers(3), names));
    EXPECT_EQ(m.size(), 3u);
    EXPECT_EQ(m.at(0), "b");
    fm.insert_range(views::zip(vi{0}, names));
    EXPECT_EQ(fm.begin()->second, "b");
    // sets
    sgcl::set<int> s(from_range, numbers(4));
    EXPECT_EQ(s.size(), 4u);
    s.insert_range(vi{3, 9});
    EXPECT_EQ(s.size(), 5u);
    sgcl::sorted_set<int> ss(from_range, unsized(3));
    ss.insert_range(sized_not_common(5));
    EXPECT_EQ(values(ss), (vi{0, 1, 2, 3, 4}));
    sgcl::flat_set<int> fs(from_range, vi{3, 1, 3});
    fs.insert_range(numbers(2));
    EXPECT_EQ(values(fs), (vi{0, 1, 3}));
    sgcl::multiset<int> ms(from_range, vi{1, 1});
    EXPECT_EQ(ms.count(1), 2u);
    sgcl::ordered_set<int> os(from_range, vi{5, 4, 5});
    EXPECT_EQ(values(os), (vi{5, 4}));
    sgcl::sorted_multiset<int> sms(from_range, vi{2, 1, 2});
    EXPECT_EQ(values(sms), (vi{1, 2, 2}));
    // bucket count and comparison passed on
    sgcl::map<int, int> sized(from_range, views::zip(keys, keys), 100);
    EXPECT_GE(sized.bucket_count(), 100u);
    sgcl::sorted_set<int, std::greater<int>> down(from_range, keys, std::greater<int>());
    EXPECT_EQ(values(down), (vi{2, 1}));
    // a map is copied by its own constructor, not taken as a range
    sgcl::map<int, std::string> copy(m);
    EXPECT_EQ(copy.size(), m.size());
}

TEST(Ranges23Containers, StringFromCharacters) {
    sgcl::string a(from_range, std::views::iota('a', 'd'));
    EXPECT_EQ(a, "abc");
    sgcl::string b(from_range, std::vector<char>{'x', 'y'});
    EXPECT_EQ(b, "xy");
    sgcl::string c(from_range, std::views::istream<char>(*std::make_unique<std::istringstream>("q r").get()));
    EXPECT_EQ(c, "qr");
    sgcl::string empty(from_range, std::vector<char>());
    EXPECT_TRUE(empty.empty());
    // what a string_view is made of still takes its own constructor
    std::string s = "std";
    sgcl::string d(s);
    EXPECT_EQ(d, "std");
    static_assert(std::is_same_v<decltype(sgcl::basic_string(from_range, std::vector<char16_t>())), sgcl::u16string>);
}

TEST(Ranges23Containers, AdaptorsFromRanges) {
    sgcl::queue<int> q(from_range, vi{1, 2});
    q.push_range(numbers(2));
    std::vector<int> order;
    while (!q.empty()) {
        order.push_back(q.front());
        q.pop();
    }
    EXPECT_EQ(order, (vi{1, 2, 0, 1}));
    sgcl::stack<int> st(from_range, vi{1, 2});
    st.push_range(unsized(2));
    EXPECT_EQ(st.top(), 1);
    EXPECT_EQ(st.size(), 4u);
    sgcl::priority_queue<int> pq(from_range, vi{3, 9, 1});
    EXPECT_EQ(pq.top(), 9);
    pq.push_range(sized_not_common(20));
    EXPECT_EQ(pq.top(), 19);
    pq.push_range(vi());
    EXPECT_EQ(pq.size(), 23u);
    sgcl::priority_queue<int, sgcl::vector<int>, std::greater<int>> low(from_range, vi{3, 9, 1}, std::greater<int>());
    EXPECT_EQ(low.top(), 1);
}

TEST(Ranges23Containers, ImmutableFromRanges) {
    vi keys{2, 1};
    std::vector<std::string> names{"b", "a"};
    sgcl::immutable::map<int, std::string> m(from_range, views::zip(keys, names));
    EXPECT_EQ(m.size(), 2u);
    EXPECT_EQ(*m.find(1), (std::pair<const int, std::string>(1, "a")));
    sgcl::immutable::map<int, std::string> m2(from_range, views::zip(numbers(2), names));
    EXPECT_EQ(m2.size(), 2u);
    sgcl::immutable::set<int> s(from_range, sized_not_common(3));
    EXPECT_EQ(s.size(), 3u);
    sgcl::immutable::vector<int> v(from_range, numbers(40));
    EXPECT_EQ(v.size(), 40u);
    EXPECT_EQ(v[39], 39);
}

TEST(Ranges23Containers, ConcurrentFromRanges) {
    vi keys{2, 1, 2};
    std::vector<std::string> names{"b", "a", "x"};
    sgcl::concurrent::map<int, std::string> m(views::zip(keys, names));
    EXPECT_EQ(m.size(), 2u);
    sgcl::concurrent::sorted_map<int, std::string> sm(views::zip(keys, names));
    EXPECT_EQ(sm.size(), 2u);
    sgcl::concurrent::set<int> s(numbers(5));
    EXPECT_EQ(s.size(), 5u);
    sgcl::concurrent::sorted_set<int> ss(unsized(3));
    EXPECT_EQ(ss.size(), 3u);
    sgcl::concurrent::queue<int> q(vi{1, 2});
    EXPECT_EQ(q.try_pop(), optional<int>(1));
    sgcl::concurrent::stack<int> st(vi{1, 2});
    EXPECT_EQ(st.try_pop(), optional<int>(2));
    // the least first, as the page of concurrent::priority_queue says
    sgcl::concurrent::priority_queue<int> pq(sized_not_common(4));
    EXPECT_EQ(pq.try_pop(), optional<int>(0));
    sgcl::concurrent::bounded_queue<int> bq(vi{1, 2, 3}, 4);
    EXPECT_EQ(bq.try_pop(), optional<int>(1));
    // more than the ring holds: refused
    EXPECT_THROW(sgcl::concurrent::bounded_queue<int>(sized_not_common(9), 4), length_error);
}

// An element that throws in the middle of a range: the vector keeps what it
// had (insert_range in place), counted, and no element is left behind
TEST(Ranges23Containers, AThrowingElementInTheMiddle) {
    using throwing::Val;
    throwing::Disarm disarm;
    std::vector<int> source{1, 2, 3, 4};
    for (int k = 1; k <= 4; ++k) {
        sgcl::vector<Val> v;
        v.reserve(8);
        v.push_back(Val(9));
        throwing::countdown.construct = k;
        EXPECT_THROW(v.append_range(source), throwing::Error);
        throwing::countdown = {};
        // the elements appended before the throw are destroyed again
        EXPECT_EQ(throwing::ints_of(v), (vi{9}));
        throwing::countdown.construct = k;
        EXPECT_THROW((sgcl::vector<Val>(from_range, source)), throwing::Error);
        throwing::countdown.construct = k;
        EXPECT_THROW((sgcl::list<Val>(from_range, numbers(6))), throwing::Error);
        throwing::countdown.construct = k;
        EXPECT_THROW((sgcl::deque<Val>(from_range, sized_not_common(6))), throwing::Error);
        throwing::countdown = {};
    }
}

// What grows with the range: one buffer of the elements for a sized source
// (no reallocation: the bytes of the iterator-pair constructor), nothing for
// an empty one
TEST(Ranges23Containers, OneBufferForASizedSource) {
    auto direct = managed_bytes_of(100, [] { sgcl::vector<int> v(512, 1); });
    auto sized = managed_bytes_of(100, [] { sgcl::vector<int> v(from_range, sized_not_common(512)); });
    auto from_vector = managed_bytes_of(100, [] { sgcl::vector<int> v(from_range, vi(512, 1)); });
    EXPECT_EQ(sized, direct);
    EXPECT_EQ(from_vector, direct);
    EXPECT_EQ(managed_bytes_of(100, [] { sgcl::vector<int> v(from_range, (vi())); }), 0u);
    EXPECT_EQ(managed_bytes_of(100, [] { sgcl::list<int> l(from_range, unsized(0)); }), managed_bytes_of(100, [] { sgcl::list<int> l; }));
}

// Bytes per element (DESIGN 554, managed: counted in Debug): a vector of a
// sized range is its buffer, 4 bytes an int, a size class above at most
// (bound 8); of a range of unknown size it grows by doubling, the old
// buffers allocated too (bound 24: 4 + 8 + 12 at the worst point of the
// doubling); a list a node each (bound 64: the element, two links and the
// node's header)
TEST(Ranges23Containers, VectorOfASizedRangeBytesPerElement) {
    auto gen = [](size_t n) { return sized_not_common(int(n)); };
    auto f = [](const auto& r) { return sgcl::vector<int>(from_range, r); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 8, .allocated_per_unit = 8});
}

TEST(Ranges23Containers, VectorOfAnUnsizedRangeBytesPerElement) {
    auto gen = [](size_t n) { return std::vector<int>(n, 1); };
    auto f = [](const std::vector<int>& v) { return sgcl::vector<int>(from_range, v | views::filter([](int) { return true; }) | views::take(v.size())); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 24, .allocated_per_unit = 24});
}

TEST(Ranges23Containers, ListOfARangeBytesPerElement) {
    auto gen = [](size_t n) { return sized_not_common(int(n)); };
    auto f = [](const auto& r) { return sgcl::list<int>(from_range, r); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 64, .allocated_per_unit = 64});
}

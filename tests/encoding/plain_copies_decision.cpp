//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The decision of the writers' copies of a std node container's elements
// (src/encoding/detail/plain_copies.h, package 1564): a container whose
// composite plain element (an optional, a pair, a tuple, an array, a vector of
// plain values) holds no type a view of the call stands over runs none of the
// program's code for its elements and is written on std's own iteration, no
// copy; one with such a type inside is copied first. Counted by the
// containers whose copies a writer or a graph tool asked for
// (plain_copies_gathered; since package 1567 the graph tools gather through
// the same PlainCopies, so cbor::encode's count pass counts one more), never
// by time. On 8603b015b any view of the call (a view of the record's members
// alone included) copied every list of such elements. A white-box program
// on the static library: the counter is the library's, not exported.
// AvroHeldDecision: avro::encode's decision to hold a library list's or
// set's nodes (package 1576, round 0c), counted by the held walks its writer
// made (avro_held_walks): records whose writing reaches none of the
// program's code by their types and the views are walked by the
// container's own iteration, no walk held; a getter of the elements' view
// still holds them. On 30a1bdeca avro held the nodes of every list or set
// of records, plain ones included (its decision was the element's kind)
#include <tests/types.h>

#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/avro_schema.h>
#include <src/encoding/detail/plain_copies.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace plain_decision {
    using pair_t = std::pair<std::string, int64_t>;

    struct pairs_bag {
        std::list<pair_t> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    struct texts_bag {
        std::list<std::string> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    struct vectors_bag {
        std::list<std::vector<int64_t>> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    struct maybe_bag {
        std::list<std::optional<pair_t>> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    // an int64_t inside N vectors: N + 1 levels of the element's type (not
    // optionals: std::optional's comparisons, which a set asks for, cost
    // the compiler exponentially in the depth)
    template<int N>
    struct Nest {
        using type = std::vector<typename Nest<N - 1>::type>;
    };

    template<>
    struct Nest<0> {
        using type = int64_t;
    };

    template<int N>
    struct nest_bag {
        std::list<typename Nest<N>::type> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    pairs_bag pairs(int n) {
        pairs_bag b;
        for (int i = 0; i < n; ++i) {
            b.items.emplace_back("name-" + std::to_string(i), int64_t(i));
        }
        return b;
    }

    uint64_t gathered() {
        return encoding::detail::plain_copies_gathered.count.load(std::memory_order_relaxed);
    }

    // A library count armed for one write and disarmed after it, an
    // exception's way out included (pitfall 17): silent otherwise
    class Armed {
    public:
        explicit Armed(std::atomic<bool>& flag) noexcept : _flag(flag) {
            _flag.store(true, std::memory_order_relaxed);
        }
        ~Armed() {
            _flag.store(false, std::memory_order_relaxed);
        }
        Armed(const Armed&) = delete;
        Armed& operator=(const Armed&) = delete;

    private:
        std::atomic<bool>& _flag;
    };

    // the containers a write had copied
    template<class F>
    uint64_t copies_of(F&& write) {
        const uint64_t before = gathered();
        {
            Armed counted(encoding::detail::plain_copies_gathered.armed);
            write();
        }
        return gathered() - before;
    }

    int64_t plus_one(const int64_t& v) {
        return v + 1;
    }
}

// A list of pairs by a view of the record's members alone (no view over a
// type inside the pair): no copy, by json and cbor, the text the default
// view's
TEST(PlainCopiesDecision, NoViewInsideTheElementNoCopy) {
    using namespace plain_decision;
    const pairs_bag b = pairs(16);
    const mapper_view<pairs_bag> members({{"items", &pairs_bag::items}, {"z", &pairs_bag::z}});
    string text;
    EXPECT_EQ(copies_of([&] { text = json::stringify(b, members).value(); }), 0u);
    EXPECT_EQ(text, json::stringify(b).value());
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(cbor::encode(b, members).has_value()); }), 0u);
    // the control: a list of texts under the same kind of view, no copy either
    texts_bag t;
    t.items = {"a", "b"};
    const mapper_view<texts_bag> tm({{"items", &texts_bag::items}, {"z", &texts_bag::z}});
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(json::stringify(t, tm).has_value()); }), 0u);
}

// A list of vectors by a view whose value form stands over the vectors'
// numbers (an entry's view is of what the member holds, all the way in):
// copied first, once a write, the numbers given through the value form; the
// list of pairs by a view whose value form stands over the pair itself:
// copied too
TEST(PlainCopiesDecision, AViewInsideTheElementCopies) {
    using namespace plain_decision;
    vectors_bag b;
    b.items = {{0, 1}, {2}};
    const mapper_view<int64_t> next(plus_one);
    const mapper_view<vectors_bag> v({{"items", &vectors_bag::items, next}, {"z", &vectors_bag::z}});
    string text;
    EXPECT_EQ(copies_of([&] { text = json::stringify(b, v).value(); }), 1u);
    EXPECT_EQ(text, R"({"items":[[1,2],[3]],"z":1})");
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(cbor::encode(b, v).has_value()); }), 2u);   // its count pass's, then its writer's
    const pairs_bag p = pairs(2);
    const mapper_view<pair_t> name([](const pair_t& x) { return x.first; });
    const mapper_view<pairs_bag> pv({{"items", &pairs_bag::items, name}, {"z", &pairs_bag::z}});
    EXPECT_EQ(copies_of([&] { text = json::stringify(p, pv).value(); }), 1u);
    EXPECT_EQ(text, R"({"items":["name-0","name-1"],"z":1})");
    // not armed: copied, nothing counted (no thread writes the word in a program)
    const uint64_t before = gathered();
    EXPECT_EQ(json::stringify(p, pv).value(), R"({"items":["name-0","name-1"],"z":1})");
    EXPECT_EQ(gathered(), before);
}

// An empty list runs nothing: no copy whatever the views
TEST(PlainCopiesDecision, AnEmptyContainerNoCopy) {
    using namespace plain_decision;
    const vectors_bag b;
    const mapper_view<int64_t> next(plus_one);
    const mapper_view<vectors_bag> v({{"items", &vectors_bag::items, next}, {"z", &vectors_bag::z}});
    EXPECT_EQ(copies_of([&] { EXPECT_EQ(json::stringify(b, v).value(), R"({"items":[],"z":1})"); }), 0u);
}

// The parts' types of a pair are read through an object, the first element:
// a pair inside an empty optional there is not looked through, and the list
// is copied (gather deciding); with a value there, it is looked through
TEST(PlainCopiesDecision, APairReadThroughTheFirstElement) {
    using namespace plain_decision;
    const mapper_view<maybe_bag> members({{"items", &maybe_bag::items}, {"z", &maybe_bag::z}});
    maybe_bag b;
    b.items.push_back(pair_t{"a", 1});
    b.items.push_back(std::nullopt);
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(json::stringify(b, members).has_value()); }), 0u);
    b.items.push_front(std::nullopt);
    string text;
    EXPECT_EQ(copies_of([&] { text = json::stringify(b, members).value(); }), 1u);
    EXPECT_EQ(text, R"({"items":[null,["a",1],null],"z":1})");
}

// The walk of the element's type is bounded: an int64_t inside 8 vectors
// (9 levels, the last at depth 8) is looked through and not copied; inside 9,
// past the bound, copied
TEST(PlainCopiesDecision, PastTheBoundCopied) {
    using namespace plain_decision;
    nest_bag<8> a;
    a.items.push_back(Nest<8>::type{});
    const mapper_view<nest_bag<8>> am({{"items", &nest_bag<8>::items}, {"z", &nest_bag<8>::z}});
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(json::stringify(a, am).has_value()); }), 0u);
    nest_bag<9> b;
    b.items.push_back(Nest<9>::type{});
    const mapper_view<nest_bag<9>> bm({{"items", &nest_bag<9>::items}, {"z", &nest_bag<9>::z}});
    EXPECT_EQ(copies_of([&] { ASSERT_TRUE(json::stringify(b, bm).has_value()); }), 1u);
}

// A std map is written from copies of its entries (written_by_keys, its
// name kept from core's found form it chose before package 1576) only
// where a view stands over a type inside its value: the decision itself,
// over a set of views made by hand
// (find hands back the table's pointer and never reads it)
TEST(PlainCopiesDecision, AMapByKeysOnlyWithAViewInsideItsValue) {
    using namespace plain_decision;
    using sgcl::detail::value_ops;
    using M = std::map<std::string, pair_t>;
    M m{{"k", pair_t{"a", 1}}};
    const sgcl::detail::ValueOps* ops = value_ops<M>();
    static const int dummy = 0;
    const auto* table = reinterpret_cast<const sgcl::detail::MapperTable*>(&dummy);
    {
        sgcl::detail::ViewSet views;
        views.push(value_ops<pairs_bag>(), table);   // a view of another type alone
        EXPECT_FALSE(encoding::detail::written_by_keys(&m, ops, views));
    }
    {
        sgcl::detail::ViewSet views;
        views.push(value_ops<int64_t>(), table);
        EXPECT_TRUE(encoding::detail::written_by_keys(&m, ops, views));
        EXPECT_FALSE(encoding::detail::written_by_keys(&m, ops, sgcl::detail::ViewSet{}));
    }
    // a map whose key is a number of the library's reads its first value too
    std::map<int64_t, std::optional<std::string>> n{{1, "x"}};
    sgcl::detail::ViewSet views;
    views.push(value_ops<std::string>(), table);
    EXPECT_TRUE(encoding::detail::written_by_keys(&n, value_ops<decltype(n)>(), views));
}

// A tuple's later part under the view (package 1567): the writers read a
// tuple's parts through the first element, so a view over the text of a
// tuple of an int and a text, or of a number and a pair holding a text,
// copies the list (a decision that looked at the first part alone would
// write it on std's iteration); a tuple of two numbers under the same view
// is not copied. The graph tools take the same decision
// (GraphStdGathered.ATuplesLaterPartUnderTheViewIsGathered)
namespace plain_decision {
    template<class E>
    struct tuples_bag {
        std::list<E> items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    int64_t text_size(const std::string& s) {
        return int64_t(s.size());
    }

    template<class E>
    uint64_t copies_under_text_view(const E& e, const char* want) {
        tuples_bag<E> b;
        b.items.push_back(e);
        b.items.push_back(e);
        const mapper_view<std::string> by(text_size);
        string text;
        const uint64_t json_copies = copies_of([&] { text = json::stringify(b, by).value(); });
        EXPECT_EQ(text, want);
        const uint64_t cbor_copies = copies_of([&] { ASSERT_TRUE(cbor::encode(b, by).has_value()); });
        EXPECT_EQ(cbor_copies, 2 * json_copies);   // cbor's count pass (a graph tool) and its writer: one decision
        const uint64_t text_copies = copies_of([&] { (void)debug_string(b, by); });
        EXPECT_EQ(text_copies, 2 * json_copies);   // debug_string's count pass and its walk that writes: one decision
        return json_copies;
    }
}

TEST(PlainCopiesDecision, ATuplesLaterPartUnderTheViewCopies) {
    using namespace plain_decision;
    EXPECT_EQ(copies_under_text_view(std::tuple<int64_t, std::string>{1, "abc"}, R"({"items":[[1,3],[1,3]],"z":1})"), 1u);
    EXPECT_EQ(copies_under_text_view(std::tuple<double, std::pair<int64_t, std::string>>{1.5, {2, "ab"}}, R"({"items":[[1.5,[2,2]],[1.5,[2,2]]],"z":1})"), 1u);
    EXPECT_EQ(copies_under_text_view(std::tuple<int64_t, int64_t>{1, 2}, R"({"items":[[1,2],[1,2]],"z":1})"), 0u);
}

namespace avro_held_decision {
    struct cell {
        int64_t id = 0;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }

        friend bool operator==(const cell& a, const cell& b) noexcept {
            return a.id == b.id && a.tail == b.tail;
        }
    };

    struct cell_hash {
        size_t operator()(const cell& c) const noexcept {
            return std::hash<int64_t>()(c.id);
        }
    };

    template<class C>
    struct bag {
        C items;
        int64_t z = 1;

        void describe(field_list& f) {
            f.add("items", items);
            f.add("z", z);
        }
    };

    template<class C>
    bag<C> cells(int n) {
        bag<C> b;
        for (int i = 0; i < n; ++i) {
            const cell c{1000 + i, 5000 + i};
            if constexpr (requires { b.items.push_back(c); }) {
                b.items.push_back(c);
            } else {
                b.items.insert(c);
            }
        }
        return b;
    }

    uint64_t held() {
        return encoding::detail::avro_held_walks.count.load(std::memory_order_relaxed);
    }

    // The held walks one avro::encode made, its bytes read back by
    // avro::decode (the reader's own walk) to what was written
    template<class C>
    uint64_t held_of(const bag<C>& b, const mapper_view<bag<C>>& v) {
        const avro_schema s = avro_schema::of<bag<C>>(v, "bag");
        const uint64_t before = held();
        vector<byte> bytes;
        {
            plain_decision::Armed counted(encoding::detail::avro_held_walks.armed);
            bytes = avro::encode(b, s, v);
        }
        const uint64_t walks = held() - before;
        auto back = avro::decode<bag<C>>(span<const byte>(bytes.data(), bytes.size()), s);
        EXPECT_TRUE(back.has_value());
        if (back) {
            EXPECT_TRUE(back->items == b.items);
            EXPECT_EQ(back->z, b.z);
        }
        return walks;
    }

    // the views: none; the record's members alone (the call's view, over
    // the bag); the elements' members alone (an entry's view over the
    // cells, no getter); the elements' id through a getter
    template<class C>
    mapper_view<bag<C>> members() {
        return mapper_view<bag<C>>({{"items", &bag<C>::items}, {"z", &bag<C>::z}});
    }

    template<class C>
    mapper_view<bag<C>> cell_members() {
        const mapper_view<cell> cv({{"id", &cell::id}, {"tail", &cell::tail}});
        return mapper_view<bag<C>>({{"items", &bag<C>::items, cv}, {"z", &bag<C>::z}});
    }

    template<class C>
    mapper_view<bag<C>> cell_getter() {
        const mapper_view<cell> cv({{"id", [](const cell& c) { return c.id; }}, {"tail", &cell::tail}});
        return mapper_view<bag<C>>({{"items", &bag<C>::items, cv}, {"z", &bag<C>::z}});
    }

    template<class C>
    void decides() {
        const bag<C> b = cells<C>(16);
        EXPECT_EQ(held_of(b, mapper_view<bag<C>>()), 0u);
        EXPECT_EQ(held_of(b, members<C>()), 0u);
        EXPECT_EQ(held_of(b, cell_members<C>()), 0u);
        EXPECT_EQ(held_of(b, cell_getter<C>()), 1u);
        // one element, and none: the walk decided by the types, held where the getter runs
        EXPECT_EQ(held_of(cells<C>(1), mapper_view<bag<C>>()), 0u);
        EXPECT_EQ(held_of(cells<C>(1), cell_getter<C>()), 1u);
        EXPECT_EQ(held_of(cells<C>(0), mapper_view<bag<C>>()), 0u);
        // not armed: the walk held and nothing counted (no thread writes the
        // word in a program)
        const uint64_t before = held();
        const mapper_view<bag<C>> g = cell_getter<C>();
        EXPECT_FALSE(avro::encode(b, avro_schema::of<bag<C>>(g, "bag"), g).empty());
        EXPECT_EQ(held(), before);
    }
}

// A list and a hashed set of plain records: no held walk with no view, with
// a view of the record's members, with a view of the elements' members; a
// getter in the elements' view: the walk held, once a write
TEST(AvroHeldDecision, PlainElementsByTheirIterationAGetterHeld) {
    using namespace avro_held_decision;
    decides<list<cell>>();
    decides<set<cell, cell_hash>>();
}

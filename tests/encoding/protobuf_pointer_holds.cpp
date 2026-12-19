//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// protobuf::decode's hold on what a pointer leads to (DESIGN 1502, 1609): the
// reader holds the object a pointer field leads to while it fills it, so
// that the program's code running meanwhile (a setter, a value form, a view,
// a text type's from_text, a describe run object by object, a container of
// the program's own) cannot leave it to the collector by letting go of the
// pointer. A call with no view in force whose type reaches none of that code
// takes no such hold. Counted by the holds the reader took
// (pb_pointer_holds, a counter the tests arm): one test per kind of the
// program's code showing the holds are taken, and plain chains of pointers
// (a field, a map's value, an optional's, a merge into objects the target
// holds) showing none are, the values read in every case. The walk of the
// type decides a text type, a describe run object by object, a program's
// container, a set under the program's order and a map under its hash, and
// a oneof. A setter, a value form and a view come with a mapper, a view in
// force, which takes the holds for the whole call before any walk; the
// walk's branches for their tables (a table not plain, an entry with a view
// of its own) are reached by no type's default table, so each of the three
// tests also gives its mapper's table to the walk's test of a table
// (pb_table_code) and checks the branch it takes. The holds' use
// itself (nothing dies under the walk) is tested by the held tests of decode
// (Protobuf_Tests.ReadersHoldWhatTheProgramLetsGoOf and the others under
// "what the walks by frames hold"). The oneof's test stands for the kinds
// the condition does not know (a variant, a tuple, a json value: counted as
// the program's code, not looked into). A record whose table is unknown (no
// default view) cannot be reached without a view either. A white-box program on the static library: the counter
// is the library's, not exported.
#include <tests/types.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/encoding.h>
#include <src/encoding/detail/protobuf_index.h>

#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace pb_holds {
    namespace d = sgcl::encoding::detail;

    // The holds a reading took on what pointers lead to
    template<class F>
    uint64_t holds_of(F read) {
        const uint64_t before = d::pb_pointer_holds.count.load(std::memory_order_relaxed);
        d::pb_pointer_holds.armed.store(true, std::memory_order_relaxed);
        read();
        d::pb_pointer_holds.armed.store(false, std::memory_order_relaxed);
        return d::pb_pointer_holds.count.load(std::memory_order_relaxed) - before;
    }

    // A chain of messages by pointers, numbers alone besides
    struct chain_link {
        tracked_ptr<chain_link> next;
        int32_t x = 0;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("x", x).number(2);
        }
    };

    tracked_ptr<chain_link> chain(int n) {
        tracked_ptr<chain_link> head;
        for (int i = n; i > 0; --i) {
            tracked_ptr<chain_link> l = make_tracked<chain_link>();
            l->x = i;
            l->next = head;
            head = l;
        }
        return head;
    }

    // 1, 2, ... n down the chain from l
    bool reads(const chain_link& l, int n) {
        const chain_link* p = &l;
        for (int i = 1; i <= n; ++i) {
            if (!p || p->x != i) {
                return false;
            }
            p = p->next.get();
        }
        return p == nullptr;
    }

    // A text type of the program's: its from_text is the program's code
    struct name {
        int64_t id = 0;

        string to_text() const {
            return string(std::to_string(id));
        }

        static optional<name> from_text(const string& s) {
            name n;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), n.id);
            return n;
        }
    };

    struct named_link {
        tracked_ptr<named_link> next;
        name n;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("n", n).number(2);
        }
    };

    // A message described object by object (a virtual function)
    struct poly_link {
        tracked_ptr<poly_link> next;
        int32_t x = 0;

        poly_link() = default;
        poly_link(const poly_link&) = default;
        poly_link& operator=(const poly_link&) = default;
        virtual ~poly_link() = default;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("x", x).number(2);
        }
    };

    // A container of the program's own: its clear, push_back and iteration
    // are the program's code
    struct own_ints {
        using value_type = int32_t;
        std::vector<int32_t> v;

        std::vector<int32_t>::const_iterator begin() const {
            return v.begin();
        }
        std::vector<int32_t>::const_iterator end() const {
            return v.end();
        }
        size_t size() const {
            return v.size();
        }
        void clear() {
            v.clear();
        }
        void push_back(int32_t x) {
            v.push_back(x);
        }
    };

    struct own_link {
        tracked_ptr<own_link> next;
        own_ints xs;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("xs", xs).number(2);
        }
    };

    // A oneof: a variant, which the condition does not look into
    struct oneof_link {
        tracked_ptr<oneof_link> next;
        optional<variant<int32_t, string>> pick;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("pick", pick).oneof({"i", "s"}, {2, 3});
        }
    };

    // Pointers in a map's values and in an optional, numbers alone besides
    struct holder {
        map<int32_t, tracked_ptr<chain_link>> by_id;
        optional<tracked_ptr<chain_link>> maybe;

        void describe(field_list& f) {
            f.add("by_id", by_id).number(1);
            f.add("maybe", maybe).number(2);
        }
    };

    template<class T>
    vector<byte> wire_of(const T& m) {
        return protobuf::encode(m);
    }
}

using namespace pb_holds;

TEST(ProtobufPointerHolds, APlainChainTakesNone) {
    vector<byte> wire;
    off_frame([&] { wire = wire_of(*chain(5)); });
    expected<chain_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_EQ(holds_of([&] { r = protobuf::decode<chain_link>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(reads(*r, 5));
}

TEST(ProtobufPointerHolds, AMergeIntoObjectsTheTargetHoldsTakesNone) {
    // the target's chain 1 2 3; the data's x 7 at the head and 8 a link
    // down: the merge writes into the objects there
    chain_link target;
    vector<byte> wire;
    off_frame([&] {
        const tracked_ptr<chain_link> c = chain(3);
        target.next = c->next;
        target.x = c->x;
        chain_link more;
        more.x = 7;
        more.next = make_tracked<chain_link>();
        more.next->x = 8;
        wire = wire_of(more);
    });
    EXPECT_EQ(holds_of([&] { ASSERT_TRUE(protobuf::merge(target, wire)); }), 0u);
    EXPECT_EQ(target.x, 7);
    ASSERT_TRUE(target.next);
    EXPECT_EQ(target.next->x, 8);
    ASSERT_TRUE(target.next->next);
    EXPECT_EQ(target.next->next->x, 3);
}

TEST(ProtobufPointerHolds, PointersInAMapsValuesAndAnOptionalTakeNone) {
    vector<byte> wire;
    off_frame([&] {
        holder h;
        h.by_id[1] = chain(3);
        h.by_id[2] = chain(2);
        h.maybe = chain(4);
        wire = wire_of(h);
    });
    expected<holder, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_EQ(holds_of([&] { r = protobuf::decode<holder>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_EQ(r->by_id.size(), 2u);
    EXPECT_TRUE(reads(*r->by_id[1], 3));
    EXPECT_TRUE(reads(*r->by_id[2], 2));
    ASSERT_TRUE(r->maybe && *r->maybe);
    EXPECT_TRUE(reads(**r->maybe, 4));
}

TEST(ProtobufPointerHolds, ASetterTakesThem) {
    vector<byte> wire;
    off_frame([&] { wire = wire_of(*chain(5)); });
    const mapper<chain_link> m({{"next", &chain_link::next, &chain_link::next, {.number = 1}},
                          {"x", [](chain_link& l, int32_t v) { l.x = v; }, [](const chain_link& l) { return l.x; }, {.number = 2}}});
    expected<chain_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode(wire.as_span(), m); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(reads(*r, 5));
    // its table, a setter's: not plain
    EXPECT_EQ(d::pb_table_code(sgcl::detail::MapperAccess::table(m)), d::PbTableCode::not_plain);
}

namespace pb_holds {
    void untenfold(int32_t& t, int32_t v) {
        t = v / 10;
    }

    int32_t tenfold(const int32_t& v) {
        return v * 10;
    }
}

TEST(ProtobufPointerHolds, AValueFormTakesThem) {
    const mapper<int32_t> ten(untenfold, tenfold);
    const mapper<chain_link> m({{"next", &chain_link::next, &chain_link::next, {.number = 1}}, {"x", &chain_link::x, &chain_link::x, ten, {.number = 2}}});
    vector<byte> wire;
    off_frame([&] { wire = protobuf::encode(*chain(5), m); });
    expected<chain_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode(wire.as_span(), m); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(reads(*r, 5));
    // its table: an entry with a view of its own (the value form's mapper),
    // which a plain table does not see; the value form's own table not plain
    EXPECT_EQ(d::pb_table_code(sgcl::detail::MapperAccess::table(m)), d::PbTableCode::viewed);
    EXPECT_EQ(d::pb_table_code(sgcl::detail::MapperAccess::table(ten)), d::PbTableCode::not_plain);
}

TEST(ProtobufPointerHolds, AViewTakesThem) {
    // a view of the members alone: no setter, but a view in force
    const mapper<chain_link> m({{"next", &chain_link::next, &chain_link::next, {.number = 1}}, {"x", &chain_link::x, &chain_link::x, {.number = 2}}});
    vector<byte> wire;
    off_frame([&] { wire = wire_of(*chain(5)); });
    expected<chain_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode(wire.as_span(), m); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(reads(*r, 5));
    // its table plain, its entries without views: the walk would look into
    // it; the view in force alone took the holds
    EXPECT_EQ(d::pb_table_code(sgcl::detail::MapperAccess::table(m)), d::PbTableCode::none);
    // the type's default table, the one the walk meets: plain too
    EXPECT_EQ(d::pb_table_code(sgcl::detail::value_ops<chain_link>()->default_view(nullptr, nullptr)), d::PbTableCode::none);
}

namespace pb_holds {
    // A record of the program's under its own order, and a map under its
    // own hash, each beside a chain of pointers
    struct item {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    struct by_v {
        bool operator()(const item& a, const item& b) const noexcept {
            return a.v < b.v;
        }
    };

    struct int_hash {
        size_t operator()(int32_t v) const noexcept {
            return size_t(uint32_t(v)) * 0x9e3779b1u;
        }
    };

    struct ordered_items {
        tracked_ptr<chain_link> next;
        sorted_set<item, by_v> s;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("s", s).number(2);
        }
    };

    struct hashed_ints {
        tracked_ptr<chain_link> next;
        sgcl::map<int32_t, int32_t, int_hash> m;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("m", m).number(2);
        }
    };
}

TEST(ProtobufPointerHolds, ASetUnderTheProgramsOrderTakesThem) {
    vector<byte> wire;
    off_frame([&] {
        ordered_items o;
        o.next = chain(3);
        o.s.insert(item{2});
        o.s.insert(item{1});
        wire = wire_of(o);
    });
    expected<ordered_items, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<ordered_items>(wire.as_span()); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next);
    EXPECT_TRUE(reads(*r->next, 3));
    ASSERT_EQ(r->s.size(), 2u);
    EXPECT_EQ(r->s.begin()->v, 1);
}

TEST(ProtobufPointerHolds, AMapUnderTheProgramsHashTakesThem) {
    vector<byte> wire;
    off_frame([&] {
        hashed_ints h;
        h.next = chain(3);
        h.m[7] = 70;
        h.m[8] = 80;
        wire = wire_of(h);
    });
    expected<hashed_ints, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<hashed_ints>(wire.as_span()); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next);
    EXPECT_TRUE(reads(*r->next, 3));
    ASSERT_EQ(r->m.size(), 2u);
    EXPECT_EQ(r->m.at(8), 80);
}

TEST(ProtobufPointerHolds, AProgramsTextTypeTakesThem) {
    vector<byte> wire;
    off_frame([&] {
        named_link a;
        a.n.id = 1;
        a.next = make_tracked<named_link>();
        a.next->n.id = 2;
        a.next->next = make_tracked<named_link>();
        a.next->next->n.id = 3;
        wire = wire_of(a);
    });
    expected<named_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<named_link>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next && r->next->next);
    EXPECT_EQ(r->n.id, 1);
    EXPECT_EQ(r->next->next->n.id, 3);
}

TEST(ProtobufPointerHolds, ADescribeRunObjectByObjectTakesThem) {
    vector<byte> wire;
    off_frame([&] {
        poly_link a;
        a.x = 1;
        a.next = make_tracked<poly_link>();
        a.next->x = 2;
        a.next->next = make_tracked<poly_link>();
        a.next->next->x = 3;
        wire = wire_of(a);
    });
    expected<poly_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<poly_link>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next && r->next->next);
    EXPECT_EQ(r->next->next->x, 3);
}

TEST(ProtobufPointerHolds, AProgramsContainerTakesThem) {
    vector<byte> wire;
    off_frame([&] {
        own_link a;
        a.xs.v = {1, 2};
        a.next = make_tracked<own_link>();
        a.next->xs.v = {3};
        a.next->next = make_tracked<own_link>();
        a.next->next->xs.v = {4, 5};
        wire = wire_of(a);
    });
    expected<own_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<own_link>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next && r->next->next);
    EXPECT_EQ(r->next->next->xs.v, (std::vector<int32_t>{4, 5}));
}

TEST(ProtobufPointerHolds, AKindTheConditionDoesNotKnowTakesThem) {
    // a oneof (a variant): counted as the program's code, not looked into
    vector<byte> wire;
    off_frame([&] {
        oneof_link a;
        a.pick.emplace(int32_t(1));
        a.next = make_tracked<oneof_link>();
        a.next->pick.emplace(string("two"));
        a.next->next = make_tracked<oneof_link>();
        wire = wire_of(a);
    });
    expected<oneof_link, protobuf::error> r = unexpected<protobuf::error>(protobuf::error(errc::syntax, 0, string("unset")));
    EXPECT_GT(holds_of([&] { r = protobuf::decode<oneof_link>(wire); }), 0u);
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_TRUE(r->next && r->next->next);
    ASSERT_TRUE(r->next->pick);
    EXPECT_EQ(sgcl::get<1>(*r->next->pick), "two");
}

namespace pb_holds {
    template<class F>
    uint64_t walks_of(F read) {
        const uint64_t before = d::pb_holds_decided.count.load(std::memory_order_relaxed);
        d::pb_holds_decided.armed.store(true, std::memory_order_relaxed);
        read();
        d::pb_holds_decided.armed.store(false, std::memory_order_relaxed);
        return d::pb_holds_decided.count.load(std::memory_order_relaxed) - before;
    }
}

TEST(ProtobufPointerHolds, ATypeIsWalkedAtItsFirstPointer) {
    // a message that meets no pointer: no walk of its type (on 729116540
    // every call without a view walked it); one that meets pointers: one
    // walk, at the first, whatever their number
    vector<byte> none;
    vector<byte> five;
    off_frame([&] {
        chain_link one;
        one.x = 1;
        none = wire_of(one);
        five = wire_of(*chain(5));
    });
    EXPECT_EQ(walks_of([&] { ASSERT_TRUE(protobuf::decode<chain_link>(none)); }), 0u);
    EXPECT_EQ(walks_of([&] { ASSERT_TRUE(protobuf::decode<chain_link>(five)); }), 1u);
    // a view in force: the holds taken, no walk
    const mapper<chain_link> m({{"next", &chain_link::next, &chain_link::next, {.number = 1}}, {"x", &chain_link::x, &chain_link::x, {.number = 2}}});
    EXPECT_EQ(walks_of([&] { ASSERT_TRUE(protobuf::decode(five.as_span(), m)); }), 0u);
}

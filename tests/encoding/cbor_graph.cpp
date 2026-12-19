//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// cbor::encode and cbor::decode: a program's object graph in CBOR. The bytes
// of a graph with a shared object and a cycle (tags 28 and 29), read back as
// the same graph and by cbor::parse as the diagnostic notation; the form of
// every kind of field; a type's versions (fields gained, lost, required);
// variants by index and by oneof number; the depth limits of both ways; and
// the refusals of malformed input at their places, every cut of a valid
// encoding among them; and the walks below their first 32 levels, by frames,
// held to the calls (package 1493).
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>

#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <tests/encoding/held_while_written.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace {
    std::string hexs(const sgcl::vector<byte>& v) {
        static constexpr char d[] = "0123456789abcdef";
        std::string s;
        for (auto b : v) {
            s += d[uint8_t(b) >> 4];
            s += d[uint8_t(b) & 15];
        }
        return s;
    }

    sgcl::vector<byte> bytes(std::string_view h) {
        auto v = enc_test::from_hex(h);
        return sgcl::vector<byte>(v.begin(), v.end());
    }

    struct node {
        string name;
        sgcl::vector<tracked_ptr<node>> next;

        void describe(field_list& f) {
            f.add("name", name).number(1);
            f.add("next", next).number(2);
        }
    };

    struct chain {
        tracked_ptr<chain> next;

        void describe(field_list& f) {
            f.add("next", next).number(1);
        }
    };

    struct two {
        tracked_ptr<node> a;
        tracked_ptr<chain> b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    struct shape_v1 {
        int32_t a = 0;
        string b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    struct v2 {
        int32_t a = 0;
        double c = 1.5;
        sgcl::vector<int32_t> d;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("c", c).number(3);
            f.add("d", d).number(4);
        }
    };

    struct v3 {
        int32_t a = 0;
        int32_t e = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("e", e).number(5).required();
        }
    };

    struct named {
        string title;
        int32_t count = 0;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("count", count).omit_empty();
        }
    };

    struct kinds {
        bool flag = false;
        int64_t neg = 0;
        uint64_t big = 0;
        double half = 0;
        double wide = 0;
        float single = 0;
        sgcl::vector<byte> raw;
        sgcl::map<int64_t, string> by_number;
        pair<int32_t, string> both;
        optional<int32_t> maybe;
        sgcl::variant<int32_t, string> plain;
        optional<sgcl::variant<string, int32_t>> pick;

        void describe(field_list& f) {
            f.add("flag", flag).number(1);
            f.add("neg", neg).number(2);
            f.add("big", big).number(3);
            f.add("half", half).number(4);
            f.add("wide", wide).number(5);
            f.add("single", single).number(6);
            f.add("raw", raw).number(7);
            f.add("by_number", by_number).number(8);
            f.add("both", both).number(9);
            f.add("maybe", maybe).number(10);
            f.add("plain", plain).number(11);
            f.add("pick", pick).number(12).oneof({"name", "num"}, {20, 21});
        }
    };

    tracked_ptr<node> graph() {
        tracked_ptr<node> shared = make_tracked<node>();
        shared->name = "shared";
        tracked_ptr<node> root = make_tracked<node>();
        root->name = "root";
        root->next.push_back(shared);
        root->next.push_back(shared);
        shared->next.push_back(root);   // a cycle
        return root;
    }

    tracked_ptr<chain> links(size_t n) {
        tracked_ptr<chain> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<chain> c = make_tracked<chain>();
            c->next = head;
            head = c;
        }
        return head;
    }
}

TEST(CborGraph_Tests, SharedObjectsAndCycles) {
    tracked_ptr<node> root = graph();
    auto b = cbor::encode(root);
    ASSERT_TRUE(b) << b.error().message();
    EXPECT_EQ(hexs(*b), "d81ca20164726f6f740282d81ca20166736861726564" "0281d81d00d81d01");
    EXPECT_EQ(std::string(cbor::parse(*b)->to_string().as_string_view()), "28({1: \"root\", 2: [28({1: \"shared\", 2: [29(0)]}), 29(1)]})");
    auto r = cbor::decode<tracked_ptr<node>>(*b);
    ASSERT_TRUE(r) << r.error().message();
    tracked_ptr<node> back = *r;
    ASSERT_EQ(back->next.size(), 2u);
    EXPECT_EQ(back->next[0], back->next[1]);
    EXPECT_EQ(back->next[0]->name, "shared");
    ASSERT_EQ(back->next[0]->next.size(), 1u);
    EXPECT_EQ(back->next[0]->next[0], back);
    EXPECT_TRUE(deep_equal(back, root));
    // an object reached once: no tag
    tracked_ptr<node> lone = make_tracked<node>();
    lone->name = "x";
    EXPECT_EQ(hexs(cbor::encode(lone).value()), "a2016178" "0280");
    // null
    EXPECT_EQ(hexs(cbor::encode(tracked_ptr<node>()).value()), "f6");
    EXPECT_FALSE(cbor::decode<tracked_ptr<node>>(bytes("f6")).value());
    // the object given as *p a pointer inside leads back to: refused
    auto self = cbor::encode(*root);
    ASSERT_FALSE(self);
    EXPECT_EQ(self.error().code(), errc::unsupported_value);
    // but a value whose pointers lead elsewhere is written as it is
    two t;
    t.a = lone;
    t.b = make_tracked<chain>();
    EXPECT_EQ(hexs(cbor::encode(t).value()), "a201a2016178028002a101f6");
}

TEST(CborGraph_Tests, TheFormOfEachKind) {
    kinds k;
    k.flag = true;
    k.neg = -500;
    k.big = UINT64_MAX;
    k.half = 0.5;
    k.wide = 1.1;
    k.single = 1.1f;
    k.raw = {byte(1), byte(0xff)};
    k.by_number.insert_or_assign(-1, string("a"));
    k.both = {7, "z"};
    k.plain = string("x");
    k.pick = sgcl::variant<string, int32_t>(int32_t(5));
    const auto b = cbor::encode(k).value();
    EXPECT_EQ(hexs(b), "ac"
                       "01f5"
                       "023901f3"
                       "031bffffffffffffffff"
                       "04f93800"
                       "05fb3ff199999999999a"
                       "06fa3f8ccccd"
                       "074201ff"
                       "08a1206161"
                       "098207617a"
                       "0af6"
                       "0b82016178"
                       "0c821505");
    auto back = cbor::decode<kinds>(b);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_TRUE(deep_equal(*back, k));
    EXPECT_EQ(back->single, 1.1f);
    ASSERT_TRUE(back->pick);
    EXPECT_EQ(sgcl::get<int32_t>(*back->pick), 5);
    // a record without numbers keyed by names, omit_empty left out
    named n{"t", 0};
    EXPECT_EQ(hexs(cbor::encode(n).value()), "a1657469746c656174");
    n.count = 2;
    EXPECT_EQ(hexs(cbor::encode(n).value()), "a2657469746c65617465636f756e7402");
    // NaN as the half NaN, read back as NaN
    kinds nan;
    nan.half = std::nan("");
    auto nb = cbor::encode(nan).value();
    EXPECT_NE(hexs(nb).find("04f97e00"), std::string::npos);
    EXPECT_TRUE(std::isnan(cbor::decode<kinds>(nb)->half));
    // integers and other floats read into a double
    EXPECT_EQ(cbor::decode<v2>(bytes("a10305"))->c, 5.0);
    EXPECT_EQ(cbor::decode<v2>(bytes("a10320"))->c, -1.0);
    EXPECT_EQ(cbor::decode<v2>(bytes("a103fa3fc00000"))->c, 1.5);
}

TEST(CborGraph_Tests, VersionsOfAType) {
    shape_v1 a{7, "gone"};
    const auto b = cbor::encode(a).value();
    // a field lost skipped, a field gained at its default
    auto r = cbor::decode<v2>(b);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->a, 7);
    EXPECT_EQ(r->c, 1.5);
    EXPECT_TRUE(r->d.empty());
    // a field gained required: missing_field at its path
    auto m = cbor::decode<v3>(b);
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), errc::missing_field);
    EXPECT_EQ(m.error().path(), "/e");
    // skipped: nested containers and tags of a field not known
    auto s = cbor::decode<shape_v1>(bytes("a2" "0901" "18638182a1f6c11a00000001f5"));
    ASSERT_TRUE(s) << s.error().message();
    EXPECT_EQ(s->a, 0);
    // other tags around a value read to their content
    EXPECT_EQ(cbor::decode<shape_v1>(bytes("a101c105"))->a, 5);
}

TEST(CborGraph_Tests, Limits) {
    // 300 links: 600 levels, written; read past the default 512 refused
    tracked_ptr<chain> deep = links(300);
    auto b = cbor::encode(deep);
    ASSERT_TRUE(b) << b.error().message();
    auto r = cbor::decode<tracked_ptr<chain>>(*b);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::depth_limit);
    cbor::options o;
    o.max_depth = 1000;
    auto ok = cbor::decode<tracked_ptr<chain>>(*b, o);
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_TRUE(deep_equal(*ok, deep));
    // 600 links: past the walk's 1000
    auto past = cbor::encode(links(600));
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::unsupported_value);
    // a skipped field nested past the limit
    std::string nested = "a109";
    for (int i = 0; i < 600; ++i) {
        nested += "81";
    }
    nested += "00";
    EXPECT_EQ(cbor::decode<shape_v1>(bytes(nested)).error().code(), errc::depth_limit);
    // ... and at it: the record's map and 511 arrays are 512 containers nested
    // (max_depth, 512, counts arrays, maps and tags), the 512th array one more
    auto skipped = [](int arrays) {
        std::string s = "a109";
        for (int i = 0; i < arrays; ++i) {
            s += "81";
        }
        return s + "00";
    };
    auto at = cbor::decode<shape_v1>(bytes(skipped(511)));
    ASSERT_TRUE(at) << at.error().message();
    EXPECT_EQ(at->a, 0);
    auto past_it = cbor::decode<shape_v1>(bytes(skipped(512)));
    ASSERT_FALSE(past_it);
    EXPECT_EQ(past_it.error().code(), errc::depth_limit);
}

TEST(CborGraph_Tests, RefusesWithThePlace) {
    // every cut of a valid graph
    const auto whole = cbor::encode(graph()).value();
    for (size_t n = 0; n < whole.size(); ++n) {
        auto r = cbor::decode<tracked_ptr<node>>(sgcl::span<const byte>(whole.data(), n));
        ASSERT_FALSE(r) << n;
        EXPECT_EQ(r.error().code(), errc::unexpected_end) << n << ": " << r.error().message();
    }
    struct Case {
        std::string_view hex;
        errc code;
        uint64_t at;
    };
    for (const Case& c : {Case{"d81d05", errc::syntax, 0}, Case{"d81cf6", errc::syntax, 0}, Case{"a1029affffffff", errc::unexpected_end, 2},
                          Case{"9f", errc::syntax, 0}, Case{"bf", errc::syntax, 0}, Case{"a2016178028000", errc::syntax, 6},
                          Case{"a30161610161620280", errc::duplicate_key, 4}, Case{"a10101", errc::type_mismatch, 2},
                          Case{"a10161ff", errc::invalid_utf8, 2}, Case{"a1f600", errc::type_mismatch, 1}}) {
        auto r = cbor::decode<tracked_ptr<node>>(bytes(c.hex));
        ASSERT_FALSE(r) << c.hex;
        EXPECT_EQ(r.error().code(), c.code) << c.hex << ": " << r.error().message();
        EXPECT_EQ(r.error().offset(), c.at) << c.hex << ": " << r.error().message();
    }
    // a reference where the field is no pointer
    EXPECT_EQ(cbor::decode<shape_v1>(bytes("a102d81d00")).error().code(), errc::type_mismatch);
    // a reference to an object of another type
    auto other = cbor::decode<two>(bytes("a201d81ca1016178" "02d81d00"));
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code(), errc::type_mismatch);
    EXPECT_EQ(other.error().path(), "/b");
    // an alternative the variant has not
    EXPECT_EQ(cbor::decode<kinds>(bytes("a10b820500")).error().code(), errc::type_mismatch);
    EXPECT_EQ(cbor::decode<kinds>(bytes("a10c820500")).error().code(), errc::type_mismatch);
    // an integer past the field's range
    EXPECT_EQ(cbor::decode<shape_v1>(bytes("a1011a80000000")).error().code(), errc::out_of_range);
    EXPECT_EQ(cbor::decode<kinds>(bytes("a1033b0000000000000000")).error().code(), errc::out_of_range);
    // invalid UTF-8 read when asked so
    cbor::options lax;
    lax.allow_invalid_utf8 = true;
    EXPECT_TRUE(cbor::decode<shape_v1>(bytes("a10261ff"), lax));
    // a map's key that does not read (an array) fails the map, where it
    // ended the map short and the bytes after it were read as the record's
    // next field ({8: {[...]: ...}, 1: true} read as a flag; package 1493)
    auto key = cbor::decode<kinds>(bytes("a208a18101f5"));
    ASSERT_FALSE(key);
    EXPECT_EQ(key.error().code(), errc::type_mismatch);
    EXPECT_EQ(key.error().offset(), 3u);
    EXPECT_EQ(key.error().path(), "/by_number");
    auto cut_key = cbor::decode<kinds>(bytes("a208a16261"));
    ASSERT_FALSE(cut_key);
    EXPECT_EQ(cut_key.error().code(), errc::unexpected_end);
    EXPECT_EQ(cut_key.error().path(), "/by_number");
    // the path of a value deep inside
    auto deep = cbor::decode<tracked_ptr<node>>(bytes("a20161610281a2016162028101"));
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().path(), "/next/0/next/0");
}

namespace {
    // An alternative whose constructor from a bool throws: a variant
    // emplacing it is left valueless (valueless_by_exception)
    struct boom {
        int32_t x = 0;

        boom() = default;

        explicit boom(bool) {
            throw std::runtime_error("boom");
        }

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    using boom_variant = sgcl::variant<int32_t, boom>;

    void make_valueless(boom_variant& v) {
        try {
            v.emplace<1>(true);
        } catch (const std::runtime_error&) {
        }
    }

    struct holds_boom {
        boom_variant plain;
        optional<boom_variant> pick;

        void describe(field_list& f) {
            f.add("plain", plain).number(1);
            f.add("pick", pick).number(2).oneof({"n", "b"}, {20, 21});
        }
    };
}

// A variant valueless by an exception has no alternative to write: encode
// refuses it (errc::unsupported_value) where it followed the null
// alternative into a null description (a crash), alone, as a record's
// field and as a oneof's
TEST(CborGraph_Tests, ValuelessVariantRefused) {
    boom_variant v;
    make_valueless(v);
    ASSERT_TRUE(v.valueless_by_exception());
    auto alone = cbor::encode(v);
    ASSERT_FALSE(alone);
    EXPECT_EQ(alone.error().code(), errc::unsupported_value);
    holds_boom h;
    make_valueless(h.plain);
    ASSERT_TRUE(h.plain.valueless_by_exception());
    auto field = cbor::encode(h);
    ASSERT_FALSE(field);
    EXPECT_EQ(field.error().code(), errc::unsupported_value);
    holds_boom o;
    o.pick.emplace();
    make_valueless(*o.pick);
    ASSERT_TRUE(o.pick->valueless_by_exception());
    auto oneof = cbor::encode(o);
    ASSERT_FALSE(oneof);
    EXPECT_EQ(oneof.error().code(), errc::unsupported_value);
    // the same values holding an alternative are written and read back
    holds_boom ok;
    ok.plain = int32_t(7);
    ok.pick = boom_variant(boom());
    auto b = cbor::encode(ok);
    ASSERT_TRUE(b) << b.error().message();
    auto back = cbor::decode<holds_boom>(*b);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(sgcl::get<0>(back->plain), 7);
    ASSERT_TRUE(back->pick);
    EXPECT_EQ(back->pick->index(), 1u);
}

// ---------------------------------------------------------------- the walks by frames (package 1493)

namespace cbor_frames {
    // The hook of encoding/detail/typed_walks.h for a scope: the walks
    // begun in it by frames from their first level (true), or by calls for
    // their first 32 levels and frames below (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(sgcl::encoding::detail::typed_walks_by_frames) {
            sgcl::encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            sgcl::encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    struct ctree;

    struct cleaf {
        int32_t x = 0;
        void describe(field_list& f) {
            f.add("x", x).number(1);
        }
    };

    struct cbranch {
        tracked_ptr<ctree> t;
        void describe(field_list& f);
    };

    // A record a mapper reads and writes as the ctree it points to (a value
    // form), described plainly as a record of that pointer
    struct cref {
        tracked_ptr<ctree> t;
        void describe(field_list& f);
    };

    // A level of every kind the frames have: a record, a sequence kept in
    // place and found by its index (vector), a map of text keys and one of
    // number keys, a sequence made apart (dynamic_array), a set, a fixed
    // array of numbers and one of pointers, a pair, an optional, a pointer,
    // a pointer back to any object made before (a shared object, a cycle:
    // tags 28 and 29), a variant by its index and an optional one by its
    // oneof numbers, a record a mapper's value form reads, a sequence of
    // numbers (read whole)
    struct ctree {
        int32_t v = 0;
        vector<tracked_ptr<ctree>> kids;
        map<string, tracked_ptr<ctree>> named;
        map<int32_t, tracked_ptr<ctree>> numbered;
        dynamic_array<tracked_ptr<ctree>> made;
        set<string> tags;
        std::array<int32_t, 2> two{};
        std::array<tracked_ptr<ctree>, 2> both;
        std::pair<int32_t, tracked_ptr<ctree>> pair;
        optional<int32_t> maybe;
        tracked_ptr<ctree> next;
        tracked_ptr<ctree> back;
        sgcl::variant<cleaf, cbranch> alt;
        optional<sgcl::variant<cleaf, cbranch>> pick;
        cref ref;
        vector<int32_t> nums;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2).omit_empty();
            f.add("named", named).number(3).omit_empty();
            f.add("numbered", numbered).number(4).omit_empty();
            f.add("made", made).number(5).omit_empty();
            f.add("tags", tags).number(6).omit_empty();
            f.add("two", two).number(7);
            f.add("both", both).number(8);
            f.add("pair", pair).number(9);
            f.add("maybe", maybe).number(10);
            f.add("next", next).number(11);
            f.add("back", back).number(12);
            f.add("alt", alt).number(13);
            f.add("pick", pick).number(14).oneof({"leaf", "branch"}, {20, 21});
            f.add("ref", ref).number(15);
            f.add("nums", nums).number(16).omit_empty();
        }
    };

    void cbranch::describe(field_list& f) {
        f.add("t", t).number(1);
    }

    void cref::describe(field_list& f) {
        f.add("t", t).number(1);
    }

    // ctree through a mapper: next through a setter (which refuses a record
    // of v 996) and a getter giving its value, ref through its value form
    // (the ctree it points to), the others in place
    mapper<ctree> ctree_mapper() {
        auto as_ref = mapper<cref>([](cref& r, const tracked_ptr<ctree>& t) { r.t = t; }, [](const cref& r) { return r.t; });
        return mapper<ctree>({
            {"v", &ctree::v, &ctree::v},
            {"kids", &ctree::kids, &ctree::kids, {.omit_empty = true}},
            {"named", &ctree::named, &ctree::named, {.omit_empty = true}},
            {"numbered", &ctree::numbered, &ctree::numbered, {.omit_empty = true}},
            {"made", &ctree::made, &ctree::made, {.omit_empty = true}},
            {"tags", &ctree::tags, &ctree::tags, {.omit_empty = true}},
            {"two", &ctree::two, &ctree::two},
            {"both", &ctree::both, &ctree::both},
            {"pair", &ctree::pair, &ctree::pair},
            {"maybe", &ctree::maybe, &ctree::maybe},
            {"next",
             [](ctree& t, const tracked_ptr<ctree>& v) -> expected<void, string> {
                 if (v && v->v == 996) {
                     return unexpected(string("a next of 996"));
                 }
                 t.next = v;
                 return {};
             },
             [](const ctree& t) { return t.next; }},
            {"back", &ctree::back, &ctree::back},
            {"alt", &ctree::alt, &ctree::alt},
            {"ref", &ctree::ref, &ctree::ref, as_ref},
            {"nums", &ctree::nums, &ctree::nums, {.omit_empty = true}},
        });
    }

    struct crandom {
        uint64_t s;
        uint32_t next() {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            return uint32_t(s >> 11);
        }
        uint32_t below(uint32_t n) {
            return next() % n;
        }
    };

    // A tree of at most `budget` nodes going `depth` levels down along one
    // of its slots, the others filled at random as it goes; `made` the
    // nodes made before, which a back pointer leads to (an ancestor: a
    // cycle; another: a shared object)
    tracked_ptr<ctree> ctree_of(crandom& r, uint32_t depth, size_t& budget, sgcl::vector<tracked_ptr<ctree>>& made) {
        tracked_ptr<ctree> t = make_tracked<ctree>();
        made.push_back(t);
        --budget;
        t->v = int32_t(r.below(1000));
        t->two = {int32_t(r.below(9)), int32_t(r.below(9))};
        if (r.below(2)) {
            t->maybe = int32_t(r.below(50));
        }
        if (r.below(3) == 0) {
            t->tags.insert(string("t" + std::to_string(r.below(5))));
            t->tags.insert(string("u"));
        }
        if (r.below(4) == 0) {
            for (uint32_t i = 0, n = 1 + r.below(4); i < n; ++i) {
                t->nums.push_back(int32_t(r.below(100)) - 50);
            }
        }
        if (r.below(3) == 0) {
            t->back = made[r.below(uint32_t(made.size()))];
        }
        if (r.below(5) == 0) {
            t->pick = sgcl::variant<cleaf, cbranch>(cleaf{int32_t(r.below(9))});
        }
        if (depth == 0 || budget == 0) {
            return t;
        }
        auto child = [&](uint32_t d) { return budget ? ctree_of(r, d, budget, made) : make_tracked<ctree>(); };
        // the slot the depth goes on, and a shallow sibling now and then
        switch (r.below(11)) {
            case 0:
                t->kids.push_back(child(depth - 1));
                break;
            case 1:
                t->named.insert_or_assign(string("k" + std::to_string(r.below(4))), child(depth - 1));
                break;
            case 2:
                t->numbered.insert_or_assign(int32_t(r.below(100)), child(depth - 1));
                break;
            case 3:
                t->made = dynamic_array<tracked_ptr<ctree>>(1);
                t->made[0] = child(depth - 1);
                break;
            case 4:
                t->pair = {int32_t(r.below(7)), child(depth - 1)};
                break;
            case 5:
                t->alt = cbranch{child(depth - 1)};
                break;
            case 6:
                t->ref.t = child(depth - 1);
                break;
            case 7:
                t->both[r.below(2)] = child(depth - 1);
                break;
            case 8:
                t->pick = sgcl::variant<cleaf, cbranch>(cbranch{child(depth - 1)});
                break;
            default:
                t->next = child(depth - 1);
                break;
        }
        if (r.below(4) == 0) {
            t->kids.push_back(child(r.below(3)));
        }
        return t;
    }

    std::string failure(const cbor::error& e) {
        return "error " + std::to_string(int(e.code())) + " at " + std::to_string(e.offset()) + " " + std::string(e.path().as_string_view()) + ": " + std::string(e.message().as_string_view());
    }

    // What a read gives: its value written again, or its failure whole
    std::string read_outcome(const expected<tracked_ptr<ctree>, cbor::error>& r, const mapper<ctree>* m) {
        if (!r) {
            return failure(r.error());
        }
        auto w = m ? cbor::encode(*r, *m) : cbor::encode(*r);
        return w ? hexs(*w) : "unwritable: " + failure(w.error());
    }

    std::string write_outcome(const expected<sgcl::vector<byte>, cbor::error>& w) {
        return w ? hexs(*w) : failure(w.error());
    }
}

// The frames write what the calls write and read what the calls read, and
// fail where and as the calls fail (the code, the place, the path, the
// words): graphs of every kind of level, shared objects and cycles among
// them, 1 to 70 levels of records deep (across the 32 the calls serve),
// whole, cut short and with a byte changed, under the default limit and
// one of 1 to 80 levels (where the count of a container's items before it
// is read stops), keys given twice refused or allowed; by their
// description and through a mapper of a setter, a getter and a value form
// (under the default options).
// The calls are the oracle here; the cbor graph tests above hold both to
// expected values of their own (by the environment's hook,
// SGCL_TYPED_WALKS_BY_FRAMES=1, they run against the frames)
TEST(CborGraph_Tests, FramesReadAsTheCalls) {
    using namespace cbor_frames;
    crandom r{0x9E3779B97F4A7C15ull};
    const mapper<ctree> m = ctree_mapper();
    size_t inputs_read = 0;
    size_t failures[2] = {0, 0};
    size_t deep = 0;
    size_t shared = 0;
    for (uint32_t round = 0; round < 300; ++round) {
        size_t budget = 200;
        const uint32_t depth = 1 + r.below(70);
        sgcl::vector<tracked_ptr<ctree>> made;
        tracked_ptr<ctree> t = ctree_of(r, depth, budget, made);
        deep += depth > 32;
        for (int way = 0; way < 2; ++way) {
            const mapper<ctree>* via = way ? &m : nullptr;
            std::string by_calls_w, by_frames_w;
            {
                walks_by_frames hook(false);
                by_calls_w = write_outcome(via ? cbor::encode(t, m) : cbor::encode(t));
            }
            {
                walks_by_frames hook(true);
                by_frames_w = write_outcome(via ? cbor::encode(t, m) : cbor::encode(t));
            }
            ASSERT_EQ(by_frames_w, by_calls_w) << "round " << round << " way " << way;
            auto whole = cbor::encode(t).value();
            if (via) {
                whole = cbor::encode(t, m).value();
            }
            shared += hexs(whole).find("d81d") != std::string::npos;
            std::vector<std::vector<byte>> ins{std::vector<byte>(whole.begin(), whole.end())};
            for (int k = 0; k < 12; ++k) {
                const size_t at = r.below(uint32_t(whole.size()));
                ins.emplace_back(whole.begin(), whole.begin() + ptrdiff_t(at));
                std::vector<byte> changed(whole.begin(), whole.end());
                changed[at] = byte(r.below(256));
                ins.push_back(changed);
            }
            for (const std::vector<byte>& in : ins) {
                ++inputs_read;
                cbor::options o;   // through the mapper the defaults alone (a V holding Ts takes no options)
                if (!via && r.below(4) == 0) {
                    o.max_depth = 1 + r.below(80);
                }
                o.allow_duplicate_keys = !via && r.below(2) == 0;
                const sgcl::span<const byte> b(in.data(), in.size());
                std::string calls, frames;
                {
                    walks_by_frames hook(false);
                    auto x = via ? cbor::decode<tracked_ptr<ctree>>(b, m) : cbor::decode<tracked_ptr<ctree>>(b, o);
                    failures[way] += !x;
                    calls = read_outcome(x, via);
                }
                {
                    walks_by_frames hook(true);
                    frames = read_outcome(via ? cbor::decode<tracked_ptr<ctree>>(b, m) : cbor::decode<tracked_ptr<ctree>>(b, o), via);
                }
                ASSERT_EQ(frames, calls) << "round " << round << " way " << way << " max_depth " << o.max_depth << ": "
                                         << hexs(sgcl::vector<byte>(in.begin(), in.end()));
            }
        }
    }
    // the deep paths reached, shared objects among them, and the failures
    // as well as the reads, both ways
    EXPECT_GT(deep, 100u);
    EXPECT_GT(shared, 100u);
    EXPECT_GT(failures[0], inputs_read / 8);
    EXPECT_GT(failures[1], inputs_read / 8);
    EXPECT_LT(failures[0] + failures[1], inputs_read);
}

// An input of no bytes whose data pointer is null (a default span, an empty
// std::vector's): unexpected_end at offset 0, for a pointer and for a record,
// by the calls and by the frames. The reader asked for a tag's two bytes as
// `_p + 1 < _end`, which adds 1 to a null pointer, undefined by the language
// (DESIGN 1624): the undefined-behaviour sanitizer reports it at
// cbor_graph.cpp's _value (a pointer, then any value) and _by_frames (the
// same two), the answer unchanged; the other builds hold the answer
TEST(CborGraph_Tests, AnEmptyInputWithNoDataPointer) {
    using namespace cbor_frames;
    const std::vector<byte> empty;
    for (const sgcl::span<const byte> none : {sgcl::span<const byte>(), sgcl::span<const byte>(empty.data(), empty.size())}) {
        ASSERT_EQ(none.data(), nullptr);
        for (const bool frames : {false, true}) {
            walks_by_frames hook(frames);
            auto p = cbor::decode<tracked_ptr<ctree>>(none);
            ASSERT_FALSE(p) << frames;
            EXPECT_EQ(p.error().code(), errc::unexpected_end) << frames;
            EXPECT_EQ(p.error().offset(), 0u) << frames;
            auto o = cbor::decode<std::optional<tracked_ptr<ctree>>>(none);
            ASSERT_FALSE(o) << frames;
            EXPECT_EQ(o.error().code(), errc::unexpected_end) << frames;
            EXPECT_EQ(o.error().offset(), 0u) << frames;
            auto r = cbor::decode<shape_v1>(none);
            ASSERT_FALSE(r) << frames;
            EXPECT_EQ(r.error().code(), errc::unexpected_end) << frames;
            EXPECT_EQ(r.error().offset(), 0u) << frames;
        }
    }
}

namespace cbor_frames {
    struct mlink {
        int32_t v = 0;
        tracked_ptr<mlink> next;
        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("next", next).number(2);
        }
    };

    tracked_ptr<mlink> mlink_of(size_t n) {
        tracked_ptr<mlink> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<mlink> c = make_tracked<mlink>();
            c->v = 1;
            c->next = head;
            head = c;
        }
        return head;
    }

    // {1: 1, 2: next} n times, then null
    std::vector<byte> mlink_bytes(size_t n) {
        std::vector<byte> b;
        b.reserve(4 * n + 1);
        for (size_t i = 0; i < n; ++i) {
            for (uint8_t x : {0xa2, 0x01, 0x01, 0x02}) {
                b.push_back(byte(x));
            }
        }
        b.push_back(byte(0xf6));
        return b;
    }

    template<class G, class F>
    void linear_in(const char* what, G gen, F call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        ::testing::Test::RecordProperty(what, r.describe());
        std::printf("%s: %s\n", what, r.describe().c_str());
        EXPECT_TRUE(r.ok) << what << ": " << r.describe();
    }

    // The memory a link of a chain by frames, measured in Debug (the figures
    // in the test's record, printed by the final code), each bound the
    // link's composition below with about a tenth of slack. A frame past
    // the inline eight lies in a block of FrameStack's, the blocks doubling:
    // between n and 4n links 1.024 frames a link are allocated at 2000 and
    // 8000, 1.067 at 120 and 480. A link of the chain is one link of the
    // walk's KeptWay too, 48 B (the anchor of the object its pointer leads
    // to), in a vector doubling with a copy: 49 B a link at 2000 and 8000
    // where the run's peak falls after a growth, up to 74 B where it falls
    // inside one (the old block and the new alive), 98 B allocated; at 120
    // and 480, 51 B, up to 77 B, and 102 B allocated (DESIGN 1528). The
    // writer: the frame of a link's fields (no Commit where no view is in
    // force) and the object held for it, beside the 4 bytes written, 131 B
    // peak and 161 B allocated a link before package 1507's way, and the
    // way: the frame's place (16 B more of a frame of 80 B, 17.1 B a link)
    // and the link, at most 225 B peak and 281 B allocated; the final code
    // prints 194 B and 275 B. The reader: the same frame, the object it
    // makes and holds, its field marks, 150 B peak and 151 B allocated a
    // link before the way, and the way: the frame's place and count of the
    // program's runs (24 B more of a frame of 136 B, 24.6 B a link) and the
    // link, at most 249 B peak and 274 B allocated; the final code prints
    // 224 B and 274 B
    constexpr memory_linearity::Options WriterMemory{.n = 120, .peak_per_unit = 250, .allocated_per_unit = 310};
    constexpr memory_linearity::Options ReaderMemory{.n = 2000, .peak_per_unit = 275, .allocated_per_unit = 300};
}

// The frames' memory a level, by frames from the first level (the hook):
// the writer at 120 and 480 links (the 1000 levels it takes), the reader at
// 2000 and 8000 under a raised max_depth
TEST(CborGraph_Tests, FramesMemoryIsLinearInTheDepth) {
    using namespace cbor_frames;
    walks_by_frames hook(true);
    linear_in("memory_encode", [](size_t n) { return mlink_of(n); }, [](const tracked_ptr<mlink>& c) { return cbor::encode(c).has_value(); }, WriterMemory);
    cbor::options o;
    o.max_depth = 1 << 20;
    linear_in("memory_decode", [](size_t n) { return mlink_bytes(n); },
              [&](const std::vector<byte>& b) { return cbor::decode<tracked_ptr<mlink>>(sgcl::span<const byte>(b.data(), b.size()), o).has_value(); }, ReaderMemory);
}

// The path of a failure inside a map inside a map, by frames: each map's
// key is the one of its own entry, where the outer map took the inner
// map's previous key (graph_fuzz, regression-frames-map-path)
TEST(CborGraph_Tests, FramesPathThroughMapsInMaps) {
    using namespace cbor_frames;
    // {3: {"a": {3: {"x": null, "y": <cut>}}}}
    const auto b = bytes("a103a16161a103a26178f66179");
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        auto r = cbor::decode<tracked_ptr<ctree>>(b);
        ASSERT_FALSE(r) << frames;
        EXPECT_EQ(r.error().code(), errc::unexpected_end) << frames;
        EXPECT_EQ(r.error().offset(), 13u) << frames;
        EXPECT_EQ(r.error().path(), "/named/a/named/y") << frames;
    }
}

// The object a pointer leads the writer to, held while its fields are
// written, as json's writer holds it (held_while_written.h): a getter, a
// value form or a to_json of a link below it lets go of the program's last
// pointer to it and collects, by frames from the first level (the hook) and
// below the calls' 32 levels, the victim's frame past the eight a walk keeps
// on its stack. Nothing of the victim dies while the writer owes its fields,
// the bytes are the chain's as it stood when the writing began, and the
// victim dies once the writing ends. The count pass before the walk calls
// the getters and the value forms too: the call that lets go is the walk's
TEST(CborGraph_Tests, FramesHoldAnObjectTheProgramLetsGoOf) {
    using namespace cbor_frames;
    using namespace held_while_written;
    const sgcl::mapper_view<held_link> view = link_view();
    auto write = [&](const held_link& l) -> std::string {
        auto w = cbor::encode(l, view);
        return w ? hexs(*w) : "error " + std::string(w.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (trigger k : {trigger::getter, trigger::value_form, trigger::to_json}) {
            const outcome o = run(k, write);
            ASSERT_TRUE(o.fired) << from_first << " " << int(k);
            EXPECT_EQ(o.seen_dead, 0) << from_first << " " << int(k) << ": the victim died while the writer owed its fields";
            EXPECT_EQ(o.written, o.unchanged) << from_first << " " << int(k);
            EXPECT_EQ(o.unchanged.rfind("error", 0), std::string::npos) << o.unchanged;
            EXPECT_EQ(o.dead_after, 1) << from_first << " " << int(k);
        }
    }
}

// The reader's holds (the twin of JsonTyped_Tests.FramesReadersHoldWhatTheProgramLetsGoOf):
// a setter that drops the value it was given and collects, and one that lets
// go of the pointer leading to a link whose fields are still to read, through
// its parent's place, which the program kept from an earlier setter (the
// readers' form of held_while_written.h). By frames from the first level (the
// hook) and below the calls' 32 levels: the open link is held until its fields
// are read, a dropped one let go of once its setter returns. With the reader's
// holds taken out both fail (the reviewer's probe of package 1493)
TEST(CborGraph_Tests, FramesReaderHoldsWhatTheProgramLetsGoOf) {
    using namespace cbor_frames;
    using namespace held_while_written;
    using namespace held_while_written::reading;
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (setter_does what : {setter_does::drops_given, setter_does::lets_go_of_parent}) {
            const mapper<held_link> m = link_mapper<held_link>(what);
            std::vector<byte> b;
            off_frame([&] {
                tracked_ptr<held_link> head = plain_chain<held_link>();
                auto w = cbor::encode(*head, m).value();
                b.assign(w.begin(), w.end());
            });
            const auto o = run<held_link>(what, [&]() -> std::string {   // reading::read_outcome
                auto r = cbor::decode<held_link>(sgcl::span<const byte>(b.data(), b.size()), m);
                return r ? shape(*r) : "error " + std::string(r.error().message().as_string_view());
            });
            EXPECT_EQ(o.seen_dead, 0) << from_first << " " << int(what) << ": the link died while it was read";
            EXPECT_EQ(o.shape, cut()) << from_first << " " << int(what);
            EXPECT_EQ(o.dead_after, 1) << from_first << " " << int(what);
        }
    }
}

// The writers' holds where no view is in force (cbor's hold counted on the
// value's first frame, no Commit frame pushed; json's alike), the program's
// code a to_json that lets go and collects. With cbor's writer's holds taken
// out the cbor case fails (the reviewer's probe of package 1493)
TEST(CborGraph_Tests, FramesWritersHoldWithoutAView) {
    using namespace cbor_frames;
    using namespace held_while_written;
    auto cw = [](const held_link& l) -> std::string {
        auto w = cbor::encode(l);
        return w ? hexs(*w) : "error " + std::string(w.error().message().as_string_view());
    };
    auto jw = [](const held_link& l) -> std::string {
        auto w = json::stringify(l);
        return w ? std::string(w->as_string_view()) : "error " + std::string(w.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (int which = 0; which < 2; ++which) {
            const outcome o = which ? run(trigger::to_json, jw) : run(trigger::to_json, cw);
            ASSERT_TRUE(o.fired) << which << " " << from_first;
            EXPECT_EQ(o.seen_dead, 0) << which << " " << from_first;
            EXPECT_EQ(o.written, o.unchanged) << which << " " << from_first;
            EXPECT_EQ(o.unchanged.rfind("error", 0), std::string::npos) << o.unchanged;
            EXPECT_EQ(o.dead_after, 1) << which << " " << from_first;
        }
    }
}

// An enumeration of an unsigned type (DESIGN 1565, round 4, point 7): written
// as the unsigned integer it is and read back, a 64-bit one's of 2^63 or more
// too, flat, in a vector and as a map's value; a signed 64-bit one's minimum
// and an unsigned 8-bit one's 200 the controls. On the code before, an
// unsigned 64-bit value of 2^63 or more went out as a negative integer (2^63
// as 3b7fffffffffffffff) and decode refused it
namespace {
    enum class ce_u64 : uint64_t {};
    enum class ce_u8 : uint8_t {};
    enum class ce_i64 : int64_t {};

    template<class E>
    struct ce_box {
        E e{};
        sgcl::vector<E> l;
        sgcl::sorted_map<int32_t, E> m;

        void describe(sgcl::field_list& f) {
            f.add("e", e).number(1);
            f.add("l", l).number(2);
            f.add("m", m).number(3);
        }
    };

    template<class E>
    void ce_round(std::underlying_type_t<E> v, const char* name) {
        ce_box<E> x;
        x.e = E(v);
        x.l.push_back(E(v));
        x.l.push_back(E(std::underlying_type_t<E>(1)));
        x.m.insert_or_assign(7, E(v));
        auto b = cbor::encode(x);
        ASSERT_TRUE(b.has_value()) << name;
        auto r = cbor::decode<ce_box<E>>(*b);
        ASSERT_TRUE(r.has_value()) << name << ": " << r.error().message() << " " << hexs(*b);
        EXPECT_EQ(std::underlying_type_t<E>(r->e), v) << name;
        ASSERT_EQ(r->l.size(), 2u) << name;
        EXPECT_EQ(std::underlying_type_t<E>(r->l[0]), v) << name;
        ASSERT_EQ(r->m.size(), 1u) << name;
        EXPECT_EQ(std::underlying_type_t<E>(r->m.begin()->second), v) << name;
    }
}

TEST(CborGraph_Tests, AnUnsignedEnumIsWrittenUnsigned) {
    ce_round<ce_u64>(uint64_t(1) << 63, "uint64 2^63");
    ce_round<ce_u64>(UINT64_MAX, "uint64 max");
    ce_round<ce_u8>(200, "uint8 200");
    ce_round<ce_i64>(INT64_MIN, "int64 min");
    // 2^63 as the unsigned integer 1b8000000000000000 (RFC 8949, major type 0)
    ce_box<ce_u64> x;
    x.e = ce_u64(uint64_t(1) << 63);
    auto b = cbor::encode(x);
    ASSERT_TRUE(b.has_value());
    EXPECT_NE(hexs(*b).find("1b8000000000000000"), std::string::npos) << hexs(*b);
}

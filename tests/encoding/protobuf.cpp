//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// protobuf. Against protoc (tools/protobuf_oracle.py writes protobuf_tests.h):
// 750 messages of test.proto and test2.proto — every scalar type, repeated
// and packed, maps, a oneof, explicit presence, nesting, a tree, proto2's
// required, defaults and unpacked numbers — encoded by protoc from its text
// format: each decoded here into the types tools/sgcl_protoc.py writes of the
// same files (protobuf/test.pb.h), its proto3 JSON the JSON of the mapping,
// and encoded back to protoc's bytes, byte for byte, also from that JSON.
// Then the reading's rules (the last scalar, merged messages, packed and not,
// truncation, unknown fields kept, groups skipped) and its refusals at their
// places (cut, wire types, numbers, lengths, depth, UTF-8, required). Last,
// what the four walks by frames hold while the program's code runs
// (held_while_written.h).
#include <tests/encoding/common.h>
#include <tests/encoding/held_while_written.h>
#include <tests/encoding/protobuf_tests.h>
#include <tests/encoding/protobuf/test.pb.h>
#include <tests/encoding/protobuf/test2.pb.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace sgcl::encoding;

namespace {
    sgcl::vector<byte> bytes(std::string_view s) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    std::string text_of(const sgcl::vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string hex_of(std::string_view s) {
        return std::string(hex::encode(bytes(s)).as_string_view());
    }

    template<class M>
    void check(const protobuf_oracle::pb_case& c) {
        auto m = protobuf::decode<M>(bytes(c.wire));
        ASSERT_TRUE(m) << c.message << " " << hex_of(c.wire) << ": " << m.error().message();
        const json want = json::parse(string(c.json)).value();
        const json got = protobuf::to_json(*m);
        EXPECT_EQ(got, want) << c.message << "\n  protoc: " << c.json << "\n  here:   " << got.to_string();
        EXPECT_EQ(hex_of(text_of(protobuf::encode(*m))), hex_of(c.wire)) << c.message << " " << c.json;
        auto back = protobuf::from_json<M>(want);
        ASSERT_TRUE(back) << c.json << ": " << back.error().message();
        EXPECT_EQ(hex_of(text_of(protobuf::encode(*back))), hex_of(c.wire)) << c.json;
        EXPECT_TRUE(deep_equal(*back, *m));
    }

    // A message of a field of All alone: the rest unknown, kept
    struct thin {
        int32_t i32 = 0;
        sgcl::vector<byte> unknown;

        void describe(field_list& f) {
            f.add("i32", i32).number(1);
            f.keep_unknown(unknown);
        }
    };

    // A message field behind two levels, an optional of a pointer and a
    // pointer to an optional (package 1242, round 1, review L1)
    struct twice_inner {
        int32_t a = 0;
        string s;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("s", s).number(2);
        }
    };

    struct twice_holder {
        optional<tracked_ptr<twice_inner>> inner;
        tracked_ptr<optional<twice_inner>> boxed;

        void describe(field_list& f) {
            f.add("inner", inner).number(17);
            f.add("boxed", boxed).number(18);
        }
    };

    // A map whose values are messages behind pointers, nested in itself
    // (package 1242, round 1: an entry without its value)
    struct pointed_values {
        sgcl::map<int32_t, tracked_ptr<pointed_values>> m;

        void describe(field_list& f) {
            f.add("m", m).number(4);
        }
    };

    // A type whose description throws the first time its table is made, held
    // in an optional the data may not give, beside a pointer (package 1242,
    // round 2: the holds' walk describes the types it looks at). One K a
    // test's shape: a type's table is made once a process
    template<int K>
    struct throws_once {
        static inline int described = 0;
        int32_t v = 0;

        void describe(field_list& f) {
            if (++described == 1) {
                throw std::runtime_error("the description refused once");
            }
            f.add("v", v).number(1);
        }
    };

    struct near_one {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    template<int K>
    struct far_holder {
        int32_t x = 0;
        tracked_ptr<near_one> b;
        optional<throws_once<K>> c;

        void describe(field_list& f) {
            f.add("x", x).number(1);
            f.add("b", b).number(2);
            f.add("c", c).number(3);
        }
    };

    struct packed_ints {
        sgcl::vector<int32_t> v;
        int32_t last = 0;
        int64_t wide = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("last", last).number(2);
            f.add("wide", wide).number(3);
        }
    };
}

TEST(Protobuf_Tests, AsProtocWritesIt) {
    size_t n = 0;
    for (const auto& c : protobuf_oracle::cases) {
        if (c.message == "All") {
            check<sgcl_test::All>(c);
        } else if (c.message == "Tree") {
            check<sgcl_test::Tree>(c);
        } else {
            check<sgcl_test2::Old>(c);
        }
        ++n;
    }
    EXPECT_EQ(n, 750u);
}

TEST(Protobuf_Tests, UnknownFieldsAreKept) {
    for (const auto& c : protobuf_oracle::cases) {
        if (c.message != "All") {
            continue;
        }
        auto t = protobuf::decode<thin>(bytes(c.wire)).value();
        auto rewritten = protobuf::encode(t);
        auto all = protobuf::decode<sgcl_test::All>(rewritten).value();
        auto orig = protobuf::decode<sgcl_test::All>(bytes(c.wire)).value();
        EXPECT_TRUE(deep_equal(all, orig)) << c.json;
        // clone keeps them too
        EXPECT_EQ(text_of(clone(t).unknown), text_of(t.unknown));
    }
}

namespace {
    // bytes held in one block (copied at once) beside bytes of a fixed size
    // (an element at a time)
    struct blobs {
        sgcl::vector<byte> data;
        std::array<byte, 4> tag = {};

        void describe(field_list& f) {
            f.add("data", data).number(1);
            f.add("tag", tag).number(2);
        }
    };
}

TEST(Protobuf_Tests, BytesInOneBlock) {
    // empty: written as nothing (proto3), read back empty
    blobs empty;
    EXPECT_TRUE(protobuf::encode(empty).size() == 6u);   // the fixed tag alone: 0x12 0x04 and its four bytes
    auto e = protobuf::decode<blobs>(protobuf::encode(empty).as_slice()).value();
    EXPECT_TRUE(e.data.empty());
    // the last wins, a shorter after a longer replaces it whole
    std::string w = "\x0a\x03" "abc" "\x0a\x01z" "\x12\x04wxyz";
    auto b = protobuf::decode<blobs>(bytes(w)).value();
    EXPECT_EQ(text_of(b.data), "z");
    EXPECT_EQ(char(b.tag[0]), 'w');
    EXPECT_EQ(char(b.tag[3]), 'z');
    // a length given as empty after bytes: empty again
    auto cleared = protobuf::decode<blobs>(bytes(std::string_view("\x0a\x02" "ab" "\x0a\x00", 6))).value();
    EXPECT_TRUE(cleared.data.empty());
    // a megabyte both ways, byte for byte
    blobs big;
    big.data = sgcl::vector<byte>(size_t(1) << 20);
    for (size_t i = 0; i < big.data.size(); ++i) {
        big.data[i] = byte(i * 131 + 7);
    }
    auto wire = protobuf::encode(big);
    auto back = protobuf::decode<blobs>(wire.as_slice()).value();
    ASSERT_EQ(back.data.size(), big.data.size());
    EXPECT_TRUE(std::equal(back.data.begin(), back.data.end(), big.data.begin()));
    // cut inside the bytes: refused
    EXPECT_FALSE(protobuf::decode<blobs>(wire.as_slice().first(wire.size() - 1)));
}

TEST(Protobuf_Tests, TheReadingsRules) {
    // the last scalar wins; packed and unpacked both taken; an int32 the low
    // 32 bits of a wider varint
    std::string w;
    w += "\x10\x01\x10\x02";              // last: 1, then 2
    w += "\x0a\x02\x01\x02";              // v packed: 1, 2
    w += "\x08\x03";                      // v unpacked: 3
    w += "\x10\xff\xff\xff\xff\x1f";      // last: 0x1ffffffff, truncated to -1
    auto p = protobuf::decode<packed_ints>(bytes(w)).value();
    ASSERT_EQ(p.v.size(), 3u);
    EXPECT_EQ(p.v[2], 3);
    EXPECT_EQ(p.last, -1);
    // a message given twice is merged
    std::string twice = "\x8a\x01\x02\x08\x05" "\x8a\x01\x03\x12\x01x";   // inner {a: 5} inner {s: "x"}
    auto m = protobuf::decode<sgcl_test::All>(bytes(twice)).value();
    ASSERT_TRUE(m.inner);
    EXPECT_EQ(m.inner->a, 5);
    EXPECT_EQ(m.inner->s, "x");
    // merge into a message there is: repeated appended
    sgcl_test::All all;
    all.ri32 = {1};
    ASSERT_TRUE(protobuf::merge(all, bytes("\x92\x01\x02\x02\x03")));
    ASSERT_EQ(all.ri32.size(), 3u);
    EXPECT_EQ(all.ri32[1], 2);
    // a group of an unknown field skipped whole
    std::string group = "\xab\x02" "\x08\x01" "\xac\x02" "\x08\x07";   // field 37 group {1: 1} end, then i32: 7
    auto g = protobuf::decode<sgcl_test::All>(bytes(group));
    ASSERT_TRUE(g) << g.error().message();
    EXPECT_EQ(g->i32, 7);
    // a oneof: the last alternative
    auto o = protobuf::decode<sgcl_test::All>(bytes("\xca\x01\x01y\xd0\x01\x09")).value();   // name: "y", number: 9
    ASSERT_TRUE(o.choice);
    EXPECT_EQ(o.choice->index(), 1u);
    // no bytes: the message of defaults, which proto3 writes as no bytes
    auto none = protobuf::decode<sgcl_test::All>(sgcl::span<const byte>());
    ASSERT_TRUE(none) << none.error().message();
    EXPECT_TRUE(deep_equal(*none, sgcl_test::All()));
    EXPECT_TRUE(protobuf::encode(*none).empty());
    EXPECT_EQ(protobuf::to_json(*none), json::object({}));
    // merge of no bytes leaves the message as it was; merge of a message's
    // own bytes appends its repeated fields again
    sgcl_test::All same;
    same.ri32 = {4};
    same.str = "s";
    ASSERT_TRUE(protobuf::merge(same, sgcl::span<const byte>()));
    EXPECT_EQ(same.ri32.size(), 1u);
    const auto own = protobuf::encode(same);
    ASSERT_TRUE(protobuf::merge(same, own));
    EXPECT_EQ(same.ri32.size(), 2u);
    EXPECT_EQ(same.str, "s");
    // proto2's defaults; required written at 0
    sgcl_test2::Old old;
    EXPECT_FALSE(old.name);
    EXPECT_EQ(hex_of(text_of(protobuf::encode(old))), "0800");
}

TEST(Protobuf_Tests, AMapEntryWithoutItsValueReadsAnEmptyMessageBehindAPointer) {
    // m {1: <no value>} at depths 1 to 4 (each level the value of key 1 of
    // the one above): protoc --decode of `message D { map<int32, D> m = 4; }`
    // reads every missing value as an empty message, value {}, and its
    // --encode writes it with the value (12 00); the hex here is protoc's.
    // On the merge base a value behind a pointer read as a null pointer,
    // written without it, its JSON null, which from_json refused
    const char* const given[] = {"22020801", "22080801120422020801", "220e0801120a22080801120422020801", "221408011210220e0801120a22080801120422020801"};
    const char* const protoc[] = {"220408011200", "220a08011206220408011200", "22100801120c220a08011206220408011200",
                                  "22160801121222100801120c220a08011206220408011200"};
    std::string json_of = "{}";
    for (int d = 0; d < 4; ++d) {
        json_of = "{\"m\":{\"1\":" + json_of + "}}";
        const auto in = hex::decode(given[d]).value();
        auto m = protobuf::decode<pointed_values>(in);
        ASSERT_TRUE(m) << m.error().message();
        const pointed_values* at = &*m;
        for (int k = 0; k <= d; ++k) {
            ASSERT_EQ(at->m.size(), 1u) << "depth " << d + 1 << " level " << k;
            const auto it = at->m.find(1);
            ASSERT_TRUE(it != at->m.end() && it->second) << "depth " << d + 1 << " level " << k;
            at = it->second.get();
        }
        EXPECT_TRUE(at->m.empty());
        EXPECT_EQ(hex_of(text_of(protobuf::encode(*m))), protoc[d]) << "depth " << d + 1;
        const json j = protobuf::to_json(*m);
        EXPECT_EQ(j, json::parse(string(json_of)).value()) << j.to_string();
        auto back = protobuf::from_json<pointed_values>(j);
        ASSERT_TRUE(back) << back.error().message();
        EXPECT_TRUE(deep_equal(*back, *m));
    }
}

TEST(Protobuf_Tests, ADescriptionThatThrowsReachesTheCaller) {
    // decode's page: decode throws what the description throws. x: 1 (08 01);
    // b: {v: 2} (12 02 08 02), a pointer; c: {v: 5} (1a 02 08 05). On
    // 6dcbb5e1c the holds' walk, noexcept, described c's type when a pointer
    // was met, and its exception ended the program.
    // A type's table is made once and kept for the rest of the program
    // (field_list's page): only the first run of this test in a process
    // meets the descriptions that throw; a later one (a repeated pass) finds
    // the tables the first made, nothing described again, and reads
    const sgcl::vector<byte> given = bytes(std::string("\x08\x01\x1a\x02\x08\x05", 6));
    const sgcl::vector<byte> pointer = bytes(std::string("\x08\x01\x12\x02\x08\x02", 6));
    if (throws_once<2>::described != 0) {
        ASSERT_EQ(throws_once<2>::described, 2) << "a later run: the first one made the tables";
        ASSERT_EQ(throws_once<3>::described, 2);
        auto read = protobuf::decode<far_holder<2>>(given);
        ASSERT_TRUE(read) << read.error().message();
        ASSERT_TRUE(read->c);
        EXPECT_EQ(read->c->v, 5);
        auto after = protobuf::decode<far_holder<3>>(pointer);
        ASSERT_TRUE(after) << after.error().message();
        ASSERT_TRUE(after->b);
        EXPECT_EQ(after->b->v, 2);
        EXPECT_FALSE(after->c);
        EXPECT_EQ(throws_once<1>::described, 0);
        EXPECT_EQ(throws_once<2>::described, 2);
        EXPECT_EQ(throws_once<3>::described, 2);
        return;
    }
    // no pointer met, c not given: read, c's type never described
    auto none = protobuf::decode<far_holder<1>>(bytes(std::string("\x08\x01", 2)));
    ASSERT_TRUE(none) << none.error().message();
    EXPECT_EQ(none->x, 1);
    EXPECT_EQ(throws_once<1>::described, 0);
    // c given: its message's opening describes it, the exception passes;
    // the next decode reads
    EXPECT_THROW((void)protobuf::decode<far_holder<2>>(given), std::runtime_error);
    auto again = protobuf::decode<far_holder<2>>(given);
    ASSERT_TRUE(again) << again.error().message();
    ASSERT_TRUE(again->c);
    EXPECT_EQ(again->c->v, 5);
    // a pointer met, c not given: the walk describes c's type, the exception
    // passes; the next decode decides again and reads
    EXPECT_THROW((void)protobuf::decode<far_holder<3>>(pointer), std::runtime_error);
    EXPECT_EQ(throws_once<3>::described, 1);
    auto after = protobuf::decode<far_holder<3>>(pointer);
    ASSERT_TRUE(after) << after.error().message();
    ASSERT_TRUE(after->b);
    EXPECT_EQ(after->b->v, 2);
    EXPECT_FALSE(after->c);
    EXPECT_EQ(throws_once<3>::described, 2);
}

TEST(Protobuf_Tests, AMessageFieldBehindTwoLevelsGivenTwiceIsMerged) {
    // inner {a: 5} inner {s: "x"} as field 17, then the same as field 18:
    // protoc --decode of `message M { Inner inner = 17; }` over these bytes
    // prints inner { a: 5 s: "x" } (on 729116540 an optional of a pointer
    // and a pointer to an optional kept the last occurrence alone, s: "x")
    std::string w = "\x8a\x01\x02\x08\x05" "\x8a\x01\x03\x12\x01x";
    w += "\x92\x01\x02\x08\x05" "\x92\x01\x03\x12\x01x";
    auto m = protobuf::decode<twice_holder>(bytes(w));
    ASSERT_TRUE(m) << m.error().message();
    ASSERT_TRUE(m->inner && *m->inner);
    EXPECT_EQ((*m->inner)->a, 5);
    EXPECT_EQ((*m->inner)->s, "x");
    ASSERT_TRUE(m->boxed && *m->boxed);
    EXPECT_EQ((*m->boxed)->a, 5);
    EXPECT_EQ((*m->boxed)->s, "x");
}

TEST(Protobuf_Tests, RefusesWithThePlace) {
    struct Case {
        std::string_view wire;
        errc code;
        uint64_t at;
    };
    for (const Case& c : {Case{std::string_view("\x08", 1), errc::unexpected_end, 1}, Case{std::string_view("\x08\x80", 2), errc::unexpected_end, 1},
                          Case{std::string_view("\x00\x01", 2), errc::syntax, 0}, Case{std::string_view("\x0e\x01", 2), errc::syntax, 0},
                          Case{std::string_view("\x0c", 1), errc::syntax, 0}, Case{std::string_view("\x72\x05" "ab", 4), errc::unexpected_end, 0},
                          Case{std::string_view("\x08\xff\xff\xff\xff\xff\xff\xff\xff\xff\x7f", 11), errc::out_of_range, 1},
                          Case{std::string_view("\x09" "1234567", 8), errc::unexpected_end, 0}, Case{std::string_view("\x72\x01\xff", 3), errc::invalid_utf8, 0},
                          Case{std::string_view("\x0a\x01" "x", 3), errc::type_mismatch, 0}, Case{std::string_view("\x8b\x01", 2), errc::unexpected_end, 2}}) {
        auto m = protobuf::decode<sgcl_test::All>(bytes(c.wire));
        ASSERT_FALSE(m) << hex_of(c.wire);
        EXPECT_EQ(m.error().code(), c.code) << hex_of(c.wire) << ": " << m.error().message();
        EXPECT_EQ(m.error().offset(), c.at) << hex_of(c.wire) << ": " << m.error().message();
    }
    // the path of a field deep inside
    auto e = protobuf::decode<sgcl_test::All>(bytes("\xa2\x01\x03\x12\x01\xff")).error();   // rinner[0].s invalid UTF-8
    EXPECT_EQ(e.path(), "/rinner/s");
    // nesting past max_depth
    std::string tree;
    for (int i = 0; i < 150; ++i) {
        std::string inner = tree;
        tree = "\x12";
        sgcl::vector<byte> len;
        varint::append(len, inner.size());
        tree += text_of(len);
        tree += inner;
    }
    EXPECT_EQ(protobuf::decode<sgcl_test::Tree>(bytes(tree)).error().code(), errc::depth_limit);
    protobuf::options o;
    o.max_depth = 200;
    EXPECT_TRUE(protobuf::decode<sgcl_test::Tree>(bytes(tree), o));
    // proto2's required not there
    EXPECT_EQ(protobuf::decode<sgcl_test2::Old>(bytes("\x12\x01x")).error().code(), errc::missing_field);
    // UTF-8 not checked when asked so
    protobuf::options lax;
    lax.check_utf8 = false;
    EXPECT_TRUE(protobuf::decode<sgcl_test::All>(bytes("\x72\x01\xff"), lax));
    // JSON: an unknown name, a value of another type
    EXPECT_EQ(protobuf::from_json<sgcl_test::All>(json::parse(R"({"nope": 1})").value()).error().code(), errc::unknown_field);
    EXPECT_EQ(protobuf::from_json<sgcl_test::All>(json::parse(R"({"i32": "x"})").value()).error().code(), errc::type_mismatch);
    EXPECT_EQ(protobuf::from_json<sgcl_test::All>(json::parse(R"({"i32": 1e20})").value()).error().code(), errc::type_mismatch);
    EXPECT_EQ(protobuf::from_json<sgcl_test::All>(json::parse(R"({"by": "!!"})").value()).error().code(), errc::invalid_character);
    // JSON: either name, numbers as strings, URL base64 without padding, NaN
    auto j = protobuf::from_json<sgcl_test::All>(json::parse(R"({"big_number_field": "12", "i64": "-5", "by": "-_8", "db": "NaN", "color": 2})").value()).value();
    EXPECT_EQ(j.big_number_field, 12);
    EXPECT_EQ(j.i64, -5);
    EXPECT_EQ(j.by.size(), 2u);
    EXPECT_TRUE(std::isnan(j.db));
    EXPECT_EQ(j.color, sgcl_test::Color::GREEN);
    EXPECT_EQ(protobuf::to_json(j)["db"], json(string("NaN")));
}

namespace {
    // An alternative whose constructor from a bool throws: a variant
    // emplacing it is left valueless (valueless_by_exception)
    struct pb_boom {
        int32_t x = 0;

        pb_boom() = default;

        explicit pb_boom(bool) {
            throw std::runtime_error("boom");
        }

        void describe(field_list& f) {
            f.add("x", x).number(1);
        }
    };

    struct pb_holds_boom {
        int32_t before = 0;
        optional<sgcl::variant<int32_t, pb_boom>> choice;

        void describe(field_list& f) {
            f.add("before", before).number(1);
            f.add("choice", choice).oneof({"n", "b"}, {2, 3});
        }
    };
}

// A oneof whose variant is valueless by an exception is written as a oneof
// with nothing set: encode wrote no field already, to_json followed the null
// alternative into a null description (a crash) and now leaves the field
// out as well
TEST(Protobuf_Tests, ValuelessOneofIsUnset) {
    pb_holds_boom m;
    m.before = 5;
    m.choice.emplace();
    try {
        m.choice->emplace<1>(true);
    } catch (const std::runtime_error&) {
    }
    ASSERT_TRUE(m.choice->valueless_by_exception());
    pb_holds_boom unset;
    unset.before = 5;
    const auto wire = protobuf::encode(m);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(wire.data()), wire.size()), "\x08\x05");
    EXPECT_EQ(protobuf::to_json(m), protobuf::to_json(unset));
    EXPECT_EQ(protobuf::to_json(m), json::object({{"before", 5}}));
}

// ---------------------------------------------------------------- what the walks by frames hold (package 1502)

// The message a pointer leads a writer to, held while its fields are
// written (held_while_written.h): a getter, or a value form, of a link below
// it lets go of the program's last pointer to it and collects, the victim's
// frame past the eight a walk keeps on its stack (protobuf's walks go by
// frames from the third message on). Nothing of the victim dies while the
// writer owes its fields, the bytes and the JSON are the chain's as it stood
// when the writing began, and the victim dies once the writing ends. On the
// old code a frame kept the message by its place alone, in memory the
// collector does not read, and it died under the writing
TEST(Protobuf_Tests, WritersHoldWhatTheProgramLetsGoOf) {
    using namespace held_while_written;
    const mapper_view<pb_link> view = pb_link_view();
    auto encode = [&](const pb_link& l) -> std::string {
        return text_of(protobuf::encode(l, view));
    };
    auto to_json = [&](const pb_link& l) -> std::string {
        return std::string(protobuf::to_json(l, view).to_string().as_string_view());
    };
    for (int which = 0; which < 2; ++which) {
        for (trigger k : {trigger::getter, trigger::value_form}) {
            const outcome o = which ? pb_run(k, to_json) : pb_run(k, encode);
            ASSERT_TRUE(o.fired) << which << " " << int(k);
            EXPECT_EQ(o.seen_dead, 0) << which << " " << int(k) << ": the victim died while the writer owed its fields";
            EXPECT_EQ(o.written, o.unchanged) << which << " " << int(k);
            EXPECT_EQ(o.dead_after, 1) << which << " " << int(k);
        }
    }
}

// The readers, the program's setters run while they read: a setter that
// drops the value it was given (read whole: nothing of it is read again)
// and collects, and one that lets go of the pointer leading to a link whose
// fields are still to read, through its parent's place, which the program
// kept from an earlier setter. From the wire format (decode) and from the
// JSON (from_json): the open link is held until its fields are read, a
// dropped one is let go of once its setter returns
TEST(Protobuf_Tests, ReadersHoldWhatTheProgramLetsGoOf) {
    using namespace held_while_written;
    using namespace held_while_written::reading;
    std::string wire;
    json doc;
    off_frame([&] {
        tracked_ptr<pb_link> head = plain_chain<pb_link>();
        wire = text_of(protobuf::encode(*head));
        doc = protobuf::to_json(*head);
    });
    const sgcl::vector<byte> data = bytes(wire);
    for (bool from_json : {false, true}) {
        for (setter_does what : {setter_does::drops_given, setter_does::lets_go_of_parent}) {
            const mapper<pb_link> m = link_mapper<pb_link>(what);
            const read_outcome o = run<pb_link>(what, [&]() -> std::string {
                expected<pb_link, protobuf::error> r = from_json ? protobuf::from_json(doc, m) : protobuf::decode(data.as_span(), m);
                return r ? shape(*r) : "error " + std::string(r.error().message().as_string_view());
            });
            EXPECT_EQ(o.seen_dead, 0) << from_json << " " << int(what) << ": the link died while it was read";
            EXPECT_EQ(o.shape, cut()) << from_json << " " << int(what);
            EXPECT_EQ(o.dead_after, 1) << from_json << " " << int(what);
        }
    }
}

namespace pb_concurrent {
    using namespace sgcl;

    // a message whose next is not its last field: an item holding one opens
    // a frame (protobuf's walks write two messages deep in their places)
    struct pb_deep {
        tracked_ptr<pb_deep> next;
        int64_t x = 7;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("x", x).number(2);
        }
    };

    struct pb_item {
        tracked_ptr<pb_deep> sub;
        int64_t id = 0;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("sub", sub).number(1);
            f.add("id", id).number(2);
            f.add("tail", tail).number(3);
        }

        friend bool operator==(const pb_item& a, const pb_item& b) noexcept {
            return a.id == b.id;
        }
        friend bool operator<(const pb_item& a, const pb_item& b) noexcept {
            return a.id < b.id;
        }
    };

    // a message holding a container of items: a concurrent set, a map, a
    // list, a hashed map, a hashed set of pointers, a vector, a deque (one of
    // them filled)
    struct pb_bag {
        tracked_ptr<pb_bag> next;
        concurrent::sorted_set<pb_item> s;
        sgcl::sorted_map<int32_t, pb_item> m;
        sgcl::list<pb_item> l;
        sgcl::map<int32_t, pb_item> hm;
        sgcl::set<tracked_ptr<pb_item>> hs;
        sgcl::vector<pb_item> v;
        sgcl::deque<pb_item> d;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("s", s).number(2);
            f.add("m", m).number(3);
            f.add("l", l).number(4);
            f.add("hm", hm).number(5);
            f.add("hs", hs).number(6);
            f.add("v", v).number(7);
            f.add("d", d).number(8);
        }
    };

    // the same messages read back, the containers vectors and maps
    struct pb_bag_read {
        tracked_ptr<pb_bag_read> next;
        sgcl::vector<pb_item> s;
        sgcl::sorted_map<int32_t, pb_item> m;
        sgcl::vector<pb_item> l;
        sgcl::sorted_map<int32_t, pb_item> hm;
        sgcl::vector<pb_item> hs;
        sgcl::vector<pb_item> v;
        sgcl::vector<pb_item> d;

        void describe(field_list& f) {
            f.add("next", next).number(1);
            f.add("s", s).number(2);
            f.add("m", m).number(3);
            f.add("l", l).number(4);
            f.add("hm", hm).number(5);
            f.add("hs", hs).number(6);
            f.add("v", v).number(7);
            f.add("d", d).number(8);
        }
    };

    enum class holder : uint8_t { set, map, list, hashed_map, hashed_set, vec, deq };

    // the container the first item whose fields are written (its id's
    // getter) erases its other elements from, once, with two collections
    // after and the memory given out again: what another thread may do at
    // any moment to a concurrent container (its page: every member from any
    // thread, concurrently with any other), and the program's own code to a
    // map, a list, a hashed map or set, whose iteration an erasure of other
    // elements leaves valid (their pages: only the erased elements'
    // iterators are invalidated), and to a vector and a deque, whose pop_back
    // leaves the elements before valid. The first item is id 1000 in every
    // container with an order of its own; a hashed one's first is its
    // iteration's
    pb_bag* erase_from = nullptr;
    holder erase_kind = holder::set;
    int64_t first_written = 0;

    void erase_others(int64_t id) {
        if (!erase_from) {
            return;
        }
        pb_bag* b = erase_from;
        erase_from = nullptr;
        first_written = id;
        for (int64_t i = 0; i < 64; ++i) {
            if (1000 + i == id) {
                continue;
            }
            pb_item key;
            key.id = 1000 + i;
            if (erase_kind == holder::set) {
                b->s.erase(key);
            } else if (erase_kind == holder::map) {
                b->m.erase(int32_t(1000 + i));
            } else if (erase_kind == holder::hashed_map) {
                b->hm.erase(int32_t(1000 + i));
            }
        }
        if (erase_kind == holder::list) {
            b->l.remove_if([id](const pb_item& e) noexcept { return e.id != id; });
        } else if (erase_kind == holder::hashed_set) {
            sgcl::vector<tracked_ptr<pb_item>> others;
            for (const tracked_ptr<pb_item>& e : b->hs) {
                if (e->id != id) {
                    others.push_back(e);
                }
            }
            for (const tracked_ptr<pb_item>& e : others) {
                b->hs.erase(e);
            }
            others.clear();
        } else if (erase_kind == holder::vec) {
            while (b->v.size() > 1) {
                b->v.pop_back();
            }
        } else if (erase_kind == holder::deq) {
            while (b->d.size() > 1) {
                b->d.pop_back();
            }
        }
        collector::force_collect(true);
        collector::force_collect(true);
        sgcl::vector<tracked_ptr<pb_item>> fill;
        for (int64_t i = 0; i < 4000; ++i) {
            tracked_ptr<pb_item> f = make_tracked<pb_item>();
            f->id = 777000 + i;
            f->tail = 777000 + i;
            fill.push_back(f);
        }
    }

    mapper_view<pb_bag> bag_view() {
        const mapper_view<pb_item> item({
            {"sub", &pb_item::sub, {.number = 1}},
            {"id", [](const pb_item& i) {
                 const auto read_first = i.id;   // read first: the code below may destroy it (DESIGN 1667)
                 erase_others(i.id);
                 return read_first;
             }, {.number = 2}},
            {"tail", &pb_item::tail, {.number = 3}},
        });
        return mapper_view<pb_bag>({
            {"next", &pb_bag::next, {.number = 1}},
            {"s", &pb_bag::s, item, {.number = 2}},
            {"m", &pb_bag::m, item, {.number = 3}},
            {"l", &pb_bag::l, item, {.number = 4}},
            {"hm", &pb_bag::hm, item, {.number = 5}},
            {"hs", &pb_bag::hs, item, {.number = 6}},
            {"v", &pb_bag::v, item, {.number = 7}},
            {"d", &pb_bag::d, item, {.number = 8}},
        });
    }

    // a chain of `levels` bags, the deepest's container of ids 1000 to 1063
    // (each item's sub two messages deep, so that it opens a frame), written
    // with the container changed under it
    template<class Write>
    SGCL_NOINLINE std::string write_erasing(holder kind, size_t levels, Write write) {
        std::string out;
        off_frame([&] {
            tracked_ptr<pb_bag> head = make_tracked<pb_bag>();
            tracked_ptr<pb_bag> at = head;
            for (size_t i = 1; i < levels; ++i) {
                at->next = make_tracked<pb_bag>();
                at = at->next;
            }
            for (int64_t i = 0; i < 64; ++i) {
                pb_item e;
                e.sub = make_tracked<pb_deep>();
                e.sub->next = make_tracked<pb_deep>();
                e.id = 1000 + i;
                e.tail = 5000 + i;
                if (kind == holder::set) {
                    at->s.insert(e);
                } else if (kind == holder::map) {
                    at->m.try_emplace(int32_t(1000 + i), e);
                } else if (kind == holder::list) {
                    at->l.push_back(e);
                } else if (kind == holder::hashed_map) {
                    at->hm.try_emplace(int32_t(1000 + i), e);
                } else if (kind == holder::hashed_set) {
                    tracked_ptr<pb_item> h = make_tracked<pb_item>();
                    *h = e;
                    at->hs.insert(h);
                } else if (kind == holder::vec) {
                    at->v.push_back(e);
                } else {
                    at->d.push_back(e);
                }
            }
            erase_from = at.get();
            erase_kind = kind;
            first_written = 0;
            out = write(*head, bag_view());
            erase_from = nullptr;
        });
        return out;
    }
}

// A container's element erased while the container is written (here by the
// program's getter of its first element, collected after: a concurrent
// set's by what another thread may do at any moment, a map's and a list's
// other elements by the program) is not written from its freed place:
// the old frames kept the places of a set's, a map's and a list's elements
// past the container's iteration, which alone keeps an element that may be
// erased (the json writer's finding of entry 1480's round 1). The elements
// are now written inside the iteration, which no longer meets the erased.
// A hashed map was written in the order of its keys from places core's
// sorted iteration gathered before the first entry was written (the review's
// D1), and a vector and a deque from places taken before the program's code
// ran (D4): each is now written inside its iteration (the hashed map staged
// and put in key order after it) or by index, the count read again
TEST(Protobuf_Tests, WritersKeepNoPlaceOfAContainersElement) {
    using namespace pb_concurrent;
    for (holder kind : {holder::set, holder::map, holder::list, holder::hashed_map, holder::hashed_set, holder::vec, holder::deq}) {
        for (size_t levels : {size_t(1), size_t(4)}) {
            const std::string json_text = write_erasing(kind, levels, [](const pb_bag& b, const mapper_view<pb_bag>& v) {
                return std::string(protobuf::to_json(b, v).to_string().as_string_view());
            });
            const int64_t first = first_written;
            EXPECT_TRUE(first >= 1000 && first < 1064) << int(kind) << " " << levels;
            EXPECT_TRUE(kind == holder::hashed_map || kind == holder::hashed_set || first == 1000) << int(kind) << " " << levels;
            EXPECT_NE(json_text.find("\"" + std::to_string(first) + "\""), std::string::npos) << int(kind) << " " << levels << ": " << json_text.substr(0, 300);
            for (int64_t i = 0; i < 64; ++i) {
                if (1000 + i != first) {
                    EXPECT_EQ(json_text.find("\"" + std::to_string(1000 + i) + "\""), std::string::npos) << int(kind) << " " << levels << ": " << json_text.substr(0, 400);
                }
            }
            EXPECT_EQ(json_text.find("777"), std::string::npos) << int(kind) << " " << levels;
            const std::string wire = write_erasing(kind, levels, [](const pb_bag& b, const mapper_view<pb_bag>& v) {
                return text_of(protobuf::encode(b, v));
            });
            const int64_t first_encoded = first_written;
            const sgcl::vector<byte> data = bytes(wire);
            auto back = protobuf::decode<pb_bag_read>(data.as_span());
            ASSERT_TRUE(back) << int(kind) << " " << levels << ": " << back.error().message();
            const pb_bag_read* deepest = &*back;
            while (deepest->next) {
                deepest = deepest->next.get();
            }
            // the first element alone: none erased before the iteration met it
            std::vector<std::pair<int64_t, int64_t>> got;
            for (const pb_item& e : deepest->s) {
                got.emplace_back(e.id, e.tail);
            }
            for (const auto& [k, e] : deepest->m) {
                got.emplace_back(e.id, e.tail);
            }
            for (const pb_item& e : deepest->l) {
                got.emplace_back(e.id, e.tail);
            }
            for (const auto& [k, e] : deepest->hm) {
                got.emplace_back(e.id, e.tail);
            }
            for (const sgcl::vector<pb_item>* c : {&deepest->hs, &deepest->v, &deepest->d}) {
                for (const pb_item& e : *c) {
                    got.emplace_back(e.id, e.tail);
                }
            }
            const std::vector<std::pair<int64_t, int64_t>> want = {{first_encoded, first_encoded + 4000}};
            EXPECT_EQ(got, want) << int(kind) << " " << levels << ": " << got.size() << " written";
        }
    }
}

namespace pb_concurrent {
    // the messages read back into a set, a map and a list, and into vectors
    // and a hash map
    struct pb_kept_nodes {
        tracked_ptr<pb_kept_nodes> next;
        sgcl::sorted_set<pb_item> s;
        sgcl::sorted_map<int32_t, pb_item> m;
        sgcl::list<pb_item> l;
    };

    struct pb_kept_flat {
        tracked_ptr<pb_kept_flat> next;
        sgcl::vector<pb_item> s;
        sgcl::map<int32_t, pb_item> m;
        sgcl::deque<pb_item> l;
    };

    int collect_left = 0;

    // the setter of an item's id: at the last item of every container (id
    // 1063) two collections and the memory given out again, while the items before
    // it lie read in their places (a vector's, a deque's, a list's) or made
    // apart (a set's, a map's)
    void kept_id(pb_item& i, int64_t v) {
        i.id = v;
        if (v == 1063 && collect_left > 0) {
            --collect_left;
            collector::force_collect(true);
            collector::force_collect(true);
            sgcl::vector<tracked_ptr<pb_item>> fill;
            for (int64_t k = 0; k < 4000; ++k) {
                tracked_ptr<pb_item> f = make_tracked<pb_item>();
                f->id = 777000 + k;
                f->tail = 777000 + k;
                fill.push_back(f);
            }
        }
    }

    template<class Bag>
    mapper<Bag> kept_mapper() {
        const mapper<pb_deep> deep({
            {"next", &pb_deep::next, &pb_deep::next, {.number = 1}},
            {"x", &pb_deep::x, &pb_deep::x, {.number = 2}},
        });
        const mapper<pb_item> item({
            {"sub", &pb_item::sub, &pb_item::sub, deep, {.number = 1}},
            {"id", kept_id, [](const pb_item& i) { return i.id; }, {.number = 2}},
            {"tail", &pb_item::tail, &pb_item::tail, {.number = 3}},
        });
        return mapper<Bag>({
            {"next", &Bag::next, &Bag::next, {.number = 1}},
            {"s", &Bag::s, &Bag::s, item, {.number = 2}},
            {"m", &Bag::m, &Bag::m, item, {.number = 3}},
            {"l", &Bag::l, &Bag::l, item, {.number = 4}},
        });
    }

    // every item of a container read whole: ids 1000 to 1063 (a hash map's
    // in its own order), each with its tail and its sub two messages deep
    template<class C>
    std::string kept_shape(const C& c) {
        std::vector<const pb_item*> items;
        for (const auto& x : c) {
            if constexpr (requires { x.second; }) {
                items.push_back(&x.second);
            } else {
                items.push_back(&x);
            }
        }
        std::sort(items.begin(), items.end(), [](const pb_item* a, const pb_item* b) { return a->id < b->id; });
        std::string out;
        int64_t want = 1000;
        for (const pb_item* e : items) {
            if (e->id != want || e->tail != want + 4000 || !e->sub || !e->sub->next || e->sub->next->x != 7) {
                out += std::to_string(e->id) + ":" + std::to_string(e->tail) + " ";
            }
            ++want;
        }
        if (want != 1064) {
            out += "count " + std::to_string(want - 1000);
        }
        return out;
    }
}

namespace pb_erasing {
    // The review's probe of package 1502 (its D2), made the tree's own: a bag
    // of 64 items, each holding a message two deep; the bag's tag setter
    // keeps the bag's place (the program's own choice), and the first item's
    // id setter erases the other items, as std allows while that one is
    // visited (a list's other nodes, a deque's and a vector's last ones),
    // and collects twice. A setter given an item its container destroyed
    // counts it: the item's destructor marks it by a volatile store
    using namespace sgcl;
    using pb_concurrent::pb_deep;

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    int seen_dead = 0;
    bool armed = false;
    void* bag = nullptr;
    void (*erase)(void*) = nullptr;

    struct item {
        tracked_ptr<pb_deep> sub;
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        item() = default;
        item(const item&) = default;
        item(item&&) = default;
        item& operator=(const item&) = default;
        item& operator=(item&&) = default;
        ~item() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("sub", sub).number(1);
            f.add("id", id).number(2);
            f.add("tail", tail).number(3);
        }
    };

    template<class C>
    struct holder {
        int64_t tag = 0;
        C l;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("l", l).number(2);
        }
    };

    template<class C>
    void erase_others(void* p) {
        auto* b = static_cast<holder<C>*>(p);
        if constexpr (std::is_same_v<C, sgcl::list<item>>) {
            b->l.remove_if([](const item& e) noexcept { return e.id != 1000; });
        } else {
            while (b->l.size() > 1) {
                b->l.pop_back();
            }
        }
    }

    template<class C>
    void set_tag(holder<C>& b, int64_t v) {
        b.tag = v;
        bag = &b;
        erase = &erase_others<C>;
    }

    void set_id(item& i, int64_t v) {
        if (i.magic != Alive) {
            ++seen_dead;
        }
        i.id = v;
        if (v == 1000 && armed && bag) {
            armed = false;
            erase(bag);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    template<class C>
    mapper<holder<C>> holder_mapper() {
        const mapper<pb_deep> deep({
            {"next", &pb_deep::next, &pb_deep::next, {.number = 1}},
            {"x", &pb_deep::x, &pb_deep::x, {.number = 2}},
        });
        const mapper<item> it({
            {"sub", &item::sub, &item::sub, deep, {.number = 1}},
            {"id", set_id, [](const item& i) { return i.id; }, {.number = 2}},
            {"tail", &item::tail, &item::tail, {.number = 3}},
        });
        return mapper<holder<C>>({
            {"tag", set_tag<C>, [](const holder<C>& b) { return b.tag; }, {.number = 1}},
            {"l", &holder<C>::l, &holder<C>::l, it, {.number = 2}},
        });
    }

    // an element by value or by pointer, made and read alike
    inline const item& item_of(const item& e) noexcept {
        return e;
    }

    inline const item& item_of(const tracked_ptr<item>& e) noexcept {
        return *e;
    }

    template<class E>
    E element_from(const item& e) {
        if constexpr (std::is_same_v<E, item>) {
            return e;
        } else {
            return make_tracked<item>(e);
        }
    }

    // each kind read by both readers: no setter is given a destroyed item,
    // and what the setter's erasure left is the field's result (want)
    template<class C>
    void read_erasing(const char* name, const std::string& want) {
        const mapper<holder<C>> m = holder_mapper<C>();
        std::string wire;
        json doc;
        off_frame([&] {
            holder<C> src;
            src.tag = 5;
            for (int64_t i = 0; i < 64; ++i) {
                item e;
                e.sub = make_tracked<pb_deep>();
                e.sub->next = make_tracked<pb_deep>();
                e.id = 1000 + i;
                e.tail = 5000 + i;
                src.l.push_back(element_from<typename C::value_type>(e));
            }
            wire = text_of(protobuf::encode(src));
            doc = protobuf::to_json(src);
        });
        const sgcl::vector<byte> data = bytes(wire);
        for (bool from_json : {false, true}) {
            int dead = -1;
            std::string got;
            off_frame([&] {
                seen_dead = 0;
                armed = true;
                expected<holder<C>, protobuf::error> r = from_json ? protobuf::from_json(doc, m) : protobuf::decode(data.as_span(), m);
                armed = false;
                bag = nullptr;
                dead = seen_dead;
                if (!r) {
                    got = "error " + std::string(r.error().message().as_string_view());
                    return;
                }
                int64_t want_id = 1000;
                for (const auto& x : r->l) {
                    const item& e = item_of(x);
                    if (e.id != want_id || e.tail != want_id + 4000 || !e.sub || !e.sub->next || e.sub->next->x != 7) {
                        got += std::to_string(e.id) + ":" + std::to_string(e.tail) + " ";
                    }
                    ++want_id;
                }
                got += "count " + std::to_string(r->l.size());
            });
            collector::force_collect(true);
            EXPECT_EQ(dead, 0) << name << " " << from_json << ": a setter was given an item its container had destroyed";
            EXPECT_EQ(got, want) << name << " " << from_json;
        }
    }
}

// The readers keep the places of a container's elements across the
// program's setters: a vector's, a deque's and a list's elements are read
// where they lie, in the container the reading made and holds, a set's and a
// map's are made apart in a managed block the reading holds and moved in at
// the field's end. Two collections run by the setter of the last element's
// id find every element before it whole, in both readers and every kind
// (shown on the base as now: what holds them is the reading's own). Then the
// setter of the first element erases the later ones (the review's D2): the
// readers kept every element's place in plain memory, made first, and gave
// the 63 erased ones to the setters (126 calls on destroyed items, on the
// base too). Now a vector's, a deque's and a list's messages by value are
// read one at a time as read_elements adds them, each in read_elements' own
// element, so the setter of the first meets an empty container and all 64
// are read; a vector's or a deque's pointers are read by frames, each slot
// found by its index when it is read, the count read again, so the field
// ends where the setter cut it (one item)
TEST(Protobuf_Tests, ReadersKeepTheElementsOfAContainerTheyFill) {
    using namespace pb_concurrent;
    std::string wire;
    json doc;
    off_frame([&] {
        tracked_ptr<pb_bag> head = make_tracked<pb_bag>();
        head->next = make_tracked<pb_bag>();
        for (const tracked_ptr<pb_bag>& at : {head, head->next}) {
            for (int64_t i = 0; i < 64; ++i) {
                pb_item e;
                e.sub = make_tracked<pb_deep>();
                e.sub->next = make_tracked<pb_deep>();
                e.id = 1000 + i;
                e.tail = 5000 + i;
                at->s.insert(e);
                at->m.try_emplace(int32_t(1000 + i), e);
                at->l.push_back(e);
            }
        }
        wire = text_of(protobuf::encode(*head));
        doc = protobuf::to_json(*head);
    });
    const sgcl::vector<byte> data = bytes(wire);
    const auto check = [&]<class Bag>(Bag*) {
        const mapper<Bag> m = kept_mapper<Bag>();
        for (bool from_json : {false, true}) {
            std::string shapes;
            int fired = 0;
            off_frame([&] {
                collect_left = 6;   // three containers in each of two messages
                expected<Bag, protobuf::error> r = from_json ? protobuf::from_json(doc, m) : protobuf::decode(data.as_span(), m);
                fired = 6 - collect_left;
                collect_left = 0;
                if (!r) {
                    shapes = "error " + std::string(r.error().message().as_string_view());
                    return;
                }
                for (const Bag* b = &*r; b; b = b->next.get()) {
                    shapes += "[" + kept_shape(b->s) + "|" + kept_shape(b->m) + "|" + kept_shape(b->l) + "]";
                }
            });
            EXPECT_EQ(shapes, "[||][||]") << from_json;
            EXPECT_EQ(fired, 6) << from_json;
        }
    };
    check(static_cast<pb_kept_nodes*>(nullptr));
    check(static_cast<pb_kept_flat*>(nullptr));
    pb_erasing::read_erasing<sgcl::vector<pb_erasing::item>>("vector", "count 64");
    pb_erasing::read_erasing<sgcl::deque<pb_erasing::item>>("deque", "count 64");
    pb_erasing::read_erasing<sgcl::list<pb_erasing::item>>("list", "count 64");
    pb_erasing::read_erasing<sgcl::vector<tracked_ptr<pb_erasing::item>>>("vector of pointers", "count 1");
    pb_erasing::read_erasing<sgcl::deque<tracked_ptr<pb_erasing::item>>>("deque of pointers", "count 1");
}

namespace pb_hashed {
    // A hashed map (sgcl::map: its order is no order) written by both
    // writers while the program's code run for its first entry written
    // erases the others and collects twice: a value form of the program's
    // own text (to_text, no view) or, values that hold messages, a view's
    // getter. Each value marks itself in its destructor (a volatile store),
    // and the program's code given a destroyed one counts it
    using namespace sgcl;
    using pb_concurrent::pb_deep;

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    int seen_dead = 0;
    int64_t first_id = -1;
    void* bag = nullptr;
    void (*erase)(void*, int64_t) = nullptr;

    void fire(int64_t id, uint64_t magic) {
        if (magic != Alive) {
            ++seen_dead;
        }
        if (first_id < 0 && bag) {
            first_id = id;
            erase(bag, id);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    // the program's text form: written as a string, its to_text() the
    // program's code
    struct label {
        int64_t id = 0;
        uint64_t magic = Alive;

        label() = default;
        explicit label(int64_t i) noexcept
        : id(i) {
        }
        label(const label&) = default;
        label& operator=(const label&) = default;
        ~label() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        string to_text() const {
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(id, magic);
            return string(std::to_string(own));
        }

        static optional<label> from_text(const string& s) {
            int64_t v = 0;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), v);
            return label(v);
        }
    };

    // a value that holds a message two deep (it opens a frame)
    struct boxed {
        tracked_ptr<pb_deep> sub;
        int64_t id = 0;
        uint64_t magic = Alive;

        boxed() = default;
        boxed(const boxed&) = default;
        boxed& operator=(const boxed&) = default;
        ~boxed() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("sub", sub).number(1);
            f.add("id", id).number(2);
        }
    };

    template<class K>
    K key_of(int64_t id) {
        if constexpr (std::is_same_v<K, string>) {
            return string("k" + std::to_string(id));
        } else {
            return K(id);
        }
    }

    template<class K, class V>
    struct bag_of {
        sgcl::map<K, V> m;

        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    template<class K, class V>
    struct read_of {
        sgcl::sorted_map<K, V> m;

        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    template<class K, class V>
    void erase_others(void* p, int64_t keep) {
        auto* b = static_cast<bag_of<K, V>*>(p);
        sgcl::vector<K> others;
        for (const auto& e : b->m) {
            if (!(e.first == key_of<K>(keep))) {
                others.push_back(e.first);
            }
        }
        for (const K& k : others) {
            b->m.erase(k);
        }
    }

    template<class K, class V>
    mapper_view<bag_of<K, V>> view_of() {
        const mapper_view<boxed> item({
            {"sub", &boxed::sub, {.number = 1}},
            {"id", [](const boxed& b) {
                 const auto read_first = b.id;   // read first: the code below may destroy it (DESIGN 1667)
                 fire(b.id, b.magic);
                 return read_first;
             }, {.number = 2}},
        });
        return mapper_view<bag_of<K, V>>({
            {"m", &bag_of<K, V>::m, item, {.number = 1}},
        });
    }

    // n entries of ids 1000 on, written by encode (json false) or to_json
    // while the first entry's code erases the others; the entries written,
    // read back
    template<class K, class V>
    size_t write_erasing(size_t n, bool json_form) {
        size_t written = 0;
        std::string out;
        off_frame([&] {
            bag_of<K, V> b;
            for (size_t i = 0; i < n; ++i) {
                const int64_t id = 1000 + int64_t(i);
                V v;
                if constexpr (std::is_same_v<V, boxed>) {
                    v.sub = make_tracked<pb_deep>();
                    v.sub->next = make_tracked<pb_deep>();
                }
                v.id = id;
                b.m.try_emplace(key_of<K>(id), v);
            }
            seen_dead = 0;
            first_id = -1;
            bag = &b;
            erase = &erase_others<K, V>;
            if constexpr (std::is_same_v<V, boxed>) {
                out = json_form ? std::string(protobuf::to_json(b, view_of<K, V>()).to_string().as_string_view()) : text_of(protobuf::encode(b, view_of<K, V>()));
            } else {
                out = json_form ? std::string(protobuf::to_json(b).to_string().as_string_view()) : text_of(protobuf::encode(b));
            }
            bag = nullptr;
        });
        collector::force_collect(true);
        if (json_form) {
            auto j = json::parse(out);
            EXPECT_TRUE(j.has_value());
            auto back = protobuf::from_json<read_of<K, V>>(*j);
            EXPECT_TRUE(back.has_value());
            written = back ? back->m.size() : 0;
        } else {
            const sgcl::vector<byte> data = bytes(out);
            auto back = protobuf::decode<read_of<K, V>>(data.as_span());
            EXPECT_TRUE(back.has_value());
            written = back ? back->m.size() : 0;
        }
        return written;
    }

    template<class K, class V>
    void erasing_case(const char* name) {
        for (size_t n : {size_t(8), size_t(64)}) {
            for (bool json_form : {false, true}) {
                const size_t written = write_erasing<K, V>(n, json_form);
                EXPECT_EQ(seen_dead, 0) << name << " " << n << " " << json_form << ": the program's code was given a destroyed value";
                EXPECT_EQ(written, 1u) << name << " " << n << " " << json_form;
            }
        }
    }
}

// A hashed map's entries erased by the program's code while it is written
// (the review's D1): core's sorted iteration gathered every value's place
// first (on the stack up to 16 entries, past them in plain memory) and the
// writers wrote the erased entries from their places, 63 of 64 given to the
// program's code destroyed. Each entry is now written inside the map's own
// iteration, staged and put in the order of the keys after it: the entry
// whose code ran first is written alone, whatever the keys (text, integers),
// the count (below and past 16), the values (the program's text form, no
// view; messages through a view's getter)
TEST(Protobuf_Tests, WritersWriteAHashedMapInsideItsIteration) {
    using namespace pb_hashed;
    erasing_case<int32_t, label>("integer keys, text form");
    erasing_case<string, label>("text keys, text form");
    erasing_case<int32_t, boxed>("integer keys, getter");
    erasing_case<string, boxed>("text keys, getter");
}

namespace pb_hashed {
    // keys whose texts order otherwise than their numbers or their bytes
    // as signed chars: negative and of different lengths; text keys with
    // bytes past 0x7f, which order after every ASCII byte (as unsigned char)
    std::vector<int32_t> int_keys(size_t n) {
        std::vector<int32_t> ks;
        for (size_t i = 0; i < n; ++i) {
            const int32_t s = int32_t(i);
            ks.push_back(i % 3 == 0 ? -s * 7 - 1 : i % 3 == 1 ? s * 131 : s * 100003);
        }
        return ks;
    }

    std::vector<std::string> text_keys(size_t n) {
        std::vector<std::string> ks;
        for (size_t i = 0; i < n; ++i) {
            std::string k = (i % 2 ? "\xc3\xa9" : "e") + std::to_string(i * 37 % 101);
            ks.push_back(i % 5 == 0 ? std::string() + k + "z" : k);
        }
        return ks;
    }

    template<class K>
    std::string text_of_key(const K& k) {
        if constexpr (std::is_same_v<K, string>) {
            return std::string(k.as_string_view());
        } else {
            return std::to_string(k);
        }
    }

    template<class K, class V>
    struct one_of {
        sgcl::sorted_map<K, V> m;

        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    // the value of entry i: a number, or a message two deep (its value
    // opens a frame, written inside the map's iteration by calls)
    template<class V>
    V value_at(size_t i) {
        if constexpr (std::is_same_v<V, boxed>) {
            boxed b;
            b.sub = make_tracked<pb_deep>();
            b.sub->next = make_tracked<pb_deep>();
            b.sub->next->x = int64_t(i);
            b.id = int64_t(i) + 1;
            return b;
        } else {
            return V(i + 1);
        }
    }

    // a hashed map of n entries against the order its keys' texts give
    // (ascending, compared as unsigned bytes): each entry is a field 1 of
    // its own on the wire, so the map written is the entries written one by
    // one in that order, and to_json's members come in it
    template<class V, class Keys>
    void in_key_order(const Keys& keys) {
        using K = std::remove_cvref_t<decltype(keys[0])>;
        bag_of<K, V> b;
        std::vector<std::pair<std::string, size_t>> order;
        for (size_t i = 0; i < keys.size(); ++i) {
            b.m.try_emplace(keys[i], value_at<V>(i));
            order.emplace_back(text_of_key(keys[i]), i);
        }
        std::sort(order.begin(), order.end());
        std::string want;
        std::vector<std::string> want_keys;
        for (const auto& [text, i] : order) {
            one_of<K, V> one;
            one.m.try_emplace(keys[i], value_at<V>(i));
            want += text_of(protobuf::encode(one));
            want_keys.push_back(text);
        }
        EXPECT_EQ(hex_of(text_of(protobuf::encode(b))), hex_of(want)) << keys.size();
        const json j = protobuf::to_json(b);
        std::vector<std::string> got_keys;
        for (const json::member& m : j.members()[0].value.members()) {
            got_keys.emplace_back(m.key.as_string_view());
        }
        EXPECT_EQ(got_keys, want_keys) << keys.size();
    }
}

// A hashed map nobody changes is written as before the staging: its entries
// in the order of their keys' texts, the bytes and the members of the order
// core's sorted iteration gave, below and past 16 entries, values that are
// numbers and values that open frames
TEST(Protobuf_Tests, AHashedMapIsWrittenInTheOrderOfItsKeys) {
    using namespace pb_hashed;
    for (size_t n : {size_t(2), size_t(8), size_t(17), size_t(64)}) {
        const std::vector<int32_t> ints = int_keys(n);
        sgcl::vector<string> texts;
        for (const std::string& k : text_keys(n)) {
            texts.push_back(string(k));
        }
        in_key_order<int64_t>(ints);
        in_key_order<int64_t>(texts);
        in_key_order<boxed>(ints);
        in_key_order<boxed>(texts);
    }
}

namespace pb_tail {
    // The writer's tail (the review's D3, its probe made the tree's own): a
    // ta's next is its last field, written in its caller's place; a tb opens
    // a frame (its kids hold a message three deep) and its tail comes after
    // its next, so a tb's frame stays open under the rest of the chain, past
    // the eighth frame in plain memory. A ta's id getter deeper down lets go
    // of the program's last pointer to a tb whose frame is open and collects
    using namespace sgcl;
    using pb_concurrent::pb_deep;

    struct tb;

    struct ta {
        int64_t id = 0;
        tracked_ptr<tb> next;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("next", next).number(2);
        }
    };

    std::atomic<int> tb_dead{0};

    struct tb {
        int64_t id = 0;
        sgcl::vector<tracked_ptr<pb_deep>> kids;
        tracked_ptr<ta> next;
        int64_t tail = 0;
        bool watched = false;

        tb() = default;
        tb(const tb&) = default;
        tb& operator=(const tb&) = default;
        ~tb() {
            if (watched) {
                tb_dead.fetch_add(1);
            }
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("kids", kids).number(2);
            f.add("next", next).number(3);
            f.add("tail", tail).number(4);
        }
    };

    constexpr int64_t Links = 80;     // a0 b1 a2 b3 ...
    constexpr int64_t Victim = 51;    // a tb, the 26th tb frame
    constexpr int64_t Trigger = 60;   // a ta's id getter, below the victim
    ta* parent = nullptr;             // the victim's parent (held by the chain)
    bool armed = false;
    int seen = -1;
    int before = 0;

    SGCL_NOINLINE tracked_ptr<ta> chain() {
        tracked_ptr<ta> head;
        tracked_ptr<tb> below;
        for (int64_t i = Links; i-- > 0;) {
            if (i % 2) {
                tracked_ptr<tb> b = make_tracked<tb>();
                b->id = i;
                b->tail = 1000 + i;
                b->watched = i == Victim;
                tracked_ptr<pb_deep> d = make_tracked<pb_deep>();
                d->next = make_tracked<pb_deep>();
                d->next->next = make_tracked<pb_deep>();
                b->kids.push_back(d);
                b->next = head;
                below = b;
            } else {
                tracked_ptr<ta> a = make_tracked<ta>();
                a->id = i;
                a->next = below;
                head = a;
                if (i == Victim - 1) {
                    parent = a.get();
                }
            }
        }
        return head;
    }

    mapper_view<ta> view() {
        return mapper_view<ta>({
            {"id", [](const ta& a) {
                 if (a.id == Trigger && armed) {
                     armed = false;
                     parent->next.reset();
                     collector::force_collect(true);
                     seen = tb_dead.load() - before;
                 }
                 return a.id;
             }, {.number = 1}},
            {"next", &ta::next, {.number = 2}},
        });
    }
}

// A message reached as its caller's last field (the tail, written in its
// caller's place) whose own fields open a frame is held while that frame is
// open: the program's getter lets go of its last pointer and collects, and
// the message is written whole, as it stood (round 0 took the hold, the
// review's D3 found it untested: this test fails with it taken out)
TEST(Protobuf_Tests, WriterHoldsATailMessageWhileItsFrameIsOpen) {
    using namespace pb_tail;
    const mapper_view<ta> v = view();
    for (int which = 0; which < 2; ++which) {
        std::string unchanged, written;
        off_frame([&] {
            tracked_ptr<ta> head = chain();
            collector::clear_stack();
            auto w = [&]() -> std::string {
                return which ? std::string(protobuf::to_json(*head, v).to_string().as_string_view()) : text_of(protobuf::encode(*head, v));
            };
            unchanged = w();
            seen = -1;
            before = tb_dead.load();
            armed = true;
            written = w();
            armed = false;
        });
        collector::force_collect(true);
        EXPECT_EQ(seen, 0) << which << ": the tail's message died while its frame was open";
        EXPECT_EQ(written, unchanged) << which;
    }
}

namespace pb_growing {
    // The open element's place (the review of package 1501's finding, for
    // protobuf): the first item's id setter grows the container being read
    // by 4096 items (a vector moves its elements, a deque may), and the later
    // fields' setters of that item check that they are given a live item
    using namespace sgcl;
    using pb_concurrent::pb_deep;
    using pb_erasing::item;
    using pb_erasing::holder;
    using pb_erasing::Alive;

    int seen_dead = 0;
    bool armed = false;
    void* bag = nullptr;
    void (*grow)(void*) = nullptr;

    template<class C>
    void grow_it(void* p) {
        auto* b = static_cast<holder<C>*>(p);
        for (int i = 0; i < 4096; ++i) {
            b->l.push_back(pb_erasing::element_from<typename C::value_type>(item{}));
        }
    }

    template<class C>
    void set_tag(holder<C>& b, int64_t v) {
        b.tag = v;
        bag = &b;
        grow = &grow_it<C>;
    }

    void set_id(item& i, int64_t v) {
        if (i.magic != Alive) {
            ++seen_dead;
        }
        i.id = v;
        if (v == 1000 && armed && bag) {
            armed = false;
            grow(bag);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    void set_tail(item& i, int64_t v) {
        if (i.magic != Alive) {
            ++seen_dead;
        }
        i.tail = v;
    }

    template<class C>
    mapper<holder<C>> holder_mapper() {
        const mapper<pb_deep> deep({
            {"next", &pb_deep::next, &pb_deep::next, {.number = 1}},
            {"x", &pb_deep::x, &pb_deep::x, {.number = 2}},
        });
        const mapper<item> it({
            {"sub", &item::sub, &item::sub, deep, {.number = 1}},
            {"id", set_id, [](const item& i) { return i.id; }, {.number = 2}},
            {"tail", set_tail, [](const item& i) { return i.tail; }, {.number = 3}},
        });
        return mapper<holder<C>>({
            {"tag", set_tag<C>, [](const holder<C>& b) { return b.tag; }, {.number = 1}},
            {"l", &holder<C>::l, &holder<C>::l, it, {.number = 2}},
        });
    }

    template<class C>
    void read_growing(const char* name) {
        const mapper<holder<C>> m = holder_mapper<C>();
        std::string wire;
        json doc;
        off_frame([&] {
            holder<C> src;
            src.tag = 5;
            for (int64_t i = 0; i < 4; ++i) {
                item e;
                e.sub = make_tracked<pb_deep>();
                e.id = 1000 + i;
                e.tail = 5000 + i;
                src.l.push_back(pb_erasing::element_from<typename C::value_type>(e));
            }
            wire = text_of(protobuf::encode(src));
            doc = protobuf::to_json(src);
        });
        const sgcl::vector<byte> data = bytes(wire);
        for (bool from_json : {false, true}) {
            int dead = -1;
            size_t count = 0;
            std::string ids;
            off_frame([&] {
                seen_dead = 0;
                armed = true;
                expected<holder<C>, protobuf::error> r = from_json ? protobuf::from_json(doc, m) : protobuf::decode(data.as_span(), m);
                armed = false;
                bag = nullptr;
                dead = seen_dead;
                count = r ? r->l.size() : 0;
                if (r) {
                    for (const auto& x : r->l) {
                        const item& e = pb_erasing::item_of(x);
                        if (e.id >= 1000) {
                            ids += std::to_string(e.id) + ":" + std::to_string(e.tail) + " ";
                        }
                    }
                }
            });
            collector::force_collect(true);
            std::printf("growing %s %d: dead %d count %zu\n", name, int(from_json), dead, count);
            EXPECT_EQ(dead, 0) << name << " " << from_json << ": a setter was given an item its container had moved";
            EXPECT_EQ(count, 4100u) << name << " " << from_json;
            EXPECT_EQ(ids, "1000:5000 1001:5001 1002:5002 1003:5003 ") << name << " " << from_json;
        }
    }
}

// A setter of the element being read grows its container (DESIGN 1502,
// round 1, with package 1501's finding): round 1's first form read a
// vector's and a deque's messages by value where they lay, found by index,
// and the grown vector had moved the open item, so its tail's setter was
// given the moved-from one (on 0ce68c584, request 75601: the vector dead 1
// in decode and in from_json; a deque, whose growth at its end moves no
// element, and a list passed). Now they are
// read one at a time in read_elements' own element: the 4096 items the
// setter added come first, then the four read; a vector's and a deque's
// pointers are filled by frames from their held objects, the slots found by
// index, so the four come first and the 4096 after
TEST(Protobuf_Tests, ReadersFindTheOpenElementAfterASetterGrewItsContainer) {
    pb_growing::read_growing<sgcl::vector<pb_erasing::item>>("vector");
    pb_growing::read_growing<sgcl::deque<pb_erasing::item>>("deque");
    pb_growing::read_growing<sgcl::list<pb_erasing::item>>("list");
    pb_growing::read_growing<sgcl::vector<tracked_ptr<pb_erasing::item>>>("vector of pointers");
    pb_growing::read_growing<sgcl::deque<tracked_ptr<pb_erasing::item>>>("deque of pointers");
}

namespace pb_moving {
    // The writers' open element (the re-review's R1 of package 1502, its
    // probe made the tree's own): a getter of an element of a vector or a
    // deque of messages by value, or of a record by value inside it, grows
    // the container (a vector moves every element), erases its first
    // element (the later ones shift down, the last slot destroyed), inserts
    // one in front (a deque moves them) or empties the optional being
    // written, and collects twice. The later getters of the element and of
    // its records check that they are given a live one: a destructor marks
    // it by a volatile store
    using namespace sgcl;
    using pb_concurrent::pb_deep;
    using pb_erasing::Alive;

    enum class change : uint8_t { grow, erase_first, insert_first, reset_optional };

    int seen_dead = 0;
    bool armed = false;
    change what = change::grow;
    int64_t trigger = 0;      // the value of the getter that changes the container
    void* bag = nullptr;
    void (*act)(void*, change) = nullptr;

    struct inner {
        int64_t a = 0;
        int64_t b = 0;
        uint64_t magic = Alive;

        inner() = default;
        inner(const inner&) = default;
        inner(inner&&) = default;
        inner& operator=(const inner&) = default;
        inner& operator=(inner&&) = default;
        ~inner() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    struct item {
        int64_t id = 0;
        tracked_ptr<pb_deep> sub;
        inner in;
        optional<inner> opt;
        int64_t tail = 0;
        uint64_t magic = Alive;

        item() = default;
        item(const item&) = default;
        item(item&&) = default;
        item& operator=(const item&) = default;
        item& operator=(item&&) = default;
        ~item() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }
    };

    template<class C>
    struct holder {
        int64_t tag = 0;
        C l;
    };

    // what reads it back
    struct inner_read {
        int64_t a = 0;
        int64_t b = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    struct item_read {
        int64_t id = 0;
        tracked_ptr<pb_deep> sub;
        inner_read in;
        optional<inner_read> opt;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("sub", sub).number(2);
            f.add("in", in).number(3);
            f.add("opt", opt).number(4);
            f.add("tail", tail).number(5);
        }
    };

    struct holder_read {
        int64_t tag = 0;
        sgcl::vector<item_read> l;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("l", l).number(2);
        }
    };

    template<class C>
    void act_on(void* p, change c) {
        auto* b = static_cast<holder<C>*>(p);
        item extra;
        extra.id = 9;
        if (c == change::grow) {
            for (int i = 0; i < 4096; ++i) {
                b->l.push_back(extra);
            }
        } else if (c == change::erase_first) {
            b->l.erase(b->l.begin());
        } else if (c == change::insert_first) {
            b->l.insert(b->l.begin(), extra);
        } else {
            for (item& e : b->l) {
                if (e.opt && e.opt->a == trigger) {
                    e.opt.reset();
                }
            }
        }
    }

    void maybe_act(int64_t v) {
        if (armed && v == trigger) {
            armed = false;
            act(bag, what);
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    template<class C>
    mapper_view<holder<C>> view() {
        const mapper_view<pb_deep> deep({
            {"next", &pb_deep::next, {.number = 1}},
            {"x", &pb_deep::x, {.number = 2}},
        });
        const mapper_view<inner> in({
            {"a", [](const inner& i) {
                 const int64_t a = i.a;
                 maybe_act(a);
                 return a;
             }, {.number = 1}},
            {"b", [](const inner& i) {
                 if (i.magic != Alive) {
                     ++seen_dead;
                 }
                 return i.b;
             }, {.number = 2}},
        });
        const mapper_view<item> it({
            {"id", [](const item& i) {
                 const int64_t id = i.id;
                 maybe_act(id);
                 return id;
             }, {.number = 1}},
            {"sub", &item::sub, deep, {.number = 2}},
            {"in", &item::in, in, {.number = 3}},
            {"opt", &item::opt, in, {.number = 4}},
            {"tail", [](const item& i) {
                 if (i.magic != Alive) {
                     ++seen_dead;
                 }
                 return i.tail;
             }, {.number = 5}},
        });
        return mapper_view<holder<C>>({
            {"tag", &holder<C>::tag, {.number = 1}},
            {"l", &holder<C>::l, it, {.number = 2}},
        });
    }

    std::string summary(const holder_read& r) {
        std::string s = std::to_string(r.l.size()) + ":";
        for (const item_read& e : r.l) {
            if (e.id >= 1000) {
                s += " " + std::to_string(e.id) + "/" + std::to_string(e.in.a) + "/" + std::to_string(e.in.b) + "/"
                     + (e.opt ? std::to_string(e.opt->a) + "/" + std::to_string(e.opt->b) : std::string("-")) + "/" + std::to_string(e.tail)
                     + (e.sub && e.sub->next ? "" : "!");
            }
        }
        return s;
    }

    // the items from to to as written whole, by the values they were made with
    std::string whole(int64_t from, int64_t to) {
        std::string s;
        for (int64_t i = from; i <= to; ++i) {
            const int64_t k = i - 1000;
            s += " " + std::to_string(i) + "/" + std::to_string(2000 + k) + "/" + std::to_string(3000 + k) + "/" + std::to_string(4000 + k) + "/" + std::to_string(6000 + k) + "/" + std::to_string(5000 + k);
        }
        return s;
    }

    template<class C>
    void write_moving(const char* name, change c, int64_t at, const std::string& want) {
        const mapper_view<holder<C>> v = view<C>();
        for (bool json_form : {false, true}) {
            int dead = -1;
            std::string got;
            off_frame([&] {
                holder<C> b;
                b.tag = 5;
                for (int64_t i = 0; i < 64; ++i) {
                    item e;
                    e.id = 1000 + i;
                    e.sub = make_tracked<pb_deep>();
                    e.sub->next = make_tracked<pb_deep>();
                    e.in.a = 2000 + i;
                    e.in.b = 3000 + i;
                    e.opt = inner{};
                    e.opt->a = 4000 + i;
                    e.opt->b = 6000 + i;
                    e.tail = 5000 + i;
                    b.l.push_back(e);
                }
                bag = &b;
                act = &act_on<C>;
                what = c;
                trigger = at;
                seen_dead = 0;
                armed = true;
                // an open element gone (past the count, its optional
                // emptied): std::logic_error naming the writer (DESIGN 1514,
                // 1515), "gone" here
                try {
                    expected<holder_read, protobuf::error> r = json_form ? protobuf::from_json<holder_read>(protobuf::to_json(b, v)) : protobuf::decode<holder_read>(protobuf::encode(b, v).as_span());
                    got = r ? summary(*r) : "refused: " + std::string(r.error().message().as_string_view());
                } catch (const std::logic_error& e) {
                    const std::string w = e.what();
                    got = w.starts_with(json_form ? "protobuf::to_json:" : "protobuf::encode:") && w.find("gone") != std::string::npos ? "gone" : "logic_error: " + w;
                }
                armed = false;
                bag = nullptr;
                dead = seen_dead;
            });
            collector::force_collect(true);
            std::printf("moving %s %s: dead %d\n", name, json_form ? "to_json" : "encode", dead);
            EXPECT_EQ(dead, 0) << name << " " << json_form << ": a getter was given an element its container had destroyed";
            EXPECT_EQ(got, want) << name << " " << json_form;
        }
    }
}

// A getter of the element being written changes its container (the
// re-review's R1 of DESIGN 1502, round 2): round 1's writers found a
// vector's and a deque's element by its index once and wrote the rest of it
// from that place, so a growth left them reading the moved-from element and
// an erase the destroyed last slot (on 9c1b4fe4d, request 77185: a vector's
// getters given a destroyed element in every case, the optional's emptied
// one included; a deque's, whose growth at its end and erase at its front
// move no element, wrote the rest of the sixth from its old place after
// the insert in front). Now a kept place inside an element by value is found
// again by the container and the index after the program's code ran: after
// a growth the rest is written from where the element lies now, after an
// insert in front from what the container holds at that index then; past
// the count, or with its optional emptied, the open element is gone and the
// writer throws std::logic_error (DESIGN 1514, 1515: it ended there silently
// before)
TEST(Protobuf_Tests, WritersFindTheOpenElementAfterAGetterMovedIt) {
    using namespace pb_moving;
    using vec = sgcl::vector<item>;
    using deq = sgcl::deque<item>;
    const std::string grown = std::to_string(64 + 4096) + ":" + whole(1000, 1063);
    // grown at the first item's id, before its fields that open frames
    write_moving<vec>("vector grown at the id", change::grow, 1000, grown);
    write_moving<deq>("deque grown at the id", change::grow, 1000, grown);
    // grown inside the first item's record by value
    write_moving<vec>("vector grown inside a record", change::grow, 2000, grown);
    // the first erased at the last item's id: past the count, gone
    write_moving<vec>("vector erased at the last", change::erase_first, 1063, "gone");
    write_moving<deq>("deque erased at the last", change::erase_first, 1063, "gone");
    // the first erased inside the last item's optional: gone
    write_moving<vec>("vector erased inside an optional", change::erase_first, 4063, "gone");
    // one inserted in front at the sixth: its rest from what lies at its
    // index then (the fifth), the sixth after it
    write_moving<deq>("deque inserted in front", change::insert_first, 1005, "65:" + whole(1000, 1004) + " 1005/2004/3004/4004/6004/5004" + whole(1005, 1063));
    // the optional emptied while its value is written: gone
    write_moving<vec>("vector's optional emptied", change::reset_optional, 4010, "gone");
}

namespace pb_described {
    // A record described object by object (a class with a virtual function,
    // not final: its describe, the program's code, runs on each object before
    // its fields are read) whose first element's describe grows the vector it
    // lies in and collects twice (the re-review's R2-1 of package 1502, its
    // probe Rv1502R2.DescribePerObjectGrowsTheVector made the tree's own). The
    // destructor scribbles the numbers, so a field read from the destroyed
    // old place shows on the wire
    using namespace sgcl;
    using pb_concurrent::pb_deep;

    bool armed = false;
    void* bag = nullptr;
    void (*grow)(void*) = nullptr;

    struct item {
        int64_t id = 0;
        tracked_ptr<pb_deep> sub;
        int64_t tail = 0;

        item() = default;
        explicit item(int64_t i)
        : id(i), tail(i + 4000) {
        }
        item(const item&) = default;
        item& operator=(const item&) = default;
        virtual ~item() {
            *static_cast<volatile int64_t*>(&id) = -1;
            *static_cast<volatile int64_t*>(&tail) = -777;
        }

        void describe(field_list& f) {
            if (armed && id == 1000) {
                armed = false;
                grow(bag);
                collector::force_collect(true);
                collector::force_collect(true);
            }
            f.add("id", id).number(1);
            f.add("sub", sub).number(2);
            f.add("tail", tail).number(3);
        }
    };

    struct holder {
        int64_t tag = 0;
        sgcl::vector<item> l;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("l", l).number(2);
        }
    };

    void grow_holder(void* p) {
        auto* b = static_cast<holder*>(p);
        for (int k = 0; k < 4096; ++k) {
            b->l.push_back(item(9));
        }
    }

    // what reads it back
    struct item_read {
        int64_t id = 0;
        tracked_ptr<pb_deep> sub;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("sub", sub).number(2);
            f.add("tail", tail).number(3);
        }
    };

    struct holder_read {
        int64_t tag = 0;
        sgcl::vector<item_read> l;

        void describe(field_list& f) {
            f.add("tag", tag).number(1);
            f.add("l", l).number(2);
        }
    };

    // the count, each item made before the write by its id and tail ("!"
    // when it lost its message), then how many the growth added as made
    std::string summary(const holder_read& r) {
        std::string s = std::to_string(r.l.size()) + ":";
        size_t added = 0;
        for (const item_read& e : r.l) {
            if (e.id == 9 && e.tail == 4009 && !e.sub) {
                ++added;
                continue;
            }
            s += " " + std::to_string(e.id) + "/" + std::to_string(e.tail) + (e.sub ? "" : "!");
        }
        return s + " added " + std::to_string(added);
    }
}

// The open element found again after its own describe, run on each object,
// moved it (the re-review's R2-1 of DESIGN 1502, round 3): round 2's encode
// raised the counter before describe and took its mark after it, so it never
// found the element again and wrote its fields up to the first frame from the
// destroyed old place (on 4fe0f0b56, request 14092: encode wrote the first item
// as "-1/-777!", its numbers scribbled and its message lost; to_json found it
// again and was right). After the growth the element is
// written from where it lies now, and the walk by index writes the 4096 added
// items after the eight: each of the eight whole, as made
TEST(Protobuf_Tests, WritersFindTheOpenElementAfterItsDescribeMovedIt) {
    using namespace pb_described;
    std::string want = std::to_string(8 + 4096) + ":";
    for (int64_t i = 0; i < 8; ++i) {
        want += " " + std::to_string(1000 + i) + "/" + std::to_string(5000 + i);
    }
    want += " added 4096";
    for (bool json_form : {false, true}) {
        std::string got;
        bool grew = false;
        off_frame([&] {
            holder b;
            b.tag = 5;
            for (int64_t i = 0; i < 8; ++i) {
                b.l.push_back(item(1000 + i));
                b.l.back().sub = make_tracked<pb_deep>();
            }
            bag = &b;
            grow = &grow_holder;
            armed = true;
            expected<holder_read, protobuf::error> r = json_form ? protobuf::from_json<holder_read>(protobuf::to_json(b)) : protobuf::decode<holder_read>(protobuf::encode(b).as_span());
            grew = !armed;
            armed = false;
            bag = nullptr;
            got = r ? summary(*r) : "refused: " + std::string(r.error().message().as_string_view());
        });
        collector::force_collect(true);
        EXPECT_TRUE(grew) << json_form << ": the first item's describe did not run";
        EXPECT_EQ(got, want) << (json_form ? "to_json" : "encode");
    }
}

namespace pb_inner_moved {
    // A list, a sorted map and a hashed map inside a vector's element by
    // value, each written inside its own iteration, while a getter of an item
    // of one grows the outer vector (the element and its containers move) and
    // collects twice (the case round 2 left open: the re-review's probe
    // Rv1502R2.ContainerInsideAMovedElement made the tree's own). The later
    // getters check that they are given a live item: a destructor marks it by
    // a volatile store
    using namespace sgcl;
    using pb_concurrent::pb_deep;
    using pb_erasing::Alive;

    int seen_dead = 0;
    int64_t trigger = -1;     // the id of the item whose getter grows the vector
    void* bag = nullptr;

    struct leaf {
        int64_t id = 0;
        tracked_ptr<pb_deep> sub;
        int64_t tail = 0;
        uint64_t magic = Alive;

        leaf() = default;
        leaf(const leaf&) = default;
        leaf& operator=(const leaf&) = default;
        ~leaf() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("sub", sub).number(2);
            f.add("tail", tail).number(3);
        }
    };

    struct element {
        int64_t id = 0;
        sgcl::list<leaf> l;
        sgcl::sorted_map<int32_t, leaf> sm;
        sgcl::map<int32_t, leaf> hm;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("l", l).number(2);
            f.add("sm", sm).number(3);
            f.add("hm", hm).number(4);
            f.add("tail", tail).number(5);
        }
    };

    struct bag_of {
        sgcl::vector<element> v;

        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    void grow_bag(bag_of& b) {
        for (int k = 0; k < 4096; ++k) {
            b.v.push_back(element{});
        }
    }

    mapper_view<bag_of> view() {
        const mapper_view<pb_deep> deep({
            {"next", &pb_deep::next, {.number = 1}},
            {"x", &pb_deep::x, {.number = 2}},
        });
        const mapper_view<leaf> item({
            {"id", [](const leaf& i) {
                 const int64_t id = i.id;
                 if (id == trigger && bag) {
                     trigger = -1;
                     grow_bag(*static_cast<bag_of*>(bag));
                     collector::force_collect(true);
                     collector::force_collect(true);
                 }
                 return id;
             }, {.number = 1}},
            {"sub", &leaf::sub, deep, {.number = 2}},
            {"tail", [](const leaf& i) {
                 if (i.magic != Alive) {
                     ++seen_dead;
                 }
                 return i.tail;
             }, {.number = 3}},
        });
        const mapper_view<element> el({
            {"id", &element::id, {.number = 1}},
            {"l", &element::l, item, {.number = 2}},
            {"sm", &element::sm, item, {.number = 3}},
            {"hm", &element::hm, item, {.number = 4}},
            {"tail", &element::tail, {.number = 5}},
        });
        return mapper_view<bag_of>({
            {"v", &bag_of::v, el, {.number = 1}},
        });
    }

    struct written {
        std::string out;
        int dead = -1;
        bool grew = false;
    };

    // three elements, each with three items in each container; grown before
    // the write (the expected output) or by the getter of the item at
    std::string write(const mapper_view<bag_of>& v, bool json_form, int64_t at, written& w) {
        off_frame([&] {
            bag_of b;
            for (int64_t e = 0; e < 3; ++e) {
                element x;
                x.id = e;
                x.tail = 50 + e;
                for (int64_t k = 0; k < 3; ++k) {
                    leaf it;
                    it.sub = make_tracked<pb_deep>();
                    it.tail = 1;
                    it.id = 7000 + e * 10 + k;
                    x.l.push_back(it);
                    it.id = 8000 + e * 10 + k;
                    x.sm.try_emplace(int32_t(k), it);
                    it.id = 9000 + e * 10 + k;
                    x.hm.try_emplace(int32_t(k), it);
                }
                b.v.push_back(std::move(x));
            }
            if (at < 0) {
                grow_bag(b);
            }
            bag = &b;
            seen_dead = 0;
            trigger = at;
            w.out = json_form ? std::string(protobuf::to_json(b, v).to_string().as_string_view()) : text_of(protobuf::encode(b, v));
            w.grew = at >= 0 && trigger == -1;
            trigger = -1;
            bag = nullptr;
            w.dead = seen_dead;
        });
        collector::force_collect(true);
        return w.out;
    }
}

// A getter of an item of a list, a sorted map or a hashed map inside a
// vector's element by value grows the vector while the container is written
// inside its own iteration: the container moves with its element, its
// iteration goes on over the same nodes, and the element is found again by
// its anchor after it. Every item is given live, and the output is what the
// same vector grown before the write gives (the walk by index writes the
// added elements too)
TEST(Protobuf_Tests, WritersGoOnThroughAContainerInsideAMovedElement) {
    using namespace pb_inner_moved;
    const mapper_view<bag_of> v = view();
    for (bool json_form : {false, true}) {
        written before;
        const std::string want = write(v, json_form, -1, before);
        EXPECT_EQ(before.dead, 0) << json_form;
        for (int64_t at : {int64_t(7000), int64_t(8000), int64_t(9000)}) {
            const char* name = at == 7000 ? "list" : at == 8000 ? "sorted_map" : "map";
            written w;
            const std::string got = write(v, json_form, at, w);
            EXPECT_TRUE(w.grew) << name << " " << json_form << ": the getter did not grow the vector";
            EXPECT_EQ(w.dead, 0) << name << " " << json_form << ": a getter was given an item its container had destroyed";
            EXPECT_EQ(got, want) << name << " " << json_form;
        }
    }
}

namespace pb_merging {
    // A merge writes the elements a repeated field already holds to the wire
    // format and reads them again in front of the new ones. The first old
    // element's text (a text type's to_text, the program's code) grows the
    // vector being merged into by 4096 elements and collects twice; the
    // later texts of that element check that they are given a live one
    using namespace sgcl;
    using pb_erasing::Alive;

    int seen_dead = 0;
    bool armed = false;
    void (*grow)() = nullptr;

    struct tag {
        int64_t v = 0;
        uint64_t magic = Alive;

        tag() = default;
        explicit tag(int64_t x) noexcept
        : v(x) {
        }
        tag(const tag&) = default;
        tag& operator=(const tag&) = default;
        ~tag() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        string to_text() const {
            if (magic != Alive) {
                ++seen_dead;
            }
            if (armed && v == 1000 && grow) {
                armed = false;
                grow();
                collector::force_collect(true);
                collector::force_collect(true);
            }
            return string(std::to_string(v));
        }

        static optional<tag> from_text(const string& s) {
            int64_t x = 0;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), x);
            return tag(x);
        }
    };

    struct entry {
        tag a;
        int64_t n = 0;
        tag b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("n", n).number(2);
            f.add("b", b).number(3);
        }
    };

    struct bag {
        sgcl::vector<entry> l;

        void describe(field_list& f) {
            f.add("l", l).number(1);
        }
    };

    bag* into = nullptr;

    void grow_into() {
        for (int i = 0; i < 4096; ++i) {
            into->l.push_back(entry{});
        }
    }
}

// A merge's old elements of a vector are written again by index, as encode
// writes a vector (DESIGN 1502, round 2): they were written inside core's
// iteration over the vector, which a text type's to_text that grew it left
// on the moved-from elements. The first element goes on from where it lies
// after the growth, and the elements the growth added are old elements too
TEST(Protobuf_Tests, AMergeWritesTheOldElementsOfAVectorByIndex) {
    using namespace pb_merging;
    int dead = -1;
    size_t count = 0;
    std::string first;
    std::string added;
    off_frame([&] {
        bag src;
        src.l.push_back(entry{tag(3000), 9, tag(4000)});
        const sgcl::vector<byte> data = protobuf::encode(src);
        bag b;
        for (int64_t i = 0; i < 4; ++i) {
            b.l.push_back(entry{tag(1000 + i), i, tag(2000 + i)});
        }
        into = &b;
        grow = &grow_into;
        seen_dead = 0;
        armed = true;
        auto r = protobuf::merge(b, data.as_span());
        armed = false;
        into = nullptr;
        dead = seen_dead;
        ASSERT_TRUE(r) << r.error().message();
        count = b.l.size();
        for (size_t i = 0; i < 4 && i < b.l.size(); ++i) {
            first += std::to_string(b.l[i].a.v) + "/" + std::to_string(b.l[i].n) + "/" + std::to_string(b.l[i].b.v) + " ";
        }
        if (!b.l.empty()) {
            const entry& e = b.l[b.l.size() - 1];
            added = std::to_string(e.a.v) + "/" + std::to_string(e.n) + "/" + std::to_string(e.b.v);
        }
    });
    collector::force_collect(true);
    std::printf("merge growing: dead %d count %zu\n", dead, count);
    EXPECT_EQ(dead, 0) << "a text was asked of an element the growth had destroyed";
    EXPECT_EQ(count, 4u + 4096u + 1u);
    EXPECT_EQ(first, "1000/0/2000 1001/1/2001 1002/2/2002 1003/3/2003 ");
    EXPECT_EQ(added, "3000/9/4000");
}

namespace pb_viewed_kinds {
    // a length in points, with a text of its own: a scalar of kind text
    struct pb_len {
        int64_t pt = 0;

        sgcl::string to_text() const {
            return sgcl::string(std::to_string(pt));
        }

        static sgcl::optional<pb_len> from_text(const sgcl::string& s) {
            const std::string_view v = s.as_string_view();
            int64_t n = 0;
            auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
            if (ec != std::errc() || end != v.data() + v.size()) {
                return nullopt;
            }
            return pb_len{n};
        }
    };

    struct pb_viewed {
        pb_len len;
        int64_t tail = 0;

        void describe(sgcl::field_list& f) {
            f.add("len", len).number(1);
            f.add("tail", tail).number(2);
        }
    };
}

// A scalar under a view of named entries (its representations): protobuf
// writes the plain value whatever the view, two readable entries, one or
// none, while xml writes the view's form (DESIGN 1538). A container takes a
// view of its own type only as a call's value, never at an entry (an
// entry's view is of the elements), and protobuf's call takes a message
TEST(Protobuf_Tests, AViewOfAKindThatIsNoRecordWritesThePlainValue) {
    using namespace pb_viewed_kinds;
    pb_viewed v;
    v.len.pt = 144;
    v.tail = 7;
    const std::string plain_wire = text_of(protobuf::encode(v));
    const std::string plain_json = std::string(protobuf::to_json(v).to_string().as_string_view());
    auto set_pt = [](pb_len& x, int64_t n) { x.pt = n; };
    auto get_pt = [](const pb_len& x) { return x.pt; };
    auto set_in = [](pb_len& x, int64_t n) { x.pt = n * 72; };
    auto get_in = [](const pb_len& x) { return x.pt / 72; };
    const sgcl::mapper<pb_len> lens[] = {
        sgcl::mapper<pb_len>({{"pt", set_pt, get_pt}, {"in", set_in, get_in}}),
        sgcl::mapper<pb_len>({{"pt", set_pt}, {"in", set_in, get_in}}),
        sgcl::mapper<pb_len>({{"pt", set_pt}, {"in", set_in}}),
    };
    for (size_t k = 0; k < 3; ++k) {
        const sgcl::mapper_view<pb_viewed> view({
            {"len", &pb_viewed::len, sgcl::mapper_view<pb_len>(lens[k]), sgcl::field_options{.number = 1}},
            {"tail", &pb_viewed::tail, sgcl::field_options{.number = 2}},
        });
        EXPECT_EQ(hex_of(text_of(protobuf::encode(v, view))), hex_of(plain_wire)) << k;
        EXPECT_EQ(std::string(protobuf::to_json(v, view).to_string().as_string_view()), plain_json) << k;
    }
}

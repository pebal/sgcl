//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// protobuf::decode's field index at its boundaries (package 1242): a message
// whose fields come in the order of its table is indexed by one walk, one
// whose fields come out of it by the general form, a second walk. Each input
// is read both ways, the second with every message put through the general
// form (pb_general_index, the tests' hook): the two read the same message
// (the same bytes written), or refuse alike at the same offset with the same
// code. Which form a reading took is counted (pb_general_indexed), and the
// general form's work too (pb_general_steps), at n and 4n. Expected values
// from the encoding's specification (protobuf's wire format: a tag is the
// field's number shifted left by three with the wire type, as a varint; field
// numbers from 1 to 2^29 - 1; the last value of a scalar field given twice
// wins, a repeated field's values append in their order, packed and unpacked
// alike, a message given twice merges, a oneof's last alternative wins; a
// group's end without its start is malformed), the tags worked out by hand
// in the comments. A white-box program on the static library: the hook and
// the counters are the library's, not exported.
#include <tests/types.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/encoding.h>
#include <src/encoding/detail/protobuf_index.h>
#include <tests/encoding/protobuf/test.pb.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace pb_index {
    namespace d = sgcl::encoding::detail;

    sgcl::vector<byte> bytes_of(std::string_view s) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    // The library's counters armed for one test's readings
    struct Armed {
        Armed() {
            d::pb_general_indexed.armed.store(true, std::memory_order_relaxed);
        }
        ~Armed() {
            d::pb_general_indexed.armed.store(false, std::memory_order_relaxed);
        }
        Armed(const Armed&) = delete;
        Armed& operator=(const Armed&) = delete;
    };

    uint64_t general_count() {
        return d::pb_general_indexed.count.load(std::memory_order_relaxed);
    }

    uint64_t general_steps() {
        return d::pb_general_steps.count.load(std::memory_order_relaxed);
    }

    // What a reading took, by the one walk (or the general form where the
    // fields came out of order) and by the general form forced
    template<class M>
    struct Both {
        expected<M, protobuf::error> one;
        bool general = false;   // the first reading reached the general form by itself
    };

    template<class M>
    Both<M> read_both(std::string_view wire) {
        Armed armed;
        const sgcl::vector<byte> in = bytes_of(wire);
        const uint64_t before = general_count();
        Both<M> r{protobuf::decode<M>(in), false};
        r.general = general_count() != before;
        d::pb_general_index = true;
        auto forced = protobuf::decode<M>(in);
        d::pb_general_index = false;
        EXPECT_EQ(bool(r.one), bool(forced));
        if (r.one && forced) {
            EXPECT_TRUE(deep_equal(*r.one, *forced));
            EXPECT_TRUE(protobuf::encode(*r.one) == protobuf::encode(*forced));
        } else if (!r.one && !forced) {
            EXPECT_EQ(r.one.error().code(), forced.error().code());
            EXPECT_EQ(r.one.error().offset(), forced.error().offset());
            EXPECT_EQ(r.one.error().message(), forced.error().message());
            EXPECT_EQ(r.one.error().path(), forced.error().path());
        }
        return r;
    }

    struct nothing {
        void describe(field_list&) {}
    };

    struct kept {
        sgcl::vector<byte> unknown;

        void describe(field_list& f) {
            f.keep_unknown(unknown);
        }
    };

    struct one_field {
        int32_t a = 0;

        void describe(field_list& f) {
            f.add("a", a).number(1);
        }
    };

    // Numbers at the tag's boundaries: one byte up to 15, two from 16, the
    // dense table's end at 1024 (2047 and 2048 past it, two and three tag
    // bytes), the last number protobuf allows, 2^29 - 1
    struct numbered {
        int32_t n1 = 0;
        int32_t n15 = 0;
        int32_t n16 = 0;
        int32_t n2047 = 0;
        int32_t n2048 = 0;
        int32_t nmax = 0;

        void describe(field_list& f) {
            f.add("n1", n1).number(1);
            f.add("n15", n15).number(15);
            f.add("n16", n16).number(16);
            f.add("n2047", n2047).number(2047);
            f.add("n2048", n2048).number(2048);
            f.add("nmax", nmax).number(536870911);
        }
    };

    struct mixed {
        sgcl::vector<int32_t> v;
        int32_t last = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("last", last).number(2);
        }
    };

    // Sixteen repeated fields, numbers 1 to 16 (tags 0x08 to 0x78 one byte,
    // 0x80 0x01 for 16)
    struct sixteen {
        sgcl::vector<int32_t> r[16];

        void describe(field_list& f) {
            static constexpr const char* names[16] = {"r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "r16"};
            for (int i = 0; i < 16; ++i) {
                f.add(names[i], r[i]).number(uint32_t(i + 1));
            }
        }
    };

    // At the dense table's end: 252 fields numbered 768 to 1019, then 1023
    // and 1024. The table is made where a type's numbers are compact (a
    // table of size at most 4 n + 16 over n numbers) and covers the numbers
    // below 1024: these 254 numbers make one of 1024 (1024 <= 4 * 254 + 16),
    // 1023 its last place, 1024 found by the search past it. The table is
    // made at a type's second message in a call: the type read in a vector
    // of two, so that the second element is read by it
    struct edge {
        int32_t low[252] = {};
        int32_t n1023 = 0;
        int32_t n1024 = 0;

        void describe(field_list& f) {
            static const std::vector<std::string> names = [] {
                std::vector<std::string> v;
                for (int i = 0; i < 252; ++i) {
                    v.push_back("f" + std::to_string(768 + i));
                }
                return v;
            }();
            for (int i = 0; i < 252; ++i) {
                f.add(names[size_t(i)].c_str(), low[i]).number(uint32_t(768 + i));   // kept: a static string's text
            }
            f.add("n1023", n1023).number(1023);
            f.add("n1024", n1024).number(1024);
        }
    };

    struct edges {
        sgcl::vector<edge> e;

        void describe(field_list& f) {
            f.add("e", e).number(1);
        }
    };

    std::string tag_varint(uint32_t number, uint32_t value) {
        std::string s;
        for (uint64_t x : {uint64_t(number) << 3, uint64_t(value)}) {
            while (x >= 0x80) {
                s += char(uint8_t(x | 0x80));
                x >>= 7;
            }
            s += char(uint8_t(x));
        }
        return s;
    }

    // n occurrences over fields 16 down to 1, again and again: every field
    // after a later one. Field k's values are k's own counter, so each
    // field's values read back in their order
    std::string reversed(size_t n) {
        std::string s;
        uint32_t next[17] = {};
        for (size_t i = 0; i < n; ++i) {
            const uint32_t number = 16 - uint32_t(i % 16);
            s += tag_varint(number, next[number]++);
        }
        return s;
    }
}

using namespace pb_index;

TEST(ProtobufIndex, NoField) {
    // no bytes into a message of no field and into one of a field
    auto empty = read_both<nothing>("");
    ASSERT_TRUE(empty.one);
    EXPECT_FALSE(empty.general);
    auto none = read_both<one_field>("");
    ASSERT_TRUE(none.one);
    EXPECT_EQ(none.one->a, 0);
    // fields a message has none of: skipped, or kept as they came
    const std::string_view wire("\x10\x07\x1a\x01x", 5);   // 2: 7, 3: "x"
    auto skipped = read_both<nothing>(wire);
    ASSERT_TRUE(skipped.one);
    EXPECT_FALSE(skipped.general);
    auto k = read_both<kept>(wire);
    ASSERT_TRUE(k.one);
    EXPECT_TRUE(k.one->unknown == bytes_of(wire));
    EXPECT_FALSE(k.general);
}

TEST(ProtobufIndex, OneField) {
    auto r = read_both<one_field>(std::string_view("\x08\x07", 2));   // 1: 7
    ASSERT_TRUE(r.one);
    EXPECT_EQ(r.one->a, 7);
    EXPECT_FALSE(r.general);
    // an unknown field after it and before it: the field's place unchanged
    auto after = read_both<one_field>(std::string_view("\x08\x07\x10\x01", 4));
    ASSERT_TRUE(after.one);
    EXPECT_EQ(after.one->a, 7);
    auto before = read_both<one_field>(std::string_view("\x10\x01\x08\x07", 4));
    ASSERT_TRUE(before.one);
    EXPECT_EQ(before.one->a, 7);
    EXPECT_FALSE(before.general);   // an unknown field takes no place
}

TEST(ProtobufIndex, NumbersAtTheTagsBoundaries) {
    // tags: 1 -> 08, 15 -> 78, 16 -> 80 01, 2047 -> f8 7f, 2048 -> 80 80 01,
    // 2^29 - 1 -> f8 ff ff ff 0f; values 1 to 6
    const std::string p1("\x08\x01", 2), p15("\x78\x02", 2), p16("\x80\x01\x03", 3), p2047("\xf8\x7f\x04", 3), p2048("\x80\x80\x01\x05", 4),
        pmax("\xf8\xff\xff\xff\x0f\x06", 6);
    auto check = [](const Both<numbered>& r) {
        ASSERT_TRUE(r.one) << r.one.error().message();
        EXPECT_EQ(r.one->n1, 1);
        EXPECT_EQ(r.one->n15, 2);
        EXPECT_EQ(r.one->n16, 3);
        EXPECT_EQ(r.one->n2047, 4);
        EXPECT_EQ(r.one->n2048, 5);
        EXPECT_EQ(r.one->nmax, 6);
    };
    auto in_order = read_both<numbered>(p1 + p15 + p16 + p2047 + p2048 + pmax);
    check(in_order);
    EXPECT_FALSE(in_order.general);
    auto backwards = read_both<numbered>(pmax + p2048 + p2047 + p16 + p15 + p1);
    check(backwards);
    EXPECT_TRUE(backwards.general);
    // each number alone, the rest at their defaults
    for (const std::string& one : {p1, p15, p16, p2047, p2048, pmax}) {
        auto r = read_both<numbered>(one);
        ASSERT_TRUE(r.one);
        EXPECT_FALSE(r.general);
    }
    // number 0 and 2^29 (tag 80 80 80 80 10) are no field numbers: refused
    // at the tag
    auto zero = read_both<numbered>(std::string_view("\x08\x01\x00\x01", 4));
    ASSERT_FALSE(zero.one);
    EXPECT_EQ(zero.one.error().offset(), 2u);
    auto past = read_both<numbered>(std::string_view("\x80\x80\x80\x80\x10\x01", 6));
    ASSERT_FALSE(past.one);
    EXPECT_EQ(past.one.error().offset(), 0u);
}

TEST(ProtobufIndex, TheSameFieldTwice) {
    // a scalar: the last value wins, next to each other and with another
    // field between (out of order)
    auto adjacent = read_both<mixed>(std::string_view("\x10\x01\x10\x02", 4));   // last: 1, last: 2
    ASSERT_TRUE(adjacent.one);
    EXPECT_EQ(adjacent.one->last, 2);
    EXPECT_FALSE(adjacent.general);
    auto apart = read_both<mixed>(std::string_view("\x10\x01\x08\x05\x10\x02", 6));   // last: 1, v: 5, last: 2
    ASSERT_TRUE(apart.one);
    EXPECT_EQ(apart.one->last, 2);
    EXPECT_EQ(apart.one->v, (sgcl::vector<int32_t>{5}));
    EXPECT_TRUE(apart.general);
    // a repeated field in pieces: its values in their order
    auto pieces = read_both<mixed>(std::string_view("\x08\x01\x10\x09\x08\x02", 6));   // v: 1, last: 9, v: 2
    ASSERT_TRUE(pieces.one);
    EXPECT_EQ(pieces.one->v, (sgcl::vector<int32_t>{1, 2}));
    EXPECT_EQ(pieces.one->last, 9);
    EXPECT_TRUE(pieces.general);
    // a message given twice, another field between: merged
    // (inner 17 -> 8a 01; inner {a: 5}, i32: 1, inner {s: "x"})
    auto merged = read_both<sgcl_test::All>(std::string_view("\x8a\x01\x02\x08\x05" "\x08\x01" "\x8a\x01\x03\x12\x01x", 13));
    ASSERT_TRUE(merged.one);
    ASSERT_TRUE(merged.one->inner);
    EXPECT_EQ(merged.one->inner->a, 5);
    EXPECT_EQ(merged.one->inner->s, "x");
    EXPECT_EQ(merged.one->i32, 1);
    EXPECT_TRUE(merged.general);
}

TEST(ProtobufIndex, AOneofsAlternativesInBothOrders) {
    // name 25 -> ca 01 (a string), number 26 -> d0 01 (a varint): the last
    const std::string name("\xca\x01\x01y", 4), number("\xd0\x01\x09", 3), i32("\x08\x03", 2);
    auto name_last = read_both<sgcl_test::All>(number + name);
    ASSERT_TRUE(name_last.one);
    ASSERT_TRUE(name_last.one->choice);
    EXPECT_EQ(name_last.one->choice->index(), 0u);
    EXPECT_EQ(sgcl::get<0>(*name_last.one->choice), "y");
    auto number_last = read_both<sgcl_test::All>(name + number);
    ASSERT_TRUE(number_last.one);
    ASSERT_TRUE(number_last.one->choice);
    EXPECT_EQ(number_last.one->choice->index(), 1u);
    EXPECT_EQ(sgcl::get<1>(*number_last.one->choice), 9);
    // with a field of a lower number after them: out of order, the same
    auto after = read_both<sgcl_test::All>(name + number + i32);
    ASSERT_TRUE(after.one);
    EXPECT_EQ(after.one->choice->index(), 1u);
    EXPECT_EQ(after.one->i32, 3);
    EXPECT_TRUE(after.general);
}

TEST(ProtobufIndex, PackedAndUnpackedMixed) {
    // v packed [1, 2], v 3, last 7, v packed [4, 5], v 6
    auto r = read_both<mixed>(std::string_view("\x0a\x02\x01\x02" "\x08\x03" "\x10\x07" "\x0a\x02\x04\x05" "\x08\x06", 14));
    ASSERT_TRUE(r.one);
    EXPECT_EQ(r.one->v, (sgcl::vector<int32_t>{1, 2, 3, 4, 5, 6}));
    EXPECT_EQ(r.one->last, 7);
    EXPECT_TRUE(r.general);
    // the same without the field between: in order
    auto apart = read_both<mixed>(std::string_view("\x0a\x02\x01\x02" "\x08\x03" "\x0a\x02\x04\x05" "\x08\x06" "\x10\x07", 14));
    ASSERT_TRUE(apart.one);
    EXPECT_EQ(apart.one->v, (sgcl::vector<int32_t>{1, 2, 3, 4, 5, 6}));
    EXPECT_FALSE(apart.general);
}

TEST(ProtobufIndex, AGroupsEndWithoutItsStart) {
    // field 1, wire type 4 (0c): refused at the tag, alone and after a field
    for (const std::string_view wire : {std::string_view("\x0c", 1), std::string_view("\x10\x01\x0c", 3), std::string_view("\x10\x01\x08\x01\x0c", 5)}) {
        auto r = read_both<mixed>(wire);
        ASSERT_FALSE(r.one);
        EXPECT_EQ(r.one.error().code(), errc::syntax);
        EXPECT_EQ(r.one.error().offset(), wire.size() - 1);
    }
}

TEST(ProtobufIndex, TheDenseTablesEnd) {
    // two edges, each 1019: 1 (tag d8 3f), 1023: 2 (f8 3f), 1024: 3
    // (80 40), in order, then the same backwards (out of order: the general
    // form); the second edge read by the dense table, 1023 at its last place
    // and 1024 by the search
    const std::string f1019 = tag_varint(1019, 1), f1023 = tag_varint(1023, 2), f1024 = tag_varint(1024, 3);
    ASSERT_EQ(f1023, std::string("\xf8\x3f\x02", 3));
    ASSERT_EQ(f1024, std::string("\x80\x40\x03", 3));
    for (const bool backwards : {false, true}) {
        const std::string one = backwards ? f1024 + f1023 + f1019 : f1019 + f1023 + f1024;
        const std::string element = std::string("\x0a", 1) + char(one.size()) + one;   // e (field 1, LEN)
        auto r = read_both<edges>(element + element);
        ASSERT_TRUE(r.one) << r.one.error().message();
        EXPECT_EQ(r.general, backwards);
        ASSERT_EQ(r.one->e.size(), 2u);
        for (const edge& x : r.one->e) {
            EXPECT_EQ(x.low[251], 1);
            EXPECT_EQ(x.n1023, 2);
            EXPECT_EQ(x.n1024, 3);
            EXPECT_EQ(x.low[0], 0);
        }
    }
    // 1022 and 1025, numbers it has not: unknown, skipped beside the others
    const std::string unknown = tag_varint(1022, 9) + tag_varint(1025, 9) + f1023 + f1024;
    const std::string element = std::string("\x0a", 1) + char(unknown.size()) + unknown;
    auto u = read_both<edges>(element + element);
    ASSERT_TRUE(u.one);
    ASSERT_EQ(u.one->e.size(), 2u);
    EXPECT_EQ(u.one->e[1].n1023, 2);
    EXPECT_EQ(u.one->e[1].n1024, 3);
}

TEST(ProtobufIndex, TheOrderListsFirstRoom) {
    // a repeated field given 32 times in order: one walk, its 32 places in
    // the order list's first room; 33 times: past the room, the second walk.
    // Values 0 to n - 1 (08 nn), read back in their order
    for (const size_t n : {size_t(32), size_t(33)}) {
        std::string wire;
        for (size_t i = 0; i < n; ++i) {
            wire += tag_varint(1, uint32_t(i));
        }
        auto r = read_both<mixed>(wire);
        ASSERT_TRUE(r.one);
        EXPECT_EQ(r.general, n == 33) << n;
        ASSERT_EQ(r.one->v.size(), n);
        for (size_t i = 0; i < n; ++i) {
            EXPECT_EQ(r.one->v[i], int32_t(i));
        }
    }
}

TEST(ProtobufIndex, TenThousandFieldsInReverseOrder) {
    // 10 000 occurrences over fields 16 down to 1, and 40 000: each field's
    // values in their order; the general form's work counted in its loops (a
    // step a slot it fills, a step an occurrence it places), n against 4n
    auto read = [](size_t n, uint64_t& steps) {
        const std::string wire = reversed(n);
        const uint64_t before = general_steps();
        auto r = read_both<sixteen>(wire);
        steps = general_steps() - before;   // both readings: the one walk's own general form, then the forced one
        ASSERT_TRUE(r.one);
        EXPECT_TRUE(r.general);
        for (int k = 0; k < 16; ++k) {
            const sgcl::vector<int32_t>& v = r.one->r[k];
            ASSERT_EQ(v.size(), n / 16);
            for (size_t i = 0; i < v.size(); ++i) {
                ASSERT_EQ(v[i], int32_t(i));
            }
        }
    };
    uint64_t at_n = 0;
    uint64_t at_4n = 0;
    read(10000, at_n);
    read(40000, at_4n);
    // each reading: its 16 slots and each occurrence once
    EXPECT_EQ(at_n, 2 * (10000u + 16u));
    EXPECT_EQ(at_4n, 2 * (40000u + 16u));
    EXPECT_LE(at_4n, 4 * at_n);
}

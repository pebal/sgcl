//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The FlatBuffers reader and builder of the Arrow IPC (the library's,
// src/encoding/detail/flatbuffers.h): a table of every kind of field built
// and read back; every prefix of it read without leaving its bytes; a
// vtable or an offset pointing outside refused; a DAG of one table shared
// a thousand times stopped by the budget of tables.
#include <src/encoding/detail/flatbuffers.h>   // the library's, DESIGN 571

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace sgcl::encoding::detail;

namespace {
    struct Pair {
        int64_t a;
        int32_t b;
        int32_t pad;
    };

    std::string sample() {
        FbBuilder b;
        auto name = b.create_string("monster");
        int16_t xs[] = {1, -2, 3};
        auto vec = b.create_vector(xs, 3, 2, 2);
        std::vector<FbBuilder::Ref> kids;
        for (int i = 0; i < 3; ++i) {
            auto s = b.create_string("kid " + std::to_string(i));
            b.start_table();
            b.add_offset(0, s);
            b.add_scalar<int32_t>(1, i * 10);
            kids.push_back(b.end_table());
        }
        auto kv = b.create_offsets(kids);
        Pair p{7, 8, 0};
        b.start_table();
        b.add_offset(0, name);
        b.add_scalar<uint8_t>(1, 1);
        b.add_scalar<int64_t>(2, -5);
        b.add_offset(3, vec);
        b.add_offset(4, kv);
        b.add_struct(5, &p, sizeof(p), 8);
        b.add_scalar<double>(7, 2.5);
        return b.finish(b.end_table());
    }

    // Every field read: true when each is there with its value
    bool walk(FbBuffer& buf) {
        auto t = FbTable::root(buf);
        if (!t) {
            return false;
        }
        bool ok = true;
        std::string_view s;
        ok &= t.string(0, s) && s == "monster";
        ok &= t.scalar<uint8_t>(1, 0) == 1;
        ok &= t.scalar<int64_t>(2, 0) == -5;
        ok &= t.scalar<int32_t>(6, 99) == 99;   // absent: its default
        auto v = t.vector(3, 2);
        ok &= bool(v) && v.size() == 3 && v.scalar<int16_t>(0) == 1 && v.scalar<int16_t>(1) == -2 && v.scalar<int16_t>(2) == 3;
        auto k = t.vector(4, 4);
        ok &= bool(k) && k.size() == 3;
        for (uint32_t i = 0; k && i < k.size(); ++i) {
            auto c = k.table(i);
            ok &= bool(c) && c.string(0, s) && s == "kid " + std::to_string(i) && c.scalar<int32_t>(1, -1) == int32_t(i * 10);
        }
        uint64_t at = t.structure(5, sizeof(Pair));
        ok &= at != 0 && buf.load<int64_t>(at) == 7 && buf.load<int32_t>(at + 8) == 8;
        ok &= t.scalar<double>(7, 0) == 2.5;
        return ok && !buf.failed;
    }
}

TEST(FlatBuffers, BuiltAndReadBack) {
    std::string data = sample();
    FbBuffer buf(reinterpret_cast<const uint8_t*>(data.data()), data.size(), 100);
    EXPECT_TRUE(walk(buf));
    EXPECT_EQ(data.size() % 8, 0u);   // the largest alignment of its values
    EXPECT_FALSE(FbTable::root(buf).table(9));
    EXPECT_FALSE(FbTable::root(buf).vector(9, 4));
}

// Every prefix of the buffer: read without leaving it, and none of the
// shorter ones reads whole (the string pushed first ends at the end)
TEST(FlatBuffers, EveryPrefix) {
    std::string data = sample();
    for (size_t n = 0; n < data.size(); ++n) {
        std::vector<uint8_t> copy(data.begin(), data.begin() + std::ptrdiff_t(n));   // its own memory: a read past it a sanitizer's finding
        FbBuffer buf(copy.data(), copy.size(), 100);
        bool whole = walk(buf);
        if (n + 8 < data.size()) {
            EXPECT_FALSE(whole) << n;
        }
    }
}

TEST(FlatBuffers, OutsideRefused) {
    std::string data = sample();
    // the root offset past the end
    std::string a = data;
    a[0] = char(0xff);
    a[1] = char(0xff);
    FbBuffer ba(reinterpret_cast<const uint8_t*>(a.data()), a.size(), 100);
    EXPECT_FALSE(FbTable::root(ba));
    EXPECT_TRUE(ba.failed);
    // the root table's vtable moved outside (its soffset made huge)
    uint32_t root;
    std::memcpy(&root, data.data(), 4);
    std::string b = data;
    int32_t far = -0x7fffff00;
    std::memcpy(b.data() + root, &far, 4);
    FbBuffer bb(reinterpret_cast<const uint8_t*>(b.data()), b.size(), 100);
    EXPECT_FALSE(FbTable::root(bb));
    EXPECT_TRUE(bb.failed);
    // too short for a root offset
    FbBuffer bc(reinterpret_cast<const uint8_t*>(data.data()), 3, 100);
    EXPECT_FALSE(FbTable::root(bc));
}

// One table referenced by a thousand offsets: the walk stops at its budget
TEST(FlatBuffers, SharedTablesSpendTheBudget) {
    FbBuilder b;
    b.start_table();
    b.add_scalar<int32_t>(0, 42);
    auto one = b.end_table();
    std::vector<FbBuilder::Ref> refs(1000, one);
    auto v = b.create_offsets(refs);
    b.start_table();
    b.add_offset(0, v);
    std::string data = b.finish(b.end_table());
    FbBuffer buf(reinterpret_cast<const uint8_t*>(data.data()), data.size(), 11);
    auto t = FbTable::root(buf);
    ASSERT_TRUE(t);
    auto vec = t.vector(0, 4);
    ASSERT_EQ(vec.size(), 1000u);
    uint32_t opened = 0;
    for (uint32_t i = 0; i < vec.size(); ++i) {
        auto c = vec.table(i);
        if (!c) {
            break;
        }
        EXPECT_EQ(c.scalar<int32_t>(0, 0), 42);
        ++opened;
    }
    EXPECT_EQ(opened, 10u);
    EXPECT_TRUE(buf.failed);
}

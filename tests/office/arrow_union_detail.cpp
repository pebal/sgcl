//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Arrow reader's union lookups, white box (src/office/arrow_state.h:
// SchemaData's members, which the shared library does not export, RULES 7):
// a program of the white-box sources in a shared build (tests/CMakeLists.txt,
// sgcl_white_box_sources), moved out of arrow.cpp so that the rest of the
// Arrow tests still test the shared library (DESIGN 1419, round 1)
#include <tests/office/common.h>
#include <src/office/arrow_state.h>

#include <cstddef>
#include <cstdint>

namespace office = sgcl::office;

// A union's two lookups of a row's id, the binary search of its pairs (a
// few rows, to_json) and the table of 256 (the check of more rows than
// UnionTableRows), agree on all 256 int8 ids (package 1313, fix round 1):
// a union of the ids -3, 5, 7 (pairs by id, as the schema's read makes them,
// a branch each), every other id naming none; and the ids 0, 1, 2, read as
// their branches with no pairs or table
TEST(OfficeArrow, AUnionsTableAndSearchAgreeOnEveryId) {
    office::detail::SchemaData s;
    s.union_ids.push_back({-3, 0});
    s.union_ids.push_back({5, 1});
    s.union_ids.push_back({7, 2});
    office::detail::ArrowUnionMap odd;
    odd.from = 0;
    odd.count = 3;
    odd.limit = 3;
    office::detail::ArrowUnionMap identity;
    identity.limit = 3;
    identity.identity = true;
    office::detail::ArrowUnionTable t;
    s.branch_table(odd, t);
    size_t named = 0;
    for (int id = -128; id <= 127; ++id) {
        const int64_t expected = id == -3 ? 0 : id == 5 ? 1 : id == 7 ? 2 : -1;
        EXPECT_EQ(s.branch_of(odd, int8_t(id)), expected) << id;
        EXPECT_EQ(int64_t(t.branch[uint8_t(int8_t(id)) ^ 0x80]), expected) << id;
        EXPECT_EQ(s.branch_of(identity, int8_t(id)), id >= 0 && id < 3 ? int64_t(id) : -1) << id;
        named += expected >= 0;
    }
    EXPECT_EQ(named, 3u);
    EXPECT_EQ(s.branch_of(-1, 5), -1);   // a place of none (a batch without a schema's map)
    EXPECT_EQ(s.union_at(0), nullptr);
}

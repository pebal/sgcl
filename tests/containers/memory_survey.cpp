//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicion F8 of part 1
// (.agent/handoff/audit/reports/memory-survey-part1.md) in flat_map and
// flat_set, tests that show the cost on today's code and state, derived in
// their comments, the bound the fixed code must meet. Disabled until the
// fix; each prints its numbers on one line ("memory-survey F8: ...").
// F8's insert(range) half measured NOT REAL (no test): sgcl::vector's
// buffers take the managed size class's room, so an exact reserve still
// grows by the classes' steps: 54.6 B per one-element insert, linear
// (x4.0 for 4x the inserts), on 675b0e0e2.
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>

#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

// flat_set from a range of equal keys (core/detail/flat_tree.h, FlatSet's
// _merge): the merge reserves the whole size for its result and moves it
// into _keys, so a set left with one key keeps the capacity of the range:
// 2^20 equal ints leave 4 MiB behind for 4 bytes. Today (estimate): 4 MiB
// live. The fix (part 1, "shrink after a large dedup"): a merge that drops
// more than half of the keys shrinks the vector to its size. One int then
// takes the smallest slot of the managed heap (a few tens of bytes): the
// bound 4096 B, room for a size class or a page header. Measured: the
// bytes of the live int buffers after a full collection, the set alive
// (types.h, live_buffer_bytes<int>), Debug and Release.
// memory survey F8: measured 4.26 MB held by a set of one key after 2^20 equal keys on 675b0e0e2; fixed in close-encio
TEST(ContainersMemorySurvey, F8_DedupKeepsThePreDedupCapacity) {
    constexpr size_t Keys = size_t(1) << 20;
    const std::vector<int> same(Keys, 7);
    sgcl::flat_set<int> s;
    const size_t before = live_buffer_bytes<int>();
    off_frame([&] {   // no word of the build left in this frame to keep its garbage
        s = sgcl::flat_set<int>(same.begin(), same.end());
    });
    const size_t after = live_buffer_bytes<int>();
    const size_t held = after > before ? after - before : 0;
    ASSERT_EQ(s.size(), 1u);
    std::printf("memory-survey F8: dedup keys=%zu size=%zu held=%zu bound=%zu\n", Keys, s.size(), held, size_t(4096));
    EXPECT_LE(held, 4096u);
}

// A range insert merges into the vectors where they lie (core/detail/
// flat_tree.h, _merge_back and FlatSet's _merge): before close-encio every
// insert that did not come in order made new vectors of the whole size, so
// a run of k inserts into n elements left k x n of managed buffers behind
// it (the containers fuzz, memory mode: 165 inserts of 10 into a
// flat_multimap, 2.7 MB from 496 bytes; DESIGN 581). With room for the new
// elements the buffers stay the ones the container had, the order and the
// first of equal keys as before.
TEST(ContainersMemorySurvey, RangeInsertMergesInPlace) {
    const std::vector<std::pair<int, int>> some{{5, 1}, {1, 2}, {9, 3}, {5, 4}, {3, 5}};
    sgcl::flat_multimap<int, int> mm;
    sgcl::flat_map<int, int> um;
    for (int i = 0; i < 100; ++i) {
        mm.emplace(2 * i, i);
        um.emplace(2 * i, i);
    }
    auto room = [](auto& m) {
        auto c = std::move(m).extract();
        c.keys.reserve(1024);
        c.values.reserve(1024);
        m.replace(std::move(c.keys), std::move(c.values));
    };
    room(mm);
    room(um);
    const int* mm_keys = mm.keys().data();
    const int* mm_values = mm.values().data();
    const int* um_keys = um.keys().data();
    mm.insert(some.begin(), some.end());
    um.insert(some.begin(), some.end());
    EXPECT_EQ(mm.keys().data(), mm_keys);
    EXPECT_EQ(mm.values().data(), mm_values);
    EXPECT_EQ(um.keys().data(), um_keys);
    ASSERT_EQ(mm.size(), 105u);
    ASSERT_EQ(um.size(), 104u);   // 1, 3, 5 (the first of the two), 9 new; the even keys stay
    for (size_t i = 1; i < mm.size(); ++i) {
        EXPECT_LE(mm.keys()[i - 1], mm.keys()[i]);
    }
    auto five = mm.equal_range(5);
    ASSERT_EQ(five.second - five.first, 2);
    EXPECT_EQ(five.first->second, 1);   // equal keys in the order they came
    EXPECT_EQ((five.first + 1)->second, 4);
    EXPECT_EQ(um.at(5), 1);
    EXPECT_EQ(um.at(4), 2);   // an old key keeps its value
    EXPECT_EQ(um.at(1), 2);

    sgcl::flat_set<int> s;
    for (int i = 0; i < 100; ++i) {
        s.insert(2 * i);
    }
    auto keys = std::move(s).extract();
    keys.reserve(1024);
    s.replace(std::move(keys));
    const int* s_keys = &*s.begin();
    const std::vector<int> more{7, 3, 4, 7, 201};
    s.insert(more.begin(), more.end());
    EXPECT_EQ(&*s.begin(), s_keys);
    ASSERT_EQ(s.size(), 103u);
    for (auto a = s.begin(), b = a + 1; b != s.end(); ++a, ++b) {
        EXPECT_LT(*a, *b);
    }
}

// Range inserts without room made ahead grow the vectors geometrically
// (core/detail/flat_tree.h, _append): an exact reserve per insert made new
// vectors of the whole size each time, k inserts into n elements leaving
// k x n of managed buffers (the second half of the containers fuzz finding
// of close-encio, DESIGN 581). Counted as the times the keys' buffer moved:
// 200 inserts of 10 move it once an insert before, a few times (doubling,
// about log2 of 2000) now; the bound 32.
TEST(ContainersMemorySurvey, RangeInsertsGrowGeometrically) {
    sgcl::flat_multimap<int, int> mm;
    sgcl::flat_set<int> s;
    size_t mm_moves = 0, s_moves = 0;
    const int* mm_at = nullptr;
    const int* s_at = nullptr;
    for (int i = 0; i < 200; ++i) {
        std::vector<std::pair<int, int>> some;
        std::vector<int> keys;
        for (int j = 0; j < 10; ++j) {
            some.emplace_back((i * 7 + j * 13) % 64, j);
            keys.push_back(i * 10 + j);
        }
        mm.insert(some.begin(), some.end());
        s.insert(keys.begin(), keys.end());
        mm_moves += mm.keys().data() != mm_at;
        s_moves += &*s.begin() != s_at;
        mm_at = mm.keys().data();
        s_at = &*s.begin();
    }
    ASSERT_EQ(mm.size(), 2000u);
    ASSERT_EQ(s.size(), 2000u);
    std::printf("memory-survey flat: range_inserts=200 multimap_moves=%zu set_moves=%zu bound=32\n", mm_moves, s_moves);
    EXPECT_LE(mm_moves, 32u);
    EXPECT_LE(s_moves, 32u);
}

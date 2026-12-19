//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The world's table of the fault ids a run allows (options::allow, a replay
// line: text from outside the run) hashed with the process's key (DESIGN 658).
// The ids are built to share one bucket under std::hash of this platform's
// standard library (a search over candidate ids with the bucket a
// std::unordered_set of the same size gives them); in the world's table they
// spread, and the size of the bucket a lookup walks is the count of its
// comparisons: no wall clock.
#include <tests/types.h>
#include <sgcl/sim.h>
#include <src/sim/world_state.h>

#include <algorithm>
#include <string>
#include <unordered_set>
#include <vector>

namespace {
    using Allowed = decltype(sgcl::sim::detail::WorldState::allowed);

    // `count` ids that std::hash puts in one bucket of a table of `count`
    // strings, and that table's bucket count
    std::vector<std::string> colliding_ids(size_t count, size_t& buckets) {
        std::unordered_set<std::string> probe;
        for (size_t i = 0; i < count; ++i) {
            probe.insert("seed " + std::to_string(i));
        }
        buckets = probe.bucket_count();
        std::vector<std::string> ids;
        const std::string first = "io_error@src/io/file.cpp:1#0";
        const size_t target = probe.bucket(first);
        ids.push_back(first);
        for (size_t n = 0; ids.size() < count; ++n) {
            std::string id = "io_error@src/io/file.cpp:" + std::to_string(n + 2) + "#0";
            if (probe.bucket(id) == target) {
                ids.push_back(std::move(id));
            }
        }
        return ids;
    }

    template<class Table>
    size_t largest_bucket(const Table& t, const std::vector<std::string>& ids) {
        size_t most = 0;
        for (const std::string& id : ids) {
            most = std::max(most, t.bucket_size(t.bucket(id)));
        }
        return most;
    }
}

TEST(SimHashKeys, AllowedFaultIdsCollidingUnderStdHashSpread) {
    constexpr size_t Count = 1000;
    size_t buckets = 0;
    const std::vector<std::string> ids = colliding_ids(Count, buckets);

    // the ids are what they claim: a std::unordered_set of them grows to the
    // same bucket count and holds them all in one bucket
    std::unordered_set<std::string> plain(ids.begin(), ids.end());
    ASSERT_EQ(plain.size(), Count);
    ASSERT_EQ(plain.bucket_count(), buckets);
    ASSERT_EQ(largest_bucket(plain, ids), Count);

    // the world's table: a lookup of any of them compares with a few. 1000
    // keys in at least 1000 buckets under a keyed hash: the largest bucket
    // holds a handful, 16 or more has a chance far below 1e-9
    Allowed allowed;
    for (const std::string& id : ids) {
        allowed.insert(id);
    }
    ASSERT_EQ(allowed.size(), Count);
    EXPECT_LT(largest_bucket(allowed, ids), size_t(16));
    EXPECT_EQ(allowed.count(ids.back()), 1u);
    EXPECT_EQ(allowed.count(std::string("io_error@src/io/file.cpp:0#0")), 0u);
}

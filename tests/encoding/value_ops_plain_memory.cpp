//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory of core's held walks past the 16 elements of their frames
// (DESIGN 1563), metered here: tests_core has an operator new of its own
// (tests/core/string_alloc.cpp), which keeps plain memory from the meter, so
// its tests of the same walks (ValueOpsCheckedRanges.EachCheckedMemoryPerElement,
// ValueOpsHolds.SortedWalkMemoryPerIntegerKey) count the managed node words
// alone. Each walk reserves its list at the container's count and frees it
// before it returns. The meter counts the allocator's blocks (the exact
// requests only under ASan); at the sizes measured here every block is the
// size asked, so the figures are the lists' own bytes.
#include <tests/common/memory_meter.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/detail/value_ops.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>

using namespace sgcl;

namespace value_ops_plain_memory_test {
    // The plain bytes f takes per unit at n = 4096 and 16384, printed, within
    // `bound` bytes peak and allocated
    template<class G, class F>
    void plain_linear(const char* what, G gen, F f, double bound) {
        const memory_linearity::Result r = memory_linearity::measure(
            gen, f, memory_linearity::Options{.n = 4096, .peak_per_unit = bound, .allocated_per_unit = bound, .which = memory_linearity::memory::unmanaged});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("%s: %s\n", what, r.describe().c_str());
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

using namespace value_ops_plain_memory_test;

// for_each_checked of a list (_each_held_big): the element's place, 8 bytes
// an element (std::vector<const void*> of the count). Measured 8.0 B of peak
// and 8.0 B allocated an element (Release and Debug, n = 4096 and 16384); the bound lies one
// byte above
TEST(ValueOpsPlainMemory, EachCheckedPerElement) {
    auto gen = [](size_t n) {
        list<int64_t> c;
        for (size_t i = 0; i < n; ++i) {
            c.push_back(int64_t(i));
        }
        return c;
    };
    auto f = [](const list<int64_t>& c) {
        size_t count = 0;
        detail::value_ops<list<int64_t>>()->for_each_checked(&c, &count, [](void* ctx, const void*, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, [](void*) { return true; }, nullptr);
        return count;
    };
    plain_linear("for_each_checked of a list", gen, f, 9);
}

// The held walk in key order of a map keyed by a 64-bit integer
// (_in_key_order_held_big): the node's place 8, the entry's position in the
// order 4, the key's text in a std::string 24 (an integer's text, at most 20
// characters, lies inside it) and the key gathered to be compared after the
// hold 8 (DESIGN 1563): 44 bytes an entry. Measured 44.0 B of peak and 44.0
// B allocated an entry (Release and Debug, n = 4096 and 16384); the bound lies one byte above
TEST(ValueOpsPlainMemory, IntegerKeyOrderPerEntry) {
    auto gen = [](size_t n) {
        map<int64_t, int> m;
        for (size_t i = 0; i < n; ++i) {
            m.emplace(int64_t(i), int(i));
        }
        return m;
    };
    auto f = [](const map<int64_t, int>& m) {
        size_t count = 0;
        detail::value_ops<map<int64_t, int>>()->for_each_entry_in(&m, &count, [](void* ctx, std::string_view, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, detail::EntryOrder::sorted);
        return count;
    };
    plain_linear("the key order of integer keys", gen, f, 45);
}

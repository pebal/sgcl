//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of a concurrent::map (DESIGN 1008, D1): the striped count of
// the split list is a managed object of the list's own, so that a map in a
// managed object let go of keeps no plain memory until the sweep, which the
// collector's trigger would not count (RULES 3.2, pitfall 34: 400 000 maps
// of one key made and let go of peaked at 205-295 MB of RSS with the
// counters' 2176 bytes each in malloc memory, 37-43 MB with them managed)
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>

#include <cstddef>

namespace {
    struct Holder {
        sgcl::concurrent::map<int, int> m;
    };

    tracked_ptr<Holder> holder_with_one_key(size_t i) {
        tracked_ptr<Holder> h = make_tracked<Holder>();   // held first: nothing binds through the unique_ptr
        h->m.try_emplace(int(i), int(i));
        return h;
    }
}

// The plain bytes a map keeps while it lives: none of its own (the base kept
// the counters there, 2176 bytes a map, 2560 in the malloc zone's class)
TEST(ConcurrentMapMemory_Test, AMapKeepsNoPlainMemory) {
    const double per = plain_bytes_per_object("concurrent::map of one key", 2000, holder_with_one_key);
    EXPECT_LT(per, 16.0);
}

// What one more map costs in managed memory (counted in Debug), each one
// alive with one key: the counters (17 lines of 128, 2176 B), and about 340
// B more in 7 smaller objects (the holder with the map's words, the array of
// buckets and its slots, the head's and the bucket's dummies, the key's
// node) and the vector keeping the holders (a word a map, doubling).
// Measured: 2512.4 B a map in 8 allocations, at n = 500 and 4n alike; the
// bound, 2700, is that with the size classes' slack, and a map whose
// counters doubled (another 2176) fails it
TEST(ConcurrentMapMemory_Test, ManagedMemoryPerMap) {
    auto gen = [](size_t n) { return n; };
    auto f = [](size_t n) {
        sgcl::vector<tracked_ptr<Holder>> keep;
        for (size_t i = 0; i < n; ++i) {
            keep.push_back(holder_with_one_key(i));
        }
        return keep;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 2700, .allocated_per_unit = 2700,
                                                           .which = memory_linearity::memory::managed});
}

namespace {
    struct Item {
        long value;
    };

    struct WeakHolder {
        sgcl::concurrent::weak_map<Item, long> m;
    };

    struct WeakSetHolder {
        sgcl::concurrent::weak_set<Item> s;
    };

    sgcl::vector<tracked_ptr<Item>> items(size_t n) {
        sgcl::vector<tracked_ptr<Item>> objects;
        for (size_t i = 0; i < n; ++i) {
            objects.push_back(make_tracked<Item>(long(i)));
        }
        return objects;
    }
}

// What one more entry of a concurrent weak map costs in managed memory
// (counted in Debug), the objects made apart and held by the input: the
// node (its links and split key, 24 B, and the entry, the key's weak
// pointer and a long, 16 B), the key's weak cell (8 B), and the table's
// share: a bucket's dummy (24 B) and its slot (8 B) for each bucket in use,
// one to two an entry, and the slots of the arrays the doublings left
// behind. The key is the weak pointer alone (package 1392). Measured:
// 88.1 B an entry, at n = 1000 and 4n, 2.47 allocations an entry; 96.1 B
// with the key that carried its hash, which fails the bound, 92 (the
// figure with 4 B of slack)
TEST(ConcurrentMapMemory_Test, ManagedMemoryPerWeakMapEntry) {
    auto f = [](const sgcl::vector<tracked_ptr<Item>>& objects) {
        tracked_ptr<WeakHolder> h = make_tracked<WeakHolder>();   // held first: nothing binds through the unique_ptr
        for (auto& p : objects) {
            h->m.try_emplace(p, p->value);
        }
        return h;
    };
    EXPECT_MEMORY_LINEAR(items, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 92, .allocated_per_unit = 92,
                                                             .which = memory_linearity::memory::managed});
}

// The same of a concurrent weak set: the node 24 B and the key's weak
// pointer 8 B, the cell 8 B, the table's share as above. Measured: 80.3 B
// an entry; 88.0 B with the key that carried its hash, which fails the
// bound, 84
TEST(ConcurrentMapMemory_Test, ManagedMemoryPerWeakSetEntry) {
    auto f = [](const sgcl::vector<tracked_ptr<Item>>& objects) {
        tracked_ptr<WeakSetHolder> h = make_tracked<WeakSetHolder>();
        for (auto& p : objects) {
            h->s.insert(p);
        }
        return h;
    };
    EXPECT_MEMORY_LINEAR(items, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 84, .allocated_per_unit = 84,
                                                             .which = memory_linearity::memory::managed});
}

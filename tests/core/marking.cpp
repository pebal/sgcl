//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <atomic>
#include <chrono>
#include <thread>

// A large live graph, cross-linked, with raw pointers into a large array
// (candidate words for the maps, never roots), must come out of cycles
// intact and counted once while another thread churns garbage through
// the collector.
namespace {
    struct Node {
        tracked_ptr<Node> next;
        tracked_ptr<Node> other;
        int* into_array = nullptr;   // raw pointer into a large array
        long id;
        long pad[2];
    };

    constexpr long Count = 400'000;

    SGCL_NOINLINE long check_graph(const tracked_ptr<Node>& head) {
        long seen = 0;
        for (auto n = head; n; n = n->next) {
            if (n->id != seen || !n->other || n->other->id != (seen * 7919) % Count || *n->into_array != int(seen % 1000)) {
                return -1;
            }
            ++seen;
        }
        return seen;
    }
}

// Waits, over a few forced cycles, for the live count to settle at `expected`
// (garbage of a thread that just exited may float for a cycle or two).
// Inlined into the caller: a frame of its own would sit where a dead frame
// holding pointers sat, and the counting functions zero only below the
// frame they are inlined into.
SGCL_ALWAYS_INLINE static size_t settled_live_count(size_t expected) {
    size_t count = 0;
    for (int i = 0; i < 8; ++i) {
        collector::force_collect(true);
        count = collector::get_live_object_count();
        if (count == expected) {
            break;
        }
    }
    return count;
}

// The graph of Count nodes, cross-linked, each pointing into `big`
SGCL_NOINLINE static void build_graph(tracked_ptr<Node>& head, sgcl::vector<int>& big) {
    off_frame([&] {
        sgcl::vector<tracked_ptr<Node>> nodes(Count);
        for (long i = 0; i < Count; ++i) {
            nodes[i] = make_tracked<Node>();
            nodes[i]->id = i;
            big[i % 1000] = int(i % 1000);
        }
        for (long i = 0; i < Count; ++i) {
            nodes[i]->next = i + 1 < Count ? nodes[i + 1] : nullptr;
            nodes[i]->other = nodes[(i * 7919) % Count];
            nodes[i]->into_array = &big[i % 1000];
        }
        head = nodes[0];
        for (int i = 0; i < 1000; ++i) {
            big[i] = i;
        }
    });
}

// Everything that touches the graph lives in this frame; the test's own
// frame never sees a pointer, so its final count is exact.
SGCL_NOINLINE static void build_churn_and_check(size_t before) {
    tracked_ptr<Node> head;
    sgcl::vector<int> big(1'000'000);            // 4 MB: one large array
    build_graph(head, big);
    sgcl::atomic<bool> stop = {false};
    std::thread churn([&] {                         // >= 32 MB of garbage per cycle
        while (!stop.load()) {
            for (int i = 0; i < 2000; ++i) {
                sgcl::vector<char> garbage(64 * 1024);
                garbage[100] = 1;
            }
        }
    });
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
        ASSERT_EQ(check_graph(head), Count);
    }
    stop.store(true);
    churn.join();
    // nothing lost, nothing counted twice: the graph, its array and the roots
    EXPECT_EQ(settled_live_count(before + Count + 1), before + Count + 1);
    EXPECT_EQ(check_graph(head), Count);
}

TEST(Marking_Tests, GraphIntactUnderAllocationChurn) {
    const size_t before = collector::get_live_object_count();
    build_churn_and_check(before);
    EXPECT_EQ(settled_live_count(before), before);   // the graph and the array are gone with their frame
}

// parallel_mark_runs() counts only the marking passes in which a helper
// marked an object. Alone: full cycles over a live set under
// mark_object_threshold take no helper (the policy's workers are 0 below
// it, on or off), so the count stands still; the old count, one per pass,
// grew by one at each. On the pool: the same graph as above under a
// stepper forcing two helpers on every pass (collector::stepper::helpers),
// eight cycles, the graph complete after every one. Whether a helper gets
// a share of a pass is the scheduling's, not a requirement, so it is not
// asserted.
SGCL_NOINLINE static void mark_on_the_pool(size_t before) {
    tracked_ptr<Node> head;
    sgcl::vector<int> big(1'000'000);
    build_graph(head, big);
    {
        collector::stepper s;
        s.finish_cycle();
        s.helpers(2);   // from the next cycle on
        for (int cycle = 0; cycle < 8; ++cycle) {
            s.finish_cycle();
            ASSERT_EQ(check_graph(head), Count) << "cycle " << cycle;
        }
        s.helpers(0);
    }
    EXPECT_EQ(settled_live_count(before + Count + 1), before + Count + 1);
    EXPECT_EQ(check_graph(head), Count);
}

TEST(Marking_Tests, ParallelMarkingKeepsTheGraph) {
    auto& c = sgcl::detail::collector_instance();
    for (int i = 0; i < 2; ++i) {
        collector::force_collect(true);   // the last cycle marked what is live now
    }
    const size_t live = collector::get_live_object_count();
    ASSERT_LT(live, sgcl::config::mark_object_threshold) << "the alone part needs a live set under the threshold";
    const auto alone_before = c.parallel_mark_runs();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(c.parallel_mark_runs(), alone_before) << "passes without a helper counted as parallel";
    mark_on_the_pool(live);
    EXPECT_EQ(settled_live_count(live), live);   // the graph is gone with its frame
}

// Objects of a type without children are marked and not traced (collector.h:
// _childless): never pushed on a marker's stack, never prefetched. Two kinds
// of leaf: one with no pointer words from the start (trivially constructible:
// its map is empty), one whose map empties by elimination (non-zero data in
// both words). A tree holds one of each per node; the leaves must come out of
// cycles intact and counted, and go with the tree.
namespace {
    struct PlainLeaf {
        long value;
        long index;
    };

    struct StampedLeaf {
        long value = 12345;
        long index = 0;
    };

    struct LeafNode {
        tracked_ptr<LeafNode> left, right;
        tracked_ptr<PlainLeaf> plain;
        tracked_ptr<StampedLeaf> stamped;
    };

    constexpr int LeafDepth = 14;
    constexpr long LeafNodes = (1L << (LeafDepth + 1)) - 1;

    tracked_ptr<LeafNode> leaf_tree(int depth, long& n) {
        tracked_ptr node = make_tracked<LeafNode>();
        node->plain = make_tracked<PlainLeaf>();
        node->plain->value = 777;
        node->plain->index = ++n;
        node->stamped = make_tracked<StampedLeaf>();
        node->stamped->index = n;
        if (depth > 0) {
            node->left = leaf_tree(depth - 1, n);
            node->right = leaf_tree(depth - 1, n);
        }
        return node;
    }

    SGCL_NOINLINE long check_leaves(const tracked_ptr<LeafNode>& node) {
        if (!node) {
            return 0;
        }
        if (!node->plain || node->plain->value != 777 || !node->stamped || node->stamped->value != 12345 || node->plain->index != node->stamped->index) {
            return -1;
        }
        auto l = check_leaves(node->left);
        auto r = check_leaves(node->right);
        return l < 0 || r < 0 ? -1 : 1 + l + r;
    }
}

SGCL_NOINLINE static void build_and_check_leaves(size_t before) {
    tracked_ptr<LeafNode> root;
    off_frame([&] {
        long n = 0;
        root = leaf_tree(LeafDepth, n);
    });
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
        ASSERT_EQ(check_leaves(root), LeafNodes);
    }
    // both leaf types are childless now: the path under test was taken
    EXPECT_EQ(sgcl::detail::TypeInfo<PlainLeaf>::child_pointers().map.size(), 0u);
    EXPECT_FALSE(sgcl::detail::TypeInfo<StampedLeaf>::child_pointers().any.load());
    // the nodes and both leaves of each, nothing lost, nothing counted twice
    EXPECT_EQ(settled_live_count(before + 3 * LeafNodes), before + 3 * LeafNodes);
    EXPECT_EQ(check_leaves(root), LeafNodes);
}

TEST(Marking_Tests, LeavesWithoutChildrenAreMarkedAndKept) {
    const size_t before = collector::get_live_object_count();
    build_and_check_leaves(before);
    EXPECT_EQ(settled_live_count(before), before);   // the tree and its leaves are gone with their frame
}

// DESIGN 595: while the helpers are on (the collector behind its
// allocator), a cycle of a few hundred thousand objects marks with them.
// The rule itself (64 K objects, the whole budget while on, none while
// off) is checked deterministically by
// HelperBudget_Tests.MidSizeMarkingTakesTheBudgetWhileOn, which fails on
// the old threshold of 1 M. This test checks what the rule must not break:
// MidCount nodes (73 pages of 16-byte slots) in MidLists lists, built one
// after another so each fills a page or two of its own, their heads roots
// in this frame (the marking deals their pages to every thread of a pass),
// stay complete and in order after every cycle while garbage of 1 MB
// buffers drives the cycles back to back, until MidCyclesOn cycles with
// the helpers on have been checked. Whether a helper gets a share of a
// pass is the scheduling's, not a requirement, so it is not asserted. The
// statistics of one cycle are read twice, kept only when both name the
// same cycle.
namespace {
    struct MidNode {
        tracked_ptr<MidNode> next;
        long id;
    };

    constexpr long MidCount = 300'000;
    constexpr long MidLists = 64;    // 4687 nodes a list, more than a page's 4096 slots
    constexpr size_t MidCyclesOn = 16;

    struct MidResult {
        size_t cycles = 0;          // cycles completed while the garbage ran
        size_t cycles_on = 0;       // of which with the helpers on
        size_t full_on = 0;         // of which full (the lists marked: they are old)
        size_t broken = 0;          // cycles after which a list was not complete and in order
    };

    // Every list whole: its nodes' ids descending by one from its last to
    // its first, MidCount in all
    SGCL_NOINLINE bool mid_lists_intact(const tracked_ptr<MidNode> (&heads)[MidLists]) {
        // the first id built into list l: the least i with i * MidLists / MidCount == l
        auto first = [](long l) { return (l * MidCount + MidLists - 1) / MidLists; };
        long length = 0;
        for (long l = 0; l < MidLists; ++l) {
            long expect = first(l + 1) - 1;   // the head: the last id built into it
            for (auto n = heads[l]; n; n = n->next) {
                if (n->id != expect--) {
                    return false;
                }
                ++length;
            }
            if (expect != first(l) - 1) {
                return false;
            }
        }
        return length == MidCount;
    }

    SGCL_NOINLINE MidResult mid_size_cycles() {
        tracked_ptr<MidNode> heads[MidLists];
        off_frame([&] {
            for (long i = 0; i < MidCount; ++i) {
                auto& head = heads[i * MidLists / MidCount];
                tracked_ptr<MidNode> n = make_tracked<MidNode>();
                n->next = head;
                n->id = i;
                head = n;
            }
        });
        collector::force_collect(true);   // a full cycle has marked the lists
        MidResult r;
        auto last = collector::get_statistics();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net, not the assertion
        while (r.cycles < 500 && r.cycles_on < MidCyclesOn && std::chrono::steady_clock::now() < deadline) {
            off_frame([] {
                sgcl::vector<char> garbage(size_t(1) << 20);
                garbage[100] = 1;
            });
            auto a = collector::get_statistics();
            auto b = collector::get_statistics();
            if (a.cycles != b.cycles || a.cycles == last.cycles) {
                continue;
            }
            const bool full = a.full_cycles != last.full_cycles;
            last = a;
            ++r.cycles;
            r.broken += !mid_lists_intact(heads);
            if (a.helpers_budget) {
                ++r.cycles_on;
                r.full_on += full;
            }
        }
        r.broken += !mid_lists_intact(heads);
        return r;
    }
}

TEST(Marking_Tests, MidSizeListsStayIntactThroughCyclesWithTheHelpersOn) {
    const auto r = mid_size_cycles();
    EXPECT_EQ(r.broken, 0u) << r.cycles << " cycles, " << r.cycles_on << " with the helpers on (" << r.full_on << " full)";
    if (!r.cycles_on) {
        GTEST_SKIP() << "the helpers never switched on in " << r.cycles << " cycles: the lists were checked with the collector alone";
    }
}

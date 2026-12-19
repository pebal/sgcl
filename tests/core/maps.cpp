//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>

#include <atomic>
#include <cstring>
#include <memory>

// The collector learns where the pointers are in each type by elimination
// (detail/child_pointers.h); these tests pin down what that implies.
namespace {
    struct Payload {
        int v;
        Payload(int x) : v(x) { ++alive; }
        ~Payload() { v = -1; --alive; }
        inline static sgcl::atomic<int> alive = {0};
    };

    struct Mixed {
        size_t count = 7;              // data, non-zero from the start
        double ratio = 1.5;            // data
        tracked_ptr<Payload> first;    // pointer
        char name[16] = "mixed-up-name!!";   // data, two words, both non-zero
        size_t zero = 0;               // always zero: never proven to be data
        tracked_ptr<Payload> second;   // pointer
    };

    template<class T>
    std::vector<size_t> candidate_words() {
        std::vector<size_t> result;
        auto& map = sgcl::detail::TypeInfo<T>::child_pointers().map;
        for (size_t w = 0; w < map.size(); ++w) {
            for (int b = 0; b < 64; ++b) {
                if (map[w] & (uint64_t(1) << b)) {
                    result.push_back(w * 64 + b);
                }
            }
        }
        return result;
    }

    struct Virtual {
        virtual ~Virtual() = default;
        tracked_ptr<Payload> p;
    };

    struct RawHolder {
        RawHolder() {}
        Payload* raw = nullptr;
    };

    // A root_ptr and a shared_ptr from to_shared() inside a managed object:
    // words naming a block of cells and a control block (which owns the
    // SharedHolder)
    struct Roots {
        root_ptr<Payload> root;
        std::shared_ptr<Payload> shared;   // std-shared: a to_shared holder's word in a managed object's pointer map
        tracked_ptr<Payload> tracked;
    };

    // A destructor reads a tracked_ptr member through if_alive() only: null
    // for a peer dying in the same sweep, the object otherwise. An owning
    // unique_ptr it may use as it is: the owned object is alive until the
    // owner destroys it.
    struct Node {
        tracked_ptr<Node> peer;
        tracked_ptr<Payload> live;
        unique_ptr<Payload> owned;
        inline static int saw_null_peer = 0;
        inline static int saw_live = 0;
        inline static int saw_owned = 0;
        ~Node() {
            saw_null_peer += peer.if_alive() == nullptr;
            if (auto p = live.if_alive()) {
                saw_live += p->v == 9;
            }
            saw_owned += owned != nullptr && owned->v > 0;
        }
    };

    struct Holder {
        tracked_ptr<Payload> p;
        inline static int saw_alive = 0;
        ~Holder() {
            saw_alive += p.if_alive() != nullptr;
        }
    };

    // A bool and the seven bytes of padding after it: one word, which holds
    // what was last written there (a copy's bytes, an earlier object's), so
    // in one object it is data and in another it may read as the address of
    // a managed object (DESIGN 669)
    struct PaddedFlag {
        PaddedFlag() {}
        bool flag = false;
        tracked_ptr<Payload> next;
    };

    // The bytes of the flag and its padding, as a copy or an earlier object
    // may have left them
    void plant(PaddedFlag& o, uintptr_t word) {
        std::memcpy((void*)&o, &word, sizeof(word));
    }
}

TEST(Maps_Tests, DataOffsetsAreEliminatedPointerOffsetsStay) {
    tracked_ptr<Mixed> keep[3];
    for (auto& k : keep) {
        k = make_tracked<Mixed>();
        k->first = make_tracked<Payload>(1);
        k->second = make_tracked<Payload>(2);
    }
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    std::vector<size_t> expected = {
        offsetof(Mixed, first) / sizeof(void*),
        offsetof(Mixed, zero) / sizeof(void*),
        offsetof(Mixed, second) / sizeof(void*),
    };
    EXPECT_EQ(candidate_words<Mixed>(), expected);
    // and the pointers are still followed after the elimination
    for (auto& k : keep) {
        EXPECT_EQ(k->first->v, 1);
        EXPECT_EQ(k->second->v, 2);
    }
    EXPECT_EQ(Payload::alive.load(), 6);
}

TEST(Maps_Tests, PointerBehindAVtable) {
    tracked_ptr<Virtual> v = make_tracked<Virtual>();
    v->p = make_tracked<Payload>(4);
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(v->p->v, 4);
    auto offset = size_t((char*)&v->p - (char*)v.get()) / sizeof(void*);   // offsetof: not standard-layout
    EXPECT_EQ(candidate_words<Virtual>(), std::vector<size_t>{offset});
}

// A word naming a root by state (the cell of a root_ptr, the holder of a
// to_shared) is data to the map, as a word naming unmanaged memory (a
// shared_ptr's control block) is: the offset leaves it as any data offset
// does, and the root keeps its object by its own state
TEST(Maps_Tests, WordsNamingRootsByStateAreData) {
    tracked_ptr<Roots> r = make_tracked<Roots>();
    off_frame([&] {
        r->root = make_tracked<Payload>(5);
        r->shared = tracked_ptr<Payload>(make_tracked<Payload>(6)).to_shared();
        r->tracked = make_tracked<Payload>(7);
    });
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    // the root_ptr's word (a cell of a block) and the control block's are
    // data; the shared_ptr's first word is the object's address, a raw
    // pointer to a managed object, kept as any raw pointer is
    std::vector<size_t> expected = {offsetof(Roots, shared) / sizeof(void*), offsetof(Roots, tracked) / sizeof(void*)};
    EXPECT_EQ(candidate_words<Roots>(), expected);
    off_frame([&] {                                  // the reads in a frame of their own: what they spill is cleared
        EXPECT_EQ(r->root->v, 5);
        EXPECT_EQ(r->shared->v, 6);
        EXPECT_EQ(r->tracked->v, 7);
    });
    EXPECT_EQ(Payload::alive.load(), 3);
    r = nullptr;
    collector::clear_stack(SIZE_MAX);
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Payload::alive.load(), 0);   // the Roots died: its root_ptr and shared_ptr ran their destructors in the sweep
}

// A raw pointer inside a managed object is not a reference: the target must
// be kept by a tracked_ptr. While it is, the raw pointer is usable; once the
// tracked_ptr is gone the target may be collected in any cycle.
TEST(Maps_Tests, RawPointerIsNotAReference) {
    tracked_ptr<RawHolder> h = make_tracked<RawHolder>();
    tracked_ptr<Payload> keeper = make_tracked<Payload>(3);
    off_frame([&] {
        h->raw = keeper.get();     // the raw value must not linger in the test's frame
    });
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Payload::alive.load(), 1);
    off_frame([&] {
        EXPECT_EQ(h->raw->v, 3);   // kept by `keeper`, not by `raw`
    });
    keeper = nullptr;
    h = nullptr;
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Payload::alive.load(), 0);
}

// Objects dying together, cross-linked: in the destructor if_alive() is
// null for the peer (dying too) and the survivor for the live pointer;
// each owner finds its owned object intact and destroys it exactly once.
TEST(Maps_Tests, DestructorSeesDyingPeersAsNullThroughIfAlive) {
    Node::saw_null_peer = Node::saw_live = Node::saw_owned = 0;
    tracked_ptr<Payload> survivor = make_tracked<Payload>(9);
    off_frame([&] {
        tracked_ptr<Node> a = make_tracked<Node>();
        tracked_ptr<Node> b = make_tracked<Node>();
        a->peer = b;
        b->peer = a;
        a->live = survivor;
        b->live = survivor;
        a->owned = make_tracked<Payload>(10);
        b->owned = make_tracked<Payload>(11);
    });
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Node::saw_null_peer, 2);
    EXPECT_EQ(Node::saw_live, 2);
    EXPECT_EQ(Node::saw_owned, 2);
    EXPECT_EQ(Payload::alive.load(), 1);   // only the survivor
    EXPECT_EQ(survivor->v, 9);
}

// DESIGN 563: the tracked_ptrs a destructor run by the sweep makes (if_alive,
// the node handles of map and sorted_map, which use it) do not register the
// thread that sweeps. Registered, the collector's thread or a helper stayed a
// mutator for good, its stack scanned every cycle after, and the dead frames
// there kept garbage alive (the cell blocks of root_ptr's tests after this
// one, under UBSan). A probe destroyed last sees whether its owner's
// destructor left a sweeping thread registered that was not before.
namespace {
    struct SweepProbe {
        bool before = false;   // the thread registered when the owner's destructor began
        inline static std::atomic<int> runs = {0};          // destructors run by a sweep
        inline static std::atomic<int> registered = {0};    // of which left the thread registered
        ~SweepProbe() {
            if (sgcl::detail::sweeping) {
                ++runs;
                registered += !before && sgcl::detail::thread_registered();
            }
        }
    };

    struct ProbedNode {
        SweepProbe probe;   // destroyed after the body and the members below
        tracked_ptr<ProbedNode> peer;
        tracked_ptr<Payload> live;
        inline static std::atomic<int> saw_live = {0};
        ~ProbedNode() {
            probe.before = sgcl::detail::thread_registered();
            (void)peer.if_alive();
            if (auto p = live.if_alive()) {
                saw_live += p->v == 9;
            }
        }
    };

    struct ProbedHandles {
        SweepProbe probe;
        sgcl::map<int, int>::node_type hashed;
        sgcl::sorted_map<int, int>::node_type sorted;
        ~ProbedHandles() {
            probe.before = sgcl::detail::thread_registered();
        }
    };
}

TEST(Maps_Tests, ASweepingThreadIsNotRegisteredByTheDestructorsItRuns) {
    SweepProbe::runs = 0;
    SweepProbe::registered = 0;
    ProbedNode::saw_live = 0;
    tracked_ptr<Payload> survivor = make_tracked<Payload>(9);
    off_frame([&] {
        tracked_ptr<ProbedNode> a = make_tracked<ProbedNode>();
        tracked_ptr<ProbedNode> b = make_tracked<ProbedNode>();
        a->peer = b;
        b->peer = a;
        a->live = survivor;
        b->live = survivor;
        tracked_ptr<ProbedHandles> h = make_tracked<ProbedHandles>();
        sgcl::map<int, int> hashed{{1, 10}};
        sgcl::sorted_map<int, int> sorted{{2, 20}};
        h->hashed = hashed.extract(1);
        h->sorted = sorted.extract(2);
    });
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(SweepProbe::runs.load(), 3);         // both nodes and the holder of the handles, by a sweep
    EXPECT_EQ(ProbedNode::saw_live.load(), 2);     // the live peer read through if_alive, as ever
    EXPECT_EQ(SweepProbe::registered.load(), 0);   // and no sweeping thread registered by it
    EXPECT_EQ(survivor->v, 9);
}

// Outside a sweep (a stack object, an explicit erase) if_alive() is the
// pointer: a live object's targets are live, whatever the collector is
// doing meanwhile.
TEST(Maps_Tests, IfAliveIsThePointerOutsideASweep) {
    Holder::saw_alive = 0;
    tracked_ptr<Payload> target = make_tracked<Payload>(1);
    {
        Holder on_stack;
        on_stack.p = target;
    }
    sgcl::list<Holder> in_list;
    in_list.emplace_back().p = target;
    in_list.clear();
    EXPECT_EQ(Holder::saw_alive, 2);
}

// The padding of a type alternating between data and an address is no
// mistake of the program: the map drops the offset at the first object
// that holds data there, and clears itself (DESIGN 669). A build of the
// library without the diagnostics (SGCL_DIAGNOSTICS), one with assertions
// included, says nothing of it and keeps no record of the removed offsets
// (DESIGN 670); the diagnostic build reports it (tests/core/diagnostics/
// pointer_maps.cpp: APaddingWordThatReadsAsAnAddressIsReported). Before
// DESIGN 670 a build with assertions printed "the word at byte offset 0
// was classified as data but holds a pointer to a managed object" here
TEST(Maps_Tests, APaddingWordThatReadsAsAnAddressPrintsNothing) {
    EXPECT_EQ(sgcl::detail::TypeInfo<PaddedFlag>::child_pointers().debug, nullptr);   // no record of the removed offsets
    tracked_ptr<Payload> target = make_tracked<Payload>(5);
    tracked_ptr<PaddedFlag> data = make_tracked<PaddedFlag>();
    tracked_ptr<PaddedFlag> address = make_tracked<PaddedFlag>();
    plant(*data, 12345);
    plant(*address, (uintptr_t)target.get());
    ::testing::internal::CaptureStderr();
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto output = ::testing::internal::GetCapturedStderr();
    EXPECT_EQ(output.find("classified as data"), std::string::npos) << output;
    EXPECT_EQ(output.find("PaddedFlag"), std::string::npos) << output;
    // the word of the flag left the map, the pointer stayed
    EXPECT_EQ(candidate_words<PaddedFlag>(), std::vector<size_t>{offsetof(PaddedFlag, next) / sizeof(void*)});
    EXPECT_EQ(target->v, 5);
}

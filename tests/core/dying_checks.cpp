//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Debug checks of DESIGN 636 (tracked_ptr.h: debug_check_copy and the
// others). In a destructor the collector runs, on the sweeping thread,
// where Page::dying is stable until the sweep ends: a barrier on a pointer
// to an object that dies in the same sweep (a copy, a move, a converting
// construction or assignment, a reset, a shade), a store with the barrier
// into a managed object that dies in it (the object's own member, a node
// of a member container, an erase from one), a dereference of a dying
// target. Outside a sweep: a copy of a pointer whose object was destroyed
// or whose slot is free. Each is a violation of the core README's rule 5,
// and each message names the rule and if_alive() (the death tests). The
// legal uses (if_alive()'s null, a live peer copied and read in the sweep,
// member containers cleared or left to their destructors, a box_ptr in its
// root form, a store without the barrier) fire nothing: those tests run in
// Release too, and a check that fired would end the program. NDEBUG builds
// carry none of the checks: the death tests skip there.
//   The atomics take the value they store by reference (DESIGN 1137): no
// copy is made for the call, and the operations check the target as the
// copy did (a store, an exchange, a compare-exchange's desired value, an
// assignment, a wait; atomic and atomic_ref of a tracked_ptr and of a
// handle), a dying target in a sweep and a dangling one outside it.
#include <tests/types.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace {
    struct Payload {
        int v = 0;
        explicit Payload(int v) : v(v) {}
    };

    struct Pair;

    // A live object a destructor writes into without the barrier, and
    // whose atomics it stores a dying peer into
    struct Keeper {
        tracked_ptr<Pair> kept;
        atomic<tracked_ptr<Pair>> atom;
        tracked_ptr<Pair> viewed;   // through an atomic_ref
        atomic<string> name;
        string viewed_name;         // through an atomic_ref
    };

    // What each destructor of a pair of cross-linked objects does with its
    // peer, which dies in the same sweep
    enum class Misuse {
        None,
        Copy,                 // tracked_ptr copy = peer
        ConvertingCopy,       // tracked_ptr<const Pair> copy = peer
        Assign,               // local = peer
        Move,                 // tracked_ptr moved = std::move(peer)
        MoveAssign,           // local = std::move(peer)
        ResetRaw,             // local.reset(peer.get())
        Shade,                // peer.shade()
        WeakOfPeer,           // weak_ptr<Pair> w(peer): the making of a cell shades its target (DESIGN 1174)
        WeakAssignPeer,       // w = peer
        Arrow,                // peer->id
        Star,                 // (*peer).id
        StoreOwnMember,       // own = a live target: a store into the dying object
        StoreNewOwnMember,    // own = make_tracked<Payload>(): the same, from a unique_ptr
        StoreIntoNode,        // items.front() = a live target: into a dying node
        EraseFromMember,      // items.pop_front(): the relinking of dying nodes
        BoxCopy,              // box_ptr copy = boxed (the traced form)
        BoxMove,              // box_ptr moved = std::move(boxed)
        BoxArrow,             // boxed->id
        KeepWithoutBarrier,   // keeper->kept.store(peer, barrier::off): no check, a dangling word after the sweep
        AtomicStore,          // keeper->atom.store(peer): a live atomic, a dying target
        AtomicAssign,         // keeper->atom = peer
        AtomicExchange,       // keeper->atom.exchange(peer)
        AtomicCasStrong,      // keeper->atom.compare_exchange_strong(e, peer)
        AtomicCasWeak,        // keeper->atom.compare_exchange_weak(e, peer, s, f)
        AtomicWait,           // keeper->atom.wait(peer): compared only, checked as the copy was
        AtomicRefStore,       // atomic_ref(keeper->viewed).store(peer)
        AtomicRefExchange,    // atomic_ref(keeper->viewed).exchange(peer)
        HandleStore,          // keeper->name.store(text): the string's object dies with the pair
        HandleExchange,       // keeper->name.exchange(text)
        HandleCas,            // keeper->name.compare_exchange_strong(e, text)
        HandleRefStore        // atomic_ref(keeper->viewed_name).store(text)
    };

    std::atomic<Misuse> misuse = {Misuse::None};
    std::atomic<int> destroyed = {0};

    struct Pair {
        void into_live_atomics(Keeper& k);

        int id = 0;
        tracked_ptr<Pair> peer;
        box_ptr<Pair> boxed;
        tracked_ptr<Payload> own;
        tracked_ptr<Payload> live;     // the survivor, alive through the test's root
        tracked_ptr<Keeper> keeper;    // alive through the test's root
        sgcl::list<tracked_ptr<Payload>> items;
        string text;                   // its object only the pair's: dies with it

        ~Pair() {
            ++destroyed;
            switch (misuse.load()) {
            case Misuse::None:
                break;
            case Misuse::Copy: {
                tracked_ptr<Pair> copy = peer;
                (void)copy;
                break;
            }
            case Misuse::ConvertingCopy: {
                tracked_ptr<const Pair> copy = peer;
                (void)copy;
                break;
            }
            case Misuse::Assign: {
                tracked_ptr<Pair> local;
                local = peer;
                break;
            }
            case Misuse::Move: {
                tracked_ptr<Pair> moved = std::move(peer);
                (void)moved;
                break;
            }
            case Misuse::MoveAssign: {
                tracked_ptr<Pair> local;
                local = std::move(peer);
                break;
            }
            case Misuse::ResetRaw: {
                tracked_ptr<Pair> local;
                local.reset(peer.get());
                break;
            }
            case Misuse::Shade:
                peer.shade();
                break;
            case Misuse::WeakOfPeer: {
                weak_ptr<Pair> w(peer);
                (void)w;
                break;
            }
            case Misuse::WeakAssignPeer: {
                weak_ptr<Pair> w;
                w = peer;
                break;
            }
            case Misuse::Arrow:
                id += peer->id;
                break;
            case Misuse::Star:
                id += (*peer).id;
                break;
            case Misuse::StoreOwnMember:
                own = live.if_alive();
                break;
            case Misuse::StoreNewOwnMember:
                own = make_tracked<Payload>(7);
                break;
            case Misuse::StoreIntoNode:
                items.front() = live.if_alive();
                break;
            case Misuse::EraseFromMember:
                items.pop_front();
                break;
            case Misuse::BoxCopy: {
                box_ptr<Pair> copy = boxed;
                (void)copy;
                break;
            }
            case Misuse::BoxMove: {
                box_ptr<Pair> moved = std::move(boxed);
                (void)moved;
                break;
            }
            case Misuse::BoxArrow:
                id += boxed->id;
                break;
            case Misuse::KeepWithoutBarrier:
                if (auto k = keeper.if_alive()) {
                    k->kept.store(peer, barrier::off);
                }
                break;
            default:
                if (auto k = keeper.if_alive()) {
                    into_live_atomics(*k);
                }
                break;
            }
        }
    };

    // The dying peer (or the pair's own text) stored into a live keeper's
    // atomics: the word lies in a live object, the target dies
    void Pair::into_live_atomics(Keeper& k) {
        switch (misuse.load()) {
        case Misuse::AtomicStore:
            k.atom.store(peer);
            break;
        case Misuse::AtomicAssign:
            k.atom = peer;
            break;
        case Misuse::AtomicExchange:
            (void)k.atom.exchange(peer);
            break;
        case Misuse::AtomicCasStrong: {
            tracked_ptr<Pair> e = k.atom.load();
            (void)k.atom.compare_exchange_strong(e, peer);
            break;
        }
        case Misuse::AtomicCasWeak: {
            tracked_ptr<Pair> e = k.atom.load();
            (void)k.atom.compare_exchange_weak(e, peer, std::memory_order_acq_rel, std::memory_order_acquire);
            break;
        }
        case Misuse::AtomicWait:
            k.atom.wait(peer);   // the word is null, not the peer: returns once checked
            break;
        case Misuse::AtomicRefStore:
            atomic_ref<tracked_ptr<Pair>>(k.viewed).store(peer);
            break;
        case Misuse::AtomicRefExchange:
            (void)atomic_ref<tracked_ptr<Pair>>(k.viewed).exchange(peer);
            break;
        case Misuse::HandleStore:
            k.name.store(text);
            break;
        case Misuse::HandleExchange:
            (void)k.name.exchange(text);
            break;
        case Misuse::HandleCas: {
            string e = k.name.load();
            (void)k.name.compare_exchange_strong(e, text);
            break;
        }
        case Misuse::HandleRefStore:
            atomic_ref<string>(k.viewed_name).store(text);
            break;
        default:
            break;
        }
    }

    // Two objects linked both ways (and through box_ptr), each with a
    // member list of three elements, made in a frame of their own and
    // dropped; then the cycles until the sweep that destroys them both,
    // with `m` in force there, at most four; returns the cycles it ran.
    // Under a stepper: a cycle in flight ends first, and no cycle flips the
    // epoch until finish_cycle, so the cycle that sweeps the pair registered
    // every object of it. A cycle running by itself (slow under a CPU load)
    // that flipped between the pair and its list's nodes left the nodes made
    // after the flip Fresh, unregistered by that cycle and alive through its
    // sweep: a store into such a node does not land in an object that dies in
    // the sweep, so the check rightly fired nothing and the death tests of
    // the nodes failed to die (DESIGN 1110)
    int collect_a_dying_pair(Misuse m, const tracked_ptr<Keeper>& keeper) {
        destroyed = 0;
        collector::stepper s;
        tracked_ptr<Payload> survivor = make_tracked<Payload>(9);
        off_frame([&] {
            tracked_ptr<Pair> a = make_tracked<Pair>();
            tracked_ptr<Pair> b = make_tracked<Pair>();
            a->id = 1;
            b->id = 2;
            a->peer = b;
            b->peer = a;
            a->boxed = b;
            b->boxed = a;
            for (auto& x : {a, b}) {
                x->live = survivor;
                x->keeper = keeper;
                x->text = string(std::string(40, char('0' + x->id)));
                for (int i = 0; i < 3; ++i) {
                    x->items.push_back(make_tracked<Payload>(i));
                }
            }
        });
        misuse = m;
        collector::clear_stack(SIZE_MAX);
        int collections = 0;
        while (collections < 4 && destroyed.load() < 2) {
            s.finish_cycle();   // a full cycle: the stepper's default
            ++collections;
        }
        misuse = Misuse::None;
        return collections;
    }

    // The death tests' statement: the check fires in the sweep, on the
    // collector's thread or a helper, and ends the process there. A child
    // that comes back from collect_a_dying_pair was not stopped by the
    // check, and says why on stderr, which a death test that failed to die
    // prints as its child's output: no destructor of the pair ran in the
    // cycles (the pair not collected, the misuse never ran),
    // or one ran with the misuse and nothing asserted (a check that missed;
    // DESIGN 950, 960)
    [[maybe_unused]] void dies_with(Misuse m) {
        int collections = collect_a_dying_pair(m, make_tracked<Keeper>());
        int count = destroyed.load();
        std::fprintf(stderr, "dies_with: no check fired: %d of the pair's 2 destructors ran in %d stepped cycles: %s\n",
                     count, collections,
                     count == 0 ? "the pair was not collected, the misuse never ran"
                                : "the misuse ran and nothing asserted");
    }

    // The word a destructor kept without the barrier (a pointer to its
    // dying peer), copied once the sweep has freed the peer
    [[maybe_unused]] SGCL_NOINLINE void copy_a_word_kept_past_the_sweep() {
        tracked_ptr<Keeper> keeper = make_tracked<Keeper>();
        collect_a_dying_pair(Misuse::KeepWithoutBarrier, keeper);
        tracked_ptr<Pair> copy = keeper->kept;
        (void)copy;
    }

    // The word a destructor kept without the barrier, given once the sweep
    // has freed its target to an operation of an atomic by reference: no
    // copy is made for the call, the operation checks the target itself
    enum class Through {
        Store,
        Assign,
        Exchange,
        CasStrong,
        CasWeak,
        Wait,
        RefStore,
        RefExchange,
        Construct
    };

    [[maybe_unused]] SGCL_NOINLINE void store_a_word_kept_past_the_sweep(Through how) {
        tracked_ptr<Keeper> keeper = make_tracked<Keeper>();
        collect_a_dying_pair(Misuse::KeepWithoutBarrier, keeper);
        const tracked_ptr<Pair>& kept = keeper->kept;   // the dangling word itself, never copied here
        atomic<tracked_ptr<Pair>> a;
        tracked_ptr<Pair> plain;
        tracked_ptr<Pair> e;
        switch (how) {
        case Through::Store:
            a.store(kept);
            break;
        case Through::Assign:
            a = kept;
            break;
        case Through::Exchange:
            (void)a.exchange(kept);
            break;
        case Through::CasStrong:
            (void)a.compare_exchange_strong(e, kept);
            break;
        case Through::CasWeak:
            (void)a.compare_exchange_weak(e, kept, std::memory_order_acq_rel, std::memory_order_acquire);
            break;
        case Through::Wait:
            a.wait(kept);
            break;
        case Through::RefStore:
            atomic_ref<tracked_ptr<Pair>>(plain).store(kept);
            break;
        case Through::RefExchange:
            (void)atomic_ref<tracked_ptr<Pair>>(plain).exchange(kept);
            break;
        case Through::Construct: {
            atomic<tracked_ptr<Pair>> made(kept);
            (void)made;
            break;
        }
        }
    }

    // The object of a deleted unique_ptr (state Destroyed), from its raw
    // pointer
    [[maybe_unused]] SGCL_NOINLINE void copy_a_deleted_unique_object() {
        unique_ptr<Payload> owner = make_tracked<Payload>(1);
        uintptr_t kept = hide(owner.get());
        owner.reset();
        tracked_ptr<Payload> copy(reinterpret_cast<Payload*>(unhide(kept)));
        (void)copy;
    }

    // An object collected (its slot free), from its raw pointer
    [[maybe_unused]] SGCL_NOINLINE void copy_a_collected_object() {
        uintptr_t hidden = 0;   // hidden from the stack scan, which would keep the object
        off_frame([&] {
            tracked_ptr<Payload> p = make_tracked<Payload>(2);
            hidden = hide(p.get());
        });
        collector::clear_stack(SIZE_MAX);
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
        tracked_ptr<Payload> copy(reinterpret_cast<Payload*>(unhide(hidden)));
        (void)copy;
    }
}

// The messages (tracked_ptr.h): plain substrings, no regular expression
// syntax in them
#define DYING_TARGET "of a pointer to an object that dies in this sweep, in a destructor the collector runs: the barrier"
#define DYING_LOCATION "a pointer stored into a managed object that dies in this sweep"
#define DYING_ACCESS "a dereference of a pointer to an object that dies in this sweep"
#define DANGLING "a copy of a dangling pointer"
#define NAMES_THE_RULE "if_alive.*The rules, 5"

#if defined(NDEBUG)
#define SGCL_DEATH_TESTS_ONLY_IN_DEBUG() GTEST_SKIP() << "a Debug assertion (DESIGN 636)"
#else
#define SGCL_DEATH_TESTS_ONLY_IN_DEBUG() GTEST_FLAG_SET(death_test_style, "threadsafe")
#endif

TEST(DyingChecks_Tests, CopyOfADyingPeerInADestructorAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::Copy), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::ConvertingCopy), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::Assign), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, MoveOfADyingPeerInADestructorAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::Move), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::MoveAssign), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, ResetAndShadeOfADyingPeerAssert) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::ResetRaw), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::Shade), DYING_TARGET);
#endif
}

// weak_ptr.h, _make_cell (DESIGN 1174, 1175): a weak cell made in a
// destructor the collector runs, to a peer that dies in the same sweep,
// shades the peer, as a copy of the pointer would: reported as one
TEST(DyingChecks_Tests, AWeakPointerToADyingPeerInADestructorAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::WeakOfPeer), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::WeakAssignPeer), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, DereferenceOfADyingPeerAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::Arrow), DYING_ACCESS);
    EXPECT_DEATH(dies_with(Misuse::Star), DYING_ACCESS);
#endif
}

TEST(DyingChecks_Tests, StoreIntoADyingObjectOrNodeAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::StoreOwnMember), DYING_LOCATION);
    EXPECT_DEATH(dies_with(Misuse::StoreNewOwnMember), DYING_LOCATION);
    EXPECT_DEATH(dies_with(Misuse::StoreIntoNode), DYING_LOCATION);
#endif
}

// pop_front relinks the dying list's sentinel to the next dying node: a
// barrier on a dying target, stored into a dying node
TEST(DyingChecks_Tests, EraseFromAMemberContainerAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::EraseFromMember), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, BoxPtrInItsTracedFormAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::BoxCopy), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::BoxMove), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::BoxArrow), DYING_ACCESS);
#endif
}

TEST(DyingChecks_Tests, DanglingCopyOutsideASweepAsserts) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(copy_a_word_kept_past_the_sweep(), DANGLING);
    EXPECT_DEATH(copy_a_deleted_unique_object(), DANGLING);
    EXPECT_DEATH(copy_a_collected_object(), DANGLING);
#endif
}

// DESIGN 1137: the atomics take the value by reference, and check its
// target as the copy of the by-value parameter did
TEST(DyingChecks_Tests, AtomicsStoringADyingPeerAssert) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::AtomicStore), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicAssign), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicExchange), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicCasStrong), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicCasWeak), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicWait), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicRefStore), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::AtomicRefExchange), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, HandleAtomicsStoringADyingObjectAssert) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::HandleStore), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::HandleExchange), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::HandleCas), DYING_TARGET);
    EXPECT_DEATH(dies_with(Misuse::HandleRefStore), DYING_TARGET);
#endif
}

TEST(DyingChecks_Tests, AtomicsStoringADanglingPointerAssert) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::Store), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::Assign), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::Exchange), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::CasStrong), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::CasWeak), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::Wait), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::RefStore), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::RefExchange), DANGLING);
    EXPECT_DEATH(store_a_word_kept_past_the_sweep(Through::Construct), DANGLING);
#endif
}

// Every message names core README rule 5 and if_alive()
TEST(DyingChecks_Tests, EachMessageNamesTheRuleAndIfAlive) {
    SGCL_DEATH_TESTS_ONLY_IN_DEBUG();
#if !defined(NDEBUG)
    EXPECT_DEATH(dies_with(Misuse::Copy), NAMES_THE_RULE);
    EXPECT_DEATH(dies_with(Misuse::StoreOwnMember), NAMES_THE_RULE);
    EXPECT_DEATH(dies_with(Misuse::Arrow), NAMES_THE_RULE);
    EXPECT_DEATH(copy_a_deleted_unique_object(), NAMES_THE_RULE);
#endif
}

// The legal uses in the same destructors
namespace {
    struct Legal {
        tracked_ptr<Legal> peer;
        box_ptr<Legal> boxed;
        tracked_ptr<Payload> live;
        sgcl::list<tracked_ptr<Payload>> list_items;
        sgcl::vector<tracked_ptr<Payload>> vector_items;
        sgcl::sorted_map<int, tracked_ptr<Payload>> map_items;
        sgcl::list<tracked_ptr<Payload>> left_to_its_destructor;
        std::vector<box_ptr<Payload>> roots;   // box_ptrs in unmanaged memory: the root form, targets that never reach back
        inline static std::atomic<int> saw_null_peer = {0};
        inline static std::atomic<int> saw_null_element = {0};
        inline static std::atomic<int> saw_live = {0};
        inline static std::atomic<int> saw_root = {0};
        inline static std::atomic<int> runs = {0};

        ~Legal() {
            ++runs;
            if (!peer.if_alive()) {
                ++saw_null_peer;
            }
            if (!boxed.if_alive()) {
                ++saw_null_peer;
            }
            tracked_ptr<Legal> unbarriered;
            unbarriered.store(peer, barrier::off);   // no barrier: no check of a dying target
            unbarriered = nullptr;
            peer = nullptr;   // nulls stored into the dying object: no barrier, no check
            boxed = nullptr;
            if (auto p = live.if_alive()) {   // a live peer, copied, moved, assigned, shaded and read in the sweep
                tracked_ptr<Payload> copy = p;
                tracked_ptr<Payload> moved = std::move(copy);
                moved = live;
                moved.shade();
                saw_live += moved->v == 9 && (*p).v == 9;
            }
            if (!left_to_its_destructor.front().if_alive()) {   // a member list's front read: a dying element
                ++saw_null_element;
            }
            list_items.clear();
            vector_items.clear();
            map_items.clear();
            box_ptr<Payload> root = roots.front();   // the root form: a target the root keeps, never dying
            roots.back() = live.if_alive();          // a store into the root's cell
            saw_root += root->v == 5 && roots.back()->v == 9;
        }
    };
}

// Under a stepper, as collect_a_dying_pair: a flip between the two objects
// or before their lists' elements would leave a peer or an element alive
// through the sweep of the other, and its if_alive() a copy
TEST(DyingChecks_Tests, LegalUsesInASweepDoNotAssert) {
    Legal::saw_null_peer = Legal::saw_null_element = Legal::saw_live = Legal::saw_root = Legal::runs = 0;
    collector::stepper s;
    tracked_ptr<Payload> survivor = make_tracked<Payload>(9);
    tracked_ptr<Payload> rooted = make_tracked<Payload>(5);
    off_frame([&] {
        tracked_ptr<Legal> a = make_tracked<Legal>();
        tracked_ptr<Legal> b = make_tracked<Legal>();
        a->peer = b;
        b->peer = a;
        a->boxed = b;
        b->boxed = a;
        for (auto& x : {a, b}) {
            x->live = survivor;
            x->roots.emplace_back(rooted);
            x->roots.emplace_back();
            for (int i = 0; i < 3; ++i) {
                x->list_items.push_back(make_tracked<Payload>(i));
                x->vector_items.push_back(make_tracked<Payload>(i));
                x->map_items.emplace(i, make_tracked<Payload>(i));
                x->left_to_its_destructor.push_back(make_tracked<Payload>(i));
            }
        }
    });
    collector::clear_stack(SIZE_MAX);
    for (int i = 0; i < 4 && Legal::runs.load() < 2; ++i) {
        s.finish_cycle();
    }
    EXPECT_EQ(Legal::runs.load(), 2);
    EXPECT_EQ(Legal::saw_null_peer.load(), 4);      // the peer and the boxed peer of each, dying
    EXPECT_EQ(Legal::saw_null_element.load(), 2);   // each list's first element, dying with it
    EXPECT_EQ(Legal::saw_live.load(), 2);
    EXPECT_EQ(Legal::saw_root.load(), 2);
}

// The same pair without a misuse: the sweep destroys both and nothing fires
TEST(DyingChecks_Tests, ADyingPairWithoutAMisuseDoesNotAssert) {
    collect_a_dying_pair(Misuse::None, make_tracked<Keeper>());
    EXPECT_EQ(destroyed.load(), 2);
}

// Outside a sweep an object released from its unique_ptr is live
// (Releasing, then Reachable|Fresh, then Used or Reachable after a cycle),
// and a null is never checked: copies and moves of each
namespace {
    struct Built {
        tracked_ptr<Built> self;
        int v = 3;
    };
}

TEST(DyingChecks_Tests, ObjectsBeingBuiltOrReleasedAndNullsAreNotDangling) {
    tracked_ptr<Built> p = make_tracked<Built>();   // released: Reachable|Fresh
    tracked_ptr<Built> copy = p;
    tracked_ptr<Built> moved = std::move(copy);
    moved->self = p;
    tracked_ptr<Built> null_copy = tracked_ptr<Built>();
    tracked_ptr<Built> null_moved = std::move(null_copy);
    null_moved = null_copy;
    EXPECT_EQ(moved->self->v, 3);
    EXPECT_FALSE(null_moved);
    collector::force_collect(true);   // Used or Reachable of either parity after a cycle
    tracked_ptr<Built> after = moved->self;
    EXPECT_EQ(after->v, 3);
}

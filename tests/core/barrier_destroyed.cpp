//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The write barrier on a slot in state Destroyed (the object of a deleted
// unique_ptr): a use after destruction. The barrier's store turned the
// state Reachable, and the sweep then ran the object's destructor a second
// time (engine audit, finding 8). Debug builds assert (page.h:
// set_state<Reachable>); Release is left as it is. Only unique_ptr's
// deleter leaves a slot Destroyed: a container's erase destroys the
// element and never writes the node's state (core/detail/slot.h), so this
// test, once on an erased list element, takes a deleted unique object.
#include <tests/types.h>

#include <string>

namespace {
    // The barrier a copied pointer to the object would run, on the slot of
    // an object whose unique_ptr was reset while a raw pointer to it was kept
    SGCL_NOINLINE void barrier_on_deleted_unique_object() {
        unique_ptr<std::string> owner = make_tracked<std::string>("an object long enough to live on the heap of std::string");
        auto kept = owner.get();   // the pointer the misuse keeps
        auto [guard, objects] = collector::get_live_objects();   // no sweep until the end: the slot stays Destroyed
        owner.reset();
        detail::Page::set_state<detail::State::Reachable>(kept);
    }
}

TEST(BarrierDestroyed_Tests, BarrierOnADeletedUniqueObjectAssertsInDebug) {
#if defined(NDEBUG)
    GTEST_SKIP() << "a Debug assertion";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH(barrier_on_deleted_unique_object(), "use after destruction");
#endif
}

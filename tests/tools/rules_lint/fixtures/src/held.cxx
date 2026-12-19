// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py, case 30): the unit of sgcl/fixture/held.hxx, compiled
// once plain and once with a precompiled header holding held.hxx (DESIGN 1290). With the header the plugin walks this
// unit's own declarations and what it makes of the header; every finding held.hxx's lines carry comes from here or
// from the header's own compile, as the plain compile gives it. Each line with an "expect:" comment says what the lint
// must find on it; a line without one must give nothing.
#include "../sgcl/fixture/held.hxx"

using namespace sgcl;
using namespace sgcl::fixture_held;

namespace {
    // 1. a specialization of the header's template made here
    int unit_box() {
        held_box<tracked_ptr<HeldPeer>> box;
        return box.size();
    }

    // 2. a member of the header's specialization instantiated here
    void unit_put(held_peers& peers, const tracked_ptr<HeldPeer>& p) {
        peers.put(p);
    }

    // 3. the default member initializer of the header's specialization instantiated here
    int unit_hooks() {
        held_hooks hooks;
        return hooks.set() ? 1 : 0;
    }

    // 4. a raw pointer field to a type the header makes managed
    struct UnitPointer {
        HeldMade* at = nullptr;  // expect: P1: held.hxx's held_made makes HeldMade managed
    };

    // 8. a specialization of the marked template
    int unit_marked() {
        held_marked<tracked_ptr<HeldPeer>> marked;
        return marked.size();
    }
}

// 5. the header's HeldLater and HeldDying made managed here
int unit_made() {
    auto later = make_tracked<HeldLater>();
    auto dying = make_tracked<HeldDying>();
    UnitPointer p;
    return later->n + (dying ? 1 : 0) + (p.at ? 1 : 0) + unit_box() + unit_hooks() + unit_marked();
}

// 6. a noexcept function of this unit calling the header's function that throws
int unit_calls(int x) noexcept {
    return held_throws(x);  // expect: E4
}

// 9. the state of the header's handle made here
int unit_state(held_peers& peers) {
    auto state = make_tracked<HeldState>();
    unit_put(peers, make_tracked<HeldPeer>());
    return int(state->buffer.size()) + held_count(peers);
}

// 13. R4 (package 1275): the header's file opened here and the header's throwing function called before its close:
// decided only through held_throws' body, which the unit reads under the header by its call; without that read the
// body seems the unit's and not throwing, and the row goes
int unit_open(int id) {
    auto f = open(id);  // expect: R4: a throw between open and close, decided by held.hxx's held_throws
    if (!f) return -1;
    held_throws(id);
    f->close();
    return 0;
}

// 11. explicit instantiations of the header's templates (fix round 1)
template int sgcl::fixture_held::held_counted<tracked_ptr<HeldPeer>>(const tracked_ptr<HeldPeer>&);
template void sgcl::fixture_held::HeldHolder::keep<tracked_ptr<HeldPeer>>(const tracked_ptr<HeldPeer>&);
template struct sgcl::fixture_held::HeldNamed<tracked_ptr<HeldPeer>>;

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of the fixture tree's tests: D3 (DESIGN 950)
// and V4 (DESIGN 962) hold in the tests as in the library; V5-V7 read the public API alone. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>

using namespace sgcl;

void take(string_view text);
size_t reads_only(const string& text) { return text.size(); }  // expect: none: not the public API

void test_views() {
    take(nullptr);  // expect: V4: in the tests too
    take("text");   // expect: none
}

struct Counted {
    int n = 0;
};
struct StoresWhenDestroyed {
    tracked_ptr<Counted> made;
    ~StoresWhenDestroyed() {
        made = make_tracked<Counted>();  // expect: D3: a store into the dying object, in a test's type
    }
};
struct AllocatesWhenDestroyed {
    tracked_ptr<Counted> made;
    ~AllocatesWhenDestroyed() {
        tracked_ptr<Counted> local = make_tracked<Counted>();  // expect: none: a local of the frame
        (void)local;
    }
};
struct ReadsWhenDestroyed {
    tracked_ptr<Counted> peer;
    ~ReadsWhenDestroyed() {
        if (auto p = peer.if_alive()) (void)p;  // expect: none: through if_alive()
    }
};

void test_sweep() {
    (void)make_tracked<StoresWhenDestroyed>();
    (void)make_tracked<AllocatesWhenDestroyed>();
    (void)make_tracked<ReadsWhenDestroyed>();
}

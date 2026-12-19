// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of net: G6 (package 1270) on a store a
// public member of a public class grows, the program's call (undecided). Each line with an "expect:" comment says
// what the lint must find on it; a line without one must give nothing. Under a precompiled header (case 30) this
// header is held: its own compile gives the rows its states keep, src/net/stores_net.cxx's the rows its states keep.
// M5 (package 1401) reads the same growths: a managed array of a made record's chain, grown and never shrunk.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>

namespace sgcl::fixture::stores {
    class registry {
    public:
        void add(int v) { _names.push_back(v); }

    private:
        sgcl::vector<int> _names;   // expect: G6: a public member grows it
    };

    // grown by a function of the header no unit calls; a state only src/net/stores_net.cxx makes managed (held_log)
    struct HeldLog {
        sgcl::vector<int> lines;   // expect: G6, M5: the unit's state, the header's body that grows it
    };
    inline void held_log_add(HeldLog& l, int v) {
        l.lines.push_back(v);
    }

    // a record a state of the header holds by value (HeldState, made here), grown by src/net/stores_net.cxx
    struct HeldInner {
        sgcl::vector<int> queue;   // expect: G6, M5: the header's state, the unit's body that grows it
    };
    struct HeldState {
        HeldInner inner;
    };
    inline tracked_ptr<HeldState> held_state() {
        return make_tracked<HeldState>();
    }
}

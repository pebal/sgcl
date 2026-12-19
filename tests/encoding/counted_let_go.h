//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of encoding's holders (counted_holders.cpp, counted_ends.cpp;
// DESIGN 1418) share over the loop of tests/common/let_go_plain.h: a holder's
// live count, the loop run once with a control's input and once with the
// input under test, and the check of a holder whose work ended. It reads
// nothing of the library's detail, so that counted_ends.cpp builds over the
// code before round 1 of DESIGN 1418 too (the seat's --old-code).
#pragma once

#include <tests/common/let_go_plain.h>
#include <tests/common/plain_bytes.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/string.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>

namespace encoding_counted {
    inline constexpr size_t Holders = 128;

    // What a live holder's blocks raise the count by: the count settled
    // and read before the holder is made, and again, by the holder's work,
    // while it lives (the most of its readings)
    struct Held {
        size_t before = 0;
        size_t most = 0;
        bool on = false;

        void operator()() noexcept {
            if (on) {
                const size_t now = counted_plain_bytes();
                most = std::max(most, now > before ? now - before : 0);
            }
        }
    };

    // one(input, held): a holder made, given its input, the count read while
    // it lives, then let go of; the figure printed (`held <what>: <bytes>`)
    template<class H = Held, class One>
    size_t held_counted(const char* what, One&& one) {
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        H h;
        h.before = counted_plain_bytes();
        h.on = true;
        one(true, h);
        std::printf("held %s: %zu\n", what, h.most);
        return h.most;
    }

    // The loop of let_go_plain.h over Holders holders, once with the
    // control's input and once with the input under test, the collector
    // parked at a cycle's start for each, so that nothing the loop let go of
    // is swept before its second reading
    struct LetGo {
        LetGoPlain control;
        LetGoPlain input;

        // What the two loops may differ by beyond the blocks that set them
        // apart (let_go_plain.h: engine_slack)
        double slack() const noexcept {
            return engine_slack(input, control);
        }

        double held() const noexcept {
            return input.held - control.held;
        }

        double counted() const noexcept {
            return input.counted - control.counted;
        }
    };

    // The last holder's H of each loop is copied out (a holder's report of
    // its blocks, where the program let go of it)
    template<class H = Held, class One>
    LetGo let_go(const char* what, One&& one, H* control_last = nullptr, H* input_last = nullptr) {
        LetGo r;
        const std::string control = std::string(what) + "-control";
        r.control = let_go_plain(control.c_str(), Holders, [&](size_t) {
            H off;
            one(false, off);
            if (control_last) {
                *control_last = off;
            }
        });
        r.input = let_go_plain(what, Holders, [&](size_t) {
            H off;
            one(true, off);
            if (input_last) {
                *input_last = off;
            }
        });
        return r;
    }

    // A holder whose work ended (its input read out, its stream closed or
    // failed, its error) gives its blocks back at once (RULES 3.6 e): what it
    // keeps beyond the control's holder is the engine's slack alone
    inline void expect_ended(const LetGo& f) {
        EXPECT_LE(f.held(), f.slack());
    }

    struct ColumnA {
        int a = 0;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
        }
    };

    // {"k0000000":1,"k0000001":1,...}: one object of `keys` distinct keys
    inline sgcl::string object_of_keys(size_t keys) {
        std::string t = "{";
        char key[32];
        for (size_t i = 0; i < keys; ++i) {
            std::snprintf(key, sizeof key, "%s\"k%07zu\":1", i ? "," : "", i);
            t += key;
        }
        t += "}";
        return sgcl::string(t);
    }
}

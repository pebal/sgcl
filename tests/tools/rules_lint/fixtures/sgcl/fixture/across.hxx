// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the declarations of src/across.cxx, whose bodies lie
// in src/across_defs.cxx and src/across_more.cxx (E7, package 1149: a throw of another unit). The inline entry is
// the form of async::signals(): a header's inline function that calls a function of another unit which throws.
#pragma once

namespace sgcl::fixture_e7 {
    int throws_there(int x);             // src/across_defs.cxx: throws std::runtime_error
    int throws_system(int x);            // src/across_defs.cxx: throws std::system_error
    int throws_further(int x);           // src/across_defs.cxx: calls src/across_more.cxx's, which throws
    int calm_there(int x);               // src/across_defs.cxx: throws nothing
    int caught_there(int x);             // src/across_defs.cxx: catches what its callee throws
    int narrow_there(int x);             // src/across_defs.cxx: a broken precondition's throw alone
    int quiet_there(int x) noexcept;     // src/across_defs.cxx: noexcept, listed in its own body
    int nowhere(int x);                  // no unit holds its body
    int nowhere_quiet(int x) noexcept;   // no unit holds its body, declared noexcept
    int system_call(int x) __asm("_sgcl_fixture_e7_system_call");  // the system's, by its own declaration (RULES 5)
    int hub(int x);                      // src/across_defs.cxx: calls the seventy more_N, of which more_69 throws
    // src/across_more.cxx: seventy functions, more_69 throws std::runtime_error (a hub past E7's 64 dependencies)
    int more_0(int x); int more_1(int x); int more_2(int x); int more_3(int x); int more_4(int x); int more_5(int x); int more_6(int x);
    int more_7(int x); int more_8(int x); int more_9(int x); int more_10(int x); int more_11(int x); int more_12(int x); int more_13(int x);
    int more_14(int x); int more_15(int x); int more_16(int x); int more_17(int x); int more_18(int x); int more_19(int x); int more_20(int x);
    int more_21(int x); int more_22(int x); int more_23(int x); int more_24(int x); int more_25(int x); int more_26(int x); int more_27(int x);
    int more_28(int x); int more_29(int x); int more_30(int x); int more_31(int x); int more_32(int x); int more_33(int x); int more_34(int x);
    int more_35(int x); int more_36(int x); int more_37(int x); int more_38(int x); int more_39(int x); int more_40(int x); int more_41(int x);
    int more_42(int x); int more_43(int x); int more_44(int x); int more_45(int x); int more_46(int x); int more_47(int x); int more_48(int x);
    int more_49(int x); int more_50(int x); int more_51(int x); int more_52(int x); int more_53(int x); int more_54(int x); int more_55(int x);
    int more_56(int x); int more_57(int x); int more_58(int x); int more_59(int x); int more_60(int x); int more_61(int x); int more_62(int x);
    int more_63(int x); int more_64(int x); int more_65(int x); int more_66(int x); int more_67(int x); int more_68(int x); int more_69(int x);
    struct remote {
        explicit remote(int x);          // src/across_defs.cxx: throws std::runtime_error
        int get() const;                 // src/across_defs.cxx: throws nothing
    };

    // a header's inline function, the form of async::signals(): every unit that calls it holds its body, not
    // throws_system's
    inline int notify(int x) {
        return throws_system(x) + 1;
    }
}

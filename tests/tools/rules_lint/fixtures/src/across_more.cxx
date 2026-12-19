// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the third unit of E7's join (package 1149):
// src/across_defs.cxx's throws_further and caught_there call this body without seeing it.
#include <stdexcept>

namespace sgcl::fixture_e7 {
    // the hub's seventy callees (src/across_defs.cxx, src/across.cxx): only the last throws
    int more_0(int x) { return x; } int more_1(int x) { return x; } int more_2(int x) { return x; } int more_3(int x) { return x; }
    int more_4(int x) { return x; } int more_5(int x) { return x; } int more_6(int x) { return x; } int more_7(int x) { return x; }
    int more_8(int x) { return x; } int more_9(int x) { return x; } int more_10(int x) { return x; } int more_11(int x) { return x; }
    int more_12(int x) { return x; } int more_13(int x) { return x; } int more_14(int x) { return x; } int more_15(int x) { return x; }
    int more_16(int x) { return x; } int more_17(int x) { return x; } int more_18(int x) { return x; } int more_19(int x) { return x; }
    int more_20(int x) { return x; } int more_21(int x) { return x; } int more_22(int x) { return x; } int more_23(int x) { return x; }
    int more_24(int x) { return x; } int more_25(int x) { return x; } int more_26(int x) { return x; } int more_27(int x) { return x; }
    int more_28(int x) { return x; } int more_29(int x) { return x; } int more_30(int x) { return x; } int more_31(int x) { return x; }
    int more_32(int x) { return x; } int more_33(int x) { return x; } int more_34(int x) { return x; } int more_35(int x) { return x; }
    int more_36(int x) { return x; } int more_37(int x) { return x; } int more_38(int x) { return x; } int more_39(int x) { return x; }
    int more_40(int x) { return x; } int more_41(int x) { return x; } int more_42(int x) { return x; } int more_43(int x) { return x; }
    int more_44(int x) { return x; } int more_45(int x) { return x; } int more_46(int x) { return x; } int more_47(int x) { return x; }
    int more_48(int x) { return x; } int more_49(int x) { return x; } int more_50(int x) { return x; } int more_51(int x) { return x; }
    int more_52(int x) { return x; } int more_53(int x) { return x; } int more_54(int x) { return x; } int more_55(int x) { return x; }
    int more_56(int x) { return x; } int more_57(int x) { return x; } int more_58(int x) { return x; } int more_59(int x) { return x; }
    int more_60(int x) { return x; } int more_61(int x) { return x; } int more_62(int x) { return x; } int more_63(int x) { return x; }
    int more_64(int x) { return x; } int more_65(int x) { return x; } int more_66(int x) { return x; } int more_67(int x) { return x; }
    int more_68(int x) { return x; }
    int more_69(int x) {
        if (x > 100) throw std::runtime_error("past the hub");  // expect: none: not noexcept
        return x;
    }
    int further(int x) {
        if (x > 100) throw std::runtime_error("too far");  // expect: none: not noexcept
        return x;
    }
}

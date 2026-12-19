// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies src/across.cxx calls without seeing them
// (E7, package 1149). Each definition is summarised for the driver, which joins the units: what it throws past its
// handlers, and the functions of other units it calls. Nothing here is listed: no function is noexcept but
// quiet_there, which throws nothing.
#include "../sgcl/fixture/across.hxx"
#include <stdexcept>
#include <system_error>

namespace sgcl::fixture_e7 {
    int further(int x);  // src/across_more.cxx: throws std::runtime_error

    int throws_there(int x) {
        if (x < 0) throw std::runtime_error("negative");  // expect: none: not noexcept
        return x;
    }
    int throws_system(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::function_not_supported), "no");
        return x;
    }
    int throws_further(int x) {
        return further(x) + 1;  // expect: none: not noexcept
    }
    int calm_there(int x) {
        return x + 1;
    }
    int caught_there(int x) {
        try {
            return further(x);
        } catch (const std::exception&) {  // takes runtime_error, a base of what further throws
            return 0;
        }
    }
    int narrow_there(int x) {
        if (x < 0) throw std::out_of_range("a broken precondition");  // expect: none: not noexcept
        return x;
    }
    int quiet_there(int x) noexcept {
        return x;
    }
    // a hub of seventy dependencies, past E7's bound of 64: its summary is cut (the review of package 1149, D2)
    int hub(int x) {
        return more_0(x) + more_1(x) + more_2(x) + more_3(x) + more_4(x) + more_5(x) + more_6(x)
            + more_7(x) + more_8(x) + more_9(x) + more_10(x) + more_11(x) + more_12(x) + more_13(x)
            + more_14(x) + more_15(x) + more_16(x) + more_17(x) + more_18(x) + more_19(x) + more_20(x)
            + more_21(x) + more_22(x) + more_23(x) + more_24(x) + more_25(x) + more_26(x) + more_27(x)
            + more_28(x) + more_29(x) + more_30(x) + more_31(x) + more_32(x) + more_33(x) + more_34(x)
            + more_35(x) + more_36(x) + more_37(x) + more_38(x) + more_39(x) + more_40(x) + more_41(x)
            + more_42(x) + more_43(x) + more_44(x) + more_45(x) + more_46(x) + more_47(x) + more_48(x)
            + more_49(x) + more_50(x) + more_51(x) + more_52(x) + more_53(x) + more_54(x) + more_55(x)
            + more_56(x) + more_57(x) + more_58(x) + more_59(x) + more_60(x) + more_61(x) + more_62(x)
            + more_63(x) + more_64(x) + more_65(x) + more_66(x) + more_67(x) + more_68(x) + more_69(x);
    }
    remote::remote(int x) {
        if (x == 0) throw std::runtime_error("zero");  // expect: none: not noexcept
    }
    int remote::get() const {
        return 1;
    }
}

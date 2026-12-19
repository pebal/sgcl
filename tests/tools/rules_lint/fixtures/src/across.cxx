// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7 (package 1149), information, what E4 leaves out in
// a function declared noexcept. (a) a call of a library function whose body lies in another unit, which throws there
// (src/across_defs.cxx, src/across_more.cxx), directly, through the unit's own function, through a header's inline
// function (the form of slog's rotating_file::open calling async::signals()) and through a third unit; a dependency
// no unit holds the body of, not declared noexcept, is undecided. (b) a throw a handler of another type lets through,
// the type of the handler deciding (a base of the thrown type catches it, a sibling does not), in this unit and
// across units. (c) a call of a function whose summary E7's bounds cut (another unit's hub of seventy dependencies,
// the unit's own): undecided, never dropped. E4 lists none of these. Each line with an "expect:" comment says what the lint must find on it; a
// line without one must give nothing.
#include "../sgcl/fixture/across.hxx"
#include <stdexcept>
#include <system_error>

namespace sgcl::fixture_e7 {
    int local_throws(int x) {
        if (x < 0) throw std::runtime_error("negative");  // expect: none: not noexcept
        return x;
    }
    int local_through(int x) {
        return throws_there(x) + 1;  // a function of the unit reaching another unit's throw
    }
    int local_guarded(int x) {
        try {
            return local_throws(x);
        } catch (const std::logic_error&) {  // a sibling of runtime_error: the throw goes on
            return 0;
        }
    }

    // (a) across units
    int direct() noexcept {
        return throws_there(1);  // expect: E7: another unit's runtime_error
    }
    int through_unit() noexcept {
        return local_through(1);  // expect: E7: through the unit's function, another unit's throw
    }
    int through_header() noexcept {
        return notify(1);  // expect: E7: a header's inline function calling throws_system
    }
    int through_third() noexcept {
        return throws_further(1);  // expect: E7: src/across_defs.cxx calls src/across_more.cxx's throw
    }
    void constructs() noexcept {
        remote r(1);  // expect: E7: another unit's constructor throws
        (void)r.get();  // expect: none: throws nothing
    }
    int unseen() noexcept {
        return nowhere(1);  // expect: E7: no unit holds the body, not noexcept: undecided
    }
    int asks_the_system() noexcept {
        return system_call(1);  // expect: none: a function of the system by its asm-labelled declaration, no body anywhere
    }
    int calm() noexcept {
        return calm_there(1) + caught_there(2) + narrow_there(3) + quiet_there(4) + nowhere_quiet(5);  // expect: none
    }

    // (b) a handler of another type
    int sibling() noexcept {
        try {
            return local_throws(1);  // expect: E7: a logic_error handler lets runtime_error through
        } catch (const std::logic_error&) {
            return 0;
        }
    }
    int sibling_through() noexcept {
        return local_guarded(1);  // expect: E7: the callee's handler lets runtime_error through
    }
    int own_throw() noexcept {
        try {
            throw std::runtime_error("own");  // expect: E7: the handler takes logic_error alone
        } catch (const std::invalid_argument&) {
            return 0;
        }
    }
    int base_catches() noexcept {
        try {
            return local_throws(1) + throws_system(2);  // expect: none: runtime_error and a base of system_error
        } catch (const std::runtime_error&) {
            return 0;
        }
    }
    int all_catches() noexcept {
        try {
            return local_throws(1) + throws_there(2) + nowhere(3);  // expect: none: a catch of all
        } catch (...) {
            return 0;
        }
    }
    int sibling_across() noexcept {
        try {
            return throws_system(1);  // expect: E7: another unit's system_error, a handler of logic_error
        } catch (const std::logic_error&) {
            return 0;
        }
    }
    int rethrows() noexcept {
        try {
            return local_throws(1);  // expect: none: its handler takes runtime_error
        } catch (const std::runtime_error&) {
            throw;  // expect: E4: lets out what the try threw
        }
    }
    int rethrows_past() noexcept {
        try {
            try {
                return local_throws(1);  // expect: E7: runtime_error past the inner handler, which takes logic_error
            } catch (const std::logic_error&) {
                return 1;
            }
        } catch (const std::invalid_argument&) {
            throw;  // expect: none: what the outer try lets out of its block is listed at the call
        }
    }

    // (c) a summary cut at E7's bounds (32 types, 64 dependencies) decides nothing: a call of it is undecided,
    // never dropped and never decided by what the cut kept (the review of package 1149, D2)
    int local_hub(int x) {  // seventy dependencies of another unit: cut in this unit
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
    int capped() noexcept {
        return hub(1);  // expect: E7: another unit's hub, its summary cut: undecided
    }
    int capped_here() noexcept {
        return local_hub(1);  // expect: E7: the unit's hub, its summary cut: undecided
    }
    int capped_caught() noexcept {
        try {
            return hub(1) + local_hub(2);  // expect: none: a catch of all
        } catch (...) {
            return 0;
        }
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// core: the family of the errors (DESIGN 655, 734, RULES §4 "Shared
// interfaces"): every public error type of the library declares
// family::error in its `families` line and passes req::declares<E,
// family::error>, which asks for the declaration (nominal) and the contract
// (message()): a type of the program's with a message() of its own and no
// line does not pass, one with the line does, one with the line and no
// message() does not. The family has no provider: an error whose == is
// defaulted compares its fields, one without an == stays without one, and
// two errors of different types never compare. (The members of the other
// modules: tests/io, txt, math, net, async, concurrent, sim and slog's
// families_errors.cpp.)
#include <tests/types.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>

#include <concepts>
#include <stdexcept>
#include <string>
#include <system_error>
#include <type_traits>

using namespace sgcl;

namespace {
    // The program's own error with a message(): not a member, for want of
    // the declaration (a look-alike)
    struct ProgramError {
        string message() const {
            return "the program's";
        }
    };

    // The program's error that declares it: a member, its == defaulted over
    // its fields. The minimal class of the family: the line and the
    // contract, nothing else
    struct DeclaredError {
        using families = sgcl::families<family::error>;

        int code = 0;

        string message() const {
            return "declared";
        }

        friend bool operator==(const DeclaredError&, const DeclaredError&) noexcept = default;
    };

    // Declared, without an == of its own
    struct DeclaredWithoutEquality {
        using families = sgcl::families<family::error>;

        int code = 0;

        string message() const {
            return "no equality";
        }
    };

    // The line without the contract: listed, not a member
    struct DeclaredWithoutMessage {
        using families = sgcl::families<family::error>;
    };

    // A type the program cannot change, joined through family_traits
    struct VendorError {
        std::string text;

        std::string message() const {
            return text;
        }
    };

    // A class derived from a member finds the member's line by ordinary
    // lookup (DESIGN 734: one base with the alias declares; two are a
    // hard error) and meets the contract through the base's message()
    struct DerivedFromMember : number_error {
        DerivedFromMember() : number_error(number_error::reason::empty, 0) {}
    };

    // Derived from a member without an ==, and from one with a defaulted ==:
    // the first has none, the second keeps its base's
    struct DerivedWithoutEquality : DeclaredWithoutEquality {};
    struct DerivedFromDeclared : DeclaredError {};

    // Two bases that each carry a line: the lookup of `families` is
    // ambiguous, a hard error at every req::declares (the probe of
    // family.h sees it), so the class declares its own line, and what it
    // declares is that line. The same when the two lists are equal:
    // [class.member.lookup] makes two declaration sets ambiguous whatever
    // they denote (g++-16 refuses the lookup; clang alone merges
    // typedef-names of one type and accepts the class without a line)
    struct DeclaredRange {
        using families = sgcl::families<family::enumerable<int>>;
    };

    struct TwoMembers : DeclaredError, DeclaredRange {};

    struct TwoErrors : DeclaredError, DeclaredWithoutEquality {
        using families = sgcl::families<family::error>;

        string message() const {   // the bases' two are ambiguous; the contract is the class's
            return "two errors";
        }
    };

    struct TwoMembersOwnLine : DeclaredError, DeclaredRange {
        using families = sgcl::families<family::error>;

        string message() const {
            return "own";
        }
    };

    // A function over any error: the form of the family
    string said(const req::declares<family::error> auto& e) {
        return e.message();
    }

    template<class E>
    concept TakenBySaid = requires(const E& e) { said(e); };
}

template<>
struct sgcl::family_traits<VendorError> {
    using families = sgcl::families<family::error>;
};

// Every member of core
static_assert(req::declares<number_error, family::error>);
static_assert(req::declares<duration_error, family::error>);
static_assert(req::declares<mapper_error, family::error>);
static_assert(req::declares<const number_error&, family::error> && req::declares<mapper_error&&, family::error>);

// The program's: the declaration and the contract, not the method alone
static_assert(req::declares<DeclaredError, family::error>);
static_assert(req::declares<DeclaredWithoutEquality, family::error>);
static_assert(!req::declares<ProgramError, family::error>);           // the look-alike
static_assert(!req::declares<DeclaredWithoutMessage, family::error>);   // listed, no contract
static_assert(req::declares<VendorError, family::error>);              // through family_traits
static_assert(req::declares<DerivedFromMember, family::error>);        // DESIGN 734: the base's line is found
static_assert(req::declares<TwoMembersOwnLine, family::error>);
static_assert(sgcl::detail::ambiguous_families<TwoMembers>());          // what the hard error fires on
static_assert(!sgcl::detail::ambiguous_families<TwoErrors>() && req::declares<TwoErrors, family::error>);   // two bases with lines: the class's own line
static_assert(!sgcl::detail::ambiguous_families<TwoMembersOwnLine>() && !sgcl::detail::ambiguous_families<ProgramError>() && !sgcl::detail::ambiguous_families<int>());
static_assert(TakenBySaid<number_error> && TakenBySaid<DeclaredError> && TakenBySaid<VendorError> && !TakenBySaid<ProgramError>);

// What is no error of the library's
static_assert(!req::declares<int, family::error>);
static_assert(!req::declares<string, family::error>);
static_assert(!req::declares<std::string, family::error>);
static_assert(!req::declares<std::error_code, family::error>);
static_assert(!req::declares<std::runtime_error, family::error>);
static_assert(!req::declares<bad_expected_access<number_error>, family::error>);
static_assert(!req::declares<expected<int, number_error>, family::error>);

// The declaration takes no room and changes no property the members had
static_assert(sizeof(number_error) == 16 && sizeof(duration_error) == 16);
static_assert(std::is_trivially_copyable_v<number_error> && std::is_trivially_copyable_v<duration_error>);
static_assert(std::is_nothrow_copy_constructible_v<mapper_error> && std::is_nothrow_move_constructible_v<mapper_error>);
static_assert(std::is_standard_layout_v<number_error>);
static_assert(sizeof(DeclaredError) == sizeof(int) && std::is_aggregate_v<DeclaredError>);

// number_error stays a literal type, its comparison constexpr where it was
static_assert(number_error(number_error::reason::trailing, 3).offset() == 3);
static_assert(number_error(number_error::reason::out_of_range, 0).code() == std::errc::result_out_of_range);

// ==: as before. number_error and mapper_error compare their fields (a
// defaulted ==); duration_error had none and has none; members of two
// types do not compare
static_assert(std::equality_comparable<number_error>);
static_assert(std::equality_comparable<mapper_error>);
static_assert(!std::equality_comparable<duration_error>);
static_assert(!std::equality_comparable<DeclaredWithoutEquality>);
static_assert(std::equality_comparable<DeclaredError>);
static_assert(!std::equality_comparable_with<number_error, duration_error>);
static_assert(!std::equality_comparable_with<number_error, DeclaredError>);
static_assert(!std::equality_comparable<DerivedWithoutEquality>);
static_assert(!std::equality_comparable_with<DerivedWithoutEquality, DeclaredWithoutEquality>);
static_assert(std::equality_comparable<DerivedFromDeclared>);

TEST(CoreFamiliesErrors_Tests, TheDefaultedEqualityComparesTheFields) {
    using r = number_error::reason;
    EXPECT_TRUE(number_error(r::trailing, 3) == number_error(r::trailing, 3));
    EXPECT_FALSE(number_error(r::trailing, 3) == number_error(r::trailing, 4));
    EXPECT_FALSE(number_error(r::trailing, 3) == number_error(r::empty, 3));
    EXPECT_TRUE(number_error(r::empty, 0) != number_error(r::not_a_number, 0));
    EXPECT_TRUE(mapper_error(mapper_error::reason::read_only, "a") == mapper_error(mapper_error::reason::read_only, "a"));
    EXPECT_FALSE(mapper_error(mapper_error::reason::read_only, "a") == mapper_error(mapper_error::reason::read_only, "b"));
    DeclaredError a, b;
    EXPECT_TRUE(a == b);
    b.code = 1;
    EXPECT_FALSE(a == b);
    // A class derived from it compares by its base's ==, the fields included
    DerivedFromDeclared c, d;
    EXPECT_TRUE(c == d);
    d.code = 2;
    EXPECT_FALSE(c == d);
}

// Every operation of the family (message()) through the form the library
// uses, on every member of core and on the minimal classes
TEST(CoreFamiliesErrors_Tests, TheFamilysOperationThroughTheForm) {
    auto n = parse<int>("12x");
    ASSERT_FALSE(n.has_value());
    EXPECT_EQ(said(n.error()), string("more after the number"));
    auto d = duration::parse("5 parsecs");
    ASSERT_FALSE(d.has_value());
    EXPECT_EQ(said(d.error()), d.error().message());
    EXPECT_EQ(said(mapper_error(mapper_error::reason::read_only, "a")), mapper_error(mapper_error::reason::read_only, "a").message());
    EXPECT_EQ(said(DeclaredError()), string("declared"));
    EXPECT_EQ(said(DeclaredWithoutEquality()), string("no equality"));
    EXPECT_EQ(said(VendorError{"vendor"}), string("vendor"));
    EXPECT_EQ(said(DerivedFromMember()), string("an empty text"));
    EXPECT_EQ(said(TwoMembersOwnLine()), string("own"));
    EXPECT_EQ(said(TwoErrors()), string("two errors"));
}

// What each says, as before: message() and the rest of the members' own
TEST(CoreFamiliesErrors_Tests, TheMembersSayWhatTheySaid) {
    auto n = parse<int>("12x");
    ASSERT_FALSE(n.has_value());
    EXPECT_EQ(n.error().why(), number_error::reason::trailing);
    EXPECT_EQ(n.error().offset(), 2u);
    EXPECT_EQ(n.error().message(), "more after the number");
    auto empty = parse<int>("");
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error().message(), "an empty text");
    EXPECT_EQ(empty.error().offset(), 0u);
    auto d = duration::parse("5 parsecs");
    ASSERT_FALSE(d.has_value());
    EXPECT_FALSE(d.error().message().empty());
    // A copy and a moved-from one say the same: the errors are values
    number_error kept = n.error();
    number_error moved = std::move(kept);
    EXPECT_EQ(moved, n.error());
    EXPECT_EQ(kept, n.error());
}

// An uncaught bad_expected_access of a member says its message(), as before
// (the structural ask of what(), which the program's errors take part in
// without the declaration)
TEST(CoreFamiliesErrors_Tests, BadExpectedAccessSaysTheMessage) {
    expected<int, number_error> n = parse<int>("x");
    try {
        (void)n.value();
        FAIL();
    } catch (const bad_expected_access<number_error>& e) {
        EXPECT_STREQ(e.what(), "not a number");
    }
    expected<int, ProgramError> p = unexpected(ProgramError());
    try {
        (void)p.value();
        FAIL();
    } catch (const bad_expected_access<ProgramError>& e) {
        EXPECT_STREQ(e.what(), "the program's");
    }
}

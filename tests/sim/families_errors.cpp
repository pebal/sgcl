//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::failure in the family of the errors (DESIGN 655, 794: its
// `families` line, family::error): the error of a run, a handle of one word as before, its ==
// none as before; a run's failure says what it said; its observers not noexcept, an empty
// one throwing (package 1274).
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/core/req.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>

#include <concepts>
#include <string>
#include <type_traits>
#include <utility>

static_assert(req::declares<sim::failure, family::error>);
static_assert(!req::declares<sim::failure_kind, family::error>);
static_assert(!req::declares<sim::check_failed, family::error>);   // what world::check throws: an exception, not an expected's error
static_assert(sizeof(sim::failure) == 8);
static_assert(!std::equality_comparable<sim::failure>);
// an empty failure's observers throw (package 1274, SimBoundary_Tests.AnEmptyFailureThrowsAtTheCall):
// none of them is noexcept
static_assert(std::is_nothrow_default_constructible_v<sim::failure>);
static_assert(!noexcept(std::declval<const sim::failure&>().message()) && !noexcept(std::declval<const sim::failure&>().kind()));
static_assert(!noexcept(std::declval<const sim::failure&>().seed()) && !noexcept(std::declval<const sim::failure&>().scenario()));
static_assert(!noexcept(std::declval<const sim::failure&>().signature()) && !noexcept(std::declval<const sim::failure&>().step()));
static_assert(!noexcept(std::declval<const sim::failure&>().at()) && !noexcept(std::declval<const sim::failure&>().faults()));
static_assert(!noexcept(std::declval<const sim::failure&>().trace_path()));

TEST(SimFamiliesErrors_Tests, ARunsFailureAsBefore) {
    auto r = sim::run(1, [](sim::world) -> async::task<expected<void, string>> {
        co_return unexpected(string("refused"));
    }, sim_test::quiet());
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().kind(), sim::failure_kind::check);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("refused"), std::string::npos);
    EXPECT_EQ(r.error().signature(), string("refused"));
}

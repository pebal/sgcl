//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async: the errors of the module in the family of the errors (DESIGN 655,
// 674, 794: family::error): timed_out, stopped, circuit_open, rate_error,
// pool_error and supervisor_error declare the family in their `families`
// line and pass the requirement; what is not an error of the module's does
// not. The empty base they derived until DESIGN 794 took no room and
// changed nothing a call reaches: the sizes, the copies and the == are as
// they were with it (the four defaulted ones and pool_error's own compare
// as they did, supervisor_error has none), two errors of different types
// never compare, and each says what it said. A function of the program's
// over any error (`const req::declares<family::error> auto&`) takes each of
// them; a class of the program derived from one is a member (it inherits
// the line).
#include <tests/types.h>
#include <sgcl/async/circuit_breaker.h>
#include <sgcl/async/pool.h>
#include <sgcl/async/rate_limiter.h>
#include <sgcl/async/supervisor.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/req.h>

#include <chrono>
#include <concepts>
#include <type_traits>
#include <utility>

namespace async = sgcl::async;

namespace {
    using namespace std::chrono_literals;

    // A function of the program's over any error of the library: the input
    // form of the family
    string said(const req::declares<family::error> auto& e) {
        return e.message();
    }

    template<class E>
    concept TakenBySaid = requires(const E& e) { said(e); };

    // An empty aggregate built from a brace of its own: with the base, {{}}
    // initialized the base; without it, the class has no element to take it
    template<class E>
    concept BracedTwice = requires { E{{}}; };

    // A class of the program derived from a member
    struct DerivedTimedOut : async::timed_out {};
}

// Every member of the module
static_assert(req::declares<async::timed_out, family::error>);
static_assert(req::declares<async::stopped, family::error>);
static_assert(req::declares<async::circuit_open, family::error>);
static_assert(req::declares<async::rate_error, family::error>);
static_assert(req::declares<async::pool_error, family::error>);
static_assert(req::declares<async::supervisor_error, family::error>);
static_assert(req::declares<const async::timed_out&, family::error> && req::declares<async::pool_error&&, family::error>);

// What is no error of the module's: the reasons, the records, the objects
static_assert(!req::declares<async::pool_error::reason, family::error>);
static_assert(!req::declares<async::rate_error::reason, family::error>);
static_assert(!req::declares<async::circuit_state, family::error>);
static_assert(!req::declares<async::child_exit, family::error>);
static_assert(!req::declares<async::circuit_breaker, family::error>);
static_assert(!req::declares<async::rate_limiter, family::error>);
static_assert(!req::declares<expected<int, async::timed_out>, family::error>);

// The input form takes each, and nothing else
static_assert(TakenBySaid<async::timed_out> && TakenBySaid<async::supervisor_error>);
static_assert(!TakenBySaid<async::child_exit> && !TakenBySaid<string>);

// No property the members had changes without the base (the figures of the
// base, compiled before the base line was added in DESIGN 674 and after it
// went in DESIGN 794)
static_assert(std::is_empty_v<async::timed_out> && sizeof(async::timed_out) == 1);
static_assert(std::is_empty_v<async::stopped> && sizeof(async::stopped) == 1);
static_assert(std::is_empty_v<async::circuit_open> && sizeof(async::circuit_open) == 1);
static_assert(sizeof(async::rate_error) == 1);
static_assert(sizeof(async::pool_error) == 16);
static_assert(sizeof(async::supervisor_error) == 32);
static_assert(std::is_aggregate_v<async::timed_out> && std::is_aggregate_v<async::stopped> && std::is_aggregate_v<async::circuit_open>);
static_assert(!BracedTwice<async::timed_out> && !BracedTwice<async::stopped> && !BracedTwice<async::circuit_open>);   // DESIGN 794: {} only
static_assert(req::declares<DerivedTimedOut, family::error> && TakenBySaid<DerivedTimedOut>);   // it inherits the line
static_assert(std::is_trivially_copyable_v<async::timed_out> && std::is_trivially_copyable_v<async::rate_error>);
static_assert(std::is_nothrow_copy_constructible_v<async::pool_error> && std::is_nothrow_move_constructible_v<async::supervisor_error>);
static_assert(std::is_standard_layout_v<async::rate_error> && std::is_standard_layout_v<async::pool_error>);

// ==: as before. The defaulted ones compare their fields (the base's part
// was always equal) and stay constexpr; supervisor_error had none and has
// none; members of two types do not compare
static_assert(async::timed_out{} == async::timed_out{});
static_assert(async::rate_error(async::rate_error::reason::burst) == async::rate_error(async::rate_error::reason::burst));
static_assert(async::rate_error(async::rate_error::reason::burst) != async::rate_error(async::rate_error::reason::stopped));
static_assert(std::equality_comparable<async::stopped> && std::equality_comparable<async::circuit_open>);
static_assert(std::equality_comparable<async::pool_error>);
static_assert(!std::equality_comparable<async::supervisor_error>);
static_assert(!std::equality_comparable_with<async::timed_out, async::stopped>);
static_assert(!std::equality_comparable_with<async::pool_error, async::rate_error>);
static_assert(!std::equality_comparable_with<async::rate_error, async::rate_error::reason>);
static_assert(noexcept(async::stopped{} == async::stopped{}) && noexcept(std::declval<const async::pool_error&>() == std::declval<const async::pool_error&>()));

TEST(AsyncFamiliesErrors_Tests, TheEqualityAsBefore) {
    using r = async::pool_error::reason;
    EXPECT_TRUE(async::pool_error(r::failed, "x") == async::pool_error(r::failed, "x"));
    EXPECT_FALSE(async::pool_error(r::failed, "x") == async::pool_error(r::failed, "y"));
    EXPECT_FALSE(async::pool_error(r::closed) == async::pool_error(r::timed_out));
    EXPECT_TRUE(async::pool_error(r::closed) != async::pool_error(r::failed));
    async::rate_error a(async::rate_error::reason::deadline);
    async::rate_error b = a;
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(async::circuit_open{} == async::circuit_open{});
}

// What each says, as before (the texts of src/async: pool.cpp, rate_limiter.cpp,
// supervisor.cpp and the inline ones), through the program's function over
// any error
TEST(AsyncFamiliesErrors_Tests, EachSaysWhatItSaid) {
    EXPECT_EQ(said(async::timed_out{}), string("timed out"));
    EXPECT_EQ(said(async::stopped{}), string("stopped"));
    EXPECT_EQ(said(async::circuit_open{}), string("the circuit is open"));
    EXPECT_EQ(said(async::rate_error(async::rate_error::reason::stopped)), string("stopped"));
    EXPECT_EQ(said(async::rate_error(async::rate_error::reason::deadline)), string("the tokens would come after the deadline"));
    EXPECT_EQ(said(async::rate_error(async::rate_error::reason::burst)), string("more tokens than the burst"));
    using r = async::pool_error::reason;
    EXPECT_EQ(said(async::pool_error(r::closed)), string("the pool is closed"));
    EXPECT_EQ(said(async::pool_error(r::timed_out)), string("timed out"));
    EXPECT_EQ(said(async::pool_error(r::failed)), string("the resource could not be made"));
    EXPECT_EQ(said(async::pool_error(r::failed, "refused")), string("the resource could not be made: refused"));
    EXPECT_EQ(said(async::pool_error(r::failed, string())), string("the resource could not be made"));
    async::supervisor_error s("db", "", 3, 1s);
    EXPECT_EQ(s.child(), string("db"));
    EXPECT_TRUE(s.error().empty());
    EXPECT_EQ(said(s), string("the child db ended more than 3 times within 1s"));   // 1s: Go's text of a second
    async::supervisor_error f("db", "lost", 3, 1s);
    EXPECT_EQ(said(f), string("the child db ended more than 3 times within 1s: lost"));
    // A copy and a moved-from one: values (a string moved is the same text)
    async::pool_error kept(r::failed, "refused");
    async::pool_error moved = std::move(kept);
    EXPECT_EQ(said(moved), string("the resource could not be made: refused"));
    EXPECT_EQ(moved.why(), r::failed);
}

// The errors as the module's operations give them: a race lost to the time,
// one lost to the stop
TEST(AsyncFamiliesErrors_Tests, TheRacesGiveTheirErrors) {
    auto slow = []() -> async::task<int> {
        co_await async::sleep(10s);
        co_return 1;
    };
    auto late = async::with_timeout(slow(), 1ms).wait();
    ASSERT_FALSE(late.has_value());
    EXPECT_TRUE(late.error() == async::timed_out{});
    EXPECT_EQ(said(late.error()), string("timed out"));
    async::stop_source src;
    src.request_stop();
    auto halted = async::with_deadline(slow(), src.token()).wait();
    ASSERT_FALSE(halted.has_value());
    EXPECT_EQ(said(halted.error()), string("stopped"));
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent: the error of the module in the family of the errors (DESIGN
// 655, 674, 794: family::error): concurrent::error declares the family in
// its `families` line and passes the requirement, the sketches do not. The
// empty base it derived until DESIGN 794 took no room and changed nothing a
// call reaches: the size, the copies and the == (the same sentence at the
// same byte) as with it, no comparison with another error type, and the
// sketches' from_bytes say what they said. A function
// of the program's over any error (`const req::declares<family::error> auto&`) takes it.
#include <tests/types.h>
#include <sgcl/concurrent/bloom_filter.h>
#include <sgcl/concurrent/error.h>
#include <sgcl/concurrent/hyperloglog.h>
#include <sgcl/core/req.h>

#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace {
    using sgcl::concurrent::error;

    string said(const req::declares<family::error> auto& e) {
        return e.message();
    }

    template<class E>
    concept TakenBySaid = requires(const E& e) { said(e); };
}

static_assert(req::declares<error, family::error>);
static_assert(req::declares<const error&, family::error> && req::declares<error&&, family::error>);
static_assert(!req::declares<sgcl::concurrent::bloom_filter, family::error>);
static_assert(!req::declares<sgcl::concurrent::hyperloglog, family::error>);
static_assert(!req::declares<expected<sgcl::concurrent::bloom_filter, error>, family::error>);
static_assert(TakenBySaid<error> && !TakenBySaid<sgcl::concurrent::bloom_filter>);

// The figures of the base, compiled before the base line was added (DESIGN
// 674) and after it went (DESIGN 794)
static_assert(sizeof(error) == 16);
static_assert(std::is_nothrow_copy_constructible_v<error> && std::is_nothrow_move_constructible_v<error>);
static_assert(std::is_standard_layout_v<error>);
static_assert(std::equality_comparable<error>);
static_assert(!std::equality_comparable_with<error, number_error>);
static_assert(!std::equality_comparable_with<error, string>);

TEST(ConcurrentFamiliesErrors_Tests, TheEqualityAsBefore) {
    EXPECT_TRUE(error("x", 3) == error("x", 3));
    EXPECT_FALSE(error("x", 3) == error("x", 4));
    EXPECT_FALSE(error("x", 3) == error("y", 3));
    EXPECT_TRUE(error("x") == error("x", 0));
    EXPECT_TRUE(error("", 0) != error("x", 0));
}

// What the sketches' from_bytes say, as before (the sentences and bytes of
// concurrent/detail/sketch.h): no bytes, the wrong magic, the wrong version
TEST(ConcurrentFamiliesErrors_Tests, TheSketchesSayWhatTheySaid) {
    auto empty = sgcl::concurrent::bloom_filter::from_bytes(slice<const byte>());
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(said(empty.error()), string("too short for the sketch's header"));
    EXPECT_EQ(empty.error().offset(), 0u);
    vector<byte> bytes(16);   // from_bytes keeps a slice: the bytes in an owner (DESIGN 825)
    auto magic = sgcl::concurrent::bloom_filter::from_bytes(bytes.as_slice());
    ASSERT_FALSE(magic.has_value());
    EXPECT_EQ(said(magic.error()), string("not the sketch's magic"));
    EXPECT_EQ(magic.error().offset(), 0u);
    bytes[0] = byte('S'), bytes[1] = byte('G'), bytes[2] = byte('B'), bytes[3] = byte('F'), bytes[4] = byte(2);
    auto version = sgcl::concurrent::bloom_filter::from_bytes(bytes.as_slice());
    ASSERT_FALSE(version.has_value());
    EXPECT_EQ(said(version.error()), string("an unknown version of the sketch's format"));
    EXPECT_EQ(version.error().offset(), 4u);
    // A copy and a moved-from one: values
    error kept = version.error();
    error moved = std::move(kept);
    EXPECT_EQ(moved, version.error());
}

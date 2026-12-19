//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/smtp/authentication_results.h gives the category and the codes of its parse's failures, which are its
// API (DESIGN 1097): a program including that header alone tells its io::errors apart by net::errc. First in its
// translation unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/smtp/authentication_results.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(NetAlone, AuthenticationResultsHeaderGivesTheErrorCodes) {
    auto r = sgcl::net::smtp::authentication_results::parse("example.com; dkim=pass (comment");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::malformed_message);
    EXPECT_EQ(&r.error().code().category(), &sgcl::net::category());
    EXPECT_EQ(std::string_view(sgcl::net::category().name()), "net");
}

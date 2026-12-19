//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/ldap/client.h gives the category and the codes of its failures, which are its API (DESIGN 1097): a
// program including that header alone tells its io::errors apart by net::ldap::errc. First in its translation
// unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/ldap/client.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(LdapAlone, ClientHeaderGivesTheErrorCodes) {
    sgcl::io::error e(sgcl::net::ldap::make_error_code(sgcl::net::ldap::errc::operations_error), "search");
    EXPECT_EQ(e.code(), sgcl::net::ldap::errc::operations_error);
    EXPECT_EQ(&e.code().category(), &sgcl::net::ldap::category());
    EXPECT_EQ(std::string_view(sgcl::net::ldap::category().name()), "ldap");
}

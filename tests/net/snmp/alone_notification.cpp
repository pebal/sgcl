//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/snmp/notification.h gives the category and the codes of its failures, which are its API (DESIGN 1097): a
// program including that header alone tells its io::errors apart by net::snmp::errc. First in its translation
// unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/snmp/notification.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(SnmpAlone, NotificationHeaderGivesTheErrorCodes) {
    sgcl::io::error e(sgcl::net::snmp::make_error_code(sgcl::net::snmp::errc::too_big), "inform");
    EXPECT_EQ(e.code(), sgcl::net::snmp::errc::too_big);
    EXPECT_EQ(&e.code().category(), &sgcl::net::snmp::category());
    EXPECT_EQ(std::string_view(sgcl::net::snmp::category().name()), "snmp");
}

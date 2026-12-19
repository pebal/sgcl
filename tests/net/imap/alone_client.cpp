//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/imap/client.h gives the category and the codes of its failures, which are its API (DESIGN 1097): a
// program including that header alone tells its io::errors apart by net::imap::errc. First in its translation
// unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/imap/client.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(ImapAlone, ClientHeaderGivesTheErrorCodes) {
    sgcl::io::error e(sgcl::net::imap::make_error_code(sgcl::net::imap::errc::no), "select");
    EXPECT_EQ(e.code(), sgcl::net::imap::errc::no);
    EXPECT_EQ(&e.code().category(), &sgcl::net::imap::category());
    EXPECT_EQ(std::string_view(sgcl::net::imap::category().name()), "imap");
}

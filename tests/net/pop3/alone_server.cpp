//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/pop3/server.h gives the categories and the codes of its failures, which are its API (DESIGN 1097): the
// server's serve ends with net::errc::server_closed, and its backend, an imap::backend, reports with net::imap::errc
// (validity_changed among them), so a program including that header alone names both. First in its translation unit
// and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/pop3/server.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(Pop3Alone, ServerHeaderGivesTheErrorCodes) {
    sgcl::io::error closed(sgcl::net::make_error_code(sgcl::net::errc::server_closed), "serve");
    EXPECT_EQ(closed.code(), sgcl::net::errc::server_closed);
    EXPECT_EQ(std::string_view(sgcl::net::category().name()), "net");
    sgcl::io::error backend(sgcl::net::imap::make_error_code(sgcl::net::imap::errc::validity_changed), "retr");
    EXPECT_EQ(backend.code(), sgcl::net::imap::errc::validity_changed);
    EXPECT_EQ(std::string_view(sgcl::net::imap::category().name()), "imap");
}

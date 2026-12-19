//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/nats/client.h gives the category and the codes of its failures, which are its API (DESIGN 1097): a
// program including that header alone tells its io::errors apart by net::nats::errc. First in its translation
// unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/nats/client.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(NatsAlone, ClientHeaderGivesTheErrorCodes) {
    // a server's -ERR, as the client reports it
    sgcl::io::error e(sgcl::net::nats::make_error_code(sgcl::net::nats::errc::server_error), "publish");
    EXPECT_EQ(e.code(), sgcl::net::nats::errc::server_error);
    EXPECT_EQ(&e.code().category(), &sgcl::net::nats::category());
    EXPECT_EQ(std::string_view(sgcl::net::nats::category().name()), "nats");
}

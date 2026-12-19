//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/mqtt/broker.h gives the category and the codes of its failures, which are its API (DESIGN 1097): a
// program including that header alone tells its io::errors apart by net::mqtt::errc. First in its translation
// unit and without the precompiled headers (tests/CMakeLists.txt).
#include <sgcl/net/mqtt/broker.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(MqttAlone, BrokerHeaderGivesTheErrorCodes) {
    // a broker's refusal, as its hooks and its serve report it
    sgcl::io::error e(sgcl::net::mqtt::make_error_code(sgcl::net::mqtt::errc::quota_exceeded), "publish");
    EXPECT_EQ(e.code(), sgcl::net::mqtt::errc::quota_exceeded);
    EXPECT_EQ(&e.code().category(), &sgcl::net::mqtt::category());
    EXPECT_EQ(std::string_view(sgcl::net::mqtt::category().name()), "mqtt");
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/acme/key.h gives the category and the codes of its failures, which are its API (DESIGN 1097):
// account_key::from_pem fails with crypto::errc (invalid_key for data that cannot be a key) and io::errc (closed),
// so a program including that header alone names both. First in its translation unit and without the precompiled
// headers (tests/CMakeLists.txt).
#include <sgcl/net/acme/key.h>

#include <gtest/gtest.h>

#include <string_view>

TEST(AcmeAlone, KeyHeaderGivesTheErrorCodes) {
    sgcl::io::error invalid(sgcl::crypto::make_error_code(sgcl::crypto::errc::invalid_key), "from_pem");
    EXPECT_EQ(invalid.code(), sgcl::crypto::errc::invalid_key);
    EXPECT_EQ(std::string_view(sgcl::crypto::crypto_category().name()), "crypto");
    sgcl::io::error closed(sgcl::io::errc::closed, "to_pem");
    EXPECT_EQ(closed.code(), sgcl::io::errc::closed);
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what file_server
// (sgcl/net/http/serve.h, src/net/http/file_server.cpp) reads of a name

#include <sgcl/core/detail/api.h>

#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    // Whether the last element of a name has a content fingerprint:
    // stem.<8 to 64 of 0-9 a-z, a digit among them>.ext (http::assets'
    // names are such)
    SGCL_API bool fingerprinted(std::string_view name) noexcept;

    // Whether the last element of a name has an extension
    SGCL_API bool has_extension(std::string_view name) noexcept;
}

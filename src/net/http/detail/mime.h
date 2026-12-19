//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/string.h>
#include <sgcl/encoding/mime.h>

#include <string_view>

// The Content-Type of a file by its name: the file server's (serve.h) and
// a file part's of a form (form.h)
namespace sgcl::inline v1::net::http::detail {
    // encoding::mime's table, application/octet-stream for an extension it
    // does not know
    inline string content_type_of(std::string_view name) noexcept {
        string t = encoding::mime::type_by_extension(string(name));
        return t.empty() ? string("application/octet-stream") : t;
    }
}

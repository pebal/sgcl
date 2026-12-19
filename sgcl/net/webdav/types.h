//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/time/datetime.h>

#include <cstdint>

namespace sgcl::inline v1::net::webdav {
    // A resource as a PROPFIND tells of it: its path (the href decoded), a
    // collection or a file, and the live properties the server gave
    struct resource {
        string path;                         // "/docs/report.pdf", "/docs/" for a collection
        bool collection = false;             // a directory
        uint64_t size = 0;                   // getcontentlength; 0 for a collection
        optional<time::datetime> modified;   // getlastmodified
        string etag;                         // getetag, quotes kept
        string content_type;                 // getcontenttype

        friend bool operator==(const resource&, const resource&) noexcept = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::webdav::resource) == 64);
    static_assert(alignof(sgcl::net::webdav::resource) == 8);
}
#endif
// ABI layout end

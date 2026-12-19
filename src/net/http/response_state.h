//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/response.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/wire.h>

#include <cstdint>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct ResponseImpl {
            int status = 0;
            int minor = 1;
            bool h2 = false;                 // came over HTTP/2
            string head;
            http::headers fields;
            optional<net::url> url;
            optional<uint64_t> content_length;
            tracked_ptr<Body> body;
            io::reader decoded;              // what the body is read through when set: the client's decoding, the cache's copy
            bool reads_decoded = false;
            bool uncompressed = false;
            uint8_t cache = 0;               // response::cache_status
            optional<int64_t> age;           // a response of the cache: its age, seconds
            uint64_t max_read = 0;           // text(), bytes(), json(): the most bytes they read, decoded (client::max_response_body_bytes); 0: none
            bool secret = false;             // its request's set_secret_response: read by secret_text(), its body wiped as it leaves the buffers (DESIGN 1608)
        };
    }
}

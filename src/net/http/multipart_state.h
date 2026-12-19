//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/multipart.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/multipart.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct MultipartState {
            io::reader source;
            std::string boundary;   // plain: the boundary, at most 70 characters (RFC 2046) (DESIGN 886)
            size_t max_parts = 1000;
            size_t max_header_bytes = 16384;
            tracked_ptr<MultipartBlock> block;
            size_t at = 0, end = 0;          // the window's unread bytes
            bool eof = false;                 // the source ended
            char before = '\n';              // the byte before the window's first (the body's start is a line's)
            using Phase = MultipartPhase;
            Phase phase = Phase::start;
            // plain: the delimiter, the boundary and 4 bytes (DESIGN 886)
            std::string delimiter;            // CRLF "--" boundary, or LF "--" boundary
            size_t match = 0;                 // the boundary's length where `at` stands at one (phase delimiter)
            size_t head_searched = 0;         // how far a part's head was searched for its end, from `at` (phase head; DESIGN 1628)
            size_t parts = 0;
            optional<io::error> error;

            SGCL_INLINE_HOT const char* data() const noexcept {
                return reinterpret_cast<const char*>(block->data());
            }

            SGCL_INLINE_HOT std::string_view window() const noexcept {
                return std::string_view(data() + at, end - at);
            }
        };
    }
}

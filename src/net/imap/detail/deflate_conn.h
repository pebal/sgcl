//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/net/connection.h>

#include <string_view>

// COMPRESS=DEFLATE (RFC 4978): a connection over another whose bytes go
// as one raw DEFLATE stream each way (RFC 1951, no zlib header), every
// write ended by a sync flush so that the peer can read all of it at
// once. Over the compress module's deflater and inflater.
namespace sgcl::inline v1::net::imap::detail {
    class DeflateConn;   // src/net/imap/detail/deflate_conn_state.h (the library's alone)

    SGCL_API net::connection deflate_connection(const net::connection& inner, std::string_view pending);
}

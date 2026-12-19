//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/deflate_conn.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/connection.h>
#include <src/net/imap/detail/deflate_conn.h>
#include <src/net/connection_state.h>
#include <src/net/imap/detail/deflate_conn_state.h>

#include <string_view>

namespace sgcl::inline v1::net::imap::detail {
    net::connection deflate_connection(const net::connection& inner, std::string_view pending) {
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<DeflateConn>(inner, pending)));
    }
}

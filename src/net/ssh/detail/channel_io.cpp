//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/ssh/detail/channel_io.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/net/connection_state.h>
#include <src/net/ssh/detail/channel_io_state.h>
#include <src/net/ssh/detail/conn.h>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::ssh::detail {
    endpoint endpoint_of(std::string_view host, uint32_t port) noexcept {
        auto a = ip_address::parse(string(host));
        if (!a || port > 65535) {
            return endpoint();
        }
        return endpoint(*a, uint16_t(port));
    }

    net::connection connection_of(const tracked_ptr<ChannelImpl>& c, endpoint local, endpoint remote, const string& what) {
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<ChannelConn>(c, local, remote, what)));
    }

    async::task<void> co_pipe(net::connection a, net::connection b) noexcept {
        auto t = async::spawn(co_pipe_one(b, a));
        co_await co_pipe_one(a, b);
        co_await t;
        (void)a.close();
        (void)b.close();
    }
}

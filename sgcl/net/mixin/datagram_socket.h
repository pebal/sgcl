//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

namespace sgcl::inline v1::net::mixin {
    // The provider of the sockets of datagrams (net::family::datagram_socket:
    // udp::socket, dtls::connection; MIXINS.md §6): messages sent and
    // received whole or not at all, D's send, receive and their async forms,
    // close, is_closed, the two endpoints, and the deadlines of the two
    // directions, each D's own call. What it carries is the one deadline of
    // both directions.
    template<class D>
    class datagram_socket {
    public:
        datagram_socket() = default;

        // The same absolute deadline for receiving and for sending
        // (set_read_deadline and set_write_deadline), time_point() none.
        // Not noexcept: D's own two throw on an empty handle (DESIGN 1100)
        void set_deadline(time_point t) const {
            self().set_read_deadline(t);
            self().set_write_deadline(t);
        }

    protected:
        datagram_socket(const datagram_socket&) = default;
        datagram_socket& operator=(const datagram_socket&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}

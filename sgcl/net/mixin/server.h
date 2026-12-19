//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

namespace sgcl::inline v1::net {
    class listener;   // connection.h

    namespace tls {
        struct config;   // tls.h
    }

    namespace mixin {
        // The provider of the servers of a protocol (net::family::server:
        // dns::name_server, grpc::server, http::server, imap::server,
        // mqtt::broker, ntp::server, pop3::server, smtp::server, snmp::agent,
        // socks5::server, ssh::server; MIXINS.md §6): D's async_serve of an
        // address (and of a listener, or of a UDP socket, where it has them),
        // async_serve_tls, async_shutdown and close() are its own. What it
        // carries are the forms for a thread, each the async form waited for:
        // serve() blocks the thread (main's, as Go's ListenAndServe) while the
        // connections are served on the scheduler; never from a worker, which
        // would wait for itself. Each but serve(address) exists where D has
        // the async form. A server whose serve takes a default address
        // (":53") declares its own, which hides these by ordinary lookup, and
        // brings them back by using.
        template<class D>
        class server {
        public:
            server() = default;

            // Listens on the address (":8080": every address of both
            // families) and serves until shutdown() or close(). Every member
            // serves an address: no constraint, so that a member's own form
            // of the same parameters (one with a default address) hides it
            // where the member brings these in by using
            expected<void, io::error> serve(const string& address) const {
                return self().async_serve(address).wait();
            }

            // The connections of a listener of the program's (a TCP or unix
            // one, TLS over it)
            expected<void, io::error> serve(const net::listener& l) const
            requires requires(const D& d, const net::listener& x) { d.async_serve(x); } {
                return self().async_serve(l).wait();
            }

            // Over TLS (implicit: the handshake first) with the config's
            // certificates
            expected<void, io::error> serve_tls(const string& address, const net::tls::config& c) const
            requires requires(const D& d, const string& a, const net::tls::config& x) { d.async_serve_tls(a, x); } {
                return self().async_serve_tls(address, c).wait();
            }

            // Gracefully: the listeners closed, the connections in progress
            // let finish; returns when they have
            void shutdown() const
            requires requires(const D& d) { d.async_shutdown(); } {
                self().async_shutdown().wait();
            }

        protected:
            server(const server&) = default;
            server& operator=(const server&) = default;

        private:
            SGCL_INLINE_HOT const D& self() const noexcept {
                return static_cast<const D&>(*this);
            }
        };
    }
}

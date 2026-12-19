//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/socks5_server.h, which the programs see declared only (DESIGN 571
// point 2; hidden by hand: socks5::server is defined outside struct socks5)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/socks5_server.h>
#include <src/net/detail/place_table.h>

#include <sgcl/async/stop_token.h>
#include <sgcl/async/wait_group.h>
#include <atomic>
#include <cstdio>
#include <mutex>

#include <string_view>

namespace sgcl::inline v1::net {
    namespace detail {
        // Called with the read buffer as the handshake leaves it (after its
        // zeroing), when set: a test's way to see that no byte of a password
        // stays in it, on a refusal too
        SGCL_API extern constinit std::atomic<void (*)(std::string_view)> socks5_handshake_test_hook;

        // The UDP relay's block: a datagram whole (DESIGN 582)
        inline constexpr size_t Socks5UdpBlock = 65536;

        // A connection the server holds open, in its list (Socks5ServerImpl::
        // conns): its place there kept beside it, so that its end takes it
        // out in constant time (DESIGN 1479, round 1). Its owner (the client's
        // task, the handshake or the relay of a connection out) holds the
        // record; `at` is read and written under the server's lock alone
        struct Socks5Held {
            net::connection c;
            size_t at = 0;
        };

        struct Socks5ServerImpl {
            std::mutex lock;
            vector<net::listener> listeners;
            // Every connection the server holds open, under lock: each client
            // from its accept, and each connection out (a CONNECT's from its
            // dial, a BIND's peer from its accept) until its relay ends, so
            // that close() closes both sides of a tunnel: a relay whose
            // client half-closed waits on its target alone, which closing
            // the client would not wake (DESIGN 1479). An end moves the last
            // entry into its place: no order, constant work an end
            vector<tracked_ptr<Socks5Held>> conns;
            std::atomic<size_t> count = {0};
            std::atomic<bool> closing = {false};   // shutdown() or close(): no new client
            std::atomic<bool> closed_now = {false};   // close() alone: no new connection out either
            // Requested by close(), last: the stop of each CONNECT's dial is
            // its child, so that a connection out being made ends at once too
            // (DESIGN 1479)
            async::stop_source closed;
            async::wait_group running;
            // The places of each client address (max_connections_per_address,
            // DESIGN 1098, the mail servers' table of DESIGN 1044), under
            // lock: a row per address with a client served, dropped with its
            // last; at most the clients served (max_connections rows: a
            // refused client takes no row), nothing of a client that left
            net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a client, freed with the last, never left to the sweep (PlaceTable)
            // Besides clients, a client with no network address whose
            // connection is a Unix socket's own (no PROXY header gave or
            // withheld its address): the library's setting for the default
            // server of ssh's serve_socks5 (DESIGN 1465, round 2), no field
            // of socks5::server. Set once by the library, through
            // Socks5ServerAccess, before the server is handed out; read by
            // the accept loops it starts after
            bool unix_peers = false;

            // A place of the address's: false, nothing taken, when it holds
            // cap places already (a cap of zero: no limit)
            bool enter_address(const ip_address& a, size_t cap) {
                std::lock_guard<std::mutex> g(lock);
                return addresses.enter(a, cap);
            }

            // A connection put in the list; its record, which the caller
            // hands to let_go at its end. The record is made before the lock
            // (RULES 3.8)
            tracked_ptr<Socks5Held> hold(const net::connection& c) {
                tracked_ptr<Socks5Held> h = make_tracked<Socks5Held>();
                h->c = c;
                std::lock_guard<std::mutex> g(lock);
                h->at = conns.size();
                conns.push_back(h);
                return h;
            }

            // The entry taken out, under the lock the caller holds: the last
            // moved into its place. The entries it touched (1 or 2: a
            // test's count of the work of an end)
            size_t let_go_locked(const tracked_ptr<Socks5Held>& h) noexcept {
                const size_t i = h->at;
                if (i >= conns.size() || conns[i] != h) {
                    return 0;   // not there (let go of before)
                }
                size_t touched = 1;
                if (i + 1 != conns.size()) {
                    conns[i] = conns.back();
                    conns[i]->at = i;
                    ++touched;
                }
                conns.pop_back();
                return touched;
            }

            size_t let_go(const tracked_ptr<Socks5Held>& h) noexcept {
                std::lock_guard<std::mutex> g(lock);
                return let_go_locked(h);
            }

            // A connection out kept for close(): null when close() has run,
            // the connection then closed here and its entry let go of. A
            // shutdown() lets it be: the relays in progress end by themselves.
            // close()'s flag is set before it takes the lock, so either it
            // sees the connection or this sees the flag
            tracked_ptr<Socks5Held> keep(const net::connection& c) {
                tracked_ptr<Socks5Held> h = hold(c);
                if (closed_now.load()) {
                    (void)c.close();
                    (void)let_go(h);
                    return nullptr;
                }
                return h;
            }
        };

        struct Socks5ServerAccess {
            static const tracked_ptr<Socks5ServerImpl>& impl(const socks5::server& s) noexcept {
                return s._impl;
            }

            // The server also serves a Unix socket's own clients (unix_peers)
            static void serve_unix_peers(const socks5::server& s) noexcept {
                s._impl->unix_peers = true;
            }
        };
    }
}

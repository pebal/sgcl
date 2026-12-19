//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/pop3/server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>

#include <sgcl/net/pop3/server.h>
#include <src/net/pop3/detail/session.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/place_table.h>
#include <atomic>
#include <mutex>
#include <set>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        // Called by server::close() after it has collected the connections,
        // and by a connection's task just before it links itself into the
        // list, when set: a test's way to hold a connection accepted before
        // close() until close() has collected the list
        SGCL_API extern constinit std::atomic<void (*)()> server_close_test_hook;
        SGCL_API extern constinit std::atomic<void (*)()> server_link_test_hook;
        // Called by a session right before its look at shutting_down (the
        // wait for more input), and by server::close() once it has stored
        // its flags, before it closes anything, when set: a test's way to
        // hold a session at its look until close() has begun (DESIGN 1665)
        SGCL_API extern constinit std::atomic<void (*)()> server_look_test_hook;
        SGCL_API extern constinit std::atomic<void (*)()> server_closing_test_hook;

        struct Pop3Wire;

        // One line answered, as the connection's loop does: the session's
        // command, then the line's bytes zeroed when it carried a password
        // (PASS, AUTH, an AUTH PLAIN answer), on every way out, a refusal
        // or an exception included (RULES 3.17): the copy in `line`, and,
        // given the wire it came through, its bytes in the wire's buffer and
        // read block (Pop3Wire::wipe_line; DESIGN 975)
        SGCL_API Pop3Session::Step pop3_answer(Pop3Session& session, std::string& line, Pop3Wire* wire = nullptr);

        struct Pop3ServerImpl {
            std::mutex lock;
            tracked_ptr<Pop3ServerConn> connections;
            vector<net::listener> listeners;
            // plain: the users with a session in TRANSACTION, one a live session (DESIGN 886)
            std::set<std::string> locked;   // the users with a session in TRANSACTION
            async::detail::WaitGroupState running;
            std::atomic<size_t> active = {0};
            std::atomic<bool> shutting_down = {false};
            std::atomic<bool> closed = {false};
            std::atomic<uint64_t> sequence = {0};
            // The places of each peer address (max_connections_per_address,
            // DESIGN 1044), under lock: a row per address with a session
            // linked and counted, dropped with its last session; at most
            // the sessions linked (max_connections rows: a refused connection
            // takes no row), nothing of a peer that left
            net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a session, freed with the last, never left to the sweep (PlaceTable)

            // Linked unless close() or shutdown() has begun: false then, and
            // the connection is closed without a word. They store
            // shutting_down before they take this lock to collect the list
            // (snapshot), so a connection is either in their collection or
            // refused here; one linked past it was greeted by a closed server
            [[nodiscard]] bool link(const tracked_ptr<Pop3ServerConn>& n) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (shutting_down.load()) {
                    return false;
                }
                n->next = connections;
                if (connections) {
                    connections->prev = n;
                }
                connections = n;
                return true;
            }

            void unlink(const tracked_ptr<Pop3ServerConn>& n) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (n->prev) {
                    n->prev->next = n->next;
                } else if (connections == n) {
                    connections = n->next;
                }
                if (n->next) {
                    n->next->prev = n->prev;
                }
                n->prev = tracked_ptr<Pop3ServerConn>();
                n->next = tracked_ptr<Pop3ServerConn>();
            }

            vector<tracked_ptr<Pop3ServerConn>> snapshot() noexcept {
                std::lock_guard<std::mutex> g(lock);
                vector<tracked_ptr<Pop3ServerConn>> all;
                for (auto n = connections; n; n = n->next) {
                    all.push_back(n);
                }
                return all;
            }

            void close_listeners() {
                vector<net::listener> ls;
                {
                    std::lock_guard<std::mutex> g(lock);
                    ls = listeners;
                }
                for (auto& l : ls) {
                    (void)l.close();
                }
            }

            bool lock_user(const std::string& user) {
                std::lock_guard<std::mutex> g(lock);
                return locked.insert(user).second;
            }

            void unlock_user(const std::string& user) {
                std::lock_guard<std::mutex> g(lock);
                locked.erase(user);
            }

            // A place of the address's: false, nothing taken, when it holds
            // cap places already (a cap of zero: no limit)
            bool enter_address(const ip_address& a, size_t cap) {
                std::lock_guard<std::mutex> g(lock);
                return addresses.enter(a, cap);
            }

            void leave_address(const ip_address& a) noexcept {
                std::lock_guard<std::mutex> g(lock);
                addresses.leave(a);
            }
        };

        // A server's shared state, for the library and its tests (a friend
        // of pop3::server)
        struct ServerAccess {
            static const tracked_ptr<Pop3ServerImpl>& impl(const pop3::server& s) noexcept {
                return s._impl;
            }
        };
    }
}

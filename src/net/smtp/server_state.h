//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/smtp/server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/smtp/sender_checks.h>
#include <sgcl/net/tls.h>

#include <sgcl/net/smtp/server.h>
#include <sgcl/async/wait_group.h>
#include <src/net/smtp/detail/machine.h>
#include <src/net/detail/place_table.h>
#include <sgcl/net/ip.h>
#include <atomic>
#include <mutex>
#include <unistd.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::net::smtp {
    namespace detail {

        struct SmtpServerConn {
            enum : int { active = 0, idle = 1, closed = 2 };
            net::connection c;
            std::atomic<int> state = {active};
            tracked_ptr<SmtpServerConn> prev;
            tracked_ptr<SmtpServerConn> next;

            explicit SmtpServerConn(net::connection conn) noexcept
            : c(std::move(conn)) {
            }
        };

        struct SmtpServerSettings {
            MachineSettings machine;
            optional<net::tls::config> starttls;
            optional<smtp::sender_checks> checks;
            duration timeout = 5 * minute;
            function<void(const string&)> on_error;
            size_t max_connections = 0;   // zero: none
            size_t max_connections_per_address = 0;   // zero: none

            SGCL_API void report(const string& what) const;
        };

    }
    namespace detail {

        SGCL_API async::task<smtp::reply> run_handler(tracked_ptr<SmtpServerImpl> s, tracked_ptr<SmtpServerSettings> cfg, smtp::message m) noexcept;

        // The channel's binding data, for SCRAM's -PLUS, once TLS is up
        SGCL_API void _bind_channel(ServerMachine& m, const net::connection& c);

        SGCL_API async::task<> serve_connection(tracked_ptr<SmtpServerImpl> s, tracked_ptr<SmtpServerSettings> cfg, net::connection c, bool implicit_tls) noexcept;
    }
}

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        struct MessageState {
            smtp::envelope env;
            string data;   // the string the session read the message into (adopted, never copied)
            size_t at = 0;
            optional<smtp::sender_verdict> auth;
        };
    }
}
namespace sgcl::inline v1::net::smtp {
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

        struct SmtpServerImpl {
            std::mutex lock;
            tracked_ptr<SmtpServerConn> connections;
            vector<net::listener> listeners;
            ServerHandler handler;
            async::detail::WaitGroupState running;
            std::atomic<bool> shutting_down = {false};
            std::atomic<bool> closed = {false};
            std::atomic<size_t> active = {0};   // the sessions linked, for max_connections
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
            [[nodiscard]] bool link(const tracked_ptr<SmtpServerConn>& n) noexcept {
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

            void unlink(const tracked_ptr<SmtpServerConn>& n) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (n->prev) {
                    n->prev->next = n->next;
                } else if (connections == n) {
                    connections = n->next;
                }
                if (n->next) {
                    n->next->prev = n->prev;
                }
                n->prev = tracked_ptr<SmtpServerConn>();
                n->next = tracked_ptr<SmtpServerConn>();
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

            vector<tracked_ptr<SmtpServerConn>> snapshot() noexcept {
                std::lock_guard<std::mutex> g(lock);
                vector<tracked_ptr<SmtpServerConn>> all;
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
        };

        // A server's shared state, for the library and its tests (a friend
        // of smtp::server)
        struct ServerAccess {
            static const tracked_ptr<SmtpServerImpl>& impl(const smtp::server& s) noexcept {
                return s._impl;
            }
        };
    }
}

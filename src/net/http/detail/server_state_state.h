//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/http/detail/server_state.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/stop_token.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/server.h>
#include <src/async/sweep_lock.h>
#include <src/net/http/detail/router.h>
#include <src/net/http/detail/server_state.h>

#include <atomic>
#include <cstddef>
#include <mutex>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct ServerConn {
            enum : int { active = 0, idle = 1, closed = 2 };
            net::connection c;
            std::atomic<int> state = {active};
            async::stop_source stop;
            tracked_ptr<ServerConn> prev;
            tracked_ptr<ServerConn> next;

            SGCL_INLINE_HOT ServerConn(net::connection c, const async::stop_token& parent)
            : c(std::move(c)), stop(parent) {
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        // Called by server::close() between the connections' close and the
        // requests' stop, when set: a test's way to hold the close at that
        // point (a handler the stop wakes must find its connection closed)
        SGCL_API extern constinit std::atomic<void (*)()> server_close_test_hook;

        // Called by a connection's task just before it links itself into
        // the server's list, when set: a test's way to hold a connection
        // accepted before close() until close() has collected the list
        SGCL_API extern constinit std::atomic<void (*)()> server_link_test_hook;

        struct ServerImpl {
            // The connections' and listeners' lock. A destructor the sweep
            // runs takes it (~TestServerState closes its server, DESIGN
            // 675), so nothing under it allocates managed memory (RULES 3.8,
            // DESIGN 1233): a list grows outside it (lock_with_room) and the
            // registrations have a lock of their own
            std::mutex lock;
            tracked_ptr<ServerConn> connections;      // the list's head
            vector<net::listener> listeners;
            // The registrations' lock: the routes, the handlers, not_found,
            // the middleware and `serving`. No destructor takes it; a
            // registration makes its strings and grows its vectors under it
            std::mutex config_lock;
            RouteTable routes;   // plain: the program's routes, its configuration (DESIGN 886)
            vector<Handler> handlers;
            Handler not_found;
            vector<function<Step(Step)>> middleware;  // use(), the first the outermost
            // a serve began (its settings read, _settings): route(), use()
            // and not_found() refused from then on, so that the serving
            // tasks read the routes, the handlers and not_found without
            // either lock (DESIGN 1144); read and written under config_lock
            bool serving = false;
            async::detail::WaitGroupState running;
            async::stop_source closing;               // close(): every request's stop
            std::atomic<bool> shutting_down = {false};
            std::atomic<bool> closed = {false};

            // Linked unless close() or shutdown() has begun: false then, and
            // the connection is closed unserved. They store shutting_down
            // before they take this lock to collect the list (snapshot), so
            // a connection is either in their collection or refused here;
            // one linked past it was served by a closed server (over HTTP/2
            // by ALPN, which has no idle look before its first request)
            [[nodiscard]] SGCL_INLINE_HOT bool link(const tracked_ptr<ServerConn>& n) noexcept {
                async::detail::SweepLock g(lock, "http::server's lock");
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

            void unlink(const tracked_ptr<ServerConn>& n) noexcept {
                async::detail::SweepLock g(lock, "http::server's lock");
                if (n->prev) {
                    n->prev->next = n->next;
                } else if (connections == n) {
                    connections = n->next;
                }
                if (n->next) {
                    n->next->prev = n->prev;
                }
                n->prev = tracked_ptr<ServerConn>();
                n->next = tracked_ptr<ServerConn>();
            }

            // The connections linked now. The vector's room is made with the
            // lock let go and the list counted again under it, until the
            // room holds it (RULES 3.8)
            vector<tracked_ptr<ServerConn>> snapshot() noexcept {
                vector<tracked_ptr<ServerConn>> all;
                for (;;) {
                    size_t need = 0;
                    {
                        async::detail::SweepLock g(lock, "http::server's lock");
                        for (auto n = connections; n; n = n->next) {
                            ++need;
                        }
                        if (need <= all.capacity()) {
                            for (auto n = connections; n; n = n->next) {
                                all.push_back(n);
                            }
                            return all;
                        }
                    }
                    all.reserve(need + need / 2);
                }
            }

            // The listeners closed, from a copy taken under the lock into a
            // room made before it (RULES 3.8)
            void close_listeners() {
                vector<net::listener> ls;
                for (;;) {
                    size_t need = 0;
                    {
                        async::detail::SweepLock g(lock, "http::server's lock");
                        need = listeners.size();
                        if (need <= ls.capacity()) {
                            for (auto& l : listeners) {
                                ls.push_back(l);
                            }
                            break;
                        }
                    }
                    ls.reserve(need);
                }
                for (auto& l : ls) {
                    (void)l.close();
                }
            }

            // A listener added to the list, the list grown with the lock let
            // go (a new buffer of twice the room, the listeners moved into it
            // under the lock, then swapped in: RULES 3.8)
            void add_listener(const net::listener& l) {
                vector<net::listener> grown;
                async::detail::SweepLock g(lock, "http::server's lock");
                while (listeners.size() == listeners.capacity()) {
                    if (grown.capacity() > listeners.size()) {
                        for (auto& x : listeners) {
                            grown.push_back(std::move(x));
                        }
                        listeners.swap(grown);   // the old buffer let go of with `grown`, after the lock
                        break;
                    }
                    const size_t need = listeners.size() < 4 ? 4 : listeners.size() * 2;
                    g.unlock();
                    vector<net::listener> made;
                    made.reserve(need);
                    grown.swap(made);
                    g.lock();
                }
                listeners.push_back(l);
            }
        };
    }
}

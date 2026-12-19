//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The count of a socket connection's recv calls, through the library's test
// hook (net::detail::socket_recv_test_hook, DESIGN 1436): every call, those
// that answered that the socket would wait, and those that read bytes. A
// test using it does not compile on a library without the hook (package
// 1436's base): the optimized build strips the hook's name, so it cannot be
// looked up at run time instead. One counter at a time: it sets the hook
// when made and takes it away when it goes (RULES pitfall 17).
//
//   sgcl_test::RecvCount count(&net::detail::ConnectionAccess::impl(c));   // one connection's
//   sgcl_test::RecvCount count(server_port);   // every connection to that port (a client's, whose object the test cannot name)
//   ... count.calls(), count.would_wait()
#pragma once

#include <src/net/connection_state.h>

#include <atomic>
#include <cstdint>

namespace sgcl_test {
    class RecvCount {
    public:
        using Hook = std::atomic<void (*)(const sgcl::net::detail::ConnImpl*, long)>;

        explicit RecvCount(const sgcl::net::detail::ConnImpl* conn) {
            _start(conn, 0);
        }

        explicit RecvCount(uint16_t remote_port) {
            _start(nullptr, remote_port);
        }

        RecvCount(const RecvCount&) = delete;
        RecvCount& operator=(const RecvCount&) = delete;

        ~RecvCount() {
            if (_hook) {
                _hook->store(nullptr, std::memory_order_seq_cst);
            }
            state().target.store(nullptr);
        }

        bool hooked() const {
            return _hook != nullptr;
        }

        long calls() const {
            return state().calls.load();
        }

        long would_wait() const {
            return state().would_wait.load();
        }

        long reads() const {
            return state().reads.load();
        }

        void reset() {
            state().calls = 0;
            state().would_wait = 0;
            state().reads = 0;
        }

    private:
        struct State {
            std::atomic<const sgcl::net::detail::ConnImpl*> target = {nullptr};
            std::atomic<uint16_t> port = {0};
            std::atomic<long> calls = {0};
            std::atomic<long> would_wait = {0};
            std::atomic<long> reads = {0};
        };

        static State& state() {
            static State s;
            return s;
        }

        static void _count(const sgcl::net::detail::ConnImpl* c, long n) {
            auto& s = state();
            const uint16_t port = s.port.load(std::memory_order_relaxed);
            if (port ? c->remote_endpoint().port() != port : c != s.target.load(std::memory_order_relaxed)) {
                return;
            }
            s.calls.fetch_add(1);
            if (n == -1) {
                s.would_wait.fetch_add(1);
            } else if (n > 0) {
                s.reads.fetch_add(1);
            }
        }

        void _start(const sgcl::net::detail::ConnImpl* conn, uint16_t port) {
            reset();
            state().target.store(conn);
            state().port.store(port);
            _hook = &sgcl::net::detail::socket_recv_test_hook;
            if (_hook) {
                _hook->store(&RecvCount::_count, std::memory_order_seq_cst);
            }
        }

        Hook* _hook = nullptr;
    };
}

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W7 (package 1437), the connection of package 1433's
// two self-deadlocks of ssh, cut from src/net/ssh/detail/conn.h and conn.cpp at 307442f92 and reduced. post() writes
// the posted messages at once when no write is in progress (_flush_now); a write the transport refuses at once
// (_start_out, out of line: src/locks_defs.cxx) ends the connection there (_out_done -> fail_with), and fail_with
// takes every channel's lock. close_channel takes the channel's lock first thing. The fixed forms of the tip beside
// them: FixedConn's refused write is handed to a task of its own (_fail_soon), which runs fail_with with no caller's
// lock held. Nothing here is listed: the holds stand in the units (src/locks.cxx, src/locks_defs.cxx).
#pragma once

#include <sgcl/async/coroutine.h>

#include <mutex>
#include <vector>

namespace sgcl::fixture_w7 {
    struct Channel {
        std::mutex m;
        std::mutex other;  // a second member of the same record: another key
        bool close_out = false;
        bool closing = false;
        int remote_id = 0;
    };

    struct Conn {
        std::mutex _q;
        std::mutex _ch_m;
        std::mutex _slots_m;
        std::vector<Channel*> _channels;
        bool _flushing = false;
        bool failed = false;
        int error = 0;
        int refuse = 0;  // the transport's answer: below 0 a write refused at once

        // a message the read loop owes, posted; written here when no write is in progress
        void post(int payload) {
            bool start = false;
            {
                std::lock_guard<std::mutex> g(_q);
                error += payload * 0;
                if (!_flushing) {
                    _flushing = true;
                    start = true;
                }
            }
            if (start) {
                _flush_now();
            }
        }
        void _flush_now() {
            {
                std::lock_guard<std::mutex> q(_q);
                if (failed) {
                    _flushing = false;
                    return;
                }
            }
            _start_out();
        }
        // the sealed bytes begun on the transport: a refused write ends the connection (_out_done)
        bool _start_out();
        void _out_done(int w) {
            if (w < 0) {
                fail_with(w);
            }
        }
        // the end: the transport closed, every channel's waits woken under its lock
        void fail_with(int e) {
            {
                std::lock_guard<std::mutex> g(_q);
                if (!error) {
                    error = e;
                }
            }
            if (failed) {
                return;
            }
            failed = true;
            std::vector<Channel*> all;
            {
                std::lock_guard<std::mutex> g(_ch_m);
                all = _channels;
            }
            for (auto c : all) {
                std::lock_guard<std::mutex> g(c->m);
                c->close_out = true;
            }
        }
        void close_channel(Channel* c) {
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->close_out) {
                    return;
                }
                c->closing = true;
            }
            post(c->remote_id);
        }
        // takes the channel's other member alone
        void count_other(Channel* c) {
            std::lock_guard<std::mutex> g(c->other);
            ++c->remote_id;
        }
    };

    // the tip's form: a write refused at once is recorded, and a task of its own runs the failure
    struct FixedConn {
        std::mutex _q;
        Conn* conn = nullptr;
        bool _flushing = false;
        int error = 0;
        int refuse = 0;

        void post(int payload) {
            bool start = false;
            {
                std::lock_guard<std::mutex> g(_q);
                error += payload * 0;
                if (!_flushing) {
                    _flushing = true;
                    start = true;
                }
            }
            if (start) {
                _flush_now();
            }
        }
        void _flush_now() {
            bool refused = false;
            _start_out(refused);
            if (refused) {
                _fail_soon();
            }
        }
        bool _start_out(bool& refused) {
            refused = refuse < 0;
            return !refused;
        }
        void _fail_soon() {
            async::go(_fail_task(conn, refuse));
        }
        static async::task<void> _fail_task(Conn* c, int e) {
            c->fail_with(e);
            co_return;
        }
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A connection accepted before a server's close() whose task links it into
// the server's list only after close() has collected that list (the tests
// ALateLinkIs...: smtp, pop3, imap, mqtt, ssh; http's H2Server test is the
// model). The server's link hook holds the connection's task before its
// link; its close hook, called once close() has collected, lets it go. The
// test then reads the client's end: nothing may come, and the connection
// must end (a closed server neither greets nor answers)
#pragma once

#include <sgcl/net.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

namespace sgcl_test::late_link {
    using namespace std::chrono_literals;

    // Plain flags: the hooks are plain function pointers, and these are
    // reset by every test before it starts (pitfall 19)
    inline std::atomic<bool> held{false};
    inline std::atomic<bool> released{false};

    inline void reset() {
        held = false;
        released = false;
    }

    // The link hook: on the connection's worker, until close() has collected
    inline void hold() {
        held = true;
        const auto limit = sgcl::clock::now() + 30s;   // a net for a close() that never comes, not a measure
        while (!released && sgcl::clock::now() < limit) {
            std::this_thread::yield();
        }
    }

    // The close hook: close() has collected its connections
    inline void release() {
        released = true;
    }

    // The connection's task at its link (accepted, not yet linked)
    inline bool wait_held() {
        const auto limit = sgcl::clock::now() + 30s;   // a net for a connection never accepted, not a measure
        while (!held && sgcl::clock::now() < limit) {
            std::this_thread::sleep_for(1ms);
        }
        return held;
    }

    // What comes on the client's connection to its end, and whether it
    // ended (the server's close, or a reset) rather than ran out of the
    // 30 s net
    struct End {
        std::string bytes;
        bool ended = false;
    };

    inline End read_to_end(const sgcl::net::connection& c) {
        End e;
        c.set_read_deadline(sgcl::clock::now() + 30s);   // a net, not a measure
        char buf[4096];
        for (;;) {
            auto n = c.read(sgcl::span<std::byte>(reinterpret_cast<std::byte*>(buf), sizeof(buf)));
            if (!n) {
                e.ended = !n.error().is_timeout();
                return e;
            }
            if (*n == 0) {
                e.ended = true;
                return e;
            }
            e.bytes.append(buf, *n);
        }
    }
}

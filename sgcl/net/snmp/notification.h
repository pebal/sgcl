//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/snmp/error.h>   // IWYU pragma: export (API: the failures of a notification's send are io::errors of the snmp category)
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::snmp {
    namespace detail {
        struct SnmpReceiverState;   // src/net/snmp/detail/notification.h (the library's alone)
    }

    // A notification received: a trap or an inform (an inform already
    // acknowledged when it is given)
    struct notification {
        endpoint from;
        bool inform = false;
        string community;                        // v2c
        string user;                             // v3: the USM user it came under
        vector<byte> engine_id;                  // v3: the sender's (a trap's authoritative) engine id
        string context;
        uint32_t uptime = 0;                     // sysUpTime.0, hundredths of a second
        oid trap;                                // snmpTrapOID.0
        vector<variable> variables;              // the bindings after those two
    };

    // What a receiver takes
    struct receiver_options {
        vector<string> communities = {"public"}; // v2c notifications of these communities; empty: no v2c
        vector<snmp::user> users;                // v3: the users whose notifications are taken, from any sender's
                                                 // engine (each key localized to it when it first appears)
        vector<byte> engine_id;                  // v3 informs: this receiver's engine id; empty: a random one
        size_t queue = 1024;                     // notifications kept until received; past it the oldest are dropped
    };

    // Traps and informs received on a UDP port (snmptrapd's job): those that
    // do not authenticate or do not decrypt, of an unknown community or
    // user, out of the time window, or that do not read, are dropped and
    // counted
    class trap_receiver {
    public:
        // No receiver: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        trap_receiver() noexcept = default;

        // `trap_receiver::listen(...)` on this thread, `co_await trap_receiver::async_listen(...)` in a task
        SGCL_API static expected<trap_receiver, io::error> listen(const string& address = ":162", const receiver_options& o = {});
        SGCL_API static async::task<expected<trap_receiver, io::error>> async_listen(string address = ":162", receiver_options o = {}) noexcept;

        // `receive()` on this thread, `co_await async_receive()` in a task
        SGCL_API expected<notification, io::error> receive() const;
        SGCL_API async::task<expected<notification, io::error>> async_receive() const;

        // The socket closed, the receive waiting ended; a receiver is a
        // server of notifications: nothing to report (DESIGN 1021, 1017).
        // A receiver dropped without close() lets go of its socket too: its
        // reader, which holds it weakly, closes the socket at its first look
        // (once a second) after the collection that finds the receiver
        // unreachable; close() does so at once
        SGCL_API void close() const;
        SGCL_API endpoint local_endpoint() const;

        // the datagrams dropped so far
        SGCL_API uint64_t dropped() const;

        // v3: this receiver's engine id (informs are sent to it)
        SGCL_API vector<byte> engine_id() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const trap_receiver& a, const trap_receiver& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The state, or std::logic_error for an empty handle (DESIGN 777,
        // 782); out of line, the methods using it being so too
        SGCL_API const tracked_ptr<detail::SnmpReceiverState>& _state() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT trap_receiver(sgcl::detail::FromWord, const tracked_ptr<detail::SnmpReceiverState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SnmpReceiverState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SnmpReceiverState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT explicit trap_receiver(tracked_ptr<detail::SnmpReceiverState> s) noexcept
        : _s(std::move(s)) {
        }

        tracked_ptr<detail::SnmpReceiverState> _s;
    };

    // How a notification is sent (SNMPv3 only)
    struct notify_options {
        snmp::user user;                         // the USM user it goes under (its name required)
        bool inform = false;                     // an InformRequest: acknowledged by the receiver, resent until then
        vector<byte> engine_id;                  // a trap's sender engine id (authoritative); empty: the process's
        string context;
        uint32_t engine_boots = 1;               // a trap's: the sender's boots (an agent's own when sent by it)
        duration timeout = 1 * second;           // an inform's each attempt
        int retries = 3;
        async::stop_token stop;
    };

    // A trap or an inform to "host[:162]": sysUpTime.0 (the process's
    // uptime) and snmpTrapOID.0 first, then the variables
    // `notify(...)` on this thread, `co_await async_notify(...)` in a task
    SGCL_API expected<void, io::error> notify(const string& target, const oid& trap, const vector<variable>& variables, const notify_options& o);

    SGCL_API async::task<expected<void, io::error>> async_notify(string target, oid trap, vector<variable> variables, notify_options o) noexcept;

    // The process's engine id (RFC 3411 §5): 80 01 06 DF, the first bit
    // set and the SGCL Project's IANA enterprise number 67295, then format 5
    // and 8 random bytes, made once; a long-lived agent sets its engine_id
    // and keeps engine_boots
    SGCL_API vector<byte> process_engine_id();
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::snmp::notification) == 184);
    static_assert(alignof(sgcl::net::snmp::notification) == 8);
    static_assert(sizeof(sgcl::net::snmp::receiver_options) == 80);
    static_assert(alignof(sgcl::net::snmp::receiver_options) == 8);
    static_assert(sizeof(sgcl::net::snmp::trap_receiver) == 8);
    static_assert(alignof(sgcl::net::snmp::trap_receiver) == 8);
    static_assert(sizeof(sgcl::net::snmp::notify_options) == 272);
    static_assert(alignof(sgcl::net::snmp::notify_options) == 8);
}
#endif
// ABI layout end

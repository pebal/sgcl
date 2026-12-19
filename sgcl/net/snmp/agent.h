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
#include <sgcl/core/family.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/notification.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::snmp {
    namespace detail {
        struct SnmpAgentState;   // src/net/snmp/detail/agent.h (the library's alone)
        struct SnmpAgentAccess;
    }

    // What an agent's program checks: may this user read or write this name
    enum class access : uint8_t { read, write };

    // A subtree served by the program: its instances' values asked when a request comes
    struct handler {
        function<optional<value>(const oid& name)> get;                    // nullopt: noSuchInstance
        function<optional<variable>(const oid& after)> next;               // the first instance after `after` in the subtree; nullopt: none
        function<optional<errc>(const oid& name, const value& v)> check;   // SET's first phase; empty: every value taken
        function<optional<errc>(const oid& name, const value& v)> set;     // SET's commit; empty: not writable (notWritable)
    };

    // An SNMPv3 agent (RFC 3411-3418): a MIB of the program's, answered to
    // the users it lists, with USM's discovery, time window and reports;
    // SNMPv1 and SNMPv2c requests are dropped (counted). It answers its own
    // SNMPv2-MIB system group (sysUpTime from the serve's start; sysDescr
    // "SGCL", sysObjectID zeroDotZero, sysName this host's, sysContact and
    // sysLocation empty — each set like any other name to change it), the
    // snmpEngine group and usmStats. A handle with fields read at serve(), as
    // ntp::server; the MIB is shared by copies and may change while it serves
    //
    // A server of the module (net::mixin::server): its serve of an address
    // takes a default, so its own forms stand; a server of datagrams ends
    // by close(), with no shutdown of connections in progress
    class agent
    : public net::mixin::server<agent> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API agent();

        // A value at an instance name (a scalar's ".0", a table cell's
        // column and index), fixed or computed each time it is asked; a
        // subtree handed to the program; a name or subtree taken out
        SGCL_API void set(const oid& name, const value& v) const;
        SGCL_API void set(const oid& name, const function<value()>& get) const;
        SGCL_API void handle(const oid& subtree, const handler& h) const;
        SGCL_API void remove(const oid& name) const;

        // Binds the UDP address and answers until close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        SGCL_API expected<void, io::error> serve(const string& address = ":161") const;
        SGCL_API async::task<expected<void, io::error>> async_serve(const string& address = ":161") const noexcept;
        SGCL_API expected<void, io::error> serve(const udp::socket& u) const;
        SGCL_API async::task<expected<void, io::error>> async_serve(const udp::socket& u) const;

        // Every socket closed; the serves end with server_closed
        SGCL_API void close() const;

        // A notification from this agent's engine (its engine_id and engine_boots)
        SGCL_API expected<void, io::error> notify(const string& target, const oid& trap, const vector<variable>& variables, const notify_options& o) const;
        SGCL_API async::task<expected<void, io::error>> async_notify(string target, oid trap, vector<variable> variables, notify_options o) const noexcept;

        // The requests answered so far
        SGCL_API uint64_t answered() const noexcept;

        // The engine id it serves under (engine_id, or the one made at construction)
        SGCL_API vector<byte> serving_engine_id() const;

        SGCL_INLINE_HOT friend bool operator==(const agent& a, const agent& b) noexcept {
            return a._s == b._s;
        }

        // rules-lint: ok the program's settings: users is a public field of this agent object, the program's value (each copy
        // of the handle has its own), read by serve() into the serve's settings, whose keys close() zeroes
        // (SnmpAgentSettings::wipe, NetCloseSecrets_Tests.SnmpAgentCloseLetsTheKeysGo)
        vector<snmp::user> users;                // who is answered; nobody else
        function<bool(const string& user, const oid& name, access a)> authorize;   // empty: every user reads all, writes nothing
        vector<byte> engine_id;                  // empty: one made at construction (enterprise 67295, format 5, 8 random bytes)
        uint32_t engine_boots = 1;               // the program keeps it and adds one at each start (RFC 3414 §2.2)
        size_t max_message_size = 1472;          // snmpEngineMaxMessageSize: larger answers are tooBig (GETBULK cut)
        function<void(const string&)> on_error;  // a handler's or authorize's exception (the request then unanswered); a line on stderr by default

    private:
        friend struct detail::SnmpAgentAccess;

        tracked_ptr<detail::SnmpAgentState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::snmp::handler) == 128);
    static_assert(alignof(sgcl::net::snmp::handler) == 8);
    static_assert(sizeof(sgcl::net::snmp::agent) == 136);
    static_assert(alignof(sgcl::net::snmp::agent) == 8);
}
#endif
// ABI layout end

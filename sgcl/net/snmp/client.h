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
#include <sgcl/net/snmp/error.h>   // IWYU pragma: export (API: the client's failures are io::errors of the snmp category)
#include <sgcl/net/snmp/value.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <utility>

namespace sgcl::inline v1::net::snmp {
    namespace detail {
        struct SnmpClientState;   // src/net/snmp/detail/client.h (the library's alone)
    }

    // How a client talks to an agent
    struct options {
        string community = "public";             // SNMPv2c, when user.name is empty
        snmp::user user;                         // SNMPv3 (USM) when user.name is set: noAuthNoPriv, authNoPriv or
                                                 // authPriv by its protocols
        string context;                          // v3: the contextName; empty: the default context
        int max_repetitions = 25;                // walk's GETBULK
        duration timeout = 1 * second;           // each attempt
        int retries = 3;                         // attempts after the first
        async::stop_token stop;
    };

    // A manager's client of one agent (net-snmp's session, gosnmp's GoSNMP):
    // for v3 the agent's engine id, boots and time discovered by connect()
    // (RFC 3414 §4) and kept in step. Each request in flight has a connected
    // socket of the client's (a random source port; kept for the next
    // request, so a client used by one task at a time sends from one) and a
    // random request id (and msgID), and only the answer of that id from the
    // agent is taken; requests in flight at once from several tasks never see
    // each other's answers. Without options::stop the calls on this thread
    // wait on the socket themselves (no task). A handle of one word: copies
    // share the agent's engine and the keys
    class client {
    public:
        // No client: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        client() noexcept = default;

        // "host[:161]"; v3: the engine discovered before it returns (a
        // failure here is the first error); a password of fewer than 8
        // characters: errc::weak_password
        // `client::connect(...)` on this thread, `co_await client::async_connect(...)` in a task
        SGCL_API static expected<client, io::error> connect(const string& agent, const options& o = {});
        SGCL_API static async::task<expected<client, io::error>> async_connect(string agent, options o = {}) noexcept;

        // GET of one name: its value (noSuchObject, noSuchInstance are
        // values, not errors); of several in one request: the bindings in order
        SGCL_API expected<value, io::error> get(const oid& name) const;
        SGCL_API expected<vector<variable>, io::error> get(const vector<oid>& names) const;
        SGCL_API expected<vector<variable>, io::error> get_next(const vector<oid>& names) const;
        SGCL_API expected<vector<variable>, io::error> get_bulk(const vector<oid>& names, int non_repeaters, int max_repetitions) const;

        // Every variable under the root in order (GETBULK repeated): ended
        // by a name outside the root or endOfMibView; a name not after the
        // one asked is errc::not_increasing. The root itself when it is an
        // instance with nothing under it
        SGCL_API expected<vector<variable>, io::error> walk(const oid& root) const;
        // the same a variable at a time, for tables too large to hold; f returns false to stop
        SGCL_API expected<void, io::error> walk(const oid& root, const function<bool(const variable&)>& f) const;

        // SET of the bindings, all or none (RFC 3416 §4.2.5): SNMPv3 only
        // (v2c: errc::v2c_read_only); the agent's answer bindings
        SGCL_API expected<vector<variable>, io::error> set(const vector<variable>& values) const;

        SGCL_API async::task<expected<value, io::error>> async_get(oid name) const;
        SGCL_API async::task<expected<vector<variable>, io::error>> async_get(vector<oid> names) const;
        SGCL_API async::task<expected<vector<variable>, io::error>> async_get_next(vector<oid> names) const;
        SGCL_API async::task<expected<vector<variable>, io::error>> async_get_bulk(vector<oid> names, int non_repeaters, int max_repetitions) const;
        SGCL_API async::task<expected<vector<variable>, io::error>> async_walk(oid root) const;
        SGCL_API async::task<expected<void, io::error>> async_walk(oid root, function<bool(const variable&)> f) const;
        SGCL_API async::task<expected<vector<variable>, io::error>> async_set(vector<variable> values) const;

        // The requests in flight end with ECANCELED; later ones fail at once
        SGCL_API expected<void, io::error> close() const;

        SGCL_API string agent() const;

        // v3: the agent's engine id (empty for v2c)
        SGCL_API vector<byte> engine_id() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The state, or std::logic_error for an empty handle (DESIGN 777,
        // 782); out of line, the methods using it being so too
        SGCL_API const tracked_ptr<detail::SnmpClientState>& _state() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::SnmpClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SnmpClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SnmpClientState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT explicit client(tracked_ptr<detail::SnmpClientState> s) noexcept
        : _s(std::move(s)) {
        }

        tracked_ptr<detail::SnmpClientState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::snmp::options) == 248);
    static_assert(alignof(sgcl::net::snmp::options) == 8);
    static_assert(sizeof(sgcl::net::snmp::client) == 8);
    static_assert(alignof(sgcl::net::snmp::client) == 8);
}
#endif
// ABI layout end

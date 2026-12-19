//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a manager's side of SNMP — the
// state of a client of one agent (also of an inform's sender to a
// receiver, RFC 3414 §4: the receiver is authoritative), and the exchange
// of one request: a connected socket of the client's (one per request in
// flight, kept for the next: a client used by one task at a time has one
// socket and one receive buffer for its life), a random request id and
// msgID, the answer of that id alone taken, retried; for v3 the agent's
// engine found once and its time kept.
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/snmp/client.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/message.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    inline constexpr size_t SnmpIdleSockets = 4;   // a client's sockets kept between requests (more in flight are closed after)

    struct SnmpClientState {
        string agent;                         // as given
        string address;                       // "ip:port", resolved once
        bool v3 = false;
        string community;
        std::string user;   // plain: a name (the user) (DESIGN 886)
        snmp::auth auth = snmp::auth::none;
        snmp::privacy privacy = snmp::privacy::none;
        // Ku of the passwords (RFC 3414 §2.6): read only by the discovery,
        // which localizes them to the agent's engine, and zeroed at its end,
        // done or failed (snmp_discover)
        crypto::secret_bytes auth_ku;
        crypto::secret_bytes priv_ku;
        std::string context;   // plain: a name (the context) (DESIGN 886)
        int max_repetitions = 25;
        duration timeout = 1 * second;
        int retries = 3;
        async::stop_token stop;

        // set once, by snmp_open (discovery), before the state is handed out; read without the lock after
        // plain: the agent's engine id, at most 32 bytes (RFC 3411) (DESIGN 886)
        std::vector<uint8_t> engine_id;       // the agent's (authoritative) engine
        UsmKeys keys;                         // localized to engine_id; read under a use of gate, zeroed by close() (wipe)

        std::mutex lock;                      // what follows
        uint32_t boots = 0;
        uint32_t time = 0;
        int64_t time_at = 0;                  // this clock's nanoseconds when `time` was learnt
        vector<net::udp::socket> sockets;     // the requests in flight
        vector<net::udp::socket> idle;        // connected sockets kept for the next request (at most SnmpIdleSockets)
        vector<vector<byte>> idle_buffers;    // their receive buffers, by the same index

        std::atomic<uint64_t> salt = {0};     // AES's IV counter (RFC 3826 §3.1.2.1), random at first
        std::atomic<bool> closed = {false};

        // The uses of the keys, published per thread: each one a request's
        // datagram encoded (signed, encrypted) or an answer read (verified,
        // decrypted), synchronous, on the thread that runs it; close() ends
        // the client's work with them (RULES 3.17, DESIGN 1101's form)
        crypto::detail::ThreadGate gate;

        // The keys zeroed: by close() or by the last use running beside it
        void wipe() noexcept {
            keys.auth_key = crypto::secret_bytes();
            keys.priv_key = crypto::secret_bytes();
            auth_ku = crypto::secret_bytes();
            priv_ku = crypto::secret_bytes();
        }
    };

    // The level of a client's messages
    SGCL_API uint8_t snmp_level(const SnmpClientState& s) noexcept;

    // Ku of the user's passwords and the protocols' check: errc::weak_password, EINVAL for privacy without
    // authentication or a password given to no protocol
    SGCL_API optional<io::error> snmp_user_keys(SnmpClientState& s, const snmp::user& u, const char* op);

    // RFC 3414 §4: the agent's engine id (and boots and time) from the report to an empty request; the keys
    // localized to it
    SGCL_API async::task<expected<void, io::error>> snmp_discover(tracked_ptr<SnmpClientState> s) noexcept;

    // One request and its answer (a Response's PDU); a Report is its error (errc::unknown_user ...), one
    // notInTimeWindow resynchronising the time first. `op` is "snmp get" ...
    SGCL_API async::task<expected<SnmpPdu, io::error>> snmp_exchange(tracked_ptr<SnmpClientState> s, SnmpPdu pdu, std::string op) noexcept;

    // A client's state for a target ("host[:port]", resolved once): v2c, or v3 with its keys made and the
    // target's engine discovered
    SGCL_API async::task<expected<tracked_ptr<SnmpClientState>, io::error>> snmp_open(string target, uint16_t port, options o, std::string op) noexcept;

    // A random 31-bit positive id (request-id, msgID: RFC 3412 §6.2's range)
    SGCL_API int32_t snmp_random_id() noexcept;

    // The report OIDs' errors (usmStats, snmpUnknownContexts); gen_err for any other
    SGCL_API errc snmp_report_error(const SnmpPdu& p) noexcept;

    // A copy of the bytes in a managed vector (what a socket is given)
    SGCL_API vector<byte> snmp_owned(const std::vector<uint8_t>& b);
}

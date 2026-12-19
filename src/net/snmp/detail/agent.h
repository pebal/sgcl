//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): an agent's MIB and its
// answers (RFC 3416 §4.2, RFC 3412 §7.2, RFC 3414 §3.2 as the
// authoritative engine). snmp_agent_answer is a pure function of the
// state, the serve's settings and a datagram: the fuzz harness reaches it
// without sockets.
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/snmp/agent.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/message.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    struct OidLess {
        SGCL_INLINE_HOT bool operator()(const oid& a, const oid& b) const noexcept {
            return a < b;
        }
    };

    // A name's value: fixed, or a getter's
    struct SnmpMibEntry {
        value fixed;
        function<value()> get;
    };

    // A user as a serve knows it: its keys localized to the agent's engine
    struct SnmpAgentUser {
        std::string name;
        uint8_t level = 0;   // SnmpFlagAuth | SnmpFlagPriv
        UsmKeys keys;
    };

    // What a serve reads at its start (agent's fields)
    struct SnmpAgentSettings {
        std::vector<SnmpAgentUser> users;   // plain: the program's users, its configuration (DESIGN 886)
        function<bool(const string&, const oid&, access)> authorize;
        std::vector<uint8_t> engine_id;   // plain: the engine id, at most 32 bytes (RFC 3411) (DESIGN 886)
        uint32_t boots = 1;
        size_t max_size = 1472;
        function<void(const string&)> on_error;   // a hook's exception told (DESIGN 1244)

        // The uses of the users' keys, published per thread: each one a
        // datagram answered (serve_socket's answer_under_use), synchronous;
        // the serve's end and agent::close() end the work with them (RULES
        // 3.17, DESIGN 1101's form)
        crypto::detail::ThreadGate gate;

        // The localized keys zeroed: by the serve's end, by close(), or by
        // the last answer running beside them; the names and levels stay
        void wipe() noexcept {
            for (SnmpAgentUser& u : users) {
                u.keys.auth_key = crypto::secret_bytes();
                u.keys.priv_key = crypto::secret_bytes();
            }
        }
    };

    // USM's and the MPD's counters (RFC 3414 §5 usmStats, RFC 3412 snmpMPDStats, RFC 3413 snmpUnknownContexts)
    struct SnmpAgentStats {
        std::atomic<uint32_t> unsupported_levels = {0};
        std::atomic<uint32_t> not_in_time = {0};
        std::atomic<uint32_t> unknown_users = {0};
        std::atomic<uint32_t> unknown_engine_ids = {0};
        std::atomic<uint32_t> wrong_digests = {0};
        std::atomic<uint32_t> decryption_errors = {0};
        std::atomic<uint32_t> unknown_contexts = {0};
        std::atomic<uint32_t> invalid = {0};        // snmpInvalidMsgs: messages that do not read
        std::atomic<uint32_t> unknown_models = {0}; // v1, v2c: dropped
    };

    struct SnmpAgentState {
        std::shared_mutex mib_lock;                          // the MIB: many requests read it at once
        sorted_map<oid, SnmpMibEntry, OidLess> mib;
        sorted_map<oid, handler, OidLess> handlers;          // subtrees; no fixed name lies under one

        std::mutex lock;                                     // what follows
        vector<net::udp::socket> sockets;
        tracked_ptr<SnmpAgentSettings> serving;              // the last serve's settings (snmpEngine's values)
        vector<tracked_ptr<SnmpAgentSettings>> serves;       // the settings of the serves running: close() zeroes their keys
        // plain: the engine id made, 13 bytes (DESIGN 886)
        std::vector<uint8_t> made_engine_id;                 // enterprise 67295, format 5, 8 random bytes

        std::atomic<int64_t> start_ns = {0};                 // the first serve's start: sysUpTime, snmpEngineTime
        std::atomic<bool> closed = {false};
        std::atomic<uint64_t> answered = {0};
        std::atomic<uint64_t> salt = {0};                    // AES's IV counter of the answers, random at first
        SnmpAgentStats stats;
    };

    // The tests' and the fuzz harness's way to an agent's state
    struct SnmpAgentAccess {
        static const tracked_ptr<SnmpAgentState>& state(const agent& a) noexcept {
            return a._s;
        }
    };

    // At most this many handler and getter calls a request makes (a GETBULK over names the user may not read);
    // past them the request is genErr
    inline constexpr size_t SnmpAgentWork = 65536;

    // The engine's time: seconds since the serve began (RFC 3414 §2.2.2)
    SGCL_API uint32_t snmp_agent_time(const SnmpAgentState& st) noexcept;

    // The answer to a datagram (a Response or a Report) in `out`; false when none is sent
    SGCL_API bool snmp_agent_answer(SnmpAgentState& st, const SnmpAgentSettings& cfg, const uint8_t* in, size_t n, std::vector<uint8_t>& out);

    // The Response PDU to a request PDU of the user (no message around it); a GETBULK's bindings at most
    // `max_bindings`
    SGCL_API SnmpPdu snmp_agent_process(SnmpAgentState& st, const SnmpAgentSettings& cfg, const std::string& user, const SnmpPdu& req, size_t max_bindings);

    // A serve's settings: the users' keys made and localized to the engine (errc::weak_password, EINVAL)
    SGCL_API expected<tracked_ptr<SnmpAgentSettings>, io::error> snmp_agent_settings(const vector<snmp::user>& users, const function<bool(const string&, const oid&, access)>& authorize,
                                                                                     const std::vector<uint8_t>& engine_id, uint32_t boots, size_t max_size);
}

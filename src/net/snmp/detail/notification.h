//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): notifications — a receiver's
// reading of traps and informs (RFC 3416 §4.2.6, §4.2.7; RFC 3414 §3.2 as
// a trap's non-authoritative and an inform's authoritative engine), and
// the sending of one (an agent's too, from its engine).
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/notification.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/message.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    inline constexpr size_t SnmpReceiverEngines = 1024;   // senders' engines whose keys and times a receiver keeps

    // How often an idle reader looks whether its receiver is still held: the
    // read deadline it arms, once a second (the h2 ticker's period); a
    // receiver dropped without close() lets go of its socket at the first
    // look after the collection that found it unreachable (DESIGN 1017)
    inline constexpr std::chrono::seconds SnmpReceiverLook{1};

    // Test hook: the receivers' reader tasks running (raised at a reader's
    // start, lowered at its end)
    SGCL_API extern std::atomic<int> snmp_receiver_readers;

    // A user a receiver takes: Ku of its passwords (secret_bytes: zeroed when the user goes)
    struct SnmpReceiverUser {
        std::string name;
        snmp::auth auth = snmp::auth::none;
        snmp::privacy privacy = snmp::privacy::none;
        crypto::secret_bytes auth_ku;
        crypto::secret_bytes priv_ku;
        UsmKeys own;                       // localized to the receiver's engine (informs)
    };

    // A sender's engine as a trap's receiver knows it (RFC 3414 §2.3: its latest boots and time), with the
    // user's keys localized to it
    struct SnmpSenderEngine {
        std::vector<uint8_t> engine_id;
        std::string user;
        uint32_t boots = 0;
        uint32_t time = 0;
        int64_t time_at = 0;
        uint64_t used = 0;                 // the last datagram's number: the least recently used goes
        UsmKeys keys;
    };

    struct SnmpReceiverState {
        net::udp::socket socket;
        std::vector<std::string> communities;   // plain: the program's communities, its configuration (DESIGN 886)
        // rules-lint: ok zeroed by close(): trap_receiver::close() closes the gate, whose wipe() clears every user's Ku
        // and own keys (a call the lint does not follow; NetCloseSecrets_Tests.TrapReceiverCloseLetsTheKeysGo)
        std::vector<SnmpReceiverUser> users;   // plain: the program's users, its configuration (DESIGN 886)
        // plain: the engine id, at most 32 bytes (RFC 3411) (DESIGN 886)
        std::vector<uint8_t> engine_id;    // this receiver's (informs)
        int64_t start_ns = 0;              // its engine time's origin
        async::channel<notification> queue;
        size_t capacity = 1024;

        std::mutex lock;                   // senders
        // rules-lint: ok zeroed by close(): the gate's wipe() clears every sender's localized keys under lock (a call the
        // lint does not follow; NetCloseSecrets_Tests.TrapReceiverCloseLetsTheKeysGo)
        std::vector<SnmpSenderEngine> senders;   // plain: the senders' engines met, at most SnmpReceiverEngines (1024) (DESIGN 886)
        uint64_t datagrams = 0;

        std::atomic<uint64_t> dropped = {0};
        std::atomic<bool> closed = {false};

        // The uses of the keys (the users' Ku and own keys, the senders'
        // localized keys), published per thread: each one a datagram read
        // (reader_take), synchronous; close() ends the receiver's work with
        // them (RULES 3.17, DESIGN 1101's form)
        crypto::detail::ThreadGate gate;

        // The keys zeroed: by close() or by the last datagram's read running
        // beside it; the users' names and levels stay
        void wipe() noexcept {
            for (SnmpReceiverUser& u : users) {
                u.auth_ku = crypto::secret_bytes();
                u.priv_ku = crypto::secret_bytes();
                u.own.auth_key = crypto::secret_bytes();
                u.own.priv_key = crypto::secret_bytes();
            }
            std::lock_guard<std::mutex> g(lock);
            for (SnmpSenderEngine& e : senders) {
                e.keys.auth_key = crypto::secret_bytes();
                e.keys.priv_key = crypto::secret_bytes();
            }
        }
        // No word of the reader task: it holds this state weakly (read_all,
        // notification.cpp), so a receiver the program dropped is collected

        explicit SnmpReceiverState(size_t queue_size)
        : queue(queue_size ? queue_size : 1), capacity(queue_size ? queue_size : 1) {
        }
    };

    // The reading of one datagram: a notification taken (true, in `out`), an answer to send back (an inform's
    // Response, a Report) in `reply`
    SGCL_API bool snmp_receive(SnmpReceiverState& st, const uint8_t* in, size_t n, const endpoint& from, notification& out, std::vector<uint8_t>& reply);

    // A notification sent from an engine: sysUpTime.0 the engine's uptime from `start_ns`
    SGCL_API async::task<expected<void, io::error>> snmp_notify_from(string target, oid trap, vector<variable> variables, notify_options o, std::vector<uint8_t> engine_id,
                                                                     uint32_t boots, int64_t start_ns) noexcept;

    // The process's start (sysUpTime.0 of a notification sent outside an agent)
    SGCL_API int64_t snmp_process_start() noexcept;

    // The SGCL Project's IANA Private Enterprise Number, the last arc of
    // encoding::sgcl_arc (DESIGN 983), and the format octet of an engine id
    // of administratively assigned octets (RFC 3411 §5: 5)
    inline constexpr uint32_t EngineEnterprise = 67295;
    inline constexpr uint8_t EngineIdOctets = 5;

    // RFC 3411 §5's SnmpEngineID: 80 01 06 DF (the first bit set, enterprise
    // 67295), format 5 (octets), 8 random bytes; 13 bytes
    SGCL_API std::vector<uint8_t> snmp_random_engine_id();
}

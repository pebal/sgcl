//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the pieces of the DNS UPDATE
// client (src/net/dns_update.cpp) the tests and the fuzz harness reach — the
// message of an update and the reading of an answer
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/tsig.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::detail {
    // The update's message (RFC 2136 §2), unsigned; EINVAL for a record
    // that does not read, a name outside the zone, a prerequisite both with
    // and without data for one name and type
    SGCL_API expected<std::vector<uint8_t>, io::error> update_message(const dns::update& u, const DnsName& zone, uint16_t id);

    // What an answer came to: done (with the outcome), or to be waited past
    // (over UDP: not ours, or a TSIG that does not verify, RFC 8945 §5.4)
    struct UpdateReply {
        bool done = false;
        expected<void, io::error> outcome;
        bool truncated = false;
        std::string unverified;   // an unauthenticated TSIG error seen (BADKEY, BADSIG): reported at the timeout
    };

    SGCL_API UpdateReply update_read(const uint8_t* m, size_t n, uint16_t id, const tracked_ptr<TsigKeyState>& key, const uint8_t* request_mac,
                                     size_t request_mac_size);

    // The tests' hook (tests/net/dns_update.cpp): called with the UDP socket of an update just before its message
    // is sent (a stop that closes the socket first is put in that place)
    SGCL_API extern constinit std::atomic<void (*)(const udp::socket&)> update_send_test_hook;

    // ... and once the UDP exchange has ended (its answer read, or failed), before the socket is closed (a stop
    // that comes after the answer is put in that place)
    SGCL_API extern constinit std::atomic<void (*)(const udp::socket&)> update_answered_test_hook;
}

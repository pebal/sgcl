//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ntp.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>

#include <sgcl/net/ntp.h>
#include <src/net/detail/place_table.h>
#include <deque>
#include <atomic>
#include <mutex>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::ntp {
    namespace detail {
        struct NtpServerState {
            std::mutex lock;
            vector<net::udp::socket> sockets;
            vector<net::listener> listeners;        // the NTS key exchanges'
            std::atomic<bool> closed = {false};
            std::atomic<uint64_t> answered = {0};
            std::atomic<uint64_t> key_exchanges = {0};
            // The key exchanges' sessions in progress (max_connections,
            // DESIGN 1465): checked and taken at the accept in one
            // compare-exchange (ke_take_place, src/net/ntp_nts.cpp), so that
            // the server's accept loops (one per listener) never together
            // pass the limit and connections() never reads past it; given
            // back at the session's end
            std::atomic<size_t> ke_sessions = {0};
            net::detail::PlaceTable<ip_address> ke_addresses;   // plain: a row lives while its address holds a session, freed with the last, never left to the sweep (PlaceTable); under lock

            bool enter_address(const ip_address& a, size_t cap) {
                std::lock_guard<std::mutex> g(lock);
                return ke_addresses.enter(a, cap);
            }

            void leave_address(const ip_address& a) noexcept {
                std::lock_guard<std::mutex> g(lock);
                ke_addresses.leave(a);
            }
        };

        // An NTS client's keys and cookies (RFC 8915 §5.7): those of its last
        // key exchange; a query takes one cookie under the lock and puts back
        // the answer's
        struct NtpClientState {
            string server;                           // as given ("host[:port]")
            options o;
            std::mutex m;
            uint64_t generation = 0;                 // the key exchange the keys and cookies are of
            uint16_t aead = 0;                       // 0: no exchange yet
            uint8_t c2s[32] = {};                    // the exchange's keys (key_size bytes of each)
            uint8_t s2c[32] = {};
            size_t key_size = 0;
            // plain: at most NtsCookiesHeld (8) cookies of the server's, each under 1 KB (DESIGN 886)
            std::deque<std::string> cookies;         // at most NtsCookiesHeld
            string ntp_host;                         // where the NTP queries go: record 6, else the KE's host
            uint16_t ntp_port = 123;
            // RFC 8915 §4.2: key exchanges retried after errors spaced out
            uint32_t ke_retries = 0;                 // the retries since an exchange whose keys got an answer
            bool ke_unconfirmed = false;             // the last exchange made keys no answer has come with yet
            time_point ke_last;                      // the last exchange's start

            SGCL_API ~NtpClientState();
        };

        // NTS (src/net/ntp_nts.cpp): the key exchange of the client's server, a query of the client, and
        // query()'s one query with options::nts (a client of its own); the key exchange's serve
        SGCL_API async::task<expected<void, io::error>> nts_key_exchange(tracked_ptr<NtpClientState> st) noexcept;
        SGCL_API async::task<expected<response, io::error>> nts_query(tracked_ptr<NtpClientState> st) noexcept;
        SGCL_API async::task<expected<response, io::error>> nts_query_once(string server, options o) noexcept;
        SGCL_API async::task<expected<void, io::error>> ntp_serve_ke(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::listener l) noexcept;
    }
}

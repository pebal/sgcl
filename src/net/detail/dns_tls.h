//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/mutex.h>
#include <sgcl/core/map.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/crypto/x509.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>

// DNS over TLS (RFC 7858, RFC 8310), the stub resolver's transport for a
// server "tls://...", there in every program that includes tls.h: tls.h's
// dns_tls_link links dns_tls.cpp in, whose constant dns_tls_exchange takes
// the place of the resolver's null one (net/detail/dns_resolver.h; Windows:
// tls.h calls install_dns_tls), so that dns.h itself needs no TLS.
//
// A server's connection is kept and shared by every lookup that asks it
// (RFC 7858 §3.4): the queries are written one after another, each framed
// by its length as over TCP (RFC 1035 §4.2.2), each with an id of its own
// among those in flight, and the answers are taken in whatever order they
// come (RFC 7766 §6.2.1.1). No task reads the connection for them: one of
// the queries waiting at a time holds the reader's role (a token in a
// channel), reads the frames that come and hands each to the query of its
// id, and gives the role back once its own answer is there, so that a
// lookup alone on the connection reads its answer itself, with no task in
// between. A connection idle for DotIdle is closed; one that fails, a
// frame cut short or a read that timed out inside a frame among it, fails
// the queries in flight, and the next query makes a new one, resuming the
// TLS session of the last (the slot's session cache: a cache per server,
// name, pins, roots and profile, so that a session made under one profile
// is never resumed under another — net-dns 2 of the audit). A query is
// padded to a multiple of 128 bytes (RFC 8467 §4.1) and offers "dot" by
// ALPN (RFC 8310 §7.1).
//
// Strict (the default, RFC 8310 §6): the server's chain verified against
// the roots (the system's, or the options' PEM) for the server's name (the
// name given, else the host of the address: an address is checked as one),
// or, with pins, its key checked against them instead (§4.2 of RFC 7858):
// the SHA-256 of the leaf's SubjectPublicKeyInfo matches one, the leaf
// being the key the handshake proved (its CertificateVerify, TLS 1.2's
// ServerKeyExchange, or the session of a handshake that did); a pin of another
// certificate of the chain holds only when the chain verifies against the
// roots for the name and that certificate is in the chain verification
// built (RFC 7858 §4.2: the pinned key in the validated chain), never for
// a certificate the server merely sent along (net-dns 1 of the audit: a
// chain [an attacker's leaf, the pinned certificate] passed). A failure is
// the server's, and the next server is asked. Opportunistic (RFC 8310 §5):
// neither is required, and a server that cannot be reached over TLS at all
// is asked in clear text on port 53 when its host is an address.
namespace sgcl::inline v1::net::detail {
    inline constexpr duration DotIdle = std::chrono::seconds(10);

    // The port of the opportunistic profile's clear text: 53, another in
    // the tests alone (a port below 1024 is the system's). The library's
    // (dns_tls.cpp), one per process when it is shared
    SGCL_API std::atomic<uint16_t>& dot_clear_port() noexcept;

    // A query waiting for its answer: the answer's bytes, and the channel
    // that says it came (true) or the connection failed (false)
    struct DotWait {
        SGCL_INLINE_HOT DotWait() noexcept
        : done(1) {
        }

        vector<byte> answer;
        async::detail::ChannelState<bool> done;
    };

    // One connection to a server and the queries in flight on it
    struct DotConn {
        SGCL_INLINE_HOT DotConn() noexcept
        : role(1) {
            // rules-lint: ok E7: a try_send on a channel just made, with nobody to wake: no start of the workers
            role.try_send(true);
        }

        net::connection c;
        async::mutex writing;                       // one query's bytes at a time
        async::detail::ChannelState<bool> role;     // the reader's role: its token here while nobody reads
        std::mutex m;                               // guards the rest
        map<uint16_t, tracked_ptr<DotWait>> waiting;
        time_point used;                            // the last query written or answer read
        bool dead = false;

        // The query's id: random, none of those in flight; nullopt when the
        // connection has failed
        SGCL_API optional<uint16_t> enter(const tracked_ptr<DotWait>& w) noexcept;

        void leave(uint16_t id) noexcept {
            std::lock_guard lock(m);
            waiting.erase(id);
        }

        tracked_ptr<DotWait> take(uint16_t id) noexcept {
            std::lock_guard lock(m);
            auto it = waiting.find(id);
            if (it == waiting.end()) {
                return nullptr;
            }
            tracked_ptr<DotWait> w = it->second;
            waiting.erase(it);
            used = sgcl::clock::now();
            return w;
        }

        // Failed: every query in flight told so, the connection closed
        void fail() noexcept {
            vector<tracked_ptr<DotWait>> told;
            {
                std::lock_guard lock(m);
                if (dead) {
                    return;
                }
                dead = true;
                for (auto& [id, w] : waiting) {
                    told.push_back(w);
                }
                waiting.clear();
            }
            // the queries told quietly (DESIGN 1130): noexcept, and a wake
            // where the workers cannot start would end the program at the
            // first and leave the rest untold; their tasks are queued for
            // the workers' next start
            async::detail::QuietWakes quiet;
            for (auto& w : told) {
                w->done.try_send(false);
            }
            (void)c.close();
        }

        bool alive() noexcept {
            std::lock_guard lock(m);
            return !dead;
        }

        // Idle past DotIdle, with nothing in flight: closed (true)
        bool close_if_idle() noexcept {
            {
                std::lock_guard lock(m);
                if (dead) {
                    return true;
                }
                if (!waiting.empty() || sgcl::clock::now() - used < DotIdle) {
                    return false;
                }
            }
            fail();
            return true;
        }
    };

    // A server's slot in the pool: its connection, the lock that lets one
    // query at a time make a new one, and the TLS sessions of its
    // connections (its own: the slot is of one dot_key, one profile)
    struct DotSlot {
        async::mutex connecting;
        std::mutex m;
        tracked_ptr<DotConn> conn;
        tls::session_cache sessions = tls::session_cache(4);   // one server: as many as a cache keeps of one
    };

    struct DotPool {
        std::mutex m;
        map<string, tracked_ptr<DotSlot>> slots;

        SGCL_API tracked_ptr<DotSlot> slot(const string& key) noexcept;
    };

    inline DotPool& dot_pool() noexcept {
        static root_ptr<DotPool>* pool = new root_ptr<DotPool>(make_tracked<DotPool>());   // never destroyed
        return **pool;
    }

    // What tells one connection from another (and one slot's sessions
    // from another's): the server, the name and pins it is checked for,
    // the profile, the roots (by the SHA-256 of their PEM: a key of a few
    // bytes, not the PEM); each part with its length before it, so that no
    // part runs into the next
    SGCL_API string dot_key(const DnsSettings& s, const DnsServerSpec& spec) noexcept;

    // What one read of the reader's role came to: a frame handed to the
    // query of its id (or dropped, nobody's), the deadline passed before a
    // byte of a frame, or the connection's end: closed, failed, a frame
    // shorter than a message or cut short, a deadline inside a frame
    enum class DotRead : uint8_t {
        frame,
        timeout,
        failed
    };

    SGCL_API async::task<DotRead> dot_read_one(tracked_ptr<DotConn> conn, tracked_ptr<array<byte, 2>> head) noexcept;

    // The frames of a connection read until it ends, each handed to its
    // query, the connection failed after: the reader's role held for good
    // (the fuzz harness's way to read a stream whole)
    SGCL_API async::task<void> dot_read(tracked_ptr<DotConn> conn) noexcept;

    // The idle timer: the connection closed once nothing has used it for
    // DotIdle
    SGCL_API async::task<void> dot_idle(tracked_ptr<DotConn> conn) noexcept;

    // The settings' TLS config for a server, its sessions the slot's
    SGCL_API tls::config dot_config(const DnsSettings& s, const DnsServerSpec& spec, duration handshake, const tls::session_cache& sessions) noexcept;

    // Whether the certificate's key is one of the pins
    SGCL_API bool dot_pin_matches(const crypto::x509::certificate& cert, const DnsServerSpec& spec) noexcept;

    // Whether the server's key is pinned (RFC 7858 §4.2): the leaf's, which
    // the handshake proved the server holds (its CertificateVerify, or the
    // session of a handshake of this slot that did); else a certificate of
    // the chain verification builds against the roots for the server's
    // name (the system's, or the options' PEM), the leaf excluded. The other
    // certificates the server sends prove nothing: anyone can send the
    // pinned certificate after a leaf of its own (not noexcept: the system's
    // roots are read at the first verification that needs them)
    SGCL_API bool dot_pinned(const net::connection& c, const DnsSettings& s, const DnsServerSpec& spec);

    // A server's connection: the live one, or a new one made by one query
    // while the others wait for it. The error of a failed one, and whether
    // TLS itself could not be had (refused, unreachable, timed out: the
    // opportunistic fallback's case) rather than the server refused
    struct DotDial {
        tracked_ptr<DotConn> conn;
        optional<io::error> error;
        bool unreachable = false;
    };

    SGCL_API async::task<DotDial> dot_connection(tracked_ptr<DnsContext> ctx, size_t i, time_point deadline) noexcept;

    // One query over the server's connection: written, its answer waited
    // for until the deadline or the lookup's stop. A connection found dead
    // as the query is written is made again once
    SGCL_API async::task<DnsAnswer> dot_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept;
}

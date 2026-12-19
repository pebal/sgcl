//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/park.h>

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <src/net/detail/sockaddr.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <netdb.h>
#include <string_view>
#include <sys/socket.h>

// The system's resolver (getaddrinfo, getnameinfo) under net::dns::lookup
// and reverse_lookup and under every dial and bind of a name; the sockets
// (socket.h) use it from here, below the dns class, which is above them
// (its records go over net::udp and net::tcp)
namespace sgcl::inline v1::net {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // A simulated network installed (simulated_network.h): the names
        // are its hosts' while one is, answered at once; null when none is
        SGCL_API extern constinit std::atomic<expected<vector<ip_address>, io::error> (*)(const string& host)> sim_lookup;

        // no_deadline_at_max: in connection.h (the inline dials and reads use it)

        // Whether the C library reads the host as a number (AI_NUMERICHOST:
        // inet_aton's forms, "127.1", "0x7f.1", "010.0.0.1", "2130706433").
        // Asked only of a host ip_address::parse refused, so a yes is a
        // number the strict parser refuses (audit net-conn 2): the libraries
        // read it differently (glibc's "010.0.0.1" is 8.0.0.1, macOS's
        // 10.0.0.1), and a program that checks the text as a name would
        // connect to an address it never saw
        inline bool numeric_to_libc(const string& host) noexcept {
            addrinfo hints = {};
            hints.ai_flags = AI_NUMERICHOST;
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* list = nullptr;
            if (::getaddrinfo(host.c_str(), nullptr, &hints, &list) != 0) {
                return false;
            }
            ::freeaddrinfo(list);
            return true;
        }

        // getaddrinfo, on the calling thread: the addresses in the
        // resolver's order (RFC 6724 on the systems that sort), each once;
        // a number of the C library's that the strict parser refuses is
        // errc::invalid_address, never looked up (numeric_to_libc)
        inline expected<vector<ip_address>, io::error> resolve(const string& host) noexcept {
            if (std::string_view(host.data(), host.size()).find('\0') != std::string_view::npos) {
                return io::detail::fail(net_error(errc::host_not_found, "lookup", host));   // c_str() would cut the name short and resolve another
            }
            if (numeric_to_libc(host)) {
                return io::detail::fail(net_error(errc::invalid_address, "lookup", host));
            }
            addrinfo hints = {};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;   // one entry per address, not one per socket type
            addrinfo* list = nullptr;
            int rc, saved;
            sgcl::detail::parked([&] {   // waits for the system's resolver, seconds at worst: parked (DESIGN 598)
                rc = ::getaddrinfo(host.c_str(), nullptr, &hints, &list);
                saved = errno;
            });
            if (rc != 0) {
                return io::detail::fail(lookup_error(rc, saved, "lookup", host));
            }
            vector<ip_address> out;
            for (addrinfo* p = list; p; p = p->ai_next) {
                if (p->ai_family != AF_INET && p->ai_family != AF_INET6) {
                    continue;
                }
                auto a = from_sockaddr(p->ai_addr).address();
                if (std::find(out.begin(), out.end(), a) == out.end()) {
                    out.push_back(a);
                }
            }
            ::freeaddrinfo(list);
            if (out.empty()) {
                return io::detail::fail(net_error(errc::host_not_found, "lookup", host));
            }
            return out;
        }

        // What the pool runs: nothing when the stop came or the deadline
        // passed while the job waited for a thread, so that a burst of
        // lookups given up does not hold the pool in getaddrinfo (a call
        // already inside it cannot be stopped, and finishes on its own)
        SGCL_INLINE_HOT optional<io::error> given_up(const async::stop_token& stop, time_point deadline, const string& what) noexcept {
            if (stop.stop_requested()) {
                return system_error(ECANCELED, "lookup", what);
            }
            if (deadline != time_point() && sgcl::clock::now() >= deadline) {
                return system_error(ETIMEDOUT, "lookup", what);
            }
            return nullopt;
        }

        SGCL_INLINE_HOT expected<vector<ip_address>, io::error> resolve_unless_given_up(const string& host, const async::stop_token& stop, time_point deadline) noexcept {
            if (auto e = given_up(stop, deadline, host)) {
                return io::detail::fail(*e);
            }
            return resolve(host);
        }

        // getnameinfo: the name of the address, as the system has it
        SGCL_API expected<vector<string>, io::error> resolve_name(const ip_address& address) noexcept;

        // A job of the blocking pool awaited until it is done, the token
        // is stopped or the deadline passes, whichever comes first: the
        // job's result, ECANCELED or ETIMEDOUT. The job itself runs on to
        // its end (a thread in getaddrinfo cannot be stopped), and its
        // result is dropped.
        template<class T>
        async::task<expected<T, io::error>> await_job(async::blocking_task<expected<T, io::error>> job, async::stop_token stop, time_point deadline, string what) noexcept {
            deadline = no_deadline_at_max(deadline);
            if (!stop.stop_possible() && deadline == time_point()) {
                co_return co_await job;
            }
            async::stop_source never;   // a token for the select when the caller has none
            async::stop_token token = stop.stop_possible() ? stop : never.token();
            bool stopped = false, timed = false;
            if (deadline == time_point()) {
                co_await sgcl::async::select(job.on_done([] {}), token.on_stop([&] { stopped = true; }));
            } else {
                co_await sgcl::async::select(job.on_done([] {}), token.on_stop([&] { stopped = true; }), sgcl::async::timeout(deadline, [&] { timed = true; }));
            }
            if (stopped || stop.stop_requested()) {   // the stop wins over a result that came with it
                co_return io::detail::fail(system_error(ECANCELED, "lookup", what));
            }
            if (!job.done()) {
                co_return io::detail::fail(system_error(ETIMEDOUT, "lookup", what));
            }
            (void)timed;
            co_return co_await job;
        }

        // The addresses of a host on this thread: a number at once, the
        // empty name not found, a name through getaddrinfo
        SGCL_API expected<vector<ip_address>, io::error> lookup_now(std::string_view host) noexcept;

        // The addresses of a host, the stop and the deadline of a caller
        // (a dial) applied; a numeric host answered at once, without the pool
        SGCL_API async::task<expected<vector<ip_address>, io::error>> lookup_until(string host, async::stop_token stop, time_point deadline) noexcept;
    }

}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/system_resolver.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/sockaddr.h>
#include <src/net/detail/system_resolver.h>

#include <atomic>
#include <cerrno>
#include <string_view>

namespace sgcl::inline v1::net {
    namespace detail {
        constinit std::atomic<expected<vector<ip_address>, io::error> (*)(const string& host)> sim_lookup = {nullptr};
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        expected<vector<string>, io::error> resolve_name(const ip_address& address) noexcept {
            SockAddr sa;   // the empty address is none, not "::" asked of the resolver
            if (!address.is_valid() || !to_sockaddr(endpoint(address, 0), address.is_v4() ? AF_INET : AF_INET6, sa)) {
                return io::detail::fail(net_error(errc::invalid_address, "lookup", address.to_string()));
            }
            char host[NI_MAXHOST];
            int rc, saved;
            sgcl::detail::parked([&] {   // waits for the system's resolver: parked (DESIGN 598)
                rc = ::getnameinfo(sa.get(), sa.size, host, sizeof(host), nullptr, 0, NI_NAMEREQD);
                saved = errno;
            });
            if (rc != 0) {
                return io::detail::fail(lookup_error(rc, saved, "lookup", address.to_string()));
            }
            vector<string> out;
            out.push_back(string(host));
            return out;
        }

        expected<vector<ip_address>, io::error> lookup_now(std::string_view host) noexcept {
            if (auto a = detail::IpText::parse(host)) {   // a number: no error made for a name, no string made of it
                vector<ip_address> one;
                one.push_back(*a);
                return one;
            }
            if (host.empty()) {
                return io::detail::fail(net_error(errc::host_not_found, "lookup", string()));
            }
            // a name: the system's resolver (or the simulation's) is asked
            // with a string of it, which its errors keep, beside a call
            // that takes far longer than the copy
            const string name(host);
            if (auto sim = sim_lookup.load(std::memory_order_acquire)) [[unlikely]] {
                if (numeric_to_libc(name)) {   // refused under the simulation too
                    return io::detail::fail(net_error(errc::invalid_address, "lookup", name));
                }
                return sim(name);
            }
            return resolve(name);
        }

        async::task<expected<vector<ip_address>, io::error>> lookup_until(string host, async::stop_token stop, time_point deadline) noexcept {
            if (auto a = detail::IpText::parse(detail::IpText::view(host))) {   // a number: no error made for a name
                vector<ip_address> one;
                one.push_back(*a);
                co_return one;
            }
            if (host.empty()) {
                co_return io::detail::fail(net_error(errc::host_not_found, "lookup", host));
            }
            if (auto sim = sim_lookup.load(std::memory_order_acquire)) [[unlikely]] {
                if (numeric_to_libc(host)) {   // refused under the simulation too
                    co_return io::detail::fail(net_error(errc::invalid_address, "lookup", host));
                }
                co_return sim(host);
            }
            deadline = no_deadline_at_max(deadline);
            if (auto e = given_up(stop, deadline, host)) {
                co_return io::detail::fail(*e);
            }
            co_return co_await await_job(sgcl::async::spawn_blocking([host, stop, deadline] { return resolve_unless_given_up(host, stop, deadline); }), stop, deadline, host);
        }
    }
}

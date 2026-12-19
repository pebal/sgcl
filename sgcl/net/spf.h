//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>

// The Sender Policy Framework (RFC 7208): whether a domain lets a host
// send its mail, read from the domain's "v=spf1" record — every mechanism
// (all, include, a, mx, ptr, ip4, ip6, exists) and modifier (redirect,
// exp), the macros with their transformers, the limits of §4.6.4 (ten
// terms that ask DNS, two void lookups, ten MX and PTR names)
namespace sgcl::inline v1::net::spf {
    // A check's result as RFC 7208 §2.6 names it
    enum class status : uint8_t {
        none,        // no record, or no domain to check
        neutral,     // the domain says nothing of the host ("?", or no term matched)
        pass,        // the host may send for the domain
        fail,        // it may not ("-")
        softfail,    // probably not ("~")
        temperror,   // DNS failed for now
        permerror    // the record cannot be read, or past a limit
    };

    // "pass", "softfail", ... as Received-SPF and Authentication-Results write it
    SGCL_API string to_string(status s) noexcept;

    // A check's outcome: the status, the domain checked (the sender's, or
    // HELO's for the null sender), the term that decided it ("ip4:192.0.2.0/24",
    // "-all"; "default" when none did), exp='s explanation of a fail, why
    // a temperror or permerror came, and the terms that asked DNS
    struct result {
        spf::status status = spf::status::none;
        string domain;
        string mechanism;
        string explanation;
        string reason;
        size_t lookups = 0;
    };

    // How a check asks and what it allows: the resolver (the module's own;
    // servers empty: /etc/resolv.conf's), the time the whole check may take
    // (§4.6.4: at least 20 seconds), the terms that ask DNS and the void
    // lookups past which it is permerror, and the receiving host's name for
    // %{r} of an explanation
    struct options {
        net::dns::options dns;
        duration timeout = 20 * second;
        size_t max_lookups = 10;
        size_t max_void_lookups = 2;
        string receiver;
    };

    // What a check is asked by name, in the order of the positional
    // check(): the client's address, the sender (MAIL FROM), the HELO name
    struct query {
        ip_address client;
        string sender;
        string helo;
    };

    namespace detail {
        using namespace sgcl::net::detail;

        SGCL_API async::task<spf::result> spf_check(ip_address client, string sender, string helo, spf::options o);
    }

    // check_host() for a message's sender: the domain of the sender
    // ("user@example.com"; the null sender "" takes postmaster@ of the
    // HELO name, §2.4), the client's address, the HELO name for %{h}. To
    // check HELO itself (§2.3), give the HELO name as the sender too. A
    // check never fails: what went wrong is its status and reason
    // `check(...)` on this thread, `co_await async_check(...)` in a task
    inline result check(const ip_address& client, const string& sender, const string& helo, const options& o = {}) {
        return detail::spf_check(client, sender, helo, o).wait();
    }

    SGCL_API async::task<result> async_check(ip_address client, string sender, string helo, options o = {}) noexcept;

    // check() with the query named:
    // check({.client = …, .sender = …, .helo = …})
    inline result check(const query& q, const options& o = {}) {
        return detail::spf_check(q.client, q.sender, q.helo, o).wait();
    }

    SGCL_API async::task<result> async_check(query q, options o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::spf::result) == 48);
    static_assert(alignof(sgcl::net::spf::result) == 8);
    static_assert(sizeof(sgcl::net::spf::options) == 104);
    static_assert(alignof(sgcl::net::spf::options) == 8);
    static_assert(sizeof(sgcl::net::spf::query) == 48);
    static_assert(alignof(sgcl::net::spf::query) == 8);
}
#endif
// ABI layout end

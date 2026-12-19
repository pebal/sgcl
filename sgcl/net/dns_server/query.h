//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/settings.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

namespace sgcl::inline v1::net {
    // A query as a hook of a name_server sees it: the question, who asked
    // and how. A value of fields, made only when a hook is set
    struct dns::query {
        string name;                                     // the question's name, absolute, lowercased ("app.example.com.")
        dns::type type = dns::type::a;
        ip_address client;                               // the peer's address; with use_client_subnet, the EDNS Client Subnet's
        optional<ip_network> client_subnet;              // the EDNS Client Subnet the query carried (RFC 7871), as sent
        dns::transport transport = dns::transport::udp;
        bool recursion_desired = false;                  // RD
        bool dnssec_ok = false;                          // DO
        string server_name;                              // TLS's SNI over DoT and DoH; empty otherwise
        string path;                                     // DoH: the request's path ("/dns-query/kids"); empty otherwise
    };

    // dns::answer is defined in sgcl/net/dns.h (dns::ask returns it)
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns::query) == 104);
    static_assert(alignof(sgcl::net::dns::query) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/net/dns.h>
#include <sgcl/core/string.h>

namespace sgcl::inline v1::net {
    // dns::record is defined in sgcl/net/dns.h (DNSSEC and UPDATE take it there)

    // "A", "NSEC3PARAM", "TYPE65280"
    SGCL_API string to_string(dns::type t);

    // "NOERROR", "NXDOMAIN", ..., "RCODE11"; drop: "DROP"
    SGCL_API string to_string(dns::rcode r);

    // "udp", "tcp", "tls", "https"
    SGCL_API string to_string(dns::transport t);
}


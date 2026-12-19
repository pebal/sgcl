//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/dmarc.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>

#include <sgcl/net/dmarc.h>
#include <string>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::dmarc {
    namespace detail {

        SGCL_API bool dmarc_policy(std::string_view v, policy& out) noexcept;

        SGCL_API vector<string> dmarc_list(std::string_view v, char sep);
    }
    namespace detail {
        // The records of a name that start with v=DMARC1: 0, 1 or more
        enum class DmarcFound : uint8_t { none, one, many, error };

        SGCL_API async::task<DmarcFound> dmarc_fetch(string name, net::dns::options o, string* text);

        struct DmarcDiscovery {
            DmarcFound found = DmarcFound::none;
            string domain;
            string text;
        };

        // §6.6.3: the domain's own record, else its organizational domain's
        SGCL_API async::task<DmarcDiscovery> dmarc_discover(std::string domain, net::dns::options o);

        SGCL_API bool dmarc_aligned(std::string_view id, std::string_view from, bool strict);

        // RFC 9091 §4.1: a name with no A, AAAA or MX that the DNS says
        // does not exist (NXDOMAIN of all three)
        SGCL_API async::task<bool> dmarc_nonexistent(std::string domain, net::dns::options o);
    }
}

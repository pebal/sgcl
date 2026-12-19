//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/spf.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>

#include <sgcl/net/spf.h>
#include <src/net/detail/dns_resolver.h>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::spf {
    namespace detail {

        struct SpfState {
            ip_address ip;
            std::string sender;   // plain: a name of the check (an address of at most 254 bytes, RFC 5321) (DESIGN 886)
            std::string local;   // plain: a name of the check (a local part of at most 64 bytes, RFC 5321) (DESIGN 886)
            std::string sender_domain;   // plain: a name of the check (a domain of at most 255 bytes) (DESIGN 886)
            std::string helo;   // plain: a name of the check (the HELO domain, at most 255 bytes) (DESIGN 886)
            std::string receiver;   // plain: a name of the check (the receiver's domain, at most 255 bytes) (DESIGN 886)
            DnsSettings settings;
            size_t lookups = 0;
            size_t voids = 0;
            size_t max_lookups = 10;
            size_t max_voids = 2;
            time_point deadline;
            int64_t now = 0;
            bool timed_out = false;
        };

        struct SpfOutcome {
            spf::status status = spf::status::neutral;
            std::string mechanism;
            std::string explanation;
            std::string reason;
        };

        enum class SpfKind : uint8_t { all, include, a, mx, ptr, ip4, ip6, exists };

        struct SpfTerm {
            char qualifier = '+';
            SpfKind kind = SpfKind::all;
            std::string domain;      // a macro string; empty: the current domain
            ip_address address;      // ip4, ip6
            int cidr4 = 32;
            int cidr6 = 128;
            std::string text;        // the term as written
        };

        struct SpfRecord {
            vector<SpfTerm> terms;
            std::string redirect;
            std::string exp;
            bool has_redirect = false;
            bool has_exp = false;
            bool has_all = false;
        };

        SGCL_INLINE_HOT constexpr bool spf_alpha(char c) noexcept {
            return unsigned((c | 0x20) - 'a') < 26u;
        }

        SGCL_INLINE_HOT constexpr bool spf_digit(char c) noexcept {
            return unsigned(c - '0') < 10u;
        }

        // A macro string's syntax (§7.1), letters c, r, t only where exp allows them
        SGCL_API bool spf_macro_valid(std::string_view s, bool exp) noexcept;

        // A domain-spec (§8.1): a macro string ending in a macro or in a
        // top label that is not all digits
        SGCL_API bool spf_domain_spec_valid(std::string_view s) noexcept;

        SGCL_API bool spf_cidr(std::string_view s, int max, int& out) noexcept;

        // "[domain-spec][/cidr4][//cidr6]" after a, mx
        SGCL_API bool spf_dual(std::string_view rest, SpfTerm& t) noexcept;

        // A record (§4.6.1, §12) into terms; false for any syntax error
        SGCL_API bool spf_parse(std::string_view text, SpfRecord& rec);

        // The address as %{i} writes it: IPv4's four numbers, IPv6's 32
        // nibbles split by dots
        SGCL_API std::string spf_ip_dotted(const ip_address& ip);

        // §7.3: a value split by its delimiters, reversed with "r", its
        // last n parts joined by "."
        SGCL_API std::string spf_transform(std::string_view value, size_t n, bool reverse, std::string_view delimiters);

        SGCL_API std::string spf_url_escape(std::string_view s);

        // A query of the check: never past its deadline (the settings carry
        // it, so that a server that does not answer takes the time left
        // and no more), never by multicast DNS (the settings' multicast is
        // off: the names are the sender's)
        SGCL_API async::task<DnsAnswer> spf_query(tracked_ptr<SpfState> st, std::string name, uint16_t type);

        // %{p} (§7.3): a name of the address's PTR whose A or AAAA holds
        // the address, the current domain's or one under it first;
        // "unknown" for none
        SGCL_API async::task<std::string> spf_validated_name(tracked_ptr<SpfState> st, std::string domain);

        // §7: a macro string expanded; false for a letter past its place
        SGCL_API async::task<bool> spf_expand(tracked_ptr<SpfState> st, std::string domain, std::string spec, bool exp, std::string* out);

        SGCL_API bool spf_in(const ip_address& ip, const uint8_t* address, uint8_t size, int cidr4, int cidr6);

        SGCL_API SpfOutcome spf_error(spf::status s, std::string why);

        // A query that did not answer as a check needs: temperror for a
        // DNS failure; a void lookup counted, permerror past the limit
        SGCL_API bool spf_void(SpfState& st, const DnsAnswer& a, SpfOutcome& err);

        SGCL_API status spf_qualified(char q) noexcept;

        // check_host() of §4: the record of the domain read and evaluated
        SGCL_API async::task<SpfOutcome> spf_check_host(tracked_ptr<SpfState> st, std::string domain, bool top);
    }
}

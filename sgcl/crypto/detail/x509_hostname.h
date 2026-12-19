//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <string>
#include <string_view>

// The names of X.509 as text: a host name matched against a certificate's
// dNSNames (RFC 6125 §6.4), the check of a dNSName, a mailbox (RFC 2821
// §4.1.2, as RFC 5280 §4.2.1.6 has an rfc822Name) and the host of a URI,
// and the suffix match of name constraints (RFC 5280 §4.2.1.10, with the
// leading period of errata 5997). The rules are Go's crypto/x509, which the
// tests hold this against: ASCII case folding only, a wildcard only as the
// whole leftmost label and only in the certificate, never across labels.
// Nothing here parses an IP address: an address is compared as bytes
// (x509.h); the one question asked of a text is whether it is written as
// an IPv4 address, so that such a text is never matched as a DNS name.
namespace sgcl::inline v1::crypto::detail::x509_names {
    SGCL_INLINE_HOT char lower(char c) noexcept {
        return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c;
    }

    SGCL_API std::string to_lower(std::string_view s) noexcept;

    SGCL_API bool equal_fold(std::string_view a, std::string_view b) noexcept;

    // Whether s is a host name RFC 6125 §2.2 lets be matched, with Go's
    // leniency: labels of letters, digits, '-' (not first) and '_', none
    // empty; a pattern may have "*" as its whole first label; an input may
    // end in one '.', which is dropped; "*" alone is neither
    SGCL_API bool valid_hostname(std::string_view s, bool pattern) noexcept;

    // A certificate's pattern against a host, both valid: label for label,
    // folded to lower case, the pattern's first label "*" standing for any
    // one label (never for none, never for two)
    SGCL_API bool match_hostname(std::string_view pattern, std::string_view host) noexcept;

    // The exact comparison for what is not a valid host name: folded, and
    // never of an empty name or "."
    SGCL_INLINE_HOT bool match_exactly(std::string_view a, std::string_view b) noexcept {
        if (a.empty() || a == "." || b.empty() || b == ".") {
            return false;
        }
        return equal_fold(a, b);
    }

    // Whether a certificate's dNSName pattern matches the host asked:
    // wildcards and the trailing dot only where both are valid host names,
    // else the exact comparison (Go's VerifyHostname)
    SGCL_INLINE_HOT bool host_matches(std::string_view pattern, std::string_view host) noexcept {
        if (valid_hostname(host, false) && valid_hostname(pattern, true)) {
            return match_hostname(pattern, host);
        }
        return match_exactly(pattern, host);
    }

    // Whether s is written as an IPv4 address: four decimal numbers of 0
    // to 255 with no leading zero, joined by '.'
    SGCL_API bool looks_like_ipv4(std::string_view s) noexcept;

    // Whether s is written as an IPv6 address, loosely: hex digits, ':'
    // and '.' (an IPv4 tail) with at least two ':'. Only to refuse such a
    // text where a domain is wanted
    SGCL_API bool looks_like_ipv6(std::string_view s) noexcept;

    // A domain of a SAN or of a constraint as Go checks it: printable
    // ASCII, no label empty, no trailing dot; a constraint may start with
    // '.', and may be empty (it matches every name)
    SGCL_API bool domain_valid(std::string_view s, bool constraint) noexcept;

    // A mailbox of RFC 2821 as Go reads an rfc822Name: a dot-atom or a
    // quoted string before '@' (backslash escapes and a space in quotes
    // allowed, as the errata argue), anything valid as a domain after it
    // with no second '@'. The local part without its quoting in local, the
    // domain in domain
    SGCL_API bool parse_mailbox(std::string_view in, std::string& local, std::string& domain) noexcept;

    // The host of a URI, "scheme://userinfo@host:port/path": host and port
    // as they are written (an IPv6 literal with its brackets), empty for a
    // URI with no authority. False for a control character, which Go's
    // url.Parse refuses
    SGCL_API bool uri_host(std::string_view uri, std::string_view& host) noexcept;

    // The host of a URI's authority without its port, folded, for name
    // constraints; false for an empty host, an IP address (a URI holding
    // one cannot be checked against a domain) or a host that is not a
    // valid domain
    SGCL_API bool uri_constraint_host(std::string_view authority, std::string& out) noexcept;

    // A host written as a fully qualified domain name in the preferred
    // syntax (RFC 1034 §3.5 as RFC 1123 §2.1 widens it): labels of 1 to 63
    // letters, digits and hyphens, no hyphen first or last, at most 253
    // characters; what RFC 5280 §4.2.1.10 asks of a URI's host under a URI
    // constraint. A percent-encoded byte (RFC 3986 §2.1), a '*', an
    // underscore, an empty label or a trailing dot makes none
    SGCL_API bool fqdn_valid(std::string_view s) noexcept;

    // Whether the constraint (a domain, maybe with a leading '.') covers
    // the name: a suffix of it at a label boundary, folded; ".example.com"
    // only names below example.com, "example.com" the name itself too;
    // "" every name
    SGCL_API bool dns_has_suffix(std::string_view constraint, std::string_view name) noexcept;

    // Whether an excluded constraint takes a wildcard name: "*.example.com"
    // is excluded by "foo.example.com", since it would match that name
    SGCL_INLINE_HOT bool excluded_wildcard(std::string_view constraint, std::string_view name) noexcept {
        if (name.empty() || name[0] != '*') {
            return false;
        }
        size_t nd = name.find('.');
        size_t cd = constraint.find('.');
        if (nd == std::string_view::npos || cd == std::string_view::npos) {
            return false;
        }
        return equal_fold(name.substr(nd), constraint.substr(cd));
    }
}

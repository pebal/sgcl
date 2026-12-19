//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The values of LDAP's operations (RFC 4511)
namespace sgcl::inline v1::net::ldap {
    namespace detail {
        SGCL_API bool ldap_iequal(std::string_view a, std::string_view b) noexcept;
    }

    // How a client protects its connection: TLS from the first byte
    // (ldaps://, port 636), StartTLS before anything else (RFC 4511 §4.14),
    // or none (a test's loopback, a unix socket); automatic is TLS for
    // ldaps:// and port 636, StartTLS for the rest
    enum class security : uint8_t { automatic, tls, starttls, none };

    // How far a search looks under its base (RFC 4511 §4.5.1.2)
    enum class scope : uint8_t {
        base = 0,      // the base entry alone
        one = 1,       // its children
        subtree = 2    // the base and everything under it
    };

    // When aliases are followed (RFC 4511 §4.5.1.3)
    enum class deref : uint8_t { never = 0, searching = 1, finding = 2, always = 3 };

    // An attribute of an entry: its description ("cn", "userCertificate;binary")
    // and its values, bytes in strings (a binary value as it is)
    struct attribute {
        string name;
        vector<string> values;

        friend bool operator==(const attribute&, const attribute&) noexcept = default;
    };

    // An entry: its distinguished name and its attributes, as a search gives
    // it and add takes it
    struct entry {
        string dn;
        vector<attribute> attributes;

        // The first value of the attribute (its name compared without
        // case); "" for none
        SGCL_API string get(string_view name) const;

        // Every value of the attribute; none for an attribute the entry lacks
        SGCL_API vector<string> get_all(string_view name) const;

        friend bool operator==(const entry&, const entry&) noexcept = default;
    };

    // What a search asks (RFC 4511 §4.5.1): the base, the scope, the filter
    // as RFC 4515 writes it, the attributes, the limits, paging (RFC 2696)
    struct search_request {
        string base;
        ldap::scope scope = ldap::scope::subtree;
        string filter = string("(objectClass=*)");
        vector<string> attributes;          // empty: all user attributes ("*")
        bool types_only = false;            // the attributes' names without their values
        size_t size_limit = 0;              // entries at most; 0: the server's
        duration time_limit = {};           // whole seconds; zero: the server's
        ldap::deref deref = ldap::deref::never;
        uint32_t page_size = 0;             // pages of this size requested until the last; 0: one request
        size_t max_entries = 100000;        // entries and references kept at most, over every page; past it
                                            // the rest dropped and the result truncated; 0: no cap
        size_t max_bytes = 256 * 1024 * 1024;   // the bytes of the entries and references kept at most (their
                                                // messages as received), over every page; past it the same; 0: no cap
    };

    // What a search gives: the entries, the URLs of the references to
    // other servers it met (SearchResultReference, not followed), and
    // whether a limit stopped it before the end
    struct search_result {
        vector<entry> entries;
        vector<string> referrals;
        bool truncated = false;   // the entries found until a limit: the size or the time limit (result 4 or 3), max_entries,
                                  // max_bytes, or a paged search whose pages stopped bringing anything
    };

    // How a modification changes an attribute (RFC 4511 §4.6, RFC 4525)
    enum class modify_op : uint8_t {
        add = 0,          // the values added
        remove = 1,       // the values taken off; all of them when none are given
        replace = 2,      // the values become the attribute's; none removes it
        increment = 3     // the value added to the attribute's integer (RFC 4525)
    };

    // One change of a modify
    struct modification {
        modify_op op = modify_op::replace;
        string attribute;
        vector<string> values;

        friend bool operator==(const modification&, const modification&) noexcept = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ldap::attribute) == 32);
    static_assert(alignof(sgcl::net::ldap::attribute) == 8);
    static_assert(sizeof(sgcl::net::ldap::entry) == 32);
    static_assert(alignof(sgcl::net::ldap::entry) == 8);
    static_assert(sizeof(sgcl::net::ldap::search_request) == 96);
    static_assert(alignof(sgcl::net::ldap::search_request) == 8);
    static_assert(sizeof(sgcl::net::ldap::search_result) == 56);
    static_assert(alignof(sgcl::net::ldap::search_result) == 8);
    static_assert(sizeof(sgcl::net::ldap::modification) == 40);
    static_assert(alignof(sgcl::net::ldap::modification) == 8);
}
#endif
// ABI layout end

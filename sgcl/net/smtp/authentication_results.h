//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>   // IWYU pragma: export (API: parse's failures are io::errors of the net category)

#include <cstddef>
#include <string>
#include <string_view>

// The Authentication-Results field (RFC 8601): what a receiver found of a
// message's origin, read and written; what an ARC set carries too
// (ARC-Authentication-Results, RFC 8617)
namespace sgcl::inline v1::net::smtp {
    struct authentication_results;

    namespace detail {
        SGCL_API expected<authentication_results, io::error> results_parse(std::string_view s);
    }

    // An Authentication-Results field's value (RFC 8601 §2.2): the
    // receiver that checked (authserv-id) and a result per method, each
    // with its reason and properties ("smtp.mailfrom", "header.d"). A
    // plain value; parse reads one, to_string writes it on one line.
    struct authentication_results {
        // One method's result: "dkim=pass reason=\"ok\" header.d=example.com"
        struct method_result {
            string method;                            // "spf", "dkim", "dmarc", "auth", ...
            string result;                            // "pass", "fail", "none", ...
            string reason;                            // reason=, "" for none
            vector<pair<string, string>> properties;  // ("header.d", "example.com"), in their order

            friend bool operator==(const method_result&, const method_result&) noexcept = default;
        };

        string authserv_id;
        vector<method_result> results;   // empty: the value says "none"

        authentication_results() = default;

        // The value of a field (what follows "Authentication-Results:"),
        // comments and folding passed over; a version after the id must be
        // 1. errc::malformed_message for anything else
        static expected<authentication_results, io::error> parse(string_view value) {
            return detail::results_parse(value);
        }

        // The value a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        explicit authentication_results(string_view value)
        : authentication_results(parse(value).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit authentication_results(const char (&value)[N])
        : authentication_results(sgcl::detail::array_text<char, std::char_traits<char>>(value)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        authentication_results(std::nullptr_t) = delete;

        // "mx.example.org; spf=pass smtp.mailfrom=example.com; dkim=pass
        // header.d=example.com", on one line; "mx.example.org; none" with
        // no results. A value that is not a token is quoted.
        SGCL_API string to_string() const;

        friend bool operator==(const authentication_results&, const authentication_results&) noexcept = default;
    };

    namespace detail {
        // authentication_results::parse on the value's bytes
        SGCL_API expected<authentication_results, io::error> results_parse(std::string_view s);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::smtp::authentication_results) == 32);
    static_assert(alignof(sgcl::net::smtp::authentication_results) == 8);
    static_assert(sizeof(sgcl::net::smtp::authentication_results::method_result) == 48);
    static_assert(alignof(sgcl::net::smtp::authentication_results::method_result) == 8);
}
#endif
// ABI layout end

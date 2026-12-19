//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/net/http/detail/h2/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// What makes an HTTP/2 request malformed (RFC 9113 §8.1.1, §8.2, §8.3.1),
// pure, for the server (serve.h) and its fuzzing: the fields of the head,
// the trailers, and the body's bytes against its content-length. A
// malformed request is its stream's PROTOCOL_ERROR. The rules of a field
// (field_valid) and the count of DATA against a length (BodyCount) hold
// for a response as well: the client reads its responses with them
// (transport.h).
namespace sgcl::inline v1::net::http::detail::h2 {
    using RequestField = HeadersAccess::Field;

    // The pseudo-fields of a request that passed, pointers into its fields
    struct RequestHead {
        const RequestField* method = nullptr;
        const RequestField* scheme = nullptr;
        const RequestField* authority = nullptr;
        const RequestField* path = nullptr;
        size_t regulars = 0;                  // the fields that are not pseudo-fields
        optional<uint64_t> content_length;
    };

    // §8.2.2: the fields of a connection, never in HTTP/2
    SGCL_INLINE_HOT bool connection_specific(std::string_view n) noexcept {
        return n == "connection" || n == "keep-alive" || n == "proxy-connection" || n == "transfer-encoding" || n == "upgrade";
    }

    // §8.2.1: a name with an upper-case letter is malformed (HPACK
    // carries names in lower case)
    inline bool has_upper(std::string_view n) noexcept {
        unsigned found = 0;
        for (unsigned char c : n) {
            found |= unsigned(unsigned(c) - unsigned('A') < 26u);
        }
        return found != 0;
    }

    // §8.2.1 for a field that is not a pseudo-field (RFC 9110 §5.1, §5.5,
    // as the parser of HTTP/1.1 reads them): the name a token in lower case
    // (no byte 0x00-0x20, 0x41-0x5a, 0x7f-0xff, no colon), the value no NUL,
    // CR, LF or other control (a tab allowed; obs-text passed, as HTTP/1.1
    // passes it) and no SP or HTAB at either end. HPACK carries any byte;
    // a value with CR or LF would reach the handler (a log line, a value
    // copied into a line of another protocol) where HTTP/1.1 never lets it,
    // and NUL cuts a C API's string. One pass over each, no branch on the
    // bytes (the library's rule for byte loops)
    SGCL_INLINE_HOT bool value_valid(std::string_view v) noexcept {
        if (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.back() == ' ' || v.back() == '\t')) {
            return false;
        }
        return !sgcl::detail::has_control(v, true);
    }

    // A name known to hold no upper-case letter (check_request looks at
    // every name for that first)
    SGCL_INLINE_HOT bool lower_field_valid(std::string_view n, std::string_view v) noexcept {
        return sgcl::detail::is_token(n) && value_valid(v);
    }

    SGCL_INLINE_HOT bool field_valid(std::string_view n, std::string_view v) noexcept {
        return !has_upper(n) && lower_field_valid(n, v);
    }

    // §8.3.1: the values of the pseudo-fields. :method a token; :scheme
    // RFC 3986's scheme (a letter, then letters, digits, "+", "-", ".");
    // :path visible ASCII (no space, no control, no byte past 0x7e, as the
    // request-target of HTTP/1.1), "/..." or "*", the asterisk only for
    // OPTIONS (RFC 9110 §7.1); :authority as Host is read (uri-host
    // [":" port], no userinfo: §8.3.1 forbids it for http and https), and
    // not empty (RFC 9110 §4.2.1: an http or https URI has a host). Without
    // :authority, a Host field is held to the same rules, one at most, as
    // HTTP/1.1 holds it
    SGCL_INLINE_HOT bool scheme_valid(std::string_view s) noexcept {
        if (s.empty() || !((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'))) {
            return false;
        }
        unsigned bad = 0;
        for (unsigned char c : s) {
            const bool letter = unsigned((c | 0x20) - 'a') < 26u;
            const bool digit = unsigned(c - '0') < 10u;
            bad |= unsigned(!(letter || digit || c == '+' || c == '-' || c == '.'));
        }
        return bad == 0;
    }

    SGCL_INLINE_HOT bool path_valid(std::string_view p, bool options) noexcept {
        if (p == "*") {
            return options;
        }
        if (p.empty() || p[0] != '/') {
            return false;
        }
        unsigned bad = 0;
        for (unsigned char c : p) {
            bad |= unsigned(unsigned(c) - 0x21u > 0x7Eu - 0x21u);
        }
        return bad == 0;
    }

    SGCL_API ErrorCode check_request(const headers& fields, bool end_stream, RequestHead& out) noexcept;

    // §8.1: trailers carry no pseudo-field, and the rules of names and
    // values hold (§8.2.1, §8.2.2)
    SGCL_API ErrorCode check_trailers(const headers& fields) noexcept;

    // §8.1.1: the DATA of a request against its content-length
    struct BodyCount {
        optional<uint64_t> declared;
        uint64_t received = 0;

        // n bytes more (end: the last); false when the request is malformed
        SGCL_INLINE_HOT bool data(size_t n, bool end) noexcept {
            received += n;
            if (!declared) {
                return true;
            }
            return received <= *declared && (!end || received == *declared);
        }

        // the trailers end it: the length must be met
        SGCL_INLINE_HOT bool ended() const noexcept {
            return !declared || received == *declared;
        }
    };
}

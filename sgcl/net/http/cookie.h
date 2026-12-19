//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    // A cookie as a server sets it (Set-Cookie, RFC 6265 §4.1) and as a
    // client reads one back (§5.2): a value type with its attributes as
    // fields, Go's http.Cookie. Which cookies go to which request is the
    // jar's (cookie_jar.h), which a client takes in its `jar`.
    //
    // to_string writes a Set-Cookie value; a name that is not a token is
    // a broken contract (invalid_argument), a byte of the value no cookie
    // may hold is dropped, and a value with a space or a comma is quoted,
    // as Go does. parse reads one leniently, as a browser does: an
    // attribute it does not understand is ignored, and nullopt comes back
    // only for a first pair without a '=' or with an empty name.
    class cookie {
    public:
        string name;
        string value;
        string path;                 // "/" and below; "" for the default
        string domain;               // "example.com" (and its subdomains); "" for the host alone
        optional<time::datetime> expires;   // Expires; Max-Age wins over it where both are given
        optional<duration> max_age;  // Max-Age in seconds: zero or less deletes the cookie now
        bool secure = false;
        bool http_only = false;
        bool partitioned = false;
        string same_site;            // "Strict", "Lax", "None", or "" for none

        cookie() noexcept = default;

        SGCL_INLINE_HOT cookie(const string& name, const string& value) noexcept
        : name(name), value(value) {
        }

        // The cookie a Set-Cookie literal in the program spells: parse's
        // value or its bad_expected_access<io::error> (DESIGN 234)
        SGCL_INLINE_HOT explicit cookie(string_view field)
        : cookie(parse(field).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit cookie(const char (&field)[N])
        : cookie(sgcl::detail::array_text<char, std::char_traits<char>>(field)) {
        }

        cookie(std::nullptr_t) = delete;

        // The value of a Set-Cookie field
        SGCL_API string to_string() const;

        // A Set-Cookie value, read where it lies; net::errc::invalid_cookie
        // when it holds no cookie
        static expected<cookie, io::error> parse(string_view field) noexcept;
    };

    namespace detail {
        // cookie::parse without the error, for a reading that may find none
        SGCL_API optional<cookie> parse_cookie(string_view field) noexcept;
    }

    namespace detail {
        // cookie-octet of RFC 6265 §4.1.1
        SGCL_INLINE_HOT constexpr bool cookie_octet(uint8_t c) noexcept {
            return c == 0x21 || (c >= 0x23 && c <= 0x2B) || (c >= 0x2D && c <= 0x3A) || (c >= 0x3C && c <= 0x5B) || (c >= 0x5D && c <= 0x7E);
        }

        // The cookie-date of RFC 6265 §5.1.1, which takes what browsers
        // take ("Wed, 09 Jun 2021 10:18:14 GMT", "Wednesday, 09-Jun-21
        // 10:18:14 GMT", "Wed Jun  9 10:18:14 2021", "09 Jun 2021 10:18:14"):
        // the text cut at its delimiters, and of the tokens the first that
        // is a time, a day of the month, a month and a year, each once. A
        // year of two digits is 1970 to 2069; before 1601 is no date. In
        // UTC; a date past 2262 is the end of datetime's range
        SGCL_API optional<time::datetime> cookie_date(std::string_view v) noexcept;

        SGCL_INLINE_HOT std::string_view cookie_unquote(std::string_view v) noexcept {
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
                v.remove_prefix(1);
                v.remove_suffix(1);
            }
            return v;
        }

        // The value of the first cookie of the name in the Cookie fields
        // of a request ("a=1; b=2"), "" when there is none
        SGCL_API optional<string> request_cookie(const headers& h, string_view name) noexcept;

        // The same value where it lies in the fields (a view living as
        // long as h): what a reader that keeps no copy takes (a session's
        // id, a secret, DESIGN 973)
        SGCL_API optional<string_view> request_cookie_view(const headers& h, string_view name) noexcept;
    }

    // The Set-Cookie value, written twice over the same steps: a pass that
    // counts, then one into the string of that size (a string each for the
    // name, the value and the whole before, and a copy between them)


    SGCL_INLINE_HOT expected<cookie, io::error> cookie::parse(string_view field) noexcept {
        if (auto c = detail::parse_cookie(field)) {
            return std::move(*c);
        }
        return unexpected(net::detail::net_error(net::errc::invalid_cookie, "parse cookie", string(field)));   // the failure's copy
    }


}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::cookie) == 88);
    static_assert(alignof(sgcl::net::http::cookie) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <string>
#include <string_view>

// What DKIM, SPF and DMARC read mail and records by: a message's head as
// fields (RFC 5322 §2.2, folded lines kept as they are), the tag lists of
// DKIM-Signature, of a key record and of a DMARC record (RFC 6376 §3.2),
// names compared without case, a domain's labels
namespace sgcl::inline v1::net::detail {
    SGCL_INLINE_HOT constexpr char mail_lower(char c) noexcept {
        return char(c + (unsigned(c - 'A') < 26u) * 32);
    }

    SGCL_API bool mail_iequal(std::string_view a, std::string_view b) noexcept;

    SGCL_API std::string mail_lowered(std::string_view s);

    SGCL_INLINE_HOT constexpr bool mail_wsp(char c) noexcept {
        return c == ' ' || c == '\t';
    }

    // FWS and CR/LF at both ends taken off
    SGCL_API std::string_view mail_trim(std::string_view s) noexcept;

    // The text without its whitespace (FWS inside base64 of b=, bh=, p=)
    SGCL_API std::string mail_no_space(std::string_view s);

    // A message in CRLF: as it is when it has no bare LF (what SMTP
    // carries), else a copy with every bare LF made CRLF (a file of LF lines)
    SGCL_API bool mail_has_bare_lf(std::string_view m) noexcept;

    SGCL_API std::string mail_crlf(std::string_view m);

    // One field of a head: its name as written, and its whole text from
    // the name to the CRLF that ends its last line, that CRLF included
    struct MailHeaderField {
        std::string_view name;
        std::string_view raw;
    };

    // A message (CRLF lines) cut into its fields and its body: the head
    // ends at the first empty line, the body is what follows it (none
    // without an empty line). A line of the head without a colon that is
    // no continuation ends the head there (as the readers of mail take
    // it); malformed says so
    struct MailSplit {
        vector<MailHeaderField> fields;
        std::string_view body;
        bool has_body = false;
        bool malformed = false;
    };

    SGCL_API MailSplit mail_split(std::string_view m);

    // A tag list (RFC 6376 §3.2): tag=value pairs split by ";", FWS
    // around both taken off; a tag without "=", an empty or repeated name,
    // a name that is not ALPHA *ALNUMPUNC is false (lenient: any name of
    // visible characters, for DMARC's unknown tags, RFC 7489 §6.3). The
    // repeated names found by an index (KeyIndex): a list of a hundred
    // thousand tags costs a pass, not a comparison of every pair
    struct MailTag {
        std::string_view name;
        std::string_view value;
    };

    SGCL_API bool mail_tag_list(std::string_view s, vector<MailTag>& out, bool lenient = false);

    SGCL_API const MailTag* mail_tag(const vector<MailTag>& tags, std::string_view name) noexcept;

    // A domain without a dot at its end, in lower case
    SGCL_API std::string mail_domain(std::string_view d);

    // Whether sub is domain or a name under it (both lower case, no dot at
    // the end)
    SGCL_API bool mail_under(std::string_view sub, std::string_view domain) noexcept;

    // The domain of an address "local@domain" (the last "@"), in lower
    // case; "" without one
    SGCL_API std::string mail_address_domain(std::string_view a);

    // Whether the name is a domain a check may ask for: labels of 1 to 63
    // characters, 253 at most in all, at least two labels (RFC 7208 §4.3)
    SGCL_API bool mail_valid_domain(std::string_view d, bool multi_label = true) noexcept;
}

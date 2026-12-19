//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the text of a URL a program
// gave, as an error message may show it (RULES 4 "Errors": no secret in a
// message; DESIGN 1002, 1017).
#include <sgcl/core/string.h>
#include <sgcl/net/url.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::detail {
    // A text that did not parse (url::parse's error, a site whose parse
    // failed), as an error message shows it: everything from the
    // scheme's "://" (from the start of a text without a scheme) through
    // the text's LAST '@', wherever it lies. Such a text may hold a '/',
    // '?' or '#' in its password, so the authority's end cannot be told;
    // an '@' of its path or query goes with it, the host among what is
    // left out. A "://" counts only after a scheme's characters (RFC 3986
    // 3.1), never one inside a password. A text without an '@' is the
    // same string, no copy
    // Where the userinfo of such a text lies: [from, at] left out; at is
    // npos for a text that shows whole
    inline std::pair<size_t, size_t> unparsed_userinfo(std::string_view v) noexcept {
        size_t from = 0;
        if (const size_t sep = v.find("://"); sep != std::string_view::npos && sep != 0) {
            bool scheme = uint8_t((v[0] | 0x20) - 'a') <= 'z' - 'a';
            for (size_t i = 1; i < sep && scheme; ++i) {
                const char c = v[i];
                scheme = uint8_t((c | 0x20) - 'a') <= 'z' - 'a' || uint8_t(c - '0') <= 9 || c == '+' || c == '-' || c == '.';
            }
            from = scheme ? sep + 3 : 0;
        }
        const size_t at = v.rfind('@');
        return {from, at == std::string_view::npos || at < from ? std::string_view::npos : at};
    }

    inline string unparsed_url_in_message(const string& text) {
        const std::string_view v = text.as_string_view();
        const auto [from, at] = unparsed_userinfo(v);
        if (at == std::string_view::npos) {
            return text;
        }
        return string::concat(v.substr(0, from), v.substr(at + 1));
    }

    // The same of a view (url::parse's text, never copied whole: a
    // password in it would stay in a managed copy, DESIGN 1033)
    inline string unparsed_view_in_message(std::string_view v) {
        const auto [from, at] = unparsed_userinfo(v);
        if (at == std::string_view::npos) {
            return string(v);
        }
        return string::concat(v.substr(0, from), v.substr(at + 1));
    }

    // A URL that parsed, as an error message shows it: its text
    // (to_string) without the userinfo the parse found and the '@' that
    // ends it, "https://example.com/?to=a@b.c" of
    // "https://u:p@example.com/?to=a@b.c"; everything else as the URL
    // writes it, an '@' of its path, query or fragment kept. Cut by the
    // URL's own offsets: no second parse, and a URL without userinfo is
    // the same string, no copy. A URL without a host has no userinfo,
    // yet a site wanting one may hold such a text with a password in it
    // ("amqp:u:pw@host", an opaque path): it is shown as a text that did
    // not parse. A site holding the parsed URL calls this
    inline string url_in_message(const url& u) {
        const string text = u.to_string();
        if (!u.has_host()) {
            return unparsed_url_in_message(text);
        }
        const uint32_t from = UrlAccess::userinfo_begin(u);
        const uint32_t to = UrlAccess::host_begin(u);
        if (to == from) {
            return text;
        }
        const std::string_view v = text.as_string_view();
        return string::concat(v.substr(0, from), v.substr(to));
    }

    // A program's text where the site holds no parsed URL (the URL kept
    // as given, an address that may be "host:port"), on a failure path:
    // url::parse's answer decides. A text that parses with a host and no
    // userinfo is the same string, as given; one with userinfo is shown
    // as the parsed URL above (the parse's offsets lie in its
    // serialization, never in the text as given); any other (no parse,
    // or no host: "user:pass@host" parses as a scheme "user" with an
    // opaque path) as the text that did not parse
    inline string url_in_message(const string& text) {
        if (const auto u = url::parse(text.as_string_view()); u && u->has_host()) {
            return UrlAccess::host_begin(*u) == UrlAccess::userinfo_begin(*u) ? text : url_in_message(*u);
        }
        return unparsed_url_in_message(text);
    }
}

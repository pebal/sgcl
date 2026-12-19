//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/content.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/content.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    std::string_view scan_etag(std::string_view s, std::string_view& rest) noexcept {
        s = trim_ows(s);
        size_t at = 0;
        if (s.size() >= 2 && s[0] == 'W' && s[1] == '/') {
            at = 2;
        }
        if (s.size() - at < 2 || s[at] != '"') {
            return {};
        }
        for (size_t i = at + 1; i < s.size(); ++i) {
            const uint8_t c = uint8_t(s[i]);
            if (c == '"') {
                rest = s.substr(i + 1);
                return s.substr(0, i + 1);
            }
            if (!etag_char(c)) {
                return {};
            }
        }
        return {};
    }

    bool etag_list_matches(std::string_view list, std::string_view ours, bool strong) noexcept {
        std::string_view s = list;
        for (;;) {
            s = trim_ows(s);
            if (s.empty()) {
                return false;
            }
            if (s[0] == ',') {
                s.remove_prefix(1);
                continue;
            }
            if (s[0] == '*') {
                return true;
            }
            std::string_view rest;
            auto tag = scan_etag(s, rest);
            if (tag.empty()) {
                return false;
            }
            if (strong ? etag_strong_match(tag, ours) : etag_weak_match(tag, ours)) {
                return true;
            }
            s = rest;
        }
    }

    Precondition check_preconditions(const http::headers& h, std::string_view method, std::string_view etag,
                                            optional<int64_t> modified) noexcept {
        const bool get_or_head = method == "GET" || method == "HEAD";
        if (auto im = HeadersAccess::find(h, "if-match")) {
            if (!etag_list_matches(*im, etag, true)) {
                return Precondition::failed;
            }
        } else if (modified && HeadersAccess::find(h, "if-unmodified-since")) {
            if (auto since = h.date("If-Unmodified-Since"); since && *modified > since->unix_seconds()) {
                return Precondition::failed;
            }
        }
        if (auto inm = HeadersAccess::find(h, "if-none-match")) {
            if (etag_list_matches(*inm, etag, false)) {
                return get_or_head ? Precondition::not_modified : Precondition::failed;
            }
        } else if (get_or_head && modified && HeadersAccess::find(h, "if-modified-since")) {
            if (auto since = h.date("If-Modified-Since"); since && *modified <= since->unix_seconds()) {
                return Precondition::not_modified;
            }
        }
        return Precondition::proceed;
    }

    bool if_range_allows(const http::headers& h, std::string_view etag, optional<int64_t> modified) noexcept {
        auto ir = HeadersAccess::find(h, "if-range");
        if (!ir) {
            return true;
        }
        std::string_view v = trim_ows(*ir);
        if (!v.empty() && (v[0] == '"' || (v.size() > 1 && v[0] == 'W' && v[1] == '/'))) {
            std::string_view rest;
            auto tag = scan_etag(v, rest);
            return !tag.empty() && etag_strong_match(tag, etag);
        }
        if (!modified) {
            return false;
        }
        auto t = h.date("If-Range");
        return t && t->unix_seconds() == *modified;
    }
}

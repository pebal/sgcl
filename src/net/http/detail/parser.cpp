//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/parser.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/url.h>
#include <src/core/detail/text_simd.h>
#include <src/net/http/detail/parser.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    constinit std::atomic<void (*)(size_t, size_t)> head_search_test_hook = {nullptr};

    size_t find_head_end(const char* p, size_t n, size_t from) noexcept {
        if (auto hook = head_search_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook(from, n);
        }
        return text_simd::find_blank_line(p, n, from);
    }

    size_t leading_empty_lines(const char* p, size_t n) noexcept {
        size_t i = 0;
        for (;;) {
            if (i < n && p[i] == '\n') {
                ++i;
            } else if (i + 1 < n && p[i] == '\r' && p[i + 1] == '\n') {
                i += 2;
            } else {
                return i;
            }
        }
    }

    int parse_request_head(const string& s, RequestLine& line, headers& h) noexcept {
        auto v = s.as_string_view();
        size_t e, next;
        if (!next_line(v, 0, e, next, false)) {
            return 400;
        }
        auto sp1 = v.find(' ');
        if (sp1 == std::string_view::npos || sp1 >= e) {
            return 400;
        }
        auto sp2 = v.find(' ', sp1 + 1);
        if (sp2 == std::string_view::npos || sp2 >= e) {
            return 400;
        }
        auto method = v.substr(0, sp1);
        auto target = v.substr(sp1 + 1, sp2 - sp1 - 1);
        auto version = v.substr(sp2 + 1, e - sp2 - 1);
        if (!is_token(method) || target.empty()) {
            return 400;
        }
        // no whitespace, no controls, ASCII only
        const char* t = target.data();
#if defined(SGCL_TEXT_SIMD)
        if (text_simd::find_if(t, t + target.size(),
                               [](text_simd::Bytes16 b) { return b.below(0x21) | b.at_least(0x7F); },
                               [](uint8_t b) { return b <= 0x20 || b >= 0x7F; }) != t + target.size()) {
#else
        if (text_simd::find_if(t, t + target.size(), nullptr,
                               [](uint8_t b) { return b <= 0x20 || b >= 0x7F; }) != t + target.size()) {
#endif
            return 400;
        }
        int minor = parse_version(version);
        if (minor == -1) {
            return 505;
        }
        if (minor < 0) {
            return 400;
        }
        // the four forms (RFC 9112 §3.2): origin ("/x"), asterisk (OPTIONS
        // only), authority (CONNECT only), absolute ("http://h/x")
        if (method == "CONNECT") {
            if (target.front() == '/' || target == "*") {
                return 400;
            }
        } else if (target == "*") {
            if (method != "OPTIONS") {
                return 400;
            }
        } else if (target.front() != '/') {
            auto colon = target.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                return 400;
            }
            for (size_t i = 0; i < colon; ++i) {
                char c = target[i];
                bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i > 0 && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'));
                if (!ok) {
                    return 400;
                }
            }
        }
        line.method_at = 0;
        line.method_size = sp1;
        line.target_at = sp1 + 1;
        line.target_size = target.size();
        line.minor = minor;
        size_t end;
        return parse_fields(s, next, h, false, end);
    }

    int parse_response_head(const string& s, StatusLine& line, headers& h) noexcept {
        auto v = s.as_string_view();
        size_t e, next;
        if (!next_line(v, 0, e, next, false)) {
            return 1;
        }
        if (e < 12 || v[8] != ' ') {
            return 1;
        }
        int minor = parse_version(v.substr(0, 8));
        if (minor < 0) {
            return 1;
        }
        int code = 0;
        for (size_t i = 9; i < 12; ++i) {
            if (v[i] < '0' || v[i] > '9') {
                return 1;
            }
            code = code * 10 + (v[i] - '0');
        }
        if (code < 100) {
            return 1;
        }
        size_t reason = e;
        if (e > 12) {
            if (v[12] != ' ') {
                return 1;
            }
            reason = 13;
            for (size_t i = 13; i < e; ++i) {
                if (!field_value_char(uint8_t(v[i]))) {
                    return 1;
                }
            }
        }
        line.minor = minor;
        line.status = code;
        line.reason_at = reason;
        line.reason_size = e - reason;
        size_t end;
        return parse_fields(s, next, h, false, end) ? 1 : 0;
    }

    int transfer_encoding(const headers& h) noexcept {
        bool any = false;
        int chunked = 0, other = 0;
        for (auto& f : HeadersAccess::fields(h)) {
            if (!iequal(f.first.as_string_view(), "transfer-encoding")) {
                continue;
            }
            any = true;
            std::string_view v = f.second.as_string_view();
            for (;;) {
                auto comma = v.find(',');
                auto item = trim_ows(v.substr(0, comma));
                if (iequal(item, "chunked")) {
                    ++chunked;
                } else if (!item.empty()) {
                    ++other;
                }
                if (comma == std::string_view::npos) {
                    break;
                }
                v.remove_prefix(comma + 1);
            }
        }
        if (!any) {
            return 0;
        }
        if (other) {
            return 501;
        }
        if (chunked != 1) {
            return 400;
        }
        return 1;
    }

    int request_framing(const headers& h, int minor, BodyFraming& out) noexcept {
        int te = transfer_encoding(h);
        optional<uint64_t> cl;
        bool cl_ok = content_length(h, cl);
        bool has_cl = HeadersAccess::count(h, "content-length") != 0;
        if (te && has_cl) {
            return 400;
        }
        if (te) {
            if (minor == 0) {
                return 400;
            }
            if (te != 1) {
                return te;
            }
            out = {Framing::chunked, 0};
            return 0;
        }
        if (!cl_ok) {
            return 400;
        }
        if (cl) {
            out = {*cl ? Framing::length : Framing::none, *cl};
            return 0;
        }
        out = {Framing::none, 0};
        return 0;
    }

    bool response_framing(const headers& h, int status, bool head_request, BodyFraming& out) noexcept {
        if (head_request || (status >= 100 && status < 200) || status == 204 || status == 304) {
            out = {Framing::none, 0};
            return true;
        }
        int te = transfer_encoding(h);
        optional<uint64_t> cl;
        bool cl_ok = content_length(h, cl);
        bool has_cl = HeadersAccess::count(h, "content-length") != 0;
        if (te && has_cl) {
            return false;
        }
        if (te) {
            if (te != 1) {
                return false;
            }
            out = {Framing::chunked, 0};
            return true;
        }
        if (!cl_ok) {
            return false;
        }
        if (cl) {
            out = {*cl ? Framing::length : Framing::none, *cl};
            return true;
        }
        out = {Framing::until_close, 0};
        return true;
    }

    bool valid_host(std::string_view v) noexcept {
        std::string_view host = v, port;
        if (!v.empty() && v.front() == '[') {
            auto close = v.find(']');
            if (close == std::string_view::npos) {
                return false;
            }
            host = v.substr(0, close + 1);
            auto rest = v.substr(close + 1);
            if (!rest.empty()) {
                if (rest.front() != ':') {
                    return false;
                }
                port = rest.substr(1);
            }
            uint16_t pieces[8];
            if (host.size() < 3 || !net::detail::url_parse_ipv6(host.substr(1, host.size() - 2), pieces)) {
                return false;
            }
        } else {
            auto colon = v.rfind(':');
            if (colon != std::string_view::npos) {
                host = v.substr(0, colon);
                port = v.substr(colon + 1);
            }
            for (size_t i = 0; i < host.size(); ++i) {
                uint8_t c = uint8_t(host[i]);
                bool unreserved = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
                bool sub = c == '!' || c == '$' || c == '&' || c == '\'' || c == '(' || c == ')' || c == '*' || c == '+' || c == ',' || c == ';' || c == '=';
                if (c == '%') {
                    if (i + 2 >= host.size() || net::detail::url_hex(uint8_t(host[i + 1])) < 0 || net::detail::url_hex(uint8_t(host[i + 2])) < 0) {
                        return false;
                    }
                    i += 2;
                    continue;
                }
                if (!unreserved && !sub) {
                    return false;
                }
            }
        }
        for (char c : port) {
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return true;
    }

    int check_request_head(const string& head, RequestLine& line, headers& h, BodyFraming& framing) noexcept {
        int refused = parse_request_head(head, line, h);
        if (!refused) {
            refused = request_framing(h, line.minor, framing);
        }
        if (!refused) {
            auto count = HeadersAccess::count(h, "host");
            auto host = HeadersAccess::find(h, "host");
            if (count > 1 || (line.minor == 1 && count == 0) || (host && !valid_host(*host))) {
                refused = 400;
            }
        }
        return refused;
    }
}

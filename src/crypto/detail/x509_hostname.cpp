//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/x509_hostname.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/x509_hostname.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::crypto::detail::x509_names {
    bool equal_fold(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            if (lower(a[i]) != lower(b[i])) {
                return false;
            }
        }
        return true;
    }

    bool valid_hostname(std::string_view s, bool pattern) noexcept {
        if (!pattern && !s.empty() && s.back() == '.') {
            s.remove_suffix(1);
        }
        if (s.empty() || s == "*") {
            return false;
        }
        size_t i = 0;
        for (size_t label = 0;; ++label) {
            size_t end = s.find('.', i);
            std::string_view part = s.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i);
            if (part.empty()) {
                return false;
            }
            if (!(pattern && label == 0 && part == "*")) {
                for (size_t j = 0; j < part.size(); ++j) {
                    char c = part[j];
                    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c == '-' && j != 0) || c == '_';
                    if (!ok) {
                        return false;
                    }
                }
            }
            if (end == std::string_view::npos) {
                return true;
            }
            i = end + 1;
        }
    }

    bool match_hostname(std::string_view pattern, std::string_view host) noexcept {
        if (!host.empty() && host.back() == '.') {
            host.remove_suffix(1);
        }
        size_t pi = 0, hi = 0;
        for (size_t label = 0;; ++label) {
            size_t pe = pattern.find('.', pi);
            size_t he = host.find('.', hi);
            std::string_view p = pattern.substr(pi, pe == std::string_view::npos ? std::string_view::npos : pe - pi);
            std::string_view h = host.substr(hi, he == std::string_view::npos ? std::string_view::npos : he - hi);
            if (!(label == 0 && p == "*") && !equal_fold(p, h)) {
                return false;
            }
            if (label == 0 && p == "*" && h.empty()) {
                return false;
            }
            if ((pe == std::string_view::npos) != (he == std::string_view::npos)) {
                return false;   // not as many labels
            }
            if (pe == std::string_view::npos) {
                return true;
            }
            pi = pe + 1;
            hi = he + 1;
        }
    }

    bool looks_like_ipv4(std::string_view s) noexcept {
        int parts = 0;
        size_t i = 0;
        while (true) {
            size_t start = i;
            unsigned v = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9' && i - start < 3) {
                v = v * 10 + unsigned(s[i] - '0');
                ++i;
            }
            size_t len = i - start;
            if (len == 0 || v > 255 || (len > 1 && s[start] == '0')) {
                return false;
            }
            ++parts;
            if (i == s.size()) {
                return parts == 4;
            }
            if (s[i] != '.' || parts == 4) {
                return false;
            }
            ++i;
        }
    }

    bool looks_like_ipv6(std::string_view s) noexcept {
        int colons = 0;
        for (char c : s) {
            if (c == ':') {
                ++colons;
            } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '.')) {
                return false;
            }
        }
        return colons >= 2;
    }

    bool domain_valid(std::string_view s, bool constraint) noexcept {
        if (s.empty()) {
            return true;
        }
        if (s.back() == '.') {
            return false;
        }
        if (constraint && s[0] == '.') {
            s.remove_prefix(1);
        }
        size_t label = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i < s.size() && (static_cast<unsigned char>(s[i]) < 33 || static_cast<unsigned char>(s[i]) > 126)) {
                return false;
            }
            if (i == s.size() || s[i] == '.') {
                if (label == 0) {
                    return false;
                }
                label = 0;
            } else {
                ++label;
            }
        }
        return true;
    }

    bool parse_mailbox(std::string_view in, std::string& local, std::string& domain) noexcept {
        local.clear();
        if (in.empty()) {
            return false;
        }
        size_t i = 0;
        if (in[0] == '"') {
            ++i;
            for (;;) {
                if (i >= in.size()) {
                    return false;
                }
                unsigned char c = static_cast<unsigned char>(in[i++]);
                if (c == '"') {
                    break;
                }
                if (c == '\\') {
                    if (i >= in.size()) {
                        return false;
                    }
                    unsigned char d = static_cast<unsigned char>(in[i]);
                    if (d == 11 || d == 12 || (d >= 1 && d <= 9) || (d >= 14 && d <= 127)) {
                        local += char(d);
                        ++i;
                        continue;
                    }
                    return false;
                }
                if (c == 11 || c == 12 || c == 32 || c == 33 || c == 127 || (c >= 1 && c <= 8) || (c >= 14 && c <= 31) || (c >= 35 && c <= 91) || (c >= 93 && c <= 126)) {
                    local += char(c);
                    continue;
                }
                return false;
            }
        } else {
            while (i < in.size()) {
                char c = in[i];
                if (c == '\\') {
                    ++i;
                    if (i >= in.size()) {
                        return false;
                    }
                    c = in[i];
                    // an escaped character counts as an atext one, whatever it is
                    local += c;
                    ++i;
                    continue;
                }
                bool atext = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '!' || c == '#' || c == '$'
                          || c == '%' || c == '&' || c == '\'' || c == '*' || c == '+' || c == '-' || c == '/' || c == '=' || c == '?' || c == '^'
                          || c == '_' || c == '`' || c == '{' || c == '|' || c == '}' || c == '~' || c == '.';
                if (!atext) {
                    break;
                }
                local += c;
                ++i;
            }
            if (local.empty() || local.front() == '.' || local.back() == '.' || local.find("..") != std::string::npos) {
                return false;
            }
        }
        if (i >= in.size() || in[i] != '@') {
            return false;
        }
        std::string_view d = in.substr(i + 1);
        if (!domain_valid(d, false) || d.find('@') != std::string_view::npos) {
            return false;
        }
        domain.assign(d);
        return true;
    }

    bool uri_host(std::string_view uri, std::string_view& host) noexcept {
        host = {};
        for (char c : uri) {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
                return false;
            }
        }
        size_t colon = uri.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            return true;   // a relative reference: no authority
        }
        for (size_t i = 0; i < colon; ++i) {
            char c = uri[i];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i > 0 && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'));
            if (!ok) {
                return true;   // not a scheme: a path with a colon
            }
        }
        std::string_view rest = uri.substr(colon + 1);
        if (rest.substr(0, 2) != "//") {
            return true;
        }
        rest.remove_prefix(2);
        size_t end = rest.find_first_of("/?#");
        std::string_view authority = rest.substr(0, end);
        size_t at = authority.rfind('@');
        if (at != std::string_view::npos) {
            authority.remove_prefix(at + 1);
        }
        host = authority;
        return true;
    }

    bool fqdn_valid(std::string_view s) noexcept {
        if (s.empty() || s.size() > 253) {
            return false;
        }
        size_t start = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i < s.size() && s[i] != '.') {
                char c = s[i];
                bool ldh = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
                if (!ldh) {
                    return false;
                }
                continue;
            }
            size_t length = i - start;
            if (length == 0 || length > 63 || s[start] == '-' || s[i - 1] == '-') {
                return false;
            }
            start = i + 1;
        }
        return true;
    }

    bool uri_constraint_host(std::string_view authority, std::string& out) noexcept {
        std::string host = to_lower(authority);
        if (host.empty()) {
            return false;
        }
        if (host.front() == '[') {
            return false;   // an IPv6 literal
        }
        size_t colon = host.find(':');
        if (colon != std::string::npos) {
            std::string_view port = std::string_view(host).substr(colon + 1);
            for (char c : port) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            host.resize(colon);
            if (host.empty()) {
                return false;
            }
        }
        if (looks_like_ipv4(host) || !domain_valid(host, false)) {
            return false;
        }
        out = std::move(host);
        return true;
    }

    bool dns_has_suffix(std::string_view constraint, std::string_view name) noexcept {
        if (constraint.empty()) {
            return true;
        }
        if (constraint.size() > name.size()) {
            return false;
        }
        size_t off = name.size() - constraint.size();
        if (!equal_fold(constraint, name.substr(off))) {
            return false;
        }
        if (constraint[0] != '.' && name.size() > constraint.size() && name[off - 1] != '.') {
            return false;
        }
        return true;
    }
}

namespace sgcl::inline v1::crypto::detail::x509_names {
    std::string to_lower(std::string_view s) noexcept {
        std::string r(s);
        for (auto& c : r) {
            c = lower(c);
        }
        return r;
    }
}

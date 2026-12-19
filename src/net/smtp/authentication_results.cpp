//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/smtp/authentication_results.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>

#include <sgcl/net/smtp/authentication_results.h>
#include <src/net/detail/mail_auth.h>
#include <string>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        expected<authentication_results, io::error> results_parse(std::string_view s) {
                size_t i = 0;
                auto bad = [] { return unexpected(net::detail::net_error(net::errc::malformed_message, "authentication results", string("malformed Authentication-Results"))); };
                auto cfws = [&]() -> bool {
                    for (;;) {
                        while (i < s.size() && (net::detail::mail_wsp(s[i]) || s[i] == '\r' || s[i] == '\n')) {
                            ++i;
                        }
                        if (i >= s.size() || s[i] != '(') {
                            return true;
                        }
                        int depth = 0;
                        while (i < s.size()) {
                            char c = s[i++];
                            if (c == '\\') {
                                ++i;
                            } else if (c == '(') {
                                ++depth;
                            } else if (c == ')' && --depth == 0) {
                                break;
                            }
                        }
                        if (depth != 0) {
                            return false;
                        }
                    }
                };
                auto special = [](char c) { return c == ';' || c == '=' || c == '(' || c == ')' || c == '"' || net::detail::mail_wsp(c) || c == '\r' || c == '\n'; };
                // a value: a quoted string or a run of characters up to a special
                auto value_of = [&](std::string& out, bool stop_at_dot) -> bool {
                    out.clear();
                    if (i < s.size() && s[i] == '"') {
                        ++i;
                        while (i < s.size() && s[i] != '"') {
                            if (s[i] == '\\' && i + 1 < s.size()) {
                                ++i;
                            }
                            out += s[i++];
                        }
                        if (i >= s.size()) {
                            return false;
                        }
                        ++i;
                        return true;
                    }
                    while (i < s.size() && !special(s[i]) && !(stop_at_dot && (s[i] == '.' || s[i] == '/'))) {
                        if (uint8_t(s[i]) <= 0x20 || uint8_t(s[i]) >= 0x7F) {
                            return false;   // a token is visible ASCII; anything else is quoted
                        }
                        out += s[i++];
                    }
                    return !out.empty();
                };
                // a method's, a ptype's, a property's name: letters, digits, "-" and "_"
                auto keyword = [](const std::string& w) {
                    for (char c : w) {
                        if (!((c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '-' || c == '_')) {
                            return false;
                        }
                    }
                    return !w.empty();
                };
                authentication_results r;
                std::string word;
                if (!cfws() || !value_of(word, false)) {
                    return bad();
                }
                r.authserv_id = string(word);
                if (!cfws()) {
                    return bad();
                }
                if (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    value_of(word, false);
                    if (word != "1") {
                        return bad();
                    }
                    if (!cfws()) {
                        return bad();
                    }
                }
                bool none = false;
                while (i < s.size()) {
                    if (s[i] != ';') {
                        return bad();
                    }
                    ++i;
                    if (!cfws()) {
                        return bad();
                    }
                    if (i >= s.size()) {
                        break;   // a ";" at the end
                    }
                    std::string method;
                    if (!value_of(method, true) || !keyword(method)) {
                        return bad();
                    }
                    if (!cfws()) {
                        return bad();
                    }
                    if (i < s.size() && s[i] == '/') {   // a method's version
                        ++i;
                        cfws();
                        value_of(word, true);
                        cfws();
                    }
                    if (net::detail::mail_iequal(method, "none") && (i >= s.size() || s[i] == ';')) {
                        none = true;
                        continue;
                    }
                    if (i >= s.size() || s[i] != '=') {
                        return bad();
                    }
                    ++i;
                    authentication_results::method_result m;
                    m.method = string(net::detail::mail_lowered(method));
                    if (!cfws() || i >= s.size() || s[i] == '"' || !value_of(word, false) || !keyword(word)) {
                        return bad();   // a result is a keyword (RFC 8601 §2.2)
                    }
                    m.result = string(net::detail::mail_lowered(word));
                    for (;;) {
                        if (!cfws()) {
                            return bad();
                        }
                        if (i >= s.size() || s[i] == ';') {
                            break;
                        }
                        std::string ptype;
                        if (!value_of(ptype, true) || !keyword(ptype)) {
                            return bad();
                        }
                        cfws();
                        if (net::detail::mail_iequal(ptype, "reason") && i < s.size() && s[i] == '=') {
                            ++i;
                            cfws();
                            if (!value_of(word, false)) {
                                return bad();
                            }
                            m.reason = string(word);
                            continue;
                        }
                        if (i >= s.size() || s[i] != '.') {
                            return bad();
                        }
                        ++i;
                        cfws();
                        std::string property;
                        if (!value_of(property, true) || !keyword(property)) {
                            return bad();
                        }
                        cfws();
                        if (i >= s.size() || s[i] != '=') {
                            return bad();
                        }
                        ++i;
                        cfws();
                        if (!value_of(word, false)) {
                            return bad();
                        }
                        m.properties.push_back({string(net::detail::mail_lowered(ptype) + "." + net::detail::mail_lowered(property)), string(word)});
                    }
                    r.results.push_back(std::move(m));
                }
                if (none && !r.results.empty()) {
                    return bad();
                }
                return r;
        }
    }
}

namespace sgcl::inline v1::net::smtp {
    auto authentication_results::to_string() const -> string {
        auto token = [](std::string_view v) {
            if (v.empty()) {
                return false;
            }
            for (char c : v) {
                if (unsigned(c) <= 0x20 || unsigned(c) >= 0x7F || std::string_view("()<>,;:\\\"/[]?=").find(c) != std::string_view::npos) {
                    return false;
                }
            }
            return true;
        };
        auto put = [&](std::string& out, std::string_view v, bool address) {
            // a property's value may be an address or a domain, dots and "@" included
            std::string_view check = v;
            std::string plain;
            if (address) {
                for (char c : v) {
                    plain += c == '@' ? 'a' : c;
                }
                check = plain;
            }
            if (token(check)) {
                out += v;
                return;
            }
            out += '"';
            for (char c : v) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                }
                out += c;
            }
            out += '"';
        };
        std::string out;
        put(out, authserv_id.as_string_view(), true);
        if (results.empty()) {
            out += "; none";
            return string(out);
        }
        for (auto& m : results) {
            out += "; ";
            out += m.method.as_string_view();
            out += '=';
            out += m.result.as_string_view();
            if (!m.reason.empty()) {
                out += " reason=";
                put(out, m.reason.as_string_view(), false);
            }
            for (auto& p : m.properties) {
                out += ' ';
                out += p.first.as_string_view();
                out += '=';
                put(out, p.second.as_string_view(), true);
            }
        }
        return string(out);
    }
}

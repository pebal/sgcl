//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/smtp/envelope.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>

#include <sgcl/net/smtp/envelope.h>
#include <string>
#include <string_view>

#include <cstddef>

namespace sgcl::inline v1::net::smtp {
    optional<reply> reply_of(const io::error& e) noexcept {
        if (e.code() != errc::smtp_reply && e.code() != errc::smtp_auth_failed) {
            return nullopt;
        }
        std::string_view p = e.path().as_string_view();
        if (p.size() < 3 || p[0] < '2' || p[0] > '5' || p[1] < '0' || p[1] > '9' || p[2] < '0' || p[2] > '9') {
            return nullopt;
        }
        reply r;
        r.code = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
        p.remove_prefix(3);
        if (!p.empty() && p.front() == ' ') {
            p.remove_prefix(1);
        }
        // "5.1.1 " when it is there
        size_t sp = p.find(' ');
        std::string_view first = p.substr(0, sp);
        auto digits = [](std::string_view s) {
            if (s.empty() || s.size() > 3) {
                return false;
            }
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            return true;
        };
        size_t d1 = first.find('.');
        size_t d2 = d1 == std::string_view::npos ? std::string_view::npos : first.find('.', d1 + 1);
        if (d2 != std::string_view::npos && first.size() >= 5 && first[0] == p[0] && first[0] - '0' == r.code / 100 && digits(first.substr(0, d1))
            && digits(first.substr(d1 + 1, d2 - d1 - 1)) && digits(first.substr(d2 + 1))) {
            r.enhanced = string(first);
            p = sp == std::string_view::npos ? std::string_view() : p.substr(sp + 1);
        }
        std::string text;
        for (size_t i = 0; i < p.size(); ++i) {
            if (p[i] == ';' && i + 1 < p.size() && p[i + 1] == ' ') {
                text += '\n';
                ++i;
            } else {
                text += p[i];
            }
        }
        r.text = string(text);
        return r;
    }
}

namespace sgcl::inline v1::net::smtp {
    auto reply::to_string() const -> string {
        std::string out = std::to_string(code);
        if (!enhanced.empty()) {
            out += ' ';
            out += enhanced.as_string_view();
        }
        if (!text.empty()) {
            out += ' ';
            for (char c : text.as_string_view()) {
                if (c == '\n') {
                    out += "; ";
                } else {
                    out += c;
                }
            }
        }
        return string(out);
    }
}

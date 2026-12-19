//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/criteria.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/net/imap/criteria.h>
#include <sgcl/time/date.h>
#include <src/net/imap/detail/syntax.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap {
    criteria operator&&(const criteria& a, const criteria& b) noexcept {
        if (a._text.empty()) {
            return b;
        }
        if (b._text.empty()) {
            return a;
        }
        return criteria(a._text + " " + b._text, false);
    }

    auto criteria::_single_text() const noexcept -> string {
        if (_text.empty()) {
            return string("ALL");
        }
        if (_single) {
            return _text;
        }
        return "(" + _text + ")";
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        void put_argument(std::string& out, std::string_view s) {
            out += '\0';
            for (char c : s) {
                if (c != '\0') {
                    out += c;
                }
            }
            out += '\0';
        }
    }

    criteria criteria::header(string_view field, string_view value) noexcept {
        std::string t = "HEADER ";
        detail::put_argument(t, field);
        t += ' ';
        detail::put_argument(t, value);
        return criteria(string(t), true);
    }

    auto criteria::to_string() const noexcept -> string {
        if (_text.empty()) {
            return string("ALL");
        }
        std::string out;
        std::string_view t = _text.as_string_view();
        size_t i = 0;
        while (i < t.size()) {
            if (t[i] == '\0') {
                const size_t end = t.find('\0', i + 1);
                detail::put_quoted(out, t.substr(i + 1, end - i - 1));
                i = end + 1;
            } else {
                out += t[i++];
            }
        }
        return string(out);
    }

    criteria criteria::_key_string(const char* k, string_view s) noexcept {
        std::string t = k;
        t += ' ';
        detail::put_argument(t, s);
        return criteria(string(t), true);
    }

    criteria criteria::_key_atom(const char* k, string_view s) noexcept {
        std::string t = k;
        t += ' ';
        bool atom = !s.empty();
        for (unsigned char c : s) {
            atom &= detail::atom_char(c);
        }
        if (atom) {
            t += s;
        } else {
            detail::put_argument(t, s);
        }
        return criteria(string(t), true);
    }

    criteria criteria::_key_number(const char* k, uint64_t n) noexcept {
        std::string t = k;
        t += ' ';
        detail::put_number(t, n);
        return criteria(string(t), true);
    }

    criteria criteria::_key_date(const char* k, const time::date& d) noexcept {
        std::string t = k;
        t += ' ';
        t += detail::format_date(detail::days_from_civil(d.year(), unsigned(int(d.month())), unsigned(d.day())));
        return criteria(string(t), true);
    }
}

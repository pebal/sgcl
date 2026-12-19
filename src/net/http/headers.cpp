//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/headers.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::http {
    auto headers::get_all(string_view name) const noexcept -> vector<string> {
        vector<string> out;
        for (auto& f : _fields) {
            if (detail::iequal(f.first.as_string_view(), name)) {
                out.push_back(string(f.second));
            }
        }
        return out;
    }

    auto headers::date(string_view name) const noexcept -> optional<time::datetime> {
        for (auto& f : _fields) {
            if (detail::iequal(f.first.as_string_view(), name)) {
                auto t = time::datetime::parse(f.second.as_string_view(), time::http);
                if (!t) {
                    return nullopt;
                }
                return *t;
            }
        }
        return nullopt;
    }

    namespace detail {
        bool HeadersAccess::has_token(const headers& h, std::string_view name, std::string_view token) noexcept {
            for (auto& f : h._fields) {
                if (!iequal(f.first.as_string_view(), name)) {
                    continue;
                }
                std::string_view v = f.second.as_string_view();
                while (!v.empty()) {
                    auto comma = v.find(',');
                    auto item = trim_ows(v.substr(0, comma));
                    if (iequal(item, token)) {
                        return true;
                    }
                    if (comma == std::string_view::npos) {
                        break;
                    }
                    v.remove_prefix(comma + 1);
                }
            }
            return false;
        }
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        std::string printable(std::string_view s) noexcept {
            std::string out;
            for (unsigned char c : s) {
                if (c >= 0x20 && c < 0x7F) {
                    out += char(c);
                } else {
                    static const char digits[] = "0123456789ABCDEF";
                    out += "\\x";
                    out += digits[c >> 4];
                    out += digits[c & 15];
                }
            }
            return out;
        }
    }

    auto headers::get(string_view name) const noexcept -> string {
        for (auto& f : _fields) {
            if (detail::iequal(f.first.as_string_view(), name)) {
                return string(f.second);
            }
        }
        return string();
    }

    bool headers::contains(string_view name) const noexcept {
        for (auto& f : _fields) {
            if (detail::iequal(f.first.as_string_view(), name)) {
                return true;
            }
        }
        return false;
    }

    headers& headers::set(const string& name, const string& value) noexcept {
        const string& v = value;
        bool found = false;
        size_t kept = 0;
        for (size_t i = 0; i < _fields.size(); ++i) {
            if (detail::iequal(_fields[i].first.as_string_view(), name.as_string_view())) {
                if (found) {
                    continue;
                }
                found = true;
                _fields[i].second = v.as_slice();
            }
            if (kept != i) {
                _fields[kept] = _fields[i];
            }
            ++kept;
        }
        if (found) {
            _fields.resize(kept);
        } else {
            _push(Field(name.as_slice(), v.as_slice()));
        }
        return *this;
    }

    headers& headers::erase(string_view name) noexcept {
        size_t kept = 0;
        for (size_t i = 0; i < _fields.size(); ++i) {
            if (detail::iequal(_fields[i].first.as_string_view(), name)) {
                continue;
            }
            if (kept != i) {
                _fields[kept] = _fields[i];
            }
            ++kept;
        }
        _fields.resize(kept);
        return *this;
    }

    namespace detail {
        auto HeadersAccess::find(const headers& h, std::string_view name) noexcept -> optional<std::string_view> {
            for (auto& f : h._fields) {
                if (iequal(f.first.as_string_view(), name)) {
                    return f.second.as_string_view();
                }
            }
            return nullopt;
        }

        size_t HeadersAccess::count(const headers& h, std::string_view name) noexcept {
            size_t n = 0;
            for (auto& f : h._fields) {
                n += iequal(f.first.as_string_view(), name) ? 1 : 0;
            }
            return n;
        }

        optional<string> invalid_field(const headers& h) {
            for (auto& f : HeadersAccess::fields(h)) {
                if (!is_token(f.first.as_string_view())) {
                    return string("invalid header name: " + printable(f.first.as_string_view()));
                }
                for (unsigned char c : f.second.as_string_view()) {
                    if (!field_value_char(c)) {
                        return string("invalid header value: " + printable(f.first.as_string_view()));
                    }
                }
            }
            return nullopt;
        }

        void add_vary(headers& h, std::string_view name) noexcept {
            if (!HeadersAccess::has_token(h, "vary", name) && !HeadersAccess::has_token(h, "vary", "*")) {
                h.add("Vary", string(name));
            }
        }
    }
}

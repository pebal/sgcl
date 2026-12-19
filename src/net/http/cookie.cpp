//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/cookie.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/http/cookie.h>
#include <charconv>
#include <algorithm>
#include <chrono>
#include <string>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        optional<string> request_cookie(const headers& h, string_view name) noexcept {
            auto v = request_cookie_view(h, name);
            if (!v) {
                return nullopt;
            }
            return string(*v);
        }

        optional<string_view> request_cookie_view(const headers& h, string_view name) noexcept {
            for (auto& f : HeadersAccess::fields(h)) {
                if (!iequal(f.first.as_string_view(), "cookie")) {
                    continue;
                }
                std::string_view v = f.second.as_string_view();
                while (!v.empty()) {
                    auto semi = v.find(';');
                    auto part = trim_ows(v.substr(0, semi));
                    auto eq = part.find('=');
                    if (eq != std::string_view::npos) {
                        auto n = trim_ows(part.substr(0, eq));
                        if (n == name && is_token(n)) {
                            auto value = cookie_unquote(trim_ows(part.substr(eq + 1)));
                            bool ok = true;
                            for (char c : value) {
                                ok = ok && (cookie_octet(uint8_t(c)) || c == ' ' || c == ',');
                            }
                            if (ok) {
                                return value;
                            }
                        }
                    }
                    if (semi == std::string_view::npos) {
                        break;
                    }
                    v.remove_prefix(semi + 1);
                }
            }
            return nullopt;
        }
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        optional<time::datetime> cookie_date(std::string_view v) noexcept {
            auto delimiter = [](uint8_t c) {
                return c == 0x09 || (c >= 0x20 && c <= 0x2F) || (c >= 0x3B && c <= 0x40) || (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E);
            };
            auto digit = [](char c) { return c >= '0' && c <= '9'; };
            // 1*max DIGIT at the front, and then nothing or a non-digit
            auto digits = [&](std::string_view t, size_t min, size_t max, int& out) {
                size_t n = 0;
                int value = 0;
                while (n < t.size() && digit(t[n])) {
                    value = value * 10 + (t[n] - '0');
                    ++n;
                    if (n > max) {
                        return false;
                    }
                }
                if (n < min) {
                    return false;
                }
                out = value;
                return true;
            };
            bool found_time = false, found_day = false, found_month = false, found_year = false;
            int hour = 0, minute = 0, second = 0, day = 0, month = 0, year = 0;
            size_t i = 0;
            while (i < v.size()) {
                while (i < v.size() && delimiter(uint8_t(v[i]))) {
                    ++i;
                }
                size_t from = i;
                while (i < v.size() && !delimiter(uint8_t(v[i]))) {
                    ++i;
                }
                auto token = v.substr(from, i - from);
                if (token.empty()) {
                    continue;
                }
                if (!found_time) {
                    // time-field ":" time-field ":" time-field, then nothing or a non-digit
                    int h, m, s;
                    auto c1 = token.find(':');
                    auto c2 = c1 == std::string_view::npos ? c1 : token.find(':', c1 + 1);
                    auto whole = [&](std::string_view t, int& out) {
                        return !t.empty() && t.size() <= 2 && std::all_of(t.begin(), t.end(), digit) && digits(t, 1, 2, out);
                    };
                    if (c2 != std::string_view::npos && whole(token.substr(0, c1), h) && whole(token.substr(c1 + 1, c2 - c1 - 1), m)
                        && digits(token.substr(c2 + 1), 1, 2, s)) {
                        found_time = true;
                        hour = h;
                        minute = m;
                        second = s;
                        continue;
                    }
                }
                int n;
                if (!found_day && digits(token, 1, 2, n)) {
                    found_day = true;
                    day = n;
                    continue;
                }
                if (!found_month && token.size() >= 3) {
                    static constexpr const char* Months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
                    int found = 0;
                    for (int k = 0; k < 12 && !found; ++k) {
                        if (iequal(token.substr(0, 3), Months[k])) {
                            found = k + 1;
                        }
                    }
                    if (found) {
                        found_month = true;
                        month = found;
                        continue;
                    }
                }
                if (!found_year && digits(token, 2, 4, n)) {
                    found_year = true;
                    year = n;
                    continue;
                }
            }
            if (year >= 70 && year <= 99) {
                year += 1900;
            } else if (year <= 69) {
                year += 2000;
            }
            if (!found_time || !found_day || !found_month || !found_year || day < 1 || day > 31 || year < 1601 || hour > 23 || minute > 59 || second > 59) {
                return nullopt;
            }
            if (!time::date::is_valid(year, month, day)) {
                return nullopt;
            }
            auto days = static_cast<std::chrono::sys_days>(time::date(year, month, day)).time_since_epoch().count();
            int64_t secs = int64_t(days) * 86400 + hour * 3600 + minute * 60 + second;
            return time::datetime::from_unix(secs, time::zone::utc());
        }
    }

    string cookie::to_string() const {
        if (!detail::is_token(name.as_string_view())) {
            throw invalid_argument("http::cookie: a name must be a token of RFC 6265");
        }
        string when = expires ? expires->format(time::http) : string();
        char age[24];
        size_t age_n = 0;
        if (max_age) {
            int64_t secs = max_age->nanoseconds() / 1000000000;
            age_n = size_t(std::to_chars(age, age + sizeof age, secs > 0 ? secs : int64_t(0)).ptr - age);
        }
        auto write = [&](auto&& put) {
            put(name.as_string_view());
            put(std::string_view("="));
            bool quote = false;
            for (char c : value.as_string_view()) {
                quote = quote || (!detail::cookie_octet(uint8_t(c)) && (c == ' ' || c == ','));
            }
            if (quote) {
                put(std::string_view("\""));
            }
            for (char c : value.as_string_view()) {
                if (detail::cookie_octet(uint8_t(c)) || c == ' ' || c == ',') {
                    put(std::string_view(&c, 1));
                }
            }
            if (quote) {
                put(std::string_view("\""));
            }
            if (!path.empty()) {
                put(std::string_view("; Path="));
                for (char c : path.as_string_view()) {
                    if (uint8_t(c) >= 0x20 && uint8_t(c) < 0x7F && c != ';') {
                        put(std::string_view(&c, 1));
                    }
                }
            }
            if (!domain.empty()) {
                auto d = domain.as_string_view();
                if (d.front() == '.') {
                    d.remove_prefix(1);
                }
                bool ok = !d.empty() && d.front() != '.';   // "..x" is no host name, and a reader would take one dot off again
                for (char c : d) {
                    ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_');
                }
                if (ok) {
                    put(std::string_view("; Domain="));
                    put(d);
                }
            }
            if (expires) {
                put(std::string_view("; Expires="));
                put(when.as_string_view());
            }
            if (max_age) {
                put(std::string_view("; Max-Age="));
                put(std::string_view(age, age_n));
            }
            if (http_only) {
                put(std::string_view("; HttpOnly"));
            }
            if (secure) {
                put(std::string_view("; Secure"));
            }
            if (detail::iequal(same_site.as_string_view(), "strict")) {
                put(std::string_view("; SameSite=Strict"));
            } else if (detail::iequal(same_site.as_string_view(), "lax")) {
                put(std::string_view("; SameSite=Lax"));
            } else if (detail::iequal(same_site.as_string_view(), "none")) {
                put(std::string_view("; SameSite=None"));
            }
            if (partitioned) {
                put(std::string_view("; Partitioned"));
            }
        };
        size_t n = 0;
        write([&](std::string_view piece) {
            n += piece.size();
        });
        return sgcl::detail::StringAccess::filled<string>(n, [&](char* at) {
            write([&](std::string_view piece) {
                sgcl::detail::copy_bytes(at, piece.data(), piece.size());
                at += piece.size();
            });
        });
    }

    optional<cookie> detail::parse_cookie(string_view field) noexcept {
        std::string_view v = field;
        auto semi = v.find(';');
        auto pair = detail::trim_ows(v.substr(0, semi));
        auto eq = pair.find('=');
        if (eq == std::string_view::npos) {
            return nullopt;
        }
        auto n = detail::trim_ows(pair.substr(0, eq));
        if (!detail::is_token(n)) {
            return nullopt;
        }
        cookie c;
        c.name = string(n);
        c.value = string(detail::cookie_unquote(detail::trim_ows(pair.substr(eq + 1))));
        v = semi == std::string_view::npos ? std::string_view() : v.substr(semi + 1);
        while (!v.empty()) {
            semi = v.find(';');
            auto attr = detail::trim_ows(v.substr(0, semi));
            v = semi == std::string_view::npos ? std::string_view() : v.substr(semi + 1);
            auto aeq = attr.find('=');
            auto key = detail::trim_ows(attr.substr(0, aeq));
            auto val = aeq == std::string_view::npos ? std::string_view() : detail::trim_ows(attr.substr(aeq + 1));
            if (detail::iequal(key, "secure")) {
                c.secure = true;
            } else if (detail::iequal(key, "httponly")) {
                c.http_only = true;
            } else if (detail::iequal(key, "partitioned")) {
                c.partitioned = true;
            } else if (detail::iequal(key, "path")) {
                if (!val.empty() && val.front() == '/') {
                    c.path = string(val);
                }
            } else if (detail::iequal(key, "domain")) {
                if (!val.empty() && val.front() == '.') {
                    val.remove_prefix(1);
                }
                std::string d(val);
                for (auto& ch : d) {
                    ch = detail::ascii_lower(ch);
                }
                if (!d.empty()) {
                    c.domain = string(std::string_view(d));
                }
            } else if (detail::iequal(key, "expires")) {
                if (auto t = detail::cookie_date(val)) {
                    c.expires = *t;
                }
            } else if (detail::iequal(key, "max-age")) {
                // §5.2.2: an optional '-' and digits, else the attribute is
                // ignored; a number of any length, leading zeros among it,
                // and one past 18 digits saturates (it is past duration's
                // range anyway) without the sum overflowing
                std::string_view digits = val;
                bool negative = !digits.empty() && digits.front() == '-';
                if (negative) {
                    digits.remove_prefix(1);
                }
                bool ok = !digits.empty();
                int64_t secs = 0;
                size_t significant = 0;
                for (size_t i = 0; ok && i < digits.size(); ++i) {
                    ok = digits[i] >= '0' && digits[i] <= '9';
                    significant += significant || digits[i] != '0';
                    if (significant <= 18) {
                        secs = secs * 10 + (digits[i] - '0');
                    }
                }
                if (ok) {
                    c.max_age = negative || secs == 0 ? duration::zero()
                              : significant > 18      ? duration::max()
                                                      : duration(std::chrono::seconds(secs));
                }
            } else if (detail::iequal(key, "samesite")) {
                if (detail::iequal(val, "strict")) {
                    c.same_site = "Strict";
                } else if (detail::iequal(val, "lax")) {
                    c.same_site = "Lax";
                } else if (detail::iequal(val, "none")) {
                    c.same_site = "None";
                }
            }
        }
        return c;
    }
}

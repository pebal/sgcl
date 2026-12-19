//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/normalize.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/normalize_tables.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail {
        bool quick_check_text(std::string_view text, unsigned form, bool& maybe) noexcept {
            uint8_t last = 0;
            maybe = false;
            // gathered without a branch and asked at the end: a branch on
            // every code point cost the check a tenth of its time
            bool invalid = false;
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                invalid |= (c == utf8::replacement) & (n == 1);
                i += n;
                uint8_t cc = ccc_fn(c);
                if (last > cc && cc != 0) {
                    return false;          // the marks are out of order
                }
                unsigned q = quick_check(c, form);
                if (q == QuickCheckNo) {
                    return false;
                }
                if (q == QuickCheckMaybe) {
                    maybe = true;
                }
                last = cc;
            }
            return !invalid;               // not UTF-8: a byte U+FFFD replaces
        }
    }

    bool equal_normalized(string_view a, string_view b) noexcept {
        if (a == b) {
            return true;
        }
        detail::Lent<detail::CodePoints> x;
        detail::Lent<detail::CodePoints> y;
        detail::normalized_points(a, nfd, *x);
        detail::normalized_points(b, nfd, *y);
        return *x == *y;
    }

    int compare_normalized(string_view a, string_view b) noexcept {
        detail::Lent<detail::CodePoints> xs;
        detail::Lent<detail::CodePoints> ys;
        detail::normalized_points(a, nfd, *xs);
        detail::normalized_points(b, nfd, *ys);
        auto& x = *xs;
        auto& y = *ys;
        size_t n = std::min(x.size(), y.size());
        for (size_t i = 0; i < n; ++i) {
            if (x[i] != y[i]) {
                return x[i] < y[i] ? -1 : 1;
            }
        }
        return x.size() == y.size() ? 0 : (x.size() < y.size() ? -1 : 1);
    }

    size_t hash_normalized(string_view text) noexcept {
        size_t h = 14695981039346656037ull;
        detail::Lent<detail::CodePoints> points;
        detail::normalized_points(text, nfd, *points);
        for (auto c : *points) {
            h = (h ^ size_t(c)) * 1099511628211ull;
        }
        return h;
    }

    string without_marks(const string& text) {
        auto v = text.as_string_view();
        if (utf8::all_ascii(v)) {
            return text;
        }
        detail::Lent<detail::CodePoints> points;
        detail::normalized_points(v, nfd, *points);
        // the marks dropped in place: what is kept never runs ahead of
        // what is read
        auto& p = *points;
        size_t kept = 0;
        for (auto c : p) {
            if (detail::category_of_fn(c) != category::nonspacing_mark) {
                p[kept++] = c;
            }
        }
        p.resize(kept);
        detail::compose_buffer(p);
        auto made = detail::encoded(p);
        return made == text ? text : made;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        void compose_buffer(CodePoints& buffer) noexcept {
            if (buffer.empty()) {
                return;
            }
            size_t starter = 0;
            size_t written = 1;
            int last = -1;
            for (size_t i = 1; i < buffer.size(); ++i) {
                char32_t c = buffer[i];
                int cc = ccc_fn(c);
                char32_t composite = (last < cc || last == -1) ? compose_pair(buffer[starter], c) : 0;
                if (composite) {
                    buffer[starter] = composite;
                    continue;
                }
                if (cc == 0) {
                    starter = written;
                    last = -1;
                } else {
                    last = cc;
                }
                buffer[written++] = c;
            }
            buffer.resize(written);
        }

        string encoded(const CodePoints& points) {
            size_t bytes = 0;
            for (auto c : points) {
                bytes += utf8::width(c);
            }
            // straight into the string's object: each byte written once
            return sgcl::detail::StringAccess::bounded<string>(bytes, [&](char* chars) {
                char* at = chars;
                for (auto c : points) {
                    at += utf8::encode(c, at);
                }
                return size_t(at - chars);
            });
        }
    }
}

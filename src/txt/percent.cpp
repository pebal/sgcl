//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/percent.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/percent.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::txt {
    namespace percent {
        string encode(const string& text, percent_set keep) {
            auto v = text.as_string_view();
            // A pass that counts the escapes, then the text written once
            // into a string of the size they make: the same object when
            // nothing is escaped
            size_t escaped = 0;
            for (char c : v) {
                escaped += !keep.holds(c);
            }
            if (escaped == 0) {
                return text;
            }
            return sgcl::detail::StringAccess::filled<string>(v.size() + 2 * escaped, [&](char* out) {
                static constexpr char Digits[] = "0123456789ABCDEF";
                for (char c : v) {
                    if (keep.holds(c)) {
                        *out++ = c;
                        continue;
                    }
                    *out++ = '%';
                    *out++ = Digits[uint8_t(c) >> 4];
                    *out++ = Digits[uint8_t(c) & 15];
                }
            });
        }

        optional<string> decode(const string& text) noexcept {
            auto v = text.as_string_view();
            auto nibble = [](char c) {
                if (c >= '0' && c <= '9') {
                    return c - '0';
                }
                if (c >= 'a' && c <= 'f') {
                    return c - 'a' + 10;
                }
                if (c >= 'A' && c <= 'F') {
                    return c - 'A' + 10;
                }
                return -1;
            };
            // A pass that checks the escapes and counts them, then the
            // bytes written once into a string of the size that leaves:
            // the same object when there is none
            size_t escapes = 0;
            for (size_t i = 0; i < v.size(); ++i) {
                if (v[i] != '%') {
                    continue;
                }
                if (i + 2 >= v.size() || nibble(v[i + 1]) < 0 || nibble(v[i + 2]) < 0) {
                    return nullopt;
                }
                ++escapes;
                i += 2;
            }
            if (escapes == 0) {
                return text;
            }
            return sgcl::detail::StringAccess::filled<string>(v.size() - 2 * escapes, [&](char* out) {
                for (size_t i = 0; i < v.size(); ++i) {
                    if (v[i] != '%') {
                        *out++ = v[i];
                        continue;
                    }
                    *out++ = char(nibble(v[i + 1]) * 16 + nibble(v[i + 2]));
                    i += 2;
                }
            });
        }
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/config_values.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>

#include <sgcl/encoding/detail/config_values.h>
#include <charconv>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::encoding::detail {
    optional<int64_t> config_int(std::string_view s) noexcept {
        s = config_trim(s);
        if (!s.empty() && s.front() == '+') {
            s.remove_prefix(1);
            if (!s.empty() && s.front() == '-') {
                return nullopt;
            }
        }
        int64_t v = 0;
        auto r = std::from_chars(s.data(), s.data() + s.size(), v);
        if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size()) {
            return nullopt;
        }
        return v;
    }

    optional<double> config_double(std::string_view s) noexcept {
        s = config_trim(s);
        if (!s.empty() && s.front() == '+') {
            s.remove_prefix(1);
            if (!s.empty() && s.front() == '-') {
                return nullopt;
            }
        }
        double v = 0;
        auto r = std::from_chars(s.data(), s.data() + s.size(), v);
        if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size()) {
            return nullopt;
        }
        return v;
    }

    optional<bool> config_bool(std::string_view s) noexcept {
        s = config_trim(s);
        char low[6] = {};
        if (s.empty() || s.size() > 5) {
            return nullopt;
        }
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            low[i] = c >= 'A' && c <= 'Z' ? char(c | 32) : c;
        }
        std::string_view l(low, s.size());
        if (l == "true" || l == "yes" || l == "on" || l == "1") {
            return true;
        }
        if (l == "false" || l == "no" || l == "off" || l == "0") {
            return false;
        }
        return nullopt;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/distance.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/utf8.h>
#include <sgcl/txt/distance.h>
#include <src/txt/detail/distance.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail::distance {
        void units_of(std::string_view s, bool wide, Units& u) {
            if (!wide) {
                u.bytes = reinterpret_cast<const unsigned char*>(s.data());
                u.size = s.size();
                return;
            }
            u.wide = true;
            u.points.reserve(s.size());
            for (size_t i = 0; i < s.size();) {
                auto [c, n] = utf8::decode(s, i);
                // an ill-formed byte: a unit of its own, unlike any code point
                u.points.push_back(n == 1 && static_cast<unsigned char>(s[i]) >= 0x80 ? char32_t(0x110000 + uint8_t(s[i])) : c);
                i += n;
            }
            u.size = u.points.size();
        }

        size_t run(Measure what, std::string_view a, std::string_view b, const distance_options& o) {
            bool wide = !o.bytes && !(utf8::all_ascii(a) && utf8::all_ascii(b));
            Units ua, ub;
            units_of(a, wide, ua);
            units_of(b, wide, ub);
            // the lengths alone: a distance is at least their difference
            if (what != Measure::lcs && (ua.size > ub.size ? ua.size - ub.size : ub.size - ua.size) > o.max) {
                return o.max + 1;
            }
            size_t d = wide ? measure(what, ua.points.data(), ua.size, ub.points.data(), ub.size)
                            : measure(what, ua.bytes, ua.size, ub.bytes, ub.size);
            return d > o.max ? o.max + 1 : d;
        }

        double jaro_run(std::string_view a, std::string_view b, const jaro_options& o, bool winkler) {
            bool wide = !o.bytes && !(utf8::all_ascii(a) && utf8::all_ascii(b));
            Units ua, ub;
            units_of(a, wide, ua);
            units_of(b, wide, ub);
            double j = wide ? jaro_of(ua.points.data(), ua.size, ub.points.data(), ub.size)
                            : jaro_of(ua.bytes, ua.size, ub.bytes, ub.size);
            if (!winkler || !(j > o.threshold)) {
                return j;
            }
            size_t prefix = 0, most = std::min({o.max_prefix, ua.size, ub.size});
            if (wide) {
                while (prefix < most && ua.points[prefix] == ub.points[prefix]) {
                    ++prefix;
                }
            } else {
                while (prefix < most && ua.bytes[prefix] == ub.bytes[prefix]) {
                    ++prefix;
                }
            }
            return j + double(prefix) * o.prefix_scale * (1 - j);
        }
    }
}

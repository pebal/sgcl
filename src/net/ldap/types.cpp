//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ldap/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/ldap/types.h>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::ldap {
    auto entry::get_all(string_view name) const -> vector<string> {
        for (auto& a : attributes) {
            if (detail::ldap_iequal(a.name.as_string_view(), name)) {
                return a.values;
            }
        }
        return vector<string>();
    }
}

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        bool ldap_iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                char x = a[i], y = b[i];
                x = char(x + (unsigned(x - 'A') < 26u) * 32);
                y = char(y + (unsigned(y - 'A') < 26u) * 32);
                if (x != y) {
                    return false;
                }
            }
            return true;
        }
    }

    auto entry::get(string_view name) const -> string {
        for (auto& a : attributes) {
            if (detail::ldap_iequal(a.name.as_string_view(), name) && !a.values.empty()) {
                return a.values[0];
            }
        }
        return string();
    }
}

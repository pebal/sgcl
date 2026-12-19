//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/path.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/path.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io::detail {
    bool is_local_path(std::string_view p) noexcept {
        if (p.empty() || p[0] == '/' || p.find('\\') != std::string_view::npos || p.find('\0') != std::string_view::npos) {
            return false;
        }
        int64_t depth = 0;
        while (!p.empty()) {
            auto slash = p.find('/');
            std::string_view part = p.substr(0, slash);
            p.remove_prefix(slash == std::string_view::npos ? p.size() : slash + 1);
            if (part.empty() || part == ".") {
                continue;
            }
            if (part == "..") {
                if (depth == 0) {
                    return false;
                }
                --depth;
            } else {
                ++depth;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::io::detail {
    bool link_stays_inside(std::string_view name, std::string_view target) noexcept {
        if (target.empty() || target[0] == '/') {
            return false;
        }
        const auto slash = name.rfind('/');
        std::string joined(slash == std::string_view::npos ? std::string_view() : name.substr(0, slash + 1));
        joined.append(target);
        return is_local_path(joined);
    }
}

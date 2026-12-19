//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/types.h>

#include <string_view>

namespace sgcl::inline v1::net::acme::detail {
    errc problem_code(std::string_view type) noexcept {
        if (type.substr(0, problem_prefix.size()) == problem_prefix) {
            std::string_view name = type.substr(problem_prefix.size());
            for (auto& t : problem_types) {
                if (t.name == name) {
                    return t.code;
                }
            }
        }
        return errc::unknown_problem;
    }
}

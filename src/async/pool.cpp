//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/pool.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/pool.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/core/string.h>

#include <atomic>
#include <string>

namespace sgcl::inline v1::async {
    namespace detail {
        constinit std::atomic<void (*)()> pool_room_test_hook = {nullptr};
    }

    auto pool_error::message() const -> string {
        switch (_reason) {
            case reason::closed: return "the pool is closed";
            case reason::timed_out: return "timed out";
            case reason::failed: break;
        }
        if (_detail.empty()) {
            return string("the resource could not be made");
        }
        std::string m = "the resource could not be made: ";
        sgcl::detail::append_escaped_controls(m, _detail.as_string_view());   // the factory's text: the program's or a peer's
        return string(m);
    }
}

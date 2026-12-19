//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/thrown.h
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <src/net/detail/thrown.h>

#include <exception>
#include <iostream>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    string thrown_text(std::string_view who, const std::exception_ptr& e) {
        if (e) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                return string::concat(who, " threw: ", std::string_view(x.what()));
            } catch (...) {
            }
        }
        return string::concat(who, " threw");
    }

    void tell_error(const function<void(const string&)>& on_error, std::string_view module, const string& what) noexcept {
        if (on_error) {
            try {
                on_error(what);
            } catch (...) {
            }
            return;
        }
        std::cerr << module << ": " << what.as_string_view() << '\n';
    }
}

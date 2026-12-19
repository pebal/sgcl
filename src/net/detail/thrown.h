//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what a server of net does with
// an exception a callable of the program throws inside a unit of a peer's
// work (a request, a session, a datagram; RULES §4 "Callbacks and
// conditions", DESIGN 1243 item 9, 1244): it catches it, tells on_error,
// ends that unit and goes on. These two make the line on_error is told and
// tell it; both run on the failure path alone

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/function.h>
#include <sgcl/core/string.h>

#include <exception>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    // "<who> threw: <what()>" for a std::exception, "<who> threw" for
    // anything else (a constant text: nothing of an object that is no
    // std::exception is read). `who` is the library's own text (a hook's
    // name, with what it was called for), never a peer's unescaped
    SGCL_API string thrown_text(std::string_view who, const std::exception_ptr& e);

    // `what` told to on_error, whose own throw is swallowed (a hook of the
    // log never skips a unit's cleanup); without on_error a line on stderr,
    // "<module>: <what>", as the servers' report writes
    SGCL_API void tell_error(const function<void(const string&)>& on_error, std::string_view module, const string& what) noexcept;
}

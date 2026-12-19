//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/once.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/async/once.h>

#include <exception>

namespace sgcl::inline v1::async {
    void once::_fail() noexcept {
        _error = std::current_exception();
        // the waiters woken quietly (DESIGN 1130): noexcept, its caller
        // rethrows the function's exception after it, and a wake where the
        // workers cannot start would end the program; their tasks are
        // queued for the workers' next start
        detail::QuietWakes quiet;
        _done.close();
    }
}

namespace sgcl::inline v1::async {
    void once::_rethrow() const {
        if (_error) {
            std::rethrow_exception(_error);
        }
    }
}

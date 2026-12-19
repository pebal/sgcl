//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/detail/value.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/error.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/async/coroutine.h>

#include <exception>
#include <string>

namespace sgcl::inline v1::slog::detail {
    std::string exception_text(const std::exception_ptr& e) noexcept {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            char type[256];
            async::detail::type_name(typeid(x), type, sizeof(type));
            std::string t(type);
            t += ": ";
            t += x.what();
            return t;
        } catch (...) {
            return "unknown exception";
        }
    }
}

namespace sgcl::inline v1::slog::detail {
    std::string io_error_text(const io::error& e) noexcept {
        std::string m(e.op().data(), e.op().size());
        if (!e.path().empty()) {
            m += ' ';
            m.append(e.path().data(), e.path().size());
        }
        if (!m.empty()) {
            m += ": ";
        }
        m += e.code().message();
        return m;
    }
}

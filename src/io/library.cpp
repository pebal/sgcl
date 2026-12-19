//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/library.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/library.h>
#include <src/io/detail/c_text.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/io/library_state.h>

#include <string>
#include <system_error>

namespace sgcl::inline v1::io {
    auto library::address(string_view name) const -> expected<void*, error> {
        return _get().address(name);
    }

    auto library::close() const -> expected<void, error> {
        return _get().close();
    }

    bool library::is_closed() const {
        return _get().is_closed();
    }

    auto library::path() const -> const string& {
        return _get().path();
    }

    auto library::_get() const -> detail::LibraryState& {
        if (!_state) [[unlikely]] {
            detail::used_empty("io::library");
        }
        return *_state;
    }

    namespace detail {
        auto LibraryAccess::make(void* handle, const string& path) noexcept -> library {
            return library(make_tracked<LibraryState>(handle, path));
        }
    }

    expected<library, error> open_library(const string& path, const library_options& options) noexcept {
        if (io::detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("open_library", path.as_string_view());
        }
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::open_library in a simulation run");
        }
#endif
        if (options.path_only && !path.contains('/')
#if defined(_WIN32)
            && !path.contains('\\')
#endif
        ) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "open_library", path));
        }
#if !defined(_WIN32)
        (void)::dlerror();
        void* h = ::dlopen(path.c_str(), (options.lazy ? RTLD_LAZY : RTLD_NOW) | (options.global ? RTLD_GLOBAL : RTLD_LOCAL));
        if (!h) {
            const char* why = ::dlerror();
            return detail::fail(error(errc::library, "open_library", string(why ? why : "dlopen")));
        }
        return detail::LibraryAccess::make(h, path);
#else
        (void)options;   // Windows binds every import at the load and has no RTLD_GLOBAL
        std::wstring wide = win::wide<std::wstring>(path.c_str(), int(path.size()));
        ::HINSTANCE__* h = win::load_library(wide.c_str());
        if (!h) {
            return detail::fail(error(error_code(int(win::GetLastError()), std::system_category()), "open_library", path));
        }
        return detail::LibraryAccess::make(h, path);
#endif
    }
}

namespace sgcl::inline v1::io {
    string library_file_name(string_view name) noexcept {
#if defined(_WIN32)
        return string(std::string(name).append(".dll"));
#elif defined(__APPLE__)
        return string(std::string("lib").append(name).append(".dylib"));
#else
        return string(std::string("lib").append(name).append(".so"));
#endif
    }
}

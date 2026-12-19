//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <type_traits>
#include <utility>

#if !defined(_WIN32)
#include <dlfcn.h>
#else
#include <sgcl/io/detail/win_library.h>
#include <string>
#endif

namespace sgcl::inline v1::io {
    // Dynamic libraries, loaded at run time (dlopen; LoadLibraryW on
    // Windows, written in detail/win_library.h): a plug-in, an optional
    // codec, a system library the program may do without. Go has the plugin
    // package (Go's own plug-ins only, never unloaded); this is the C ABI's.

    // How a library is loaded beyond the one-line form
    struct library_options {
        bool global = false;     // its symbols for the libraries loaded after it (RTLD_GLOBAL); default: its own (RTLD_LOCAL)
        bool lazy = false;       // a function bound at its first call (RTLD_LAZY); default: every one at the load (RTLD_NOW)
        bool path_only = false;  // a bare name (no '/') refused, invalid_argument: macOS's dyld looks for one in the working directory too
    };

    class library;

    namespace detail {
        // The system's handle of a loaded library, the object the handles
        // share. Its destructor does not unload: a function pointer taken
        // from the library is a plain pointer the handle knows nothing of,
        // and a sweep that unloaded the library under a call through one
        // would leave it jumping into unmapped code. close() unloads,
        // explicitly; a library never closed stays loaded to the end of the
        // process, as every library of Go's plugin package does
        class LibraryState;   // src/io/library_state.h (the library's alone)

        struct LibraryAccess;
    }

    // A loaded library as a handle: one tracked word to the state above,
    // copied and passed by value, the copies one library. Made by
    // open_library; a default-constructed one holds none (`!lib`):
    // operator bool and == work on it, every other operation throws
    // std::logic_error at the call (DESIGN 780).
    class library final {
    public:
        library() noexcept = default;

        // A function of the library, typed: lib.symbol<int(const char*)>("puts").
        // The type is the caller's word: nothing checks it against the
        // library's. The dynamic loader's text for a name it does not know
        // (errc::library); errc::closed after close()
        template<class F>
            requires std::is_function_v<F>
        SGCL_INLINE_HOT expected<F*, error> symbol(string_view name) const {
            auto p = address(name);
            if (!p) {
                return detail::fail(p);
            }
            return reinterpret_cast<F*>(*p);
        }

        // The address of a symbol: a variable's, or a function's untyped
        SGCL_API expected<void*, error> address(string_view name) const;

        // The library unloaded (dlclose): once; a second does nothing. A
        // pointer taken from it is not to be used after it
        SGCL_API expected<void, error> close() const;

        SGCL_API bool is_closed() const;

        // The path or the name it was opened with
        SGCL_API const string& path() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        SGCL_INLINE_HOT friend bool operator==(const library& a, const library& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::LibraryAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit library(tracked_ptr<detail::LibraryState> state) noexcept
        : _state(std::move(state)) {
        }

        SGCL_API detail::LibraryState& _get() const;

        SGCL_INLINE_HOT library(sgcl::detail::FromWord, const tracked_ptr<detail::LibraryState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LibraryState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LibraryState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::LibraryState> _state;
    };

    namespace detail {
        struct LibraryAccess {
            SGCL_API static library make(void* handle, const string& path) noexcept;
        };
    }

    // A library loaded (dlopen): a path, or a name the dynamic loader looks
    // for in its paths (library_file_name makes the platform's file name of
    // one); its functions bound at once and its symbols its own unless the
    // options say otherwise. The loader's text (errc::library, as the
    // error's path) when it cannot be loaded. A bare name on macOS: dyld
    // looks in the working directory too, after DYLD_LIBRARY_PATH and the
    // program's LC_RPATH, for a process that is not restricted (dlopen(3));
    // a program run in a directory others write to loads a library planted
    // there under the name. library_options::path_only refuses a bare name
    // (invalid_argument), for a program that names its libraries by path.
    // On Windows a bare name is looked for in the default directories alone,
    // never the current one (audit io-rest 1); on Linux the loader never
    // looks in the working directory for a bare name
    [[nodiscard]] SGCL_API expected<library, error> open_library(const string& path, const library_options& options = {}) noexcept;

    // The platform's file name of a library: "libz.dylib" for "z" on macOS,
    // "libz.so" on Linux, "z.dll" on Windows
    SGCL_API string library_file_name(string_view name) noexcept;
}

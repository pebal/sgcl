//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/library.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/library.h>
#include <src/io/detail/c_text.h>

#include <mutex>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io {
    namespace detail {
        // The text of a name no symbol has, in the loader's words for one
        // it does not find ("symbol not found"), made on the failure path
        SGCL_NOINLINE inline string missing_symbol(std::string_view name) noexcept {
            std::string t(name);
            t += ": symbol not found";
            return string(t);
        }

        class LibraryState final {
        public:
            SGCL_INLINE_HOT LibraryState(void* handle, const string& path) noexcept
            : _handle(handle), _path(path) {
            }

            expected<void*, error> address(std::string_view name) const noexcept {
                std::lock_guard g(_m);
                if (!_handle) {
                    return detail::fail(error(errc::closed, "symbol", _path));
                }
                if (nul_inside(name)) [[unlikely]] {
                    // names no symbol: the loader would look up the name cut
                    // at the NUL ("puts\0x" finding puts); the answer of a
                    // name the library lacks, before dlsym (DESIGN 1512)
                    return detail::fail(error(errc::library, "symbol", missing_symbol(name)));
                }
#if !defined(_WIN32)
                (void)::dlerror();   // the error of a call before this one is not this one's
                void* p = ::dlsym(_handle, CText(name).c_str());
                if (!p) {
                    const char* why = ::dlerror();
                    if (why) {
                        return detail::fail(error(errc::library, "symbol", string(why)));
                    }
                }
                return p;   // a symbol whose value is null is no error
#else
                void* p = win::library_symbol(static_cast<::HINSTANCE__*>(_handle), CText(name).c_str());
                if (!p) {
                    return detail::fail(error(error_code(int(win::GetLastError()), std::system_category()), "symbol", name));
                }
                return p;
#endif
            }

            expected<void, error> close() noexcept {
                std::lock_guard g(_m);
                if (!_handle) {
                    return {};
                }
                void* h = _handle;
                _handle = nullptr;
#if !defined(_WIN32)
                if (::dlclose(h) != 0) {
                    const char* why = ::dlerror();
                    return detail::fail(error(errc::library, "close", string(why ? why : "dlclose")));
                }
#else
                if (win::Dword e = win::free_library(static_cast<::HINSTANCE__*>(h))) {
                    return detail::fail(error(error_code(int(e), std::system_category()), "close", _path));
                }
#endif
                return {};
            }

            SGCL_INLINE_HOT bool is_closed() const noexcept {
                std::lock_guard g(_m);
                return !_handle;
            }

            SGCL_INLINE_HOT const string& path() const noexcept {
                return _path;
            }

        private:
            mutable std::mutex _m;   // a close beside a lookup of another thread
            void* _handle;
            string _path;
        };
    }
}

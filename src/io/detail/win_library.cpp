//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/win_library.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/win_library.h>

namespace sgcl::inline v1::io::detail::win {
#if (defined(_WIN32))
    Dword error_text(Dword code, wchar_t* buffer, Dword size) noexcept {
        Dword n = FormatMessageW(FormatMessageFromSystem | FormatMessageIgnoreInserts, nullptr, code, 0, buffer, size, nullptr);
        while (n > 0 && (buffer[n - 1] == L'\r' || buffer[n - 1] == L'\n' || buffer[n - 1] == L' ')) {
            buffer[--n] = 0;
        }
        return n;
    }

    ::HINSTANCE__* load_library(const wchar_t* path) noexcept {
        const wchar_t* p = path;
        bool separator = false;
        for (; *p; ++p) {
            separator = separator || *p == L'\\' || *p == L'/';
        }
        const bool drive = path[0] && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
        const bool unc = (path[0] == L'\\' || path[0] == L'/') && (path[1] == L'\\' || path[1] == L'/');
        const Dword flags = !separator ? LoadLibrarySearchDefaultDirs
                          : (drive || unc) ? (LoadLibrarySearchDllLoadDir | LoadLibrarySearchDefaultDirs)
                                           : Dword(0);
        return LoadLibraryExW(path, nullptr, flags);
    }
#endif
}

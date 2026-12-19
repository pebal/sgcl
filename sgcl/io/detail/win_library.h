//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // IWYU pragma: keep (SGCL_API of the Windows branch, the only code of the file); SGCL_API

#if defined(_WIN32)

#include <sgcl/io/detail/win_mapping.h>

#include <cstdarg>
#include <cstddef>

// Dynamic libraries on Windows (library.h: io::open_library, io::library):
// LoadLibraryExW of the UTF-8 path made wide, GetProcAddress, FreeLibrary,
// the system's text of an error from FormatMessageW (as UTF-16; the caller
// makes it UTF-8). Hard links (fs.h: io::link) are CreateHardLinkW. Written to
// the pattern of win_mapping.h (DESIGN 306): the SDK's declarations type for
// type, no windows.h: GetProcAddress returns FARPROC (FarProc, a pointer to
// a function; library_symbol casts it to the address it hands out) and
// FormatMessageW takes a va_list*, as the SDK declares them (DESIGN 1231:
// they were void* before, another type of one C entity, which did not
// compile beside windows.h). tests/io/win_declarations_first.cpp and
// win_declarations_after.cpp hold every declaration against windows.h in
// both orders (UNTESTED until the Windows machine). Written 2026-10-06
// against the Windows 10 SDK's libloaderapi.h, winbase.h and fileapi.h;
// compile-checked only
// (clang -target x86_64-pc-windows-msvc -fsyntax-only), not run: io's files
// are POSIX until the platform matrix.
struct HINSTANCE__;

namespace sgcl::inline v1::io::detail::win {
    // lint-rules-grep: ok the SDK's own declarations under its names, one entity with windows.h's (MSVC has no asm label; DESIGN 1231)
    extern "C" {
        __declspec(dllimport) ::HINSTANCE__* __stdcall LoadLibraryExW(const wchar_t* name, Handle file, Dword flags);
        __declspec(dllimport) Bool __stdcall FreeLibrary(::HINSTANCE__* module);
        __declspec(dllimport) FarProc __stdcall GetProcAddress(::HINSTANCE__* module, const char* name);
        __declspec(dllimport) Dword __stdcall FormatMessageW(Dword flags, const void* source, Dword message, Dword language, wchar_t* buffer, Dword size, std::va_list* arguments);
        __declspec(dllimport) Bool __stdcall CreateHardLinkW(const wchar_t* link, const wchar_t* target, ::_SECURITY_ATTRIBUTES* security);
    }

    inline constexpr Dword LoadLibrarySearchDllLoadDir = 0x00000100;    // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
    inline constexpr Dword LoadLibrarySearchDefaultDirs = 0x00001000;   // LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
    inline constexpr Dword FormatMessageFromSystem = 0x00001000;        // FORMAT_MESSAGE_FROM_SYSTEM
    inline constexpr Dword FormatMessageIgnoreInserts = 0x00000200;     // FORMAT_MESSAGE_IGNORE_INSERTS

    // The system's text of an error, in `buffer` (UTF-16, its line end
    // dropped); its length in characters, 0 when the system has none
    SGCL_API Dword error_text(Dword code, wchar_t* buffer, Dword size) noexcept;

    // A library loaded from its wide path; null and GetLastError() when not.
    // Never from the current directory (audit io-rest 1): a bare name
    // ("z.dll") is looked for in the default directories alone (the
    // program's, System32, those of AddDllDirectory:
    // LOAD_LIBRARY_SEARCH_DEFAULT_DIRS), and a full path's own dependencies
    // in its directory and those (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR, which
    // takes a fully qualified path only); a relative path with a separator
    // is the caller's, as the standard order takes it. UNTESTED here: the
    // Windows machine (P30)
    SGCL_API ::HINSTANCE__* load_library(const wchar_t* path) noexcept;

    inline void* library_symbol(::HINSTANCE__* module, const char* name) noexcept {
        return reinterpret_cast<void*>(GetProcAddress(module, name));   // a function's or a variable's address
    }

    inline Dword free_library(::HINSTANCE__* module) noexcept {
        return FreeLibrary(module) ? 0 : GetLastError();
    }
}

#endif

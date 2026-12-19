//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Windows declarations of sgcl/io/detail/win_mapping.h, win_library.h and
// win_terminal.h held against windows.h (DESIGN 306, 1231): they keep the
// SDK's names (MSVC has no asm label), so each is one entity with windows.h's
// and must be its declaration type for type, or a unit including both does not
// compile. Included last by tests/io/win_declarations_first.cpp (windows.h
// before the library's headers) and win_declarations_after.cpp (after them),
// both built without the precompiled header (tests/CMakeLists.txt), so that
// the unit compiling in either order is the first check; then the function
// types, the aliases, the copied constants, the layouts the library casts to
// the SDK's structures, and the imports' addresses against kernel32's exports.
// Windows only; UNTESTED until the Windows machine of the platform matrix.
#pragma once

#include <gtest/gtest.h>

#include <cstddef>
#include <type_traits>

namespace sgcl_test::win_declarations {
    namespace win = sgcl::io::detail::win;

    // the aliases
    static_assert(std::is_same_v<win::Handle, HANDLE>);
    static_assert(std::is_same_v<win::Dword, DWORD>);
    static_assert(std::is_same_v<win::Bool, BOOL>);
    static_assert(std::is_same_v<win::Size, SIZE_T>);
    static_assert(std::is_same_v<win::FarProc, FARPROC>);

    // the 24 functions: the type of each declaration is the SDK's
    // win_mapping.h
    static_assert(std::is_same_v<decltype(&win::CreateFileW), decltype(&::CreateFileW)>);
    static_assert(std::is_same_v<decltype(&win::GetFileSizeEx), decltype(&::GetFileSizeEx)>);
    static_assert(std::is_same_v<decltype(&win::CreateFileMappingW), decltype(&::CreateFileMappingW)>);
    static_assert(std::is_same_v<decltype(&win::OpenFileMappingW), decltype(&::OpenFileMappingW)>);
    static_assert(std::is_same_v<decltype(&win::MapViewOfFile), decltype(&::MapViewOfFile)>);
    static_assert(std::is_same_v<decltype(&win::UnmapViewOfFile), decltype(&::UnmapViewOfFile)>);
    static_assert(std::is_same_v<decltype(&win::FlushViewOfFile), decltype(&::FlushViewOfFile)>);
    static_assert(std::is_same_v<decltype(&win::FlushFileBuffers), decltype(&::FlushFileBuffers)>);
    static_assert(std::is_same_v<decltype(&win::VirtualQuery), decltype(&::VirtualQuery)>);
    static_assert(std::is_same_v<decltype(&win::CloseHandle), decltype(&::CloseHandle)>);
    static_assert(std::is_same_v<decltype(&win::GetLastError), decltype(&::GetLastError)>);
    static_assert(std::is_same_v<decltype(&win::MultiByteToWideChar), decltype(&::MultiByteToWideChar)>);
    static_assert(std::is_same_v<decltype(&win::_get_osfhandle), decltype(&::_get_osfhandle)>);
    static_assert(std::is_same_v<decltype(&win::_dup), decltype(&::_dup)>);
    static_assert(std::is_same_v<decltype(&win::_close), decltype(&::_close)>);
    // win_library.h
    static_assert(std::is_same_v<decltype(&win::LoadLibraryExW), decltype(&::LoadLibraryExW)>);
    static_assert(std::is_same_v<decltype(&win::FreeLibrary), decltype(&::FreeLibrary)>);
    static_assert(std::is_same_v<decltype(&win::GetProcAddress), decltype(&::GetProcAddress)>);
    static_assert(std::is_same_v<decltype(&win::FormatMessageW), decltype(&::FormatMessageW)>);
    static_assert(std::is_same_v<decltype(&win::CreateHardLinkW), decltype(&::CreateHardLinkW)>);
    // win_terminal.h
    static_assert(std::is_same_v<decltype(&win::GetConsoleMode), decltype(&::GetConsoleMode)>);
    static_assert(std::is_same_v<decltype(&win::SetConsoleMode), decltype(&::SetConsoleMode)>);
    static_assert(std::is_same_v<decltype(&win::GetConsoleScreenBufferInfo), decltype(&::GetConsoleScreenBufferInfo)>);
    static_assert(std::is_same_v<decltype(&win::GetStdHandle), decltype(&::GetStdHandle)>);

    // the copied constants
    static_assert(win::LoadLibrarySearchDllLoadDir == LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    static_assert(win::LoadLibrarySearchDefaultDirs == LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    static_assert(win::FormatMessageFromSystem == FORMAT_MESSAGE_FROM_SYSTEM);
    static_assert(win::FormatMessageIgnoreInserts == FORMAT_MESSAGE_IGNORE_INSERTS);
    static_assert(win::StdInputHandle == STD_INPUT_HANDLE && win::StdOutputHandle == STD_OUTPUT_HANDLE);
    static_assert(win::EnableProcessedInput == ENABLE_PROCESSED_INPUT && win::EnableLineInput == ENABLE_LINE_INPUT);
    static_assert(win::EnableEchoInput == ENABLE_ECHO_INPUT && win::EnableVirtualTerminalInput == ENABLE_VIRTUAL_TERMINAL_INPUT);
    static_assert(win::EnableProcessedOutput == ENABLE_PROCESSED_OUTPUT);
    // win_mapping.h's constants: tests/io/mapping.cpp

    // the layouts the library casts to the SDK's structures
    static_assert(sizeof(win::ScreenBufferInfo) == sizeof(CONSOLE_SCREEN_BUFFER_INFO));
    static_assert(offsetof(win::ScreenBufferInfo, size_x) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwSize.X));
    static_assert(offsetof(win::ScreenBufferInfo, size_y) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwSize.Y));
    static_assert(offsetof(win::ScreenBufferInfo, cursor_x) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwCursorPosition.X));
    static_assert(offsetof(win::ScreenBufferInfo, cursor_y) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwCursorPosition.Y));
    static_assert(offsetof(win::ScreenBufferInfo, attributes) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, wAttributes));
    static_assert(offsetof(win::ScreenBufferInfo, left) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, srWindow.Left));
    static_assert(offsetof(win::ScreenBufferInfo, top) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, srWindow.Top));
    static_assert(offsetof(win::ScreenBufferInfo, right) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, srWindow.Right));
    static_assert(offsetof(win::ScreenBufferInfo, bottom) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, srWindow.Bottom));
    static_assert(offsetof(win::ScreenBufferInfo, max_x) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwMaximumWindowSize.X));
    static_assert(offsetof(win::ScreenBufferInfo, max_y) == offsetof(CONSOLE_SCREEN_BUFFER_INFO, dwMaximumWindowSize.Y));
    static_assert(sizeof(win::MemoryInfo) == sizeof(MEMORY_BASIC_INFORMATION));
    static_assert(offsetof(win::MemoryInfo, base_address) == offsetof(MEMORY_BASIC_INFORMATION, BaseAddress));
    static_assert(offsetof(win::MemoryInfo, allocation_base) == offsetof(MEMORY_BASIC_INFORMATION, AllocationBase));
    static_assert(offsetof(win::MemoryInfo, allocation_protect) == offsetof(MEMORY_BASIC_INFORMATION, AllocationProtect));
    static_assert(offsetof(win::MemoryInfo, region_size) == offsetof(MEMORY_BASIC_INFORMATION, RegionSize));
    static_assert(offsetof(win::MemoryInfo, state) == offsetof(MEMORY_BASIC_INFORMATION, State));
    static_assert(offsetof(win::MemoryInfo, protect) == offsetof(MEMORY_BASIC_INFORMATION, Protect));
    static_assert(offsetof(win::MemoryInfo, type) == offsetof(MEMORY_BASIC_INFORMATION, Type));

    // An import's address against kernel32's export of the name, through a
    // volatile so that the compiler folds neither
    inline void expect_kernel32(const void* import, const char* name) {
        const HMODULE kernel32 = ::GetModuleHandleW(L"kernel32.dll");
        ASSERT_NE(kernel32, nullptr);
        const void* volatile exported = reinterpret_cast<const void*>(::GetProcAddress(kernel32, name));
        const void* volatile ours = import;
        EXPECT_EQ(ours, exported) << name;
    }

    // The kernel32 functions of the three headers (the CRT's _get_osfhandle,
    // _dup and _close are held by their types alone)
    inline void expect_the_symbols() {
        expect_kernel32(reinterpret_cast<const void*>(&win::CreateFileW), "CreateFileW");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetFileSizeEx), "GetFileSizeEx");
        expect_kernel32(reinterpret_cast<const void*>(&win::CreateFileMappingW), "CreateFileMappingW");
        expect_kernel32(reinterpret_cast<const void*>(&win::OpenFileMappingW), "OpenFileMappingW");
        expect_kernel32(reinterpret_cast<const void*>(&win::MapViewOfFile), "MapViewOfFile");
        expect_kernel32(reinterpret_cast<const void*>(&win::UnmapViewOfFile), "UnmapViewOfFile");
        expect_kernel32(reinterpret_cast<const void*>(&win::FlushViewOfFile), "FlushViewOfFile");
        expect_kernel32(reinterpret_cast<const void*>(&win::FlushFileBuffers), "FlushFileBuffers");
        expect_kernel32(reinterpret_cast<const void*>(&win::VirtualQuery), "VirtualQuery");
        expect_kernel32(reinterpret_cast<const void*>(&win::CloseHandle), "CloseHandle");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetLastError), "GetLastError");
        expect_kernel32(reinterpret_cast<const void*>(&win::MultiByteToWideChar), "MultiByteToWideChar");
        expect_kernel32(reinterpret_cast<const void*>(&win::LoadLibraryExW), "LoadLibraryExW");
        expect_kernel32(reinterpret_cast<const void*>(&win::FreeLibrary), "FreeLibrary");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetProcAddress), "GetProcAddress");
        expect_kernel32(reinterpret_cast<const void*>(&win::FormatMessageW), "FormatMessageW");
        expect_kernel32(reinterpret_cast<const void*>(&win::CreateHardLinkW), "CreateHardLinkW");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetConsoleMode), "GetConsoleMode");
        expect_kernel32(reinterpret_cast<const void*>(&win::SetConsoleMode), "SetConsoleMode");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetConsoleScreenBufferInfo), "GetConsoleScreenBufferInfo");
        expect_kernel32(reinterpret_cast<const void*>(&win::GetStdHandle), "GetStdHandle");
    }
}

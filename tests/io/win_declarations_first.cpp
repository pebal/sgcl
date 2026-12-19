//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Windows declarations of sgcl/io/detail/ against windows.h, included
// before the library's three headers (tests/io/win_declarations.h; DESIGN
// 1231). Built without the precompiled header (tests/CMakeLists.txt).
// Windows only.
#if defined(_WIN32)

#if !defined(NOMINMAX)
#define NOMINMAX 1
#endif
#include <io.h>        // _get_osfhandle, _dup, _close (the CRT's)
#include <windows.h>

#include <sgcl/io/detail/win_library.h>
#include <sgcl/io/detail/win_mapping.h>
#include <sgcl/io/detail/win_terminal.h>

#include <tests/io/win_declarations.h>

TEST(IoWinDeclarations_Tests, WindowsHeadersFirstTheDeclarationsAreTheSdks) {
    sgcl_test::win_declarations::expect_the_symbols();
}

#endif

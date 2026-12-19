//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/win_terminal.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/win_terminal.h>

namespace sgcl::inline v1::io::detail::win {
#if (defined(_WIN32))
    Dword console_size(Handle console, unsigned short& rows, unsigned short& columns) noexcept {
        ScreenBufferInfo info = {};
        if (!GetConsoleScreenBufferInfo(console, reinterpret_cast<::_CONSOLE_SCREEN_BUFFER_INFO*>(&info))) {
            return GetLastError();
        }
        rows = static_cast<unsigned short>(info.bottom - info.top + 1);
        columns = static_cast<unsigned short>(info.right - info.left + 1);
        return 0;
    }

    Dword console_make_raw(Handle console, Dword& saved) noexcept {
        if (!GetConsoleMode(console, &saved)) {
            return GetLastError();
        }
        Dword raw = saved & ~(EnableEchoInput | EnableProcessedInput | EnableLineInput | EnableProcessedOutput);
        raw |= EnableVirtualTerminalInput;
        return SetConsoleMode(console, raw) ? 0 : GetLastError();
    }

    Dword console_echo_off(Handle console, Dword& saved) noexcept {
        if (!GetConsoleMode(console, &saved)) {
            return GetLastError();
        }
        Dword quiet = (saved & ~EnableEchoInput) | EnableProcessedInput | EnableLineInput;
        return SetConsoleMode(console, quiet) ? 0 : GetLastError();
    }
#endif
}

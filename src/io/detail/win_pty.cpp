//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/io/detail/win_pty.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/io/detail/win_pty.h>

namespace sgcl::inline v1::io::detail::win {
#if (defined(_WIN32))
    const ConPtyFunctions& conpty_functions() noexcept {
        static const ConPtyFunctions f = [] {
            ConPtyFunctions r;
            if (auto k = GetModuleHandleW(L"kernel32.dll")) {
                r.create = reinterpret_cast<CreatePseudoConsoleFn>(GetProcAddress(k, "CreatePseudoConsole"));
                r.resize = reinterpret_cast<ResizePseudoConsoleFn>(GetProcAddress(k, "ResizePseudoConsole"));
                r.close = reinterpret_cast<ClosePseudoConsoleFn>(GetProcAddress(k, "ClosePseudoConsole"));
            }
            return r;
        }();
        return f;
    }

    Dword open_conpty(uint16_t rows, uint16_t columns, ConPty& out) noexcept {
        const auto& f = conpty_functions();
        if (!f.create || !f.resize || !f.close) {
            return ErrorProcNotFound;
        }
        Handle in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr;
        if (!CreatePipe(&in_read, &in_write, nullptr, 0)) {
            return GetLastError();
        }
        if (!CreatePipe(&out_read, &out_write, nullptr, 0)) {
            Dword e = GetLastError();
            CloseHandle(in_read);
            CloseHandle(in_write);
            return e;
        }
        void* console = nullptr;
        Hresult hr = f.create(coord(rows, columns), in_read, out_write, 0, &console);
        CloseHandle(in_read);     // the console holds its ends now
        CloseHandle(out_write);
        if (hr < 0) {
            CloseHandle(in_write);
            CloseHandle(out_read);
            return Dword(hr & 0xFFFF);
        }
        out = ConPty{console, in_write, out_read};
        return 0;
    }

    void close_conpty(ConPty& c) noexcept {
        if (c.console) {
            conpty_functions().close(c.console);
            c.console = nullptr;
        }
        if (c.input) {
            CloseHandle(c.input);
            c.input = nullptr;
        }
        if (c.output) {
            CloseHandle(c.output);
            c.output = nullptr;
        }
    }

    Dword spawn_on_conpty(const ConPty& c, wchar_t* command_line, const wchar_t* directory, wchar_t* environment, ProcessInformation& info) noexcept {
        Size bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        auto* list = static_cast<::_PROC_THREAD_ATTRIBUTE_LIST*>(std::malloc(bytes));
        if (!list) {
            return 8;   // ERROR_NOT_ENOUGH_MEMORY
        }
        if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes)) {
            Dword e = GetLastError();
            std::free(list);
            return e;
        }
        Dword e = 0;
        if (!UpdateProcThreadAttribute(list, 0, ProcThreadAttributePseudoconsole, c.console, sizeof(void*), nullptr, nullptr)) {
            e = GetLastError();
        } else {
            StartupInfoEx si = {};
            si.cb = sizeof si;
            si.flags = StartfUseStdhandles;   // no standard handle of the program's: the console's own
            si.attributes = list;
            Dword flags = ExtendedStartupinfoPresent | (environment ? CreateUnicodeEnvironment : 0);
            if (!CreateProcessW(nullptr, command_line, nullptr, nullptr, 0, flags, environment, directory,
                                reinterpret_cast<::_STARTUPINFOW*>(&si), reinterpret_cast<::_PROCESS_INFORMATION*>(&info))) {
                e = GetLastError();
            }
        }
        DeleteProcThreadAttributeList(list);
        std::free(list);
        return e;
    }
#endif
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/slog/family.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <cstdint>

// macOS's unified logging (os_log(3)), declared here rather than through
// <os/log.h> (the rule for platform headers): os_log_create and
// os_log_type_enabled as the SDK declares them, and the one function the
// SDK's os_log_with_type macro expands to, _os_log_impl, with the buffer
// the compiler's __builtin_os_log_format makes and the format string in the
// section the macro puts it in (__TEXT,__oslogstring), which is where the
// logging system reads a format from. What the macro does, in the
// library's terms; tests/slog/os_log_platform.cpp holds the declarations
// and the macro's call against the SDK's header (checked against the macOS
// 26.5 SDK), and tests/slog/additions.cpp reads the records back with
// `log show`.
namespace sgcl::inline v1::slog::detail::apple_log {
#if defined(__APPLE__)
    using Log = void*;   // os_log_t

    inline constexpr uint8_t TypeDefault = 0x00;   // OS_LOG_TYPE_DEFAULT
    inline constexpr uint8_t TypeInfo = 0x01;      // OS_LOG_TYPE_INFO
    inline constexpr uint8_t TypeDebug = 0x02;     // OS_LOG_TYPE_DEBUG
    inline constexpr uint8_t TypeError = 0x10;     // OS_LOG_TYPE_ERROR
    inline constexpr uint8_t TypeFault = 0x11;     // OS_LOG_TYPE_FAULT

    // A C-linkage name is one entity in every namespace: each is `sgcl_` and
    // the system's C name, the asm label binding the system's symbol, so a
    // program or a C library declaring the C name meets none of them; a
    // system name with leading underscores (_os_log_impl, __dso_handle) drops
    // them, as a C++ identifier holding `__` is reserved (DESIGN 1228, 1231)
    extern "C" {
        Log sgcl_os_log_create(const char* subsystem, const char* category) noexcept __asm__("_os_log_create");
        bool sgcl_os_log_type_enabled(Log log, uint8_t type) noexcept __asm__("_os_log_type_enabled");
        void sgcl_os_log_impl(void* dso, Log log, uint8_t type, const char* format, uint8_t* buffer, uint32_t size) noexcept __asm__("__os_log_impl");
        extern char sgcl_dso_handle __asm__("___dso_handle");   // the image's mach header (__dso_handle)
    }

    // One message, public (%{public}s: the text is shown, not <private>)
    SGCL_API void write(Log log, uint8_t type, const char* text) noexcept;
#endif
}

namespace sgcl::inline v1::slog {
    namespace detail {
        struct OsLogState;   // src/slog/os_log_state.h (the library's alone)

        // A handler made of an os_log_handler binds its state (handler.h):
        // the table made by the library where the state is complete
        template<>
        SGCL_API const HandlerTable& handler_table<OsLogState>() noexcept;
    }

    // A handler of records into macOS's unified logging (Console.app, `log
    // stream --predicate 'subsystem == "com.example.app"'`), under a
    // subsystem and a category: the message and the attributes as a text
    // line's (msg key=value ...), the level as the log's type — debug as
    // debug, info as info, warn as the default type, error and above as
    // error — so that the system keeps them as it keeps its own (debug and
    // info in memory unless configured, the rest on disk). The time, the
    // process and the thread are the system's own fields. Elsewhere than
    // macOS, and in a library GCC built, every record is dropped. A handle of
    // one word; the copies share the log
    class os_log_handler {
    public:
        using families = sgcl::families<family::handler>;

        SGCL_API explicit os_log_handler(const string& subsystem, const string& category = "default") noexcept;

        SGCL_API void handle(const record& r) const;

        // Whether the system keeps records of the level now (debug and
        // info only when the subsystem is configured so, or a `log stream
        // --level debug` is reading): asked before a record is made
        SGCL_API bool enabled(slog::level l) const noexcept;

        SGCL_API const string& subsystem() const noexcept;

        SGCL_API const string& category() const noexcept;

    private:
        friend struct detail::HandlerAccess;

        SGCL_INLINE_HOT const tracked_ptr<detail::OsLogState>& _handler_state() const noexcept {
            return _s;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT os_log_handler(sgcl::detail::FromWord, const tracked_ptr<detail::OsLogState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::OsLogState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::OsLogState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::OsLogState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    // A handler made of a os_log_handler binds its state (bind.h, slog/handler.h)
    template<>
    struct ValueHandle<slog::os_log_handler> : slog::detail::HandlerHandle<slog::os_log_handler> {};
}

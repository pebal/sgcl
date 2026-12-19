//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/os_log.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/os_log.h>
#include <sgcl/slog/record.h>
#include <src/slog/os_log_state.h>

#include <cstdint>

// The message's buffer is made by clang's __builtin_os_log_format, which GCC
// has not: a library it builds on macOS writes nothing there and answers as
// one on another system does
#define SGCL_SLOG_OS_LOG 0
#if defined(__APPLE__) && defined(__has_builtin)
#if __has_builtin(__builtin_os_log_format) && __has_builtin(__builtin_os_log_format_buffer_size)
#undef SGCL_SLOG_OS_LOG
#define SGCL_SLOG_OS_LOG 1
#endif
#endif

namespace sgcl::inline v1::slog::detail::apple_log {
#if SGCL_SLOG_OS_LOG
    void write(Log log, uint8_t type, const char* text) noexcept {
        __attribute__((section("__TEXT,__oslogstring,cstring_literals"))) static const char format[] = "%{public}s";
        alignas(16) uint8_t buffer[__builtin_os_log_format_buffer_size("%{public}s", text)];
        __builtin_os_log_format(buffer, "%{public}s", text);
        sgcl_os_log_impl(&sgcl_dso_handle, log, type, format, buffer, uint32_t(sizeof buffer));
    }
#endif
}

namespace sgcl::inline v1::slog {
    os_log_handler::os_log_handler(const string& subsystem, const string& category) noexcept
    : _s(make_tracked<detail::OsLogState>()) {
        _s->subsystem = subsystem;
        _s->category = category;
#if SGCL_SLOG_OS_LOG
        _s->log = detail::apple_log::sgcl_os_log_create(_s->subsystem.c_str(), _s->category.c_str());
#endif
    }

    namespace detail {
        namespace {
#if SGCL_SLOG_OS_LOG
            // The log's type of a level: debug as debug, info as info, warn
            // as the default type, error and above as error
            uint8_t os_log_type(slog::level l) noexcept {
                namespace a = apple_log;
                return int(l) >= int(slog::level::error) ? a::TypeError
                     : int(l) >= int(slog::level::warn)  ? a::TypeDefault
                     : int(l) >= int(slog::level::info)  ? a::TypeInfo
                                                         : a::TypeDebug;
            }
#endif

            void os_log_handle(const OsLogState& s, const record& r) {
#if SGCL_SLOG_OS_LOG
                const uint8_t type = os_log_type(r.level());
                if (!apple_log::sgcl_os_log_type_enabled(s.log, type)) {
                    return;
                }
                thread_local Lines w;
                thread_local Buf b;
                b.clear();
                const RecordData& d = Access::data(r);
                b.put(d.msg, d.msg_n);
                w.line.clear();
                w.prefix.clear();
                w.redact = d.tail.redact;   // the logger's list looks into a container or a document (DESIGN 1005)
                if (d.n) {
                    text_attrs(w, d.attrs, d.n, d.tail);
                } else {
                    text_attrs(w, d.tail.a, d.tail.n);
                }
                w.redact = nullptr;   // no list kept past the record
                b.put(w.line.data(), w.line.size());
                b.put('\0');
                apple_log::write(s.log, type, b.data());
                w.release_large();   // a large record's room not kept by the thread (DESIGN 561 (2))
                b.release_above(Lines::Keep);
#else
                (void)s;
                (void)r;
#endif
            }

            bool os_log_enabled(const OsLogState& s, slog::level l) noexcept {
#if SGCL_SLOG_OS_LOG
                return apple_log::sgcl_os_log_type_enabled(s.log, os_log_type(l));
#else
                (void)s;
                (void)l;
                return false;
#endif
            }
        }

        template<>
        const HandlerTable& handler_table<OsLogState>() noexcept {
            static constexpr HandlerTable table{
                [](void* object, const record& r) {
                    os_log_handle(*static_cast<const OsLogState*>(object), r);
                },
                [](void* object, slog::level l) -> bool {
                    return os_log_enabled(*static_cast<const OsLogState*>(object), l);
                }};
            return table;
        }
    }

    void os_log_handler::handle(const record& r) const {
        detail::os_log_handle(*_s, r);
    }

    bool os_log_handler::enabled(slog::level l) const noexcept {
        return detail::os_log_enabled(*_s, l);
    }

    auto os_log_handler::subsystem() const noexcept -> const string& {
        return _s->subsystem;
    }

    auto os_log_handler::category() const noexcept -> const string& {
        return _s->category;
    }
}

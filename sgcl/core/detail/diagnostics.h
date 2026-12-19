//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstddef>
#include <string>

// Where the lines of SGCL_LOG_PRINT_LEVEL go (core/config.h): to std::cout,
// byte for byte as they always went, or to a sink a module installs (slog's
// collector_log, DESIGN 283 Q7). The line is made where it is said, as
// before, and handed on whole; only its destination is decided here. A
// line comes from the collector's thread and from a thread's registration,
// where nothing managed may be touched: the sink takes plain bytes and
// must not allocate managed memory, block for long or throw. Included only
// where SGCL_LOG_PRINT_LEVEL is above 0; the bodies, with the streams they
// write to, in diagnostics.cpp.
namespace sgcl::inline v1::detail {
    // The sink: the line's level (the SGCL_LOG_PRINT_LEVEL it needs, 1 to
    // 3), its bytes without the new line; null: std::cout
    using DiagnosticSink = void (*)(int level, const char* text, size_t n) noexcept;

    SGCL_API extern constinit std::atomic<DiagnosticSink> diagnostic_sink;

    SGCL_API void diagnostic_line(int level, const std::string& line) noexcept;

    // The id of the calling thread as std::cout writes it
    SGCL_API std::string diagnostic_thread_id();
}

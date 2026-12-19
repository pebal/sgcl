//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// sgcl::slog: structured logging, as Go's log/slog. A record is a level, a
// message and attributes, key-value pairs checked by the compiler; it is
// written as text or JSON, byte for byte as slog writes it, or given to a
// handler of the program:
//
//     slog::info("server started", "port", 8080, "tls", true);
//
//     slog::logger log(slog::options{.out = file, .level = slog::level::debug, .json = true});
//     log.with("service", "api").warn("slow request", "path", path, "took", took);
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/collector_log.h>
#include <sgcl/slog/logger.h>
#include <sgcl/slog/memory.h>
#include <sgcl/slog/os_log.h>
#include <sgcl/slog/record.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/slog/syslog.h>
// IWYU pragma: end_exports

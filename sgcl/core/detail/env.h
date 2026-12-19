//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// The settings a program's environment may give the library at run time,
// each read once, where the value is first needed (as Go reads GOMAXPROCS
// and GOMEMLIMIT): SGCL_WORKERS, SGCL_WORKER_SPIN_US, SGCL_BLOCKING_THREADS
// (async: scheduler.h, blocking.h) and SGCL_MEMORY_LIMIT (the heap's
// ceiling: heap.h). A call of the program (scheduler::set_workers,
// collector::set_memory_limit, ...) wins over the environment, the
// environment over the constant of the build. A value that does not read
// is ignored, with one line on stderr, and the default taken: a setting
// of the environment never stops a program.
namespace sgcl::inline v1::detail {
    // Whether a variable's first character is a digit: what both readers
    // ask before strtoull, which would skip white space and take a sign
    inline bool env_digit(char c) noexcept {
        return c >= '0' && c <= '9';
    }

    // An unsigned number from the variable, or `fallback` when it is not
    // set or does not read (a line on stderr then)
    SGCL_API unsigned env_unsigned(const char* name, unsigned fallback) noexcept;

    // What a size in the environment says: bytes, or a percentage of a
    // base the caller knows
    struct EnvSize {
        bool set = false;           // the variable read
        bool percent = false;       // "50%": `value` is the percentage
        uint64_t value = 0;         // bytes, or the percentage (1..100)
    };

    // "536870912", "512K", "512M", "2G" (powers of 1024; lower case too),
    // or "50%" (1..100); anything else, and 0, is ignored with a line on
    // stderr
    SGCL_API EnvSize env_size_or_percent(const char* name) noexcept;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Plain memory refused where async starts its threads or grows its tables
// (DESIGN 1145; RULES §5 "Exceptions"): std::thread allocates its state with
// operator new and std containers grow through it, so a refusal is
// std::bad_alloc, which no caller of a wake answers (Scheduler::_start_for
// answers a refused thread, std::system_error, alone) and which ended a
// library thread with no word. It goes through os::memory_refused, as every
// other plain memory of the library does: one line on stderr, the end.
// Called inside a catch (...) whose cleanup ran: a std::bad_alloc in flight
// ends there, anything else goes back to the caller, which rethrows it.
// The refusal a test's hook of a start asks for is thrown here too
// (throw_refused_thread)
#pragma once

#include <sgcl/core/detail/os.h>

#include <new>
#include <system_error>

namespace sgcl::inline v1::async::detail {
    // A start of a thread that a test's hook refuses (the hooks of the
    // starts of the workers, the reactor's thread, the timers' thread and
    // the blocking pool's threads; DESIGN 1500): the std::system_error
    // std::thread's constructor gives for a thread the system refuses, its
    // code, category and text (libc++: EAGAIN of the generic category,
    // "thread constructor failed"; checked on macOS by a thread made past
    // the process's limit), thrown by the library where the hook was asked.
    // A hook answers whether to refuse and throws nothing (`noexcept`), so
    // that the start calls no callable that may throw anything (rules_lint
    // E7 reads a call through a pointer that is not noexcept as any
    // exception). Each call stands just before the std::thread whose
    // refusal it stands for, and the rules lint reads both alike, as a plain
    // std::system_error (its table of std reads a thread's start so since
    // package 1506)
    [[noreturn]] SGCL_NOINLINE inline void throw_refused_thread() {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "thread constructor failed");
    }

    inline void refused_thread_memory(const char* what) noexcept {
        try {
            throw;
        } catch (const std::bad_alloc&) {
            sgcl::detail::os::memory_refused(what);
        } catch (...) {
        }
    }
}

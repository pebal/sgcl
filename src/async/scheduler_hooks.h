//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>

namespace sgcl::inline v1::async::detail {
    // A test's hook: called by a start of the workers that failed
    // (Scheduler::_start_for), on the waker's thread, after the queues are
    // made and before the woken frames are pushed onto the global queue, so
    // that a test can let another thread's start end first (DESIGN 1116);
    // it throws nothing (DESIGN 1500)
    SGCL_API extern constinit std::atomic<void (*)() noexcept> scheduler_refused_test_hook;

    // A test's hook: called by a thief (Scheduler::_steal) after its read of
    // the victim's first slot and before it copies the rest and exchanges
    // the victim's head, on the thief's thread, so that a test can hold the
    // thief there while the owner takes and nulls the slot and a collection
    // completes (tests/async/scheduler.cpp; DESIGN 1132)
    SGCL_API extern constinit std::atomic<void (*)()> scheduler_steal_test_hook;

    // A test's hook: asked by a start of the reactor's thread
    // (Reactor::_start) before the thread is made, when set: a test's way to
    // have the start fail as std::thread's does (DESIGN 1151). True refuses
    // the thread, and the start throws the std::system_error a refused
    // thread gives (thread_memory.h: throw_refused_thread); the hook itself
    // throws nothing (DESIGN 1500), as timers_start_test_hook
    SGCL_API extern constinit std::atomic<bool (*)() noexcept> reactor_start_test_hook;
}

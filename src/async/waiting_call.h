//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// A blocking call that waits on another party for as long as it likes, made
// by a thread of the blocking pool (fix-io-load-failures, DESIGN 911): a
// read or write of a descriptor left blocking (a FIFO on macOS, a terminal,
// a pipe or socket; io/file_state.h). close() does not end such a call, so
// the pool's stop at the end of the program (scheduler.h: runtime_exit)
// does not wait for a thread in one: once every thread left is in such a
// call, it marks them abandoned in one atomic step
// and lets the program end. A thread whose call returns after that touches
// nothing (the pool, the scheduler, managed memory, its own frames above the
// call) and stays where it is until the process ends; one whose call
// returns before it goes on and leaves as any thread does, and the stop
// waits for it. A FIFO's open(2) is not made so: a regular file's open is
// the same call, and a job let go of in it would not run to its end. The
// library's alone
#include <sgcl/async/coroutine.h>   // thread_place, PlaceBlockingPool
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::async::detail {
    // The pool's threads inside a waiting call (the low bits), and the stop
    // at the end of the program's mark (PoolCallsAbandoned): every change
    // one atomic operation, so that a thread's leave from its call and the
    // stop's mark are ordered one way or the other — the stop marks only
    // the count it read (a compare and swap), a leave sees the mark or the
    // stop sees the count go down
    SGCL_API extern constinit std::atomic<uint32_t> pool_waiting_calls;
    inline constexpr uint32_t PoolCallsAbandoned = uint32_t(1) << 31;

    // The thread held for good, inside its caller's park (RULES 3.15a: its
    // stack read from the published pointer; no park of its own, a block
    // inside a block being refused), touching nothing: the end of the
    // process ends it
    [[noreturn]] SGCL_API void hold_until_exit() noexcept;

    // `call()` made as a waiting call: counted while it runs on a thread of
    // the pool; after it, a thread the stop abandoned holds, others go on.
    // Called inside the caller's park, on the call's own result alone. A
    // thread outside the pool makes the call as it is (the program's
    // threads are not the pool's stop's to wait for). Two atomic operations
    // and a thread-local read on a call that waits for another party
    template<class F>
    auto waiting_call(F&& call) -> decltype(call()) {
        if (thread_place != PlaceBlockingPool) {
            return call();
        }
        pool_waiting_calls.fetch_add(1, std::memory_order_seq_cst);
        auto r = call();
        if (pool_waiting_calls.fetch_sub(1, std::memory_order_seq_cst) & PoolCallsAbandoned) [[unlikely]] {
            hold_until_exit();   // the stop let the program end without this thread: nothing past the call may run
        }
        return r;
    }
}

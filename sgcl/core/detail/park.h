//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_ALWAYS_INLINE

#include <type_traits>

namespace sgcl::inline v1::detail {
    // A thread that blocks in the library publishes its stack pointer for
    // the time of the block (DESIGN 598): the collector then reads its
    // stack from that pointer to the top, not every page the stack ever
    // touched. An idle worker allocates nothing, so it left no record of
    // the cycle (heap.h: record_stack), and the full read of its stack took
    // the words an earlier deep call left far below its sleep for roots:
    // a whole HTTP/2 connection of a closed server was held 60 s by one.
    //
    // park_call(fn, arg) records the pointer of its own frame, below every
    // caller (each of them calling: nothing below its own pointer), with
    // the epoch StackParked, calls fn(arg), and on the way out puts the
    // epoch back as it was, then a sequentially consistent fence, before
    // the thread runs anything. `arg` is kept in park_call's frame, above
    // the published pointer, so what fn works on is read even if fn's own
    // frames, below it, are not. fn is the block alone: an atomic wait, a
    // condition variable's wait, a kernel queue's wait; nothing that makes
    // or holds a managed object in its own frames (those lie below the
    // published pointer). Without a registered thread, or where the
    // pointer cannot be read (no inline assembly for it), fn is just called.
    SGCL_API void park_call(void (*fn)(void*), void* arg);

    // The callable form: parked([&] { word.wait(v); }). The lambda lives
    // in the caller's frame, its captures (the addresses of what it waits
    // on) with it, above the published pointer
    template<class F>
    SGCL_ALWAYS_INLINE void parked(F&& f) {
        using G = std::remove_reference_t<F>;
        park_call([](void* p) { (*static_cast<G*>(p))(); }, (void*)__builtin_addressof(f));
    }
}

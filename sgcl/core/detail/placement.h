//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>

#include <typeinfo>

namespace sgcl::inline v1::detail {
    // Whether the collector reads the memory at `p` (box.h, box_ptr.h, the
    // frame_ptr of coroutine.h, which hold what they hold differently by
    // it): the managed heap (an object, a buffer, a coroutine's frame,
    // traced through its type or conservatively) or this thread's stack,
    // the thread registered first, as a tracked_ptr's constructor does.
    // Out of line, what is left (traced_place_slow), on a thread with no
    // stack range alone (a registered thread's range is the one tested
    // here): the stack of a sweeping thread, which never registers
    // (thread.h: ensure_thread_registered) and whose locals the sweep keeps
    // alive for as long as they exist, so it never needs a root.
    // Everything else is unmanaged memory: a std container, new or malloc,
    // a global or a static, an exception object. A thread_local is
    // unmanaged memory on macOS and Windows and on glibc's main thread; on
    // glibc's other threads the static TLS lies in the block that
    // pthread_getattr_np reports as the stack, so it is taken as the stack
    // and the value lies in place: safe too, since the scan reads from the
    // stack pointer up to the block's end, which covers the TLS (to verify
    // on the Linux machine: review box-2026-10-17 L4).
    SGCL_API SGCL_NOINLINE bool traced_place_slow(const void* p) noexcept;

    // Debug's slicing check of box (box.h: _not_sliced): whether p is the
    // start of a managed object whose type is derived from t and is not t.
    // A member of another object at an offset, or at offset 0 of an object
    // of a type not derived from t, is not. The derivation read from the
    // type_info by the Itanium C++ ABI (2.9.5: the class type_info kinds);
    // false where that ABI is not the platform's (MSVC). Declared and
    // defined in every build (DESIGN 571: a Debug program links a Release
    // library); called only in Debug
    SGCL_API bool sliced_in_heap(const void* p, const std::type_info& t) noexcept;

    SGCL_INLINE_HOT bool traced_place(const void* p) noexcept {
        ensure_thread_registered();
        const ThreadStack& stack = thread_stack;
        if (Heap::contains_acquire(p) || stack.holds(p)) {
            return true;
        }
        return stack.size == 0 && traced_place_slow(p);
    }
}

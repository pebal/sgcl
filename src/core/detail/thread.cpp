//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/thread.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/object_allocator_base.h>
#include <sgcl/core/detail/object_pool_allocator_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page_allocator.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <src/core/detail/os.h>          // os::is_main_thread
#include <src/core/detail/thread_id.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <thread>

#if SGCL_LOG_PRINT_LEVEL >= 3
#include <sgcl/core/detail/diagnostics.h>
#endif

namespace sgcl::inline v1::detail {
    constinit thread_local ThreadStack thread_stack SGCL_VISIBLE;

    constinit thread_local bool sweeping = false;

    constinit thread_local bool holding_pause = false;

    constinit thread_local bool collector_owned_thread = false;

    constinit std::atomic<DebugHazardWindowHook> debug_hazard_window_hook = {nullptr};

    constinit std::atomic<DebugStoreWindowHook> debug_store_window_hook = {nullptr};

    constinit std::atomic<DebugLockWindowHook> debug_lock_window_hook = {nullptr};

    Thread::Thread()
    : _page_allocator(new PageAllocator)
    , _data(new Data{_page_allocator}) {
#if SGCL_LOG_PRINT_LEVEL >= 3
        diagnostic_line(3, "[sgcl] start thread id: " + diagnostic_thread_id());
#endif
        if (!os::thread_stack(_data->stack_begin, _data->stack_end)) {
            std::fprintf(stderr, "[sgcl] cannot determine the stack range of a thread\n");
            std::terminate();
        }
        thread_stack = {_data->stack_begin, _data->stack_end - _data->stack_begin};
        _data->thread = thread_word(std::this_thread::get_id());
        _data->collector_owned = collector_owned_thread;
        barrier_word = &_data->in_barrier;
        current_thread_ptr = this;   // stays set: no re-registration from thread_local destructors
        // acq_rel (DESIGN 1184): a push after a cycle's registration of
        // threads reads its exchange (collector.cpp: _register_threads,
        // acq_rel) or a later push, so the cycle's flip happens before
        // every later read of this thread; the load above may read an
        // older null than the one replaced
        _data->next = threads_data.load(std::memory_order_acquire);
        while(!threads_data.compare_exchange_weak(_data->next, _data, std::memory_order_acq_rel, std::memory_order_relaxed));
    }

    Thread::~Thread() noexcept {
        // No more stack roots from here on: wait out a scan in progress,
        // the stack is about to disappear.
        _data->exiting.store(true, std::memory_order_seq_cst);
        while (_data->stack_scan.load(std::memory_order_seq_cst)) {
            std::this_thread::yield();
        }
        // a barrier run from here on, while the rest of this destructor
        // runs (the allocators' resets below), raises a word the
        // collector does not read: Data may be gone once is_deleted is
        // stored. After the Holder's `delete` (register_thread; a thread
        // other than the main one) the Thread itself is gone and
        // current_thread_ptr names freed memory: no use of the library
        // is allowed in a thread_local destructor run after it
        // (unique_ptr/README.md, the rule on thread_local destructors)
        barrier_word = &dead_barrier_word;
        // The allocators return their pool slots and cached headers first;
        // is_deleted is this thread's last store, and from then on the
        // collector may take the remaining pages and delete Data.
        for (auto& a : _allocators) {
            a.reset();
        }
        _data->is_deleted.store(true, std::memory_order_release);
#if SGCL_LOG_PRINT_LEVEL >= 3
        diagnostic_line(3, "[sgcl] stop thread id: " + diagnostic_thread_id());
#endif
    }

    constinit std::atomic<Thread::Data*> Thread::threads_data = {nullptr};

    constinit std::atomic<uint32_t> Thread::dead_barrier_word = {0};

    SGCL_NOINLINE auto Thread::_make_pool_allocator(std::atomic<unsigned>& slot, Metadata& m) -> ObjectAllocatorBase* {
        auto& a = _allocators[_slot_index(slot)];
        if (!a) {
            a.reset(new ObjectPoolAllocatorBase(*_page_allocator, _data->pages, _data->stack_record, m));
        }
        return a.get();
    }

    SGCL_NOINLINE unsigned Thread::_slot_index(std::atomic<unsigned>& slot) {
        auto index = slot.load(std::memory_order_acquire);
        if (index) {
            return index;
        }
        auto mine = _next_type_index();
        if (slot.compare_exchange_strong(index, mine, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return mine;
        }
        return index;   // another thread's number, read by the failed CAS
    }

    constinit std::atomic<unsigned> Thread::_type_counter = {0};

    // The Thread of the main thread terminates the collector when it exits;
    // any other thread's is deleted. Which thread is the main one is asked
    // from the system at the end (os::is_main_thread), never taken from the
    // thread that loaded the library: a shared library loaded by dlopen from
    // another thread took that thread for the main one, and its end stopped
    // the collector under a running program (DESIGN 1161)
    Thread& register_thread() noexcept {
        struct Holder {
            Thread* thread = new Thread;
            ~Holder() {
                if (os::is_main_thread()) {
                    terminate_collector();
                } else {
                    delete thread;
                }
            }
        };
        static thread_local Holder holder;
        return *holder.thread;
    }

    bool on_this_stack(const void* p) noexcept {
        if (!current_thread_ptr && sweeping) {
            uintptr_t begin = 0, end = 0;
            return os::thread_stack(begin, end) && (uintptr_t)p - begin < end - begin;
        }
        return current_thread().on_stack(p);
    }
}

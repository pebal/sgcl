//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// on_stack: runs a function on a thread of a stack of a given size and waits
// for it, for the tests of the audit's group (d) (DESIGN 540): a recursion
// driven by input must end with an error or a result, never a crash, on a
// thread of 512 KB of stack, which is what macOS gives a thread other than
// the main one (an async worker, the blocking pool, a std::thread). Linux
// gives 8 MB by default, so the size is set explicitly: a test of 512 KB
// fails alike on both (Windows: _beginthreadex with the stack reserved at
// the size). A function that needs more than the main thread has
// (a parse 10 000 levels deep, then a hash of it) takes a larger stack.
//
//     on_stack([&] { result = json::stringify(deep); });          // 512 KB
//     on_stack([&] { ... }, 64 * 1024 * 1024);                    // 64 MB
//
// An exception of the function is thrown again on the caller's thread; the
// assertions of gtest work on the thread (EXPECT_* are thread-safe).
//
// The thread gets the stack it names, not more (DESIGN 1227). On macOS
// pthread_attr_setstacksize(131072) made a thread whose stack
// pthread_get_stacksize_np reports as 143360 bytes (524288: 536576), so a
// "128 KB" depth test ran on 140 KB and passed a walk that crashes a thread
// of exactly 128 KB (musl's default, the size DESIGN 546 point 3 names). On
// POSIX the stack is therefore a region of its own, mapped here at the size
// (rounded up to the page), below it a page without access that ends the
// process at an overflow, given to the thread by pthread_attr_setstack; on
// macOS the thread checks that the size it reports is the size given. On
// Linux glibc takes the thread's own block and its static TLS from the top
// of a region it is given, so the thread has less than the size named,
// never more (not run here). Windows reserves the size given
// (STACK_SIZE_PARAM_IS_A_RESERVATION), rounded to its allocation
// granularity (64 KB), which the sizes of the tests are multiples of.
//
// Under a sanitizer (SGCL_ASAN, SGCL_TSAN, UBSan) a stack of up to 512 KB is
// SanitizerFactor times the size asked: its frames are several times larger
// (a red zone around each address-taken local, the checks' own spills, each
// local of a Debug build in a slot of its own), so
// a recursion that fits 512 KB in Release and Debug needs more there. What
// the tests prove, that a level costs no field list, no recursion past the
// depth and no frame of a kilobyte, is proved by the Release and Debug runs;
// the sanitizer runs check the memory of the same code.
#pragma once

#include <sgcl/core/detail/os.h>

#include <gtest/gtest.h>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>

namespace small_stack {
    inline constexpr size_t Default = 512 * 1024;

#if defined(__has_feature)
#if __has_feature(undefined_behavior_sanitizer)
#define SMALL_STACK_UBSAN 1
#endif
#endif

#if defined(SGCL_ASAN) || defined(SGCL_TSAN) || defined(SMALL_STACK_UBSAN)
    inline constexpr size_t SanitizerFactor = 8;
#else
    inline constexpr size_t SanitizerFactor = 1;
#endif

    struct Run {
        const std::function<void()>* f;
        std::exception_ptr error;
        size_t got = 0;   // the stack the thread reports (macOS)

        void operator()() noexcept {
#if defined(__APPLE__)
            got = pthread_get_stacksize_np(pthread_self());
#endif
            try {
                (*f)();
            } catch (...) {
                error = std::current_exception();
            }
        }
    };

#if defined(_WIN32)
    inline unsigned __stdcall thread_main(void* arg) {
        (*static_cast<Run*>(arg))();
        return 0;
    }
#else
    inline void* thread_main(void* arg) {
        (*static_cast<Run*>(arg))();
        return nullptr;
    }
#endif

    inline void on_stack(const std::function<void()>& f, size_t stack_bytes = Default) {
        Run run{&f, nullptr};
        // a small stack scaled under a sanitizer; a large one (a deep parse
        // given hundreds of MB) as it is
        const size_t bytes = stack_bytes <= Default ? stack_bytes * SanitizerFactor : stack_bytes;
#if defined(_WIN32)
        // the stack reserved at bytes, as the pthread attribute sets it
        const uintptr_t handle = _beginthreadex(nullptr, unsigned(bytes), thread_main, &run, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        ASSERT_NE(handle, 0u);
        ASSERT_EQ(WaitForSingleObject(reinterpret_cast<HANDLE>(handle), INFINITE), WAIT_OBJECT_0);
        CloseHandle(reinterpret_cast<HANDLE>(handle));
#else
        // the region: a page without access, then the stack itself
        const size_t page = size_t(sysconf(_SC_PAGESIZE));
        const size_t size = (bytes + page - 1) / page * page;
        void* region = mmap(nullptr, size + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        ASSERT_NE(region, MAP_FAILED);
        ASSERT_EQ(mprotect(region, page, PROT_NONE), 0);
        pthread_attr_t attr;
        ASSERT_EQ(pthread_attr_init(&attr), 0);
        ASSERT_EQ(pthread_attr_setstack(&attr, static_cast<char*>(region) + page, size), 0);
        pthread_t thread;
        const int created = pthread_create(&thread, &attr, thread_main, &run);
        pthread_attr_destroy(&attr);
        if (created != 0) {
            munmap(region, size + page);
        }
        ASSERT_EQ(created, 0);
        ASSERT_EQ(pthread_join(thread, nullptr), 0);
        ASSERT_EQ(munmap(region, size + page), 0);
#if defined(__APPLE__)
        EXPECT_EQ(run.got, size) << "the thread's stack is not the size asked";
#endif
#endif
        if (run.error) {
            std::rethrow_exception(run.error);
        }
    }
}

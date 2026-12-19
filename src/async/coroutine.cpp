//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/coroutine.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <thread>
#include <typeinfo>

namespace sgcl::inline v1::async::detail {
    constinit thread_local FrameWord* current_frame = nullptr;
}

namespace sgcl::inline v1::async {
    namespace detail {
        constinit thread_local int thread_place = PlaceThread;

        unsigned long long os_thread_id() noexcept {
#if defined(_WIN32)
            return (unsigned long long)::GetCurrentThreadId();
#elif defined(__APPLE__)
            uint64_t id = 0;
            ::pthread_threadid_np(nullptr, &id);
            return id;
#elif defined(__linux__)
            return (unsigned long long)::syscall(SYS_gettid);
#else
            return (unsigned long long)std::hash<std::thread::id>()(std::this_thread::get_id());
#endif
        }

        void type_name(const std::type_info& type, char* out, size_t size) noexcept {
            const char* name = type.name();
            char* demangled = nullptr;
#if __has_include(<cxxabi.h>) && !defined(_MSC_VER)
            int status = 0;
            demangled = abi::__cxa_demangle(name, nullptr, nullptr, &status);
            if (demangled && status == 0) {
                name = demangled;
            }
#endif
            size_t n = 0;
            for (const char* p = name; *p && n + 1 < size;) {
                if (std::strncmp(p, "__1::", 5) == 0) {
                    p += 5;
                } else if (std::strncmp(p, "__cxx11::", 9) == 0) {
                    p += 9;
                } else {
                    out[n++] = *p++;
                }
            }
            out[n] = 0;
            std::free(demangled);
        }

        [[noreturn]] void unhandled_default(std::exception_ptr e) noexcept {
            char place[48];
            if (thread_place >= 0) {
                std::snprintf(place, sizeof(place), "on worker %d", thread_place);
            } else if (thread_place == PlaceBlockingPool) {
                std::snprintf(place, sizeof(place), "in the blocking pool");
            } else {
                std::snprintf(place, sizeof(place), "on thread %llu", os_thread_id());
            }
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                char type[256];
                type_name(typeid(x), type, sizeof(type));
                std::fprintf(stderr, "sgcl::async: unhandled exception in a detached task %s: %s: %s\n", place, type, x.what());
            } catch (...) {
                std::fprintf(stderr, "sgcl::async: unhandled exception in a detached task %s: unknown exception\n", place);
            }
            std::fflush(stderr);
            std::terminate();
        }

        constinit std::atomic<void (*)(std::exception_ptr)> unhandled_handler = {&unhandled_default};
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void TaskPromiseBase::wait() noexcept {
            if (state.load(std::memory_order_acquire) == Done) {
                return;
            }
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::blocking_wait("a task's wait() on the run's thread (co_await it from a task)");
            }
#endif
            waiters.fetch_add(1, std::memory_order_seq_cst);
            for (auto v = state.load(std::memory_order_seq_cst); v != Done; v = state.load(std::memory_order_seq_cst)) {
                sgcl::detail::parked([&] { state.wait(v, std::memory_order_seq_cst); });
            }
            waiters.fetch_sub(1, std::memory_order_relaxed);
        }

        void TaskPromiseBase::call_handler() noexcept {
#if SGCL_SIMULATION
            if (sim::detail::unhandled_taken(self.get(), error)) [[unlikely]] {
                return;   // a task of a simulated run the world took: the collector's sweep, whatever held the task (dropped), or an earlier run's (the program's handler) (DESIGN 907)
            }
#endif
            unhandled_handler.load(std::memory_order_acquire)(error);
        }

        void TaskPromiseBase::wait_end() noexcept {
            // a few instructions on a thread that runs; a yield once the
            // pauses pass them, for a thread the system took off its core there
            for (unsigned i = 0; !released.load(std::memory_order_acquire); ++i) {
                if (i < 64) {
                    os::spin_pause();
                } else {
                    std::this_thread::yield();
                }
            }
        }
    }
}

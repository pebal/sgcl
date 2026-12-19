//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/os.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/env.h>
#include <sgcl/core/detail/settings.h>
#include <src/core/detail/os.h>   // is_main_thread

#include <algorithm>   // IWYU pragma: keep (std::max of the Linux and Windows branches)
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>   // IWYU pragma: keep (std::size, std::data of the Linux and Windows branches)
#include <vector>

// The system's headers: here, never in the library's headers (the rule of
// the platform headers; DESIGN 571 addendum)
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>       // is_main_thread: the process's threads
#else
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>    // is_main_thread: SYS_gettid
#endif

namespace sgcl::inline v1::detail::asan {
#if (defined(SGCL_ASAN))
    SGCL_NO_ASAN void poison(const void* p, size_t n, unsigned char kind) noexcept {
        if (!n) {
            return;
        }
        __asan_poison_memory_region(p, n);
#if defined(__clang__) || defined(__GNUC__)
        auto& mapping = asan::mapping();
        auto first = (uintptr_t)p >> mapping.scale;
        auto last = ((uintptr_t)p + n - 1) >> mapping.scale;
        for (auto g = first; g <= last; ++g) {
            auto shadow = (volatile unsigned char*)(g + mapping.offset);
            if (*shadow == UserPoisoned) {
                *shadow = kind;
            }
        }
#else
        (void)kind;   // MSVC's runtime: the sanitizer's own marks ("use-after-poison"), unchecked here
#endif
    }

    SGCL_NO_ASAN void release(const void* p, size_t n) noexcept {
#if !defined(_WIN32)
        static const uintptr_t page = (uintptr_t)::sysconf(_SC_PAGESIZE);
        auto& mapping = asan::mapping();
        auto begin = (uintptr_t)p;
        auto end = begin + n;
        auto shadow_begin = ((begin >> mapping.scale) + mapping.offset + page - 1) & ~(page - 1);
        auto shadow_end = ((end >> mapping.scale) + mapping.offset) & ~(page - 1);
        if (shadow_begin < shadow_end) {
            auto first = (shadow_begin - mapping.offset) << mapping.scale;
            auto last = (shadow_end - mapping.offset) << mapping.scale;
            if (::mmap((void*)shadow_begin, shadow_end - shadow_begin, PROT_READ | PROT_WRITE,
                       MAP_FIXED | MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0) != MAP_FAILED) {
                __asan_unpoison_memory_region(p, first - begin);
                __asan_unpoison_memory_region((const void*)last, end - last);
                return;
            }
        }
#endif
        __asan_unpoison_memory_region(p, n);
    }
#endif
}

namespace sgcl::inline v1::detail::os {
    constinit std::atomic<bool> forked_child = {false};

    [[noreturn]] SGCL_COLD void memory_refused(const char* what, size_t bytes) noexcept {
        if (bytes) {
            std::fprintf(stderr, "sgcl: out of memory: %s of %zu bytes was refused\n", what, bytes);
        } else {
            std::fprintf(stderr, "sgcl: out of memory: %s was refused\n", what);
        }
        std::terminate();
    }

    Reservation reserve(size_t size) noexcept {
#if defined(_WIN32)
        auto p = ::VirtualAlloc((void*)ReserveHint, size, MEM_RESERVE, PAGE_NOACCESS);
        if (!p) {
            p = ::VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
        }
        return {p, p ? size : 0, true};
#else
        int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_NORESERVE)
        flags |= MAP_NORESERVE;
#endif
        // Under Linux overcommit modes 0 and 1 a writable MAP_NORESERVE range
        // costs nothing; under the strict mode 2 it counts toward the commit
        // charge, so fall back to PROT_NONE and commit per chunk with mprotect.
        auto p = ::mmap((void*)ReserveHint, size, PROT_READ | PROT_WRITE, flags, -1, 0);
        if (p != MAP_FAILED) {
            return {p, size, false};
        }
        p = ::mmap((void*)ReserveHint, size, PROT_NONE, flags, -1, 0);
        if (p != MAP_FAILED) {
            return {p, size, true};
        }
        return {};
#endif
    }

#if !(defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)) && !(defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32))
    SGCL_NOINLINE void _clear_stack_buffer() noexcept {
        volatile uintptr_t buffer[config::stack_clear_size / sizeof(uintptr_t)];
        for (auto& w : buffer) {
            w = 0;
        }
    }
#endif

    void register_fork_handler() noexcept {
#if !defined(_WIN32)
        ::pthread_atfork(nullptr, nullptr, [] { forked_child.store(true, std::memory_order_relaxed); });
#endif
    }

    void* map_lazy(size_t size) noexcept {
#if defined(_WIN32)
        return ::VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
        int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_NORESERVE)
        flags |= MAP_NORESERVE;
#endif
        auto p = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, flags, -1, 0);
        return p == MAP_FAILED ? nullptr : p;
#endif
    }

    void release(const Reservation& r) noexcept {
        if (r.base) {
#if defined(_WIN32)
            ::VirtualFree(r.base, 0, MEM_RELEASE);
#else
            ::munmap(r.base, r.size);
#endif
        }
    }

    bool commit(void* p, size_t size) noexcept {
#if defined(_WIN32)
        return ::VirtualAlloc(p, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
        return ::mprotect(p, size, PROT_READ | PROT_WRITE) == 0;
#endif
    }

    bool decommit(void* p, size_t size, bool needs_commit) noexcept {
#if defined(_WIN32)
        (void)needs_commit;
        ::VirtualFree(p, size, MEM_DECOMMIT);
        return false;
#else
        if (needs_commit) {
            // Drops the pages and the access rights in one step; commit()
            // re-enables the range.
            ::mmap(p, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED
#if defined(MAP_NORESERVE)
                | MAP_NORESERVE
#endif
                , -1, 0);
            return false;
        }
#if defined(__APPLE__)
        // Darwin's MADV_DONTNEED leaves the pages resident and in the
        // footprint, and their next touch costs about 1 us a 16 KB page;
        // MADV_FREE_REUSABLE ("pages can be reused (by anyone)", the SDK's
        // sys/mman.h) takes them out of the footprint at once, and
        // MADV_FREE_REUSE ("caller wants to reuse those pages") is its pair
        // before the range is used again (reuse() below; DESIGN 1072)
        return ::madvise(p, size, MADV_FREE_REUSABLE) == 0;
#else
        ::madvise(p, size, MADV_DONTNEED);
        return false;
#endif
#endif
    }

    void reuse([[maybe_unused]] void* p, [[maybe_unused]] size_t size) noexcept {
#if defined(__APPLE__)
        ::madvise(p, size, MADV_FREE_REUSE);
#endif
    }

    void advise_huge_pages([[maybe_unused]] void* p, [[maybe_unused]] size_t size) noexcept {
#if defined(MADV_HUGEPAGE)
        ::madvise(p, size, MADV_HUGEPAGE);
#endif
    }

    uint64_t thread_cpu_nanoseconds() noexcept {
#if defined(_WIN32)
        FILETIME creation, exited, kernel, user;
        if (!::GetThreadTimes(::GetCurrentThread(), &creation, &exited, &kernel, &user)) {
            return 0;
        }
        auto ticks = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return (ticks(kernel) + ticks(user)) * 100;   // 100 ns units
#else
        timespec t;
        if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) {
            return 0;
        }
        return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
#endif
    }

    bool thread_stack(uintptr_t& lo, uintptr_t& hi) noexcept {
#if defined(_WIN32)
        ULONG_PTR l, h;
        ::GetCurrentThreadStackLimits(&l, &h);
        lo = l;
        hi = h;
        return true;
#elif defined(__APPLE__)
        auto self = ::pthread_self();
        auto top = (uintptr_t)::pthread_get_stackaddr_np(self);
        auto size = ::pthread_get_stacksize_np(self);
        lo = top - size;
        hi = top;
        return size != 0;
#else
        pthread_attr_t attr;
        if (::pthread_getattr_np(::pthread_self(), &attr)) {
            return false;
        }
        void* addr;
        size_t size;
        auto rc = ::pthread_attr_getstack(&attr, &addr, &size);
        ::pthread_attr_destroy(&attr);
        if (rc) {
            return false;
        }
        lo = (uintptr_t)addr;
        hi = lo + size;
        return true;
#endif
    }

#if defined(_WIN32)
    namespace {
        // The process's thread created first (GetThreadTimes' creation
        // time, among the threads a Toolhelp snapshot lists for this
        // process): the main thread, which Windows names nowhere. Taken
        // once at the library's static initialization, while the main
        // thread exists; 0 (no thread has it) when the snapshot fails.
        // Untested: the platform matrix
        DWORD first_thread_of_process() noexcept {
            const DWORD process = ::GetCurrentProcessId();
            HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snapshot == INVALID_HANDLE_VALUE) {
                return 0;
            }
            DWORD first = 0;
            ULONGLONG earliest = ~ULONGLONG(0);
            THREADENTRY32 entry;
            entry.dwSize = sizeof entry;
            for (BOOL more = ::Thread32First(snapshot, &entry); more; more = ::Thread32Next(snapshot, &entry)) {
                if (entry.th32OwnerProcessID != process) {
                    continue;
                }
                HANDLE thread = ::OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
                if (!thread) {
                    continue;
                }
                FILETIME created, exited, kernel, user;
                if (::GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
                    const ULONGLONG t = (ULONGLONG(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                    if (t < earliest) {
                        earliest = t;
                        first = entry.th32ThreadID;
                    }
                }
                ::CloseHandle(thread);
            }
            ::CloseHandle(snapshot);
            return first;
        }

        const DWORD main_thread_id = first_thread_of_process();
    }
#endif

    bool is_main_thread() noexcept {
#if defined(__APPLE__)
        return ::pthread_main_np() != 0;
#elif defined(__linux__)
        return (pid_t)::syscall(SYS_gettid) == ::getpid();
#elif defined(_WIN32)
        return ::GetCurrentThreadId() == main_thread_id;
#else
#error "is_main_thread: no query of the main thread for this system"
#endif
    }

    size_t page_size() noexcept {
#if defined(_WIN32)
        SYSTEM_INFO info;
        ::GetSystemInfo(&info);
        return info.dwPageSize;
#else
        return (size_t)::sysconf(_SC_PAGESIZE);
#endif
    }

#if defined(__linux__)
    // /proc/self/pagemap: bit 63 present, bit 62 swapped. Holes in the
    // address space (the part of the main stack not grown yet) read as 0.
    static bool _touched_pages_pagemap(uintptr_t begin, size_t pages, size_t page, unsigned char* out) noexcept {
        int fd = ::open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        uint64_t buf[512];
        size_t done = 0;
        bool ok = true;
        while (done < pages) {
            auto n = std::min(pages - done, std::size(buf));
            auto offset = (off_t)((begin / page + done) * sizeof(uint64_t));
            auto r = ::pread(fd, buf, n * sizeof(uint64_t), offset);
            if (r != (ssize_t)(n * sizeof(uint64_t))) {
                ok = false;
                break;
            }
            for (size_t i = 0; i < n; ++i) {
                out[done + i] = (buf[i] >> 62) ? 1 : 0;
            }
            done += n;
        }
        ::close(fd);
        return ok;
    }
#endif


#if !defined(_WIN32)
    // mincore over the whole range, page by page when part of it is not
    // mapped (ENOMEM). A page has been used when it is resident, referenced,
    // modified, copied or paged out; macOS also flags every page of an
    // anonymous mapping (MINCORE_ANONYMOUS, 0x80), touched or not, and that
    // bit is ignored.
    static bool _touched_pages_mincore(uintptr_t begin, size_t pages, size_t page, unsigned char* out) noexcept {
#if defined(__APPLE__)
        using Vec = char;
        constexpr unsigned char Used = 0x7F;
#else
        using Vec = unsigned char;
        constexpr unsigned char Used = 0xFF;
#endif
        if (::mincore((void*)begin, pages * page, (Vec*)out) != 0) {
            for (size_t i = 0; i < pages; ++i) {
                Vec v = 0;
                out[i] = ::mincore((void*)(begin + i * page), page, &v) == 0 ? (unsigned char)v : 0;
            }
        }
        for (size_t i = 0; i < pages; ++i) {
            out[i] &= Used;
        }
        return true;
    }
#endif


    size_t touched_pages(const void* begin, size_t size, std::vector<unsigned char>& out) noexcept {
        auto page = page_size();
        auto first = (uintptr_t)begin & ~(page - 1);
        auto last = ((uintptr_t)begin + size + page - 1) & ~(page - 1);
        auto pages = (last - first) / page;
        out.assign(pages, 0);
#if defined(_WIN32)
        // committed and readable pages; the guard page marks the growth edge
        MEMORY_BASIC_INFORMATION info;
        for (auto p = first; p < last; p += info.RegionSize) {
            if (!::VirtualQuery((void*)p, &info, sizeof(info))) {
                return 0;
            }
            auto region = (uintptr_t)info.BaseAddress;
            bool touched = info.State == MEM_COMMIT && !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS));
            auto from = std::max(region, first);
            auto to = std::min(region + info.RegionSize, last);
            if (touched) {
                std::memset(out.data() + (from - first) / page, 1, (to - from) / page);
            }
            info.RegionSize = to - p;
        }
        return page;
#else
#if defined(__linux__)
        if (_touched_pages_pagemap(first, pages, page, out.data())) {
            return page;
        }
#endif
        return _touched_pages_mincore(first, pages, page, out.data()) ? page : 0;
#endif
    }

    size_t physical_memory() noexcept {
#if defined(_WIN32)
        MEMORYSTATUSEX status;
        status.dwLength = sizeof(status);
        if (::GlobalMemoryStatusEx(&status)) {
            return (size_t)status.ullTotalPhys;
        }
        return 0;
#else
        auto pages = ::sysconf(_SC_PHYS_PAGES);
        auto page_size = ::sysconf(_SC_PAGESIZE);
        if (pages > 0 && page_size > 0) {
            return (size_t)pages * (size_t)page_size;
        }
        return 0;
#endif
    }

#if defined(__linux__)
    // Reads a byte count from a cgroup file; 0 when missing or unlimited.
    static size_t _cgroup_limit(const char* path) noexcept {
        auto f = std::fopen(path, "r");
        if (!f) {
            return 0;
        }
        char buf[64] = {};
        auto n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        if (!n || !std::strncmp(buf, "max", 3)) {
            return 0;
        }
        auto value = std::strtoull(buf, nullptr, 10);
        // cgroup v1 reports "unlimited" as a huge number
        return value < (unsigned long long)1 << 60 ? (size_t)value : 0;
    }
#endif


    size_t memory_limit() noexcept {
        auto physical = physical_memory();
        size_t limit = 0;
#if defined(__linux__)
        // cgroup v2: this process's own cgroup, then the root of the namespace
        if (auto f = std::fopen("/proc/self/cgroup", "r")) {
            char line[512];
            while (std::fgets(line, sizeof(line), f)) {
                if (!std::strncmp(line, "0::", 3)) {
                    line[std::strcspn(line, "\n")] = 0;
                    char path[600];
                    std::snprintf(path, sizeof(path), "/sys/fs/cgroup%s/memory.max", line + 3);
                    limit = _cgroup_limit(path);
                    break;
                }
            }
            std::fclose(f);
        }
        if (!limit) {
            limit = _cgroup_limit("/sys/fs/cgroup/memory.max");
        }
        if (!limit) {
            limit = _cgroup_limit("/sys/fs/cgroup/memory/memory.limit_in_bytes");   // v1
        }
#endif
        if (limit && (!physical || limit < physical)) {
            return limit;
        }
        return physical;
    }

    size_t default_memory_limit() noexcept {
        const size_t base = memory_limit();
        const auto env = env_size_or_percent("SGCL_MEMORY_LIMIT");
        if (env.set && !env.percent) {
            return env.value > size_t(-1) ? size_t(-1) : size_t(env.value);
        }
        const size_t percent = env.set ? size_t(env.value) : config::heap_limit_percent;
        return base / 100 * percent;
    }

    void fail_after_fork(const char* what) noexcept {
        std::fprintf(stderr, "[sgcl] %s in the child of a fork: the collector does not run there; the child may read the managed heap and exec or exit, not allocate managed objects or collect\n", what);
        std::terminate();
    }

#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
    __attribute__((naked, noinline)) void hidden_call(void (*)(void*), void*, uintptr_t) noexcept {
        asm volatile(
            "stp x29, x30, [sp, #-112]!\n"
            "mov x29, sp\n"
            "mvn x9, x19\n" "mvn x10, x20\n" "stp x9, x10, [sp, #16]\n"
            "mvn x9, x21\n" "mvn x10, x22\n" "stp x9, x10, [sp, #32]\n"
            "mvn x9, x23\n" "mvn x10, x24\n" "stp x9, x10, [sp, #48]\n"
            "mvn x9, x25\n" "mvn x10, x26\n" "stp x9, x10, [sp, #64]\n"
            "mvn x9, x27\n" "mvn x10, x28\n" "stp x9, x10, [sp, #80]\n"
            "stp x0, x1, [sp, #96]\n"
            "mov x19, #0\n" "mov x20, #0\n" "mov x21, #0\n" "mov x22, #0\n" "mov x23, #0\n"
            "mov x24, #0\n" "mov x25, #0\n" "mov x26, #0\n" "mov x27, #0\n" "mov x28, #0\n"
            "mov x3, #0\n" "mov x4, #0\n" "mov x5, #0\n" "mov x6, #0\n" "mov x7, #0\n" "mov x8, #0\n"
            "mov x11, #0\n" "mov x12, #0\n" "mov x13, #0\n" "mov x14, #0\n" "mov x15, #0\n"
            "mov x9, sp\n"
            "and x10, x2, #-16\n"
            "1:\n"
            "cmp x10, x9\n"
            "b.hs 2f\n"
            "stp xzr, xzr, [x10], #16\n"
            "b 1b\n"
            "2:\n"
            "ldp x9, x0, [sp, #96]\n"
            "blr x9\n"
            "ldp x9, x10, [sp, #16]\n" "mvn x19, x9\n" "mvn x20, x10\n"
            "ldp x9, x10, [sp, #32]\n" "mvn x21, x9\n" "mvn x22, x10\n"
            "ldp x9, x10, [sp, #48]\n" "mvn x23, x9\n" "mvn x24, x10\n"
            "ldp x9, x10, [sp, #64]\n" "mvn x25, x9\n" "mvn x26, x10\n"
            "ldp x9, x10, [sp, #80]\n" "mvn x27, x9\n" "mvn x28, x10\n"
            "stp xzr, xzr, [sp, #96]\n"
            "ldp x29, x30, [sp], #112\n"
            "ret\n");
    }
#elif defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
    __attribute__((naked, noinline)) void hidden_call(void (*)(void*), void*, uintptr_t) noexcept {
        asm volatile(
            "pushq %rbp\n"
            "movq %rsp, %rbp\n"
            "subq $64, %rsp\n"
            "movq %rbx, %rax\n" "notq %rax\n" "movq %rax, -8(%rbp)\n"
            "movq %r12, %rax\n" "notq %rax\n" "movq %rax, -16(%rbp)\n"
            "movq %r13, %rax\n" "notq %rax\n" "movq %rax, -24(%rbp)\n"
            "movq %r14, %rax\n" "notq %rax\n" "movq %rax, -32(%rbp)\n"
            "movq %r15, %rax\n" "notq %rax\n" "movq %rax, -40(%rbp)\n"
            "movq %rdi, -48(%rbp)\n"
            "movq %rsi, -56(%rbp)\n"
            "movq $0, -64(%rbp)\n"
            "xorl %ebx, %ebx\n" "xorl %r12d, %r12d\n" "xorl %r13d, %r13d\n" "xorl %r14d, %r14d\n" "xorl %r15d, %r15d\n"
            "xorl %r8d, %r8d\n" "xorl %r9d, %r9d\n" "xorl %r10d, %r10d\n" "xorl %r11d, %r11d\n"
            "movq %rsp, %rcx\n"
            "andq $-8, %rdx\n"
            "1:\n"
            "cmpq %rcx, %rdx\n"
            "jae 2f\n"
            "movq $0, (%rdx)\n"
            "addq $8, %rdx\n"
            "jmp 1b\n"
            "2:\n"
            "movq -48(%rbp), %rax\n"
            "movq -56(%rbp), %rdi\n"
            "call *%rax\n"
            "movq -8(%rbp), %rax\n" "notq %rax\n" "movq %rax, %rbx\n"
            "movq -16(%rbp), %rax\n" "notq %rax\n" "movq %rax, %r12\n"
            "movq -24(%rbp), %rax\n" "notq %rax\n" "movq %rax, %r13\n"
            "movq -32(%rbp), %rax\n" "notq %rax\n" "movq %rax, %r14\n"
            "movq -40(%rbp), %rax\n" "notq %rax\n" "movq %rax, %r15\n"
            "movq %rbp, %rsp\n"
            "popq %rbp\n"
            "ret\n");
    }
#endif
}

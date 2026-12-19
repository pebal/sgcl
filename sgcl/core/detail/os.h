//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <algorithm>   // std::max (lowest_touched)
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <typeinfo>    // same_type
#include <vector>      // touched_pages, lowest_touched
#if defined(_MSC_VER)
#include <intrin.h>   // _mm_pause (spin_pause)
#endif

// The system's headers (windows.h, pthread.h, sys/mman.h, unistd.h) are
// os.cpp's: the calls that need them are out of line there (DESIGN 571
// addendum, the rule of the platform headers).

// The collector reads other threads' stacks word by word while they run:
// racy by design, and the words may be in a frame's red zone. Functions
// doing that are excluded from the sanitizers.
#if defined(__clang__)
#define SGCL_NO_SANITIZE __attribute__((no_sanitize("address", "thread", "undefined")))
#define SGCL_NOINLINE __attribute__((noinline))
#define SGCL_COLD __attribute__((cold, noinline))
#define SGCL_ALWAYS_INLINE __attribute__((always_inline)) inline
#elif defined(__GNUC__)
#define SGCL_NO_SANITIZE __attribute__((no_sanitize_address, no_sanitize_thread, no_sanitize_undefined))
#define SGCL_NOINLINE __attribute__((noinline))
#define SGCL_COLD __attribute__((cold, noinline))
#define SGCL_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define SGCL_NO_SANITIZE
#define SGCL_NOINLINE __declspec(noinline)
#define SGCL_COLD __declspec(noinline)
#define SGCL_ALWAYS_INLINE __forceinline
#endif

// An inline thread_local with a dynamic initializer or a destructor keeps
// default visibility: under -fvisibility=hidden (the Release flags of the
// sgcl CMake target, SGCL_HIDDEN_VISIBILITY) clang emits its thread-local
// initialization routine hidden and not weak, so every translation unit
// that touches the variable defines it and the program does not link
// (duplicate symbol). Default visibility keeps the routine weak, one copy
// merged by the linker, and the variable one per thread across the images
// of a process. The same keeps the state of an inline function or of a
// template that stays in the headers (a function-local static, a type's
// record) one per process when the library is shared (DESIGN 571), as the
// engine's own state is by its definition in the library.
#if defined(__clang__) || defined(__GNUC__)
#define SGCL_VISIBLE __attribute__((visibility("default")))
#else
#define SGCL_VISIBLE
#endif

// The engine synchronizes some of the collector's reads with fences (a
// store with release on the mutator, a plain or relaxed load and an
// acquire fence on the collector: the states of a page before it is let
// go of), which the thread sanitizer does not model. Where such a pair
// is known, the two sides tell it so with an annotation on the page, a
// happens-before edge in its eyes and nothing in any other build.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SGCL_TSAN 1
#endif
#endif
#if !defined(SGCL_TSAN) && defined(__SANITIZE_THREAD__)
#define SGCL_TSAN 1
#endif
#if defined(SGCL_TSAN)
#include <sanitizer/tsan_interface.h>
#define SGCL_TSAN_RELEASE(p) __tsan_release((void*)(p))
#define SGCL_TSAN_ACQUIRE(p) __tsan_acquire((void*)(p))
// The runtime's interface for a garbage-collected heap (its header,
// tsan_interface_java.h, is not shipped with every toolchain; the function
// is exported by the TSan runtimes of clang and GCC): a range freed, its
// sync objects dropped (collector.h: _tsan_forget). Under a name of the
// library's, `sgcl_` and the C name without its leading underscores (a C++
// identifier holding `__` is reserved), the label binding the runtime's
// symbol (DESIGN 1231)
#if defined(__APPLE__)
// lint-rules-grep: ok I12: no header declares it to hold it against; a wrong label fails the TSan build's link
extern "C" void sgcl_tsan_java_free(unsigned long ptr, unsigned long size) __asm__("___tsan_java_free");
#else
// lint-rules-grep: ok I12: as above, held by the TSan build's link on Linux (UNTESTED here)
extern "C" void sgcl_tsan_java_free(unsigned long ptr, unsigned long size) __asm__("__tsan_java_free");
#endif
#else
#define SGCL_TSAN_RELEASE(p) ((void)0)
#define SGCL_TSAN_ACQUIRE(p) ((void)0)
#endif

// The address sanitizer sees the managed heap as one mapped range: a read
// past a managed object lands in the next slot or the size class's slack,
// both addressable to it. Under it, and only there, the heap tells it
// where the objects end: a pool slot is sizeof(T) and a redzone (page_info.h:
// SlotSize), a buffer is exactly what was asked for with a redzone after it
// (maker.h), a string ends at its terminator (string_data.h), a large object
// at its last byte (object_allocator.h); everything else of a page is
// poisoned, a free slot whole, a swept object from its sweep on
// (collector.h: _sweep). The collector's own reads of objects (the marking,
// the diagnostics) go through functions hidden from it (load_word,
// SGCL_NO_ASAN). Nothing of this exists in any other build: the macros are
// empty, the slot sizes those of the types. Every translation unit of a
// program must agree on the sanitizer, the layout of the pages depends on it.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SGCL_ASAN 1
#endif
#endif
#if !defined(SGCL_ASAN) && defined(__SANITIZE_ADDRESS__)
#define SGCL_ASAN 1
#endif
#if defined(SGCL_ASAN)
#include <sanitizer/asan_interface.h>
#if defined(__clang__)
#define SGCL_NO_ASAN __attribute__((no_sanitize("address")))
#elif defined(__GNUC__)
#define SGCL_NO_ASAN __attribute__((no_sanitize_address))
#else
#define SGCL_NO_ASAN __declspec(no_sanitize_address)
#endif
#define SGCL_ASAN_POISON(p, n) ::sgcl::detail::asan::poison((const void*)(p), (size_t)(n), ::sgcl::detail::asan::Redzone)
#define SGCL_ASAN_POISON_FREED(p, n) ::sgcl::detail::asan::poison((const void*)(p), (size_t)(n), ::sgcl::detail::asan::Freed)
#define SGCL_ASAN_UNPOISON(p, n) __asan_unpoison_memory_region((const void*)(p), (size_t)(n))
#define SGCL_ASAN_RELEASE(p, n) ::sgcl::detail::asan::release((const void*)(p), (size_t)(n))
namespace sgcl::inline v1::detail::asan {
    // The sanitizer's own marks of malloc's memory: a redzone past a block
    // ("heap-buffer-overflow" in its report) and a freed block
    // ("heap-use-after-free"). Its public poisoning marks memory "poisoned
    // by the user" (a "use-after-poison" report): the managed heap retags
    // the granules it poisons whole, so that a read past an object and a
    // read of a swept one read as they would in malloc's memory.
    enum : unsigned char { Redzone = 0xfa, Freed = 0xfd, UserPoisoned = 0xf7 };

    // [p, p + n) made unaddressable: the sanitizer's poisoning (which keeps
    // the addressable head of a granule the range starts inside), then the
    // granules it marked whole retagged as `kind`. The shadow is written
    // with plain byte stores in a function the sanitizer does not see: a
    // memset of the shadow would be checked against the shadow's shadow.
    struct Mapping {
        size_t scale;
        size_t offset;
    };

    // The shadow's place: the address of a byte's shadow is
    // (address >> scale) + offset
    inline const Mapping& mapping() noexcept {
        static const auto m = [] {
            Mapping m = {3, 0};
            __asan_get_shadow_mapping(&m.scale, &m.offset);
            return m;
        }();
        return m;
    }

    SGCL_API SGCL_NO_ASAN void poison(const void* p, size_t n, unsigned char kind) noexcept;

    // [p, p + n) addressable again, a range of whole pages of the heap,
    // with its shadow given back to the system where the shadow covers
    // whole pages of memory: a mapping of zeros in their place, as the
    // sanitizer itself clears a large shadow. Unpoisoned with a memset of
    // the shadow, a buffer of a gigabyte that the program never touched
    // held 128 MB of it resident, and poisoned once more when it died
    // (the fuzzing of the BER lengths of encoding::asn1 went past 4 GB of
    // memory in seconds); a mapping costs a call whatever the size.
    SGCL_API SGCL_NO_ASAN void release(const void* p, size_t n) noexcept;
}
#else
#define SGCL_NO_ASAN
#define SGCL_ASAN_POISON(p, n) ((void)0)
#define SGCL_ASAN_POISON_FREED(p, n) ((void)0)
#define SGCL_ASAN_UNPOISON(p, n) ((void)0)
#define SGCL_ASAN_RELEASE(p, n) ((void)0)
#endif

// Short functions (a few statements, no loop, not a slow path): inlined
// into the caller in optimized builds, whatever the compiler's estimate of
// the size around them (it counts every call in a body, a cold one too, so
// a change in one function moved the decisions elsewhere: DESIGN 452); at
// -O0 a plain call, so that the locals of a fast path (a pointer to a
// buffer that a growth then replaces) do not linger in the caller's frame
// and retain the old buffer in the counting tests. The optimization
// decides, not NDEBUG (DESIGN 1292): an optimized build with assertions
// inlines as the one without them does, where a plain inline left the
// choice to the compiler, which kept such a word in a caller's frame.
// MSVC, which names no optimization level to the preprocessor, follows
// NDEBUG.
#if defined(__OPTIMIZE__) || (defined(_MSC_VER) && !defined(__clang__) && defined(NDEBUG))
#define SGCL_INLINE_HOT SGCL_ALWAYS_INLINE
#else
#define SGCL_INLINE_HOT inline
#endif

// Whether same_type looks at the names (DESIGN 580, 589): a shared build
// whose libc++ compares a hidden type's typeinfo by address — the Unique
// implementation (1, ELF) and Apple arm64's (3, hidden types unique).
// Not the NonUnique one (2, COFF and XCOFF) nor the Microsoft ABI's
// (vcruntime): their == compares the names already (libc++'s <typeinfo>:
// _LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION; vcruntime's type_info
// compares decorated names). libstdc++ compares names itself, but for
// the names GCC marks internal ('*').
#if defined(SGCL_SHARED) && defined(_LIBCPP_VERSION) && !defined(_LIBCPP_ABI_MICROSOFT) && !defined(_LIBCPP_ABI_VCRUNTIME) \
    && defined(_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION) && _LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION != 2
#define SGCL_SAME_TYPE_BY_NAME 1
#endif

namespace sgcl::inline v1::detail {
    // same_type past the address (src/core/text_simd.cpp): a == b, else
    // whether the names are equal and carry no mark of internal linkage.
    // The marks: _GLOBAL__N (an anonymous namespace), '$' (clang's unnamed
    // type, a lambda outside an inline function), L before a length (a
    // static function or variable, the scope of a local type) and a
    // leading '*' (GCC's mark of a type local to its unit); such a type of
    // another translation unit may carry the very name. A name that only
    // looks so (an identifier ending in L before the next one's length or
    // beginning with L and a digit, an enum's value as a template's
    // argument, '$' in an identifier) stays compared by address, as before.
    SGCL_API bool same_type_by_name(const std::type_info& a, const std::type_info& b) noexcept;

    // Whether two typeinfos name one type, also when they come from two
    // images (DESIGN 580, 589): the library is built with
    // -fvisibility=hidden, and libc++ gives a hidden type a typeinfo of
    // its own in each image, compared by address, so a type an object
    // recorded in the library (tracked_ptr::is<U>, unique_ptr::is<U>,
    // any_cast, function::target) is another one to the program's typeid
    // in the shared build. There one typeinfo object is one type at once
    // (inline, no frame: a hit costs what == did), and anything else goes
    // to the library, where == and then the names decide (what libc++
    // does for typeinfos it marks non-unique); the static build is one
    // image, its typeinfos one object per type, and that address goes first
    // there too: libc++'s non-unique-RTTI bit differs between a program's
    // copy built without -fvisibility=hidden and the library's, and == of
    // the name words then said "another type" of the same object (DESIGN 986).
    SGCL_INLINE_HOT bool same_type(const std::type_info& a, const std::type_info& b) noexcept {
#if defined(SGCL_SAME_TYPE_BY_NAME)
        return &a == &b || same_type_by_name(a, b);
#else
        return &a == &b || a == b;
#endif
    }
}

// Thin platform layer for the managed heap: reserve a virtual range once,
// commit and decommit it in chunks. Everything else in the library is
// platform independent.
namespace sgcl::inline v1::detail::os {
    // The child of a fork. The collector's thread and the other mutators
    // do not exist in it, and the mutexes are copies, held or not as they
    // were in the parent at the fork: the child may read the managed heap
    // (its pages a copy-on-write snapshot; the headers live outside the
    // pages, so the parent's marking does not dirty them) and exec or
    // exit, and that is what it does in practice, but a managed
    // allocation that needs a page or a call into the collector would
    // hang on a copied lock or wait for a thread that is not there. Set
    // by the atfork handler the collector registers when it starts
    // (collector.h); the slow paths that would hang check it and fail
    // with a message instead (fail_after_fork).
    SGCL_API extern constinit std::atomic<bool> forked_child;

    // The child of a fork gets forked_child raised (POSIX only: Windows
    // has no fork)
    SGCL_API void register_fork_handler() noexcept;

    [[noreturn]] SGCL_API SGCL_COLD void fail_after_fork(const char* what) noexcept;

    // Plain memory the system would not give — a malloc or realloc of the
    // library's own (a scratch array, a log line, gathered bytes), or an
    // object of the system's a call needs — ends the program, as managed
    // memory does when it runs out (DESIGN 356, 357, 391): nothing a
    // caller could do with the error would need less memory than what was
    // refused, and a throw would make every loop that grows such a buffer
    // potentially throwing. One line on stderr names what was refused, and
    // its size when there is one; out of line and cold, so the growth
    // keeps only the call.
    [[noreturn]] SGCL_API SGCL_COLD void memory_refused(const char* what, size_t bytes = 0) noexcept;

    struct Reservation {
        void* base = nullptr;
        size_t size = 0;
        // true: pages must be committed (and can be decommitted) explicitly;
        // false: the range is readable and writable as reserved, the kernel
        // backs pages lazily on first touch
        bool needs_commit = false;
    };

    // The stacks are scanned conservatively, so a word that merely looks
    // like an address inside the range retains whatever lives there. Five
    // printable ASCII bytes with zero padding (a short string such as the
    // program's name, kept by the runtime for the life of the process) read
    // as the addresses 0x2020202020..0x7E7E7E7E7E, and that is where the
    // default placement of large mappings lands on macOS and Linux. The
    // range is therefore asked for at 1 TB, above every such word (six
    // bytes start at 35 TB); the hint is only a hint, whatever the system
    // returns is used.
    inline constexpr uintptr_t ReserveHint = uintptr_t(1) << 40;

    // A writable range backed by the operating system lazily, zero until
    // touched: for tables indexed by address (heap.h: the cards), of which
    // a program touches a few pages. Null when the system refuses.
    SGCL_API void* map_lazy(size_t size) noexcept;

    // The heap's address range, reserved and not yet usable: committed
    // chunk by chunk (commit) where the system needs it (Reservation::
    // needs_commit), usable at once where it overcommits
    SGCL_API Reservation reserve(size_t size) noexcept;

    // The range given back to the system (at exit only: the heap lives as
    // long as the process)
    SGCL_API void release(const Reservation& r) noexcept;

    // A chunk of the reservation made usable; false at the system's limit
    SGCL_API bool commit(void* p, size_t size) noexcept;

    // A chunk's pages given back to the system, the addresses kept. Zero
    // pages after it where the range is remapped (needs_commit), on
    // Windows and under Linux's MADV_DONTNEED; on Darwin MADV_FREE_REUSABLE
    // takes the pages out of the process's footprint at once and lets the
    // system take them, and they read back with their old bytes until it
    // does (DESIGN 1072). Nothing relies on the bytes either way: a page is
    // zeroed where a type needs it (object_pool_allocator_base.h:
    // _next_page, maker.h: _init). True when the range was so advised and
    // takes reuse() before it is used again.
    SGCL_API bool decommit(void* p, size_t size, bool needs_commit) noexcept;

    // A range decommit() advised reusable, taken back for use: on Darwin
    // MADV_FREE_REUSE, which counts its pages in the footprint again
    // (DESIGN 1072); nothing elsewhere, where decommit() answers false
    SGCL_API void reuse(void* p, size_t size) noexcept;

    // Transparent huge pages for the range, where the system offers them
    // (Linux): fewer TLB misses on a heap of many pages
    SGCL_API void advise_huge_pages([[maybe_unused]] void* p, [[maybe_unused]] size_t size) noexcept;

    // The CPU time the calling thread has used, in nanoseconds (user and
    // system): the collector's threads add theirs to the statistics
    // (collector.h: cpu_seconds). Each reads its own clock only. Windows
    // counts the thread's time at the scheduler's ticks, so a short cycle
    // may read none there (untested: the platform matrix).
    SGCL_API uint64_t thread_cpu_nanoseconds() noexcept;

    // [lo, hi) of the calling thread's stack: the whole range the thread may
    // ever use, not just the part in use now.
    SGCL_API bool thread_stack(uintptr_t& lo, uintptr_t& hi) noexcept;

    // The system's page size: the unit of touched_pages
    SGCL_API size_t page_size() noexcept;

    // Calls fn(arg) with the callee-saved registers zeroed for the duration,
    // their values kept inverted in this frame, after zeroing the stack
    // between `limit` and the frame (nothing when limit is not below it).
    // Below the caller's own frame the stack then holds nothing that looks
    // like a pointer: not the registers that the caller's optimized code may
    // keep raw pointers in (a callee would push them), not the frames of the
    // caller's earlier callees, and no frame lies between this one and the
    // zeroed area. Where no such trampoline exists a fixed buffer is zeroed
    // in a frame of its own and the scan may see a little more.
#if (defined(__aarch64__) || defined(__x86_64__)) && (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
    // os.cpp: the trampoline in assembly (a naked function)
    SGCL_API void hidden_call(void (*fn)(void*), void* arg, uintptr_t limit) noexcept;
#else
    // Other platforms: the frames below this one are zeroed by a buffer of
    // config::stack_clear_size on a frame of its own, the callee then runs
    // above it (the limit is not used).
    SGCL_API SGCL_NOINLINE void _clear_stack_buffer() noexcept;

    SGCL_INLINE_HOT void hidden_call(void (*fn)(void*), void* arg, uintptr_t) noexcept {
        _clear_stack_buffer();
        fn(arg);
    }
#endif

    // A pause in a spin: the hint that keeps a waiting core out of the
    // pipeline's way and the memory system's. On arm64 it is isb (yield
    // is a no-op on Apple silicon), on x86 pause; elsewhere nothing.
    SGCL_ALWAYS_INLINE void spin_pause() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
        asm volatile("isb" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#if defined(_MSC_VER)
        _mm_pause();
#else
        __builtin_ia32_pause();
#endif
#endif
    }

    // The machine's stack pointer, read from the register (inlined: the
    // caller's). Never the address of a local: inlined into a coroutine, a
    // local whose address is taken may be kept in the coroutine's frame, a
    // managed object on the heap (study-g7-crash, 2026-10-18), and under
    // ASan's detection of a use after return a local lives on its fake
    // stack, on the heap too. Not volatile: the compiler may merge two reads
    // in one function, also across a suspension of a coroutine resumed on
    // another stack, and the value is then that of an earlier read, still
    // an address of a stack, never one within the heap's range or its
    // guards, which is all the barrier's test needs (page.h: _near_stack);
    // volatile measured slower on a root store (bench_write_barrier).
    // Elsewhere the frame's address, also on the stack
    SGCL_ALWAYS_INLINE uintptr_t stack_pointer() noexcept {
        uintptr_t sp;
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        asm("mov %0, sp" : "=r"(sp));
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
        asm("mov {%%rsp, %0|%0, rsp}" : "=r"(sp));   // AT&T and -masm=intel
#elif defined(_MSC_VER)
        sp = (uintptr_t)_AddressOfReturnAddress();   // <intrin.h> above
#else
        sp = (uintptr_t)__builtin_frame_address(0);
#endif
        return sp;
    }

    // Makes the address of an object known to "someone": from here on the
    // compiler must keep the object in memory and perform its atomic
    // operations there. Without it a local tracked_ptr whose address never
    // escapes can live in a register only, invisible to the stack scan
    // (clang does that to non-escaping atomics at -O2).
#if defined(__GNUC__) || defined(__clang__)
    SGCL_ALWAYS_INLINE void escape(const void* p) noexcept {
        asm volatile("" : : "r"(p));
    }
#else
    SGCL_NOINLINE inline void escape(const void*) noexcept {
    }
#endif

    // One byte per page of [begin, begin + size), nonzero when the thread has
    // ever used the page (resident or swapped out). Untouched pages of a
    // stack are never read: the read would materialize them. Returns the
    // page size, or 0 when the answer is unknown and every page has to be
    // treated as touched.
    
    SGCL_API size_t touched_pages(const void* begin, size_t size, std::vector<unsigned char>& out) noexcept;

    // Lowest address of a touched page in [begin, end), or `end` when none:
    // how far down the calling thread's stack has ever reached, so that
    // clearing it does not touch pages that were never used (the scan would
    // then read them every cycle). Inline: stack_clear_limit (thread.h)
    // runs it in the frame of the trampoline's caller, whose layout the
    // clearing of the dead frames below it depends on (a call here moved
    // the spills of the callers in the conservative tests' frames)
    inline uintptr_t lowest_touched(uintptr_t begin, uintptr_t end) noexcept {
        if (begin >= end) {
            return end;
        }
        std::vector<unsigned char> touched;
        auto page = touched_pages((const void*)begin, end - begin, touched);
        if (!page) {
            return begin;
        }
        auto first = begin & ~(page - 1);
        for (size_t i = 0; i < touched.size(); ++i) {
            if (touched[i]) {
                return std::max(begin, first + i * page);
            }
        }
        return end;
    }

    // A word of another thread's stack, read while that thread may be
    // writing it: a plain volatile load (single-copy atomic for an aligned
    // word on every supported target), not an atomic builtin, which the
    // sanitizers intercept regardless of the attribute.
    SGCL_NO_SANITIZE inline uintptr_t load_word(const void* p) noexcept {
        return *(const volatile uintptr_t*)p;
    }

    // The machine's memory, for the default ceiling of the heap
    // (collector.h: set_memory_limit); 0 when the system does not say
    SGCL_API size_t physical_memory() noexcept;


    // The memory the process may actually use: the cgroup limit when the
    // process runs under one (exceeding it means the OOM killer, not swap),
    // otherwise the physical memory. 0 when unknown.
    SGCL_API size_t memory_limit() noexcept;

    // The heap's ceiling when the program sets none (collector.h:
    // set_memory_limit): SGCL_MEMORY_LIMIT when the environment gives it
    // (bytes, or a percentage of memory_limit() above), else
    // config::heap_limit_percent of memory_limit(); 0 (no ceiling) when the
    // system does not say how much memory there is. Read once, by the
    // heap's constructor: nothing on the paths of allocation reads it
    SGCL_API size_t default_memory_limit() noexcept;

}

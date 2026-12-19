//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>   // SGCL_COLD
#include <sgcl/core/detail/settings.h>   // config::cache_line_size

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Counted plain memory (DESIGN 1399, 1397): the library's own allocator of
// unmanaged memory for what a holder the collector may destroy keeps for
// itself — a member of a record made with make_tracked, of an unmanaged
// object such a record owns, a local of a library coroutine across a
// suspension. The system's allocator gives and takes the block, and the
// holder still frees, shrinks and reuses it at once; what is added is the
// count: the bytes held go into the collector's wake rule beside the pages
// of the managed heap (memory_counters.h: MemoryCounters::wake_rule), so
// that holders let go of with their blocks make a cycle due as garbage of
// managed blocks does, and a block its holder frees itself costs no cycle.
//
// Which memory is counted is decided by the member's type, statically: a
// member that allocates is declared CountedVector, CountedString,
// CountedPtr, CountedArray, or takes its blocks from counted_alloc. A
// call's working memory, freed before the call returns, stays on the
// ordinary allocator, the stack or a lent buffer (lent.h) and is never
// counted: a counted block there could only wake the collector for nothing.
// Nor is a counted type a static, a thread_local, a member of an object
// that lives as long as the process or the local of a call that never
// suspends: nothing the collector destroys would ever free it, and while it
// costs the rule one cycle and then widens its base as a living managed
// block does, it makes the count say less.
//
// A thread counts in a word of its own (a load, an add, two compares and a
// store a block, after the test of counted_sized) and brings the word to
// the shared count when it passes 64 KB either way, one atomic operation
// then, after which the wake rule is evaluated once, as a page taken from
// the heap evaluates it. A thread's end brings what is left and asks the
// rule the same way, waking a collector that runs. So the shared
// count is the truth less at most 64 KB a thread. The bytes are the bytes
// asked for, not the size class the system's allocator rounds them to.
// Nothing waits, is slowed or does the collector's work. Measured against
// the system's allocator alone: 0.1 to 0.9 ns more a block taken and given
// back below 64 KB, 5 ns more at 256 KB, where every block passes the step.
//
// What it is not: a place for a tracked word (RULES 3.1: this is unmanaged
// memory, which nothing scans; a tracked_ptr made here asserts in a build
// with assertions), a block another thread or the program is handed (RULES
// 3.6: that is managed, with its owner), a bound (the holder's limits stay),
// a zeroing form for secrets (RULES 3.17: the holder zeroes, or crypto's
// allocator over this one). A refusal ends the program through
// os::memory_refused: nothing here throws bad_alloc.
//
// A block is given back with the size it was taken with (the holder knows
// it: a container's capacity, the type's size): there is no header to read
// it from in an optimized build. A build of the library with assertions
// keeps one and asserts at the free that the size is the same.
//
// The library's own header (RULES 5, "The compiled library"; DESIGN 1400):
// nothing public includes it. It moves to sgcl/core/detail/, with its row in
// tools/header_budget.txt, in the package that first needs a counted member
// in the inline code of a public header.
namespace sgcl::inline v1::detail {
    // A thread's count: the bytes it took less the bytes it gave back since
    // it last brought them to MemoryCounters. A plain word, constinit and
    // trivially destructible (RULES section 5, "Inline"); what is left when
    // the thread ends is brought by a thread_local of its own, made by the
    // thread's first counted operation (counted_memory.cpp). The word starts
    // far below every step, so that first operation takes the slow path with
    // no test of its own on the fast one.
    //
    // The word lies alone on its line (RULES section 6): the library's
    // thread_locals of a thread are one small block of the system's
    // allocator, laid among other threads' such blocks and the blocks the
    // program takes, so a bare word shared its line with what other threads
    // write. Measured with 8 threads of 64 B blocks: a thread's word on the
    // line of another thread's block or thread_locals in 4 of 8 threads, the
    // slowest thread 18.8 to 22.6 ns a block against a median of 13.9; with
    // the word alone on its line 14.0 against 13.9 (review of package 1400,
    // F4; DESIGN 1400, decision 2). One line less the word before it and
    // after it keep every line the word can lie on inside this padding, at
    // any alignment of 8 the block gives
    inline constexpr ptrdiff_t CountedUnarmed = PTRDIFF_MIN / 2;
    inline constexpr ptrdiff_t CountedStep = ptrdiff_t(1) << 16;   // MemoryCounters::PlainStep
    struct CountedLine {
        char before[config::cache_line_size - sizeof(ptrdiff_t)];
        ptrdiff_t word;
        char after[config::cache_line_size - sizeof(ptrdiff_t)];
    };
    SGCL_API extern thread_local constinit CountedLine counted_line SGCL_VISIBLE;   // os.h: SGCL_VISIBLE

    // Whether the library keeps the size of a block before it, to check it
    // where the block is given back: a build of the library with
    // assertions. Read at run time, never a header constant, so that one
    // build, the library's, decides (DESIGN 571)
    SGCL_API extern const bool counted_sized;

    // The slow path of the count: the thread's first counted operation, or
    // its word past a step either way. `delta` is the word with the
    // operation's bytes in it already
    SGCL_API void counted_step(ptrdiff_t delta, ptrdiff_t bytes) noexcept;

    // counted_alloc and counted_free of a library that keeps the sizes
    [[nodiscard]] SGCL_API void* counted_sized_alloc(size_t bytes) noexcept;
    SGCL_API void counted_sized_free(void* p, size_t bytes) noexcept;

    // An operation's bytes, positive when taken, negative when given back,
    // into the thread's word: a load, an add, two compares and a store
    SGCL_INLINE_HOT void counted_count(ptrdiff_t bytes) noexcept {
        ptrdiff_t delta = counted_line.word + bytes;
        if (delta >= CountedStep || delta <= -CountedStep) [[unlikely]] {
            counted_step(delta, bytes);
            return;
        }
        counted_line.word = delta;
    }

    // `bytes` of unmanaged memory, counted; never null, aligned as malloc
    // aligns. Zero bytes give a block of their own, counted as zero
    [[nodiscard]] SGCL_INLINE_HOT void* counted_alloc(size_t bytes) noexcept {
        if (counted_sized) [[unlikely]] {
            return counted_sized_alloc(bytes);
        }
        void* p = std::malloc(bytes ? bytes : 1);
        if (!p) [[unlikely]] {
            os::memory_refused("a counted block", bytes);
        }
        counted_count(ptrdiff_t(bytes));
        return p;
    }

    // A block of counted_alloc or counted_realloc given back, with the
    // bytes it was taken with; null with zero bytes does nothing
    SGCL_INLINE_HOT void counted_free(void* p, size_t bytes) noexcept {
        if (counted_sized) [[unlikely]] {
            counted_sized_free(p, bytes);
            return;
        }
        if (p) {
            counted_count(-ptrdiff_t(bytes));
            std::free(p);
        }
    }

    // A block grown or shrunk, in place where the system's allocator can,
    // its first min(old_bytes, new_bytes) bytes kept; the difference is
    // counted. Null with zero old bytes is counted_alloc(new_bytes); zero
    // new bytes keep a block of its own, as counted_alloc(0) does. Never
    // null: a refusal ends the program, and the old block is lost with it
    [[nodiscard]] SGCL_API void* counted_realloc(void* p, size_t old_bytes, size_t new_bytes) noexcept;

    // Memory a foreign interface allocates for a holder the collector may
    // destroy and frees when the holder tells it to (a coder's state of a
    // system library): the holder reports it, positive when it is taken,
    // negative when it is given back, the same bytes both ways
    SGCL_API void counted_note(ptrdiff_t bytes) noexcept;

    // The calling thread's word brought to the shared count now, and the
    // wake rule evaluated when it brought bytes taken: what the collector
    // does at the end of every cycle for its own thread, and what a test
    // reading the count does first
    SGCL_API void counted_flush() noexcept;

    // An array of `count` elements of `size` bytes that no size_t holds:
    // refused as memory is (os::memory_refused), the program ends
    [[noreturn]] SGCL_API SGCL_COLD void counted_refused(size_t count, size_t size) noexcept;

    // The allocator of a std container that is a member of a holder the
    // collector may destroy: stateless, every one equal to every other.
    // T holds no tracked word (RULES 3.1) and is aligned no more strictly
    // than malloc aligns
    template<class T>
    struct CountedAllocator {
        using value_type = T;
        using is_always_equal = std::true_type;
        using propagate_on_container_move_assignment = std::true_type;

        constexpr CountedAllocator() noexcept = default;
        template<class U>
        constexpr CountedAllocator(const CountedAllocator<U>&) noexcept {
        }

        [[nodiscard]] T* allocate(size_t n) noexcept
            requires (alignof(T) <= alignof(std::max_align_t)) {
            if (n > size_t(-1) / sizeof(T)) [[unlikely]] {
                counted_refused(n, sizeof(T));
            }
            return static_cast<T*>(counted_alloc(n * sizeof(T)));
        }
        void deallocate(T* p, size_t n) noexcept {
            counted_free(p, n * sizeof(T));
        }
    };
    template<class T, class U>
    constexpr bool operator==(const CountedAllocator<T>&, const CountedAllocator<U>&) noexcept {
        return true;
    }

    // A growing array and a text in counted plain memory: the members that
    // were std::vector and std::string. A text of up to 22 characters lies
    // in the string object itself (libc++), where the holder's own memory
    // keeps it, uncounted
    template<class T>
    using CountedVector = std::vector<T, CountedAllocator<T>>;
    using CountedString = std::basic_string<char, std::char_traits<char>, CountedAllocator<char>>;

    template<class T>
    class CountedPtr;

    template<class T, class... A>
        requires (!std::is_array_v<T> && alignof(T) <= alignof(std::max_align_t) && std::is_constructible_v<T, A...>)
    CountedPtr<T> make_counted(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>);

    // One object a holder owns in counted plain memory, the form of a
    // std::unique_ptr<T> member: move-only, the moved-from pointer null;
    // the destructor and reset() destroy the object and give its block back
    // at once. Exactly a T: no pointer to a base, since the block is given
    // back with the size it was taken with
    template<class T>
    class CountedPtr {
    public:
        CountedPtr() noexcept = default;

        CountedPtr(std::nullptr_t) noexcept {
        }

        CountedPtr(CountedPtr&& other) noexcept
            : _p(std::exchange(other._p, nullptr)) {
        }

        CountedPtr& operator=(CountedPtr&& other) noexcept {
            if (this != &other) {
                reset();
                _p = std::exchange(other._p, nullptr);
            }
            return *this;
        }

        ~CountedPtr() {
            reset();
        }

        // The object destroyed and its block given back; null afterwards.
        // The pointer is null before the destructor runs
        void reset() noexcept {
            if (T* p = std::exchange(_p, nullptr)) {
                p->~T();
                counted_free(p, sizeof(T));
            }
        }

        T* get() const noexcept {
            return _p;
        }

        T& operator*() const noexcept {
            return *_p;
        }

        T* operator->() const noexcept {
            return _p;
        }

        explicit operator bool() const noexcept {
            return _p != nullptr;
        }

    private:
        template<class U, class... A>
            requires (!std::is_array_v<U> && alignof(U) <= alignof(std::max_align_t) && std::is_constructible_v<U, A...>)
        friend CountedPtr<U> make_counted(A&&... a) noexcept(std::is_nothrow_constructible_v<U, A...>);

        explicit CountedPtr(T* p) noexcept
            : _p(p) {
        }

        T* _p = nullptr;
    };

    // A T made in a counted block from the arguments; a constructor that
    // throws gives the block back and the exception goes on
    template<class T, class... A>
        requires (!std::is_array_v<T> && alignof(T) <= alignof(std::max_align_t) && std::is_constructible_v<T, A...>)
    CountedPtr<T> make_counted(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
        void* p = counted_alloc(sizeof(T));
        if constexpr (std::is_nothrow_constructible_v<T, A...>) {
            return CountedPtr<T>(::new (p) T(std::forward<A>(a)...));
        } else {
            try {
                return CountedPtr<T>(::new (p) T(std::forward<A>(a)...));
            } catch (...) {
                counted_free(p, sizeof(T));
                throw;
            }
        }
    }

    // An array of a size a holder sets, in counted plain memory: the form of
    // a std::unique_ptr<T[]> member, which knows its size. Elements that are
    // bytes to copy (trivially copyable and destructible), so that a resize
    // moves them as the system's allocator moves a block. Move-only, the
    // moved-from array empty; the destructor and reset() give the block back
    // at once
    template<class T>
        requires (std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>
                  && alignof(T) <= alignof(std::max_align_t))
    class CountedArray {
    public:
        CountedArray() noexcept = default;

        // n elements default-initialized, as new T[n] makes them: the bytes
        // of a type without initializers are what the block held
        explicit CountedArray(size_t n) noexcept {
            resize(n);
        }

        CountedArray(CountedArray&& other) noexcept
            : _data(std::exchange(other._data, nullptr))
            , _size(std::exchange(other._size, 0)) {
        }

        CountedArray& operator=(CountedArray&& other) noexcept {
            if (this != &other) {
                reset();
                _data = std::exchange(other._data, nullptr);
                _size = std::exchange(other._size, 0);
            }
            return *this;
        }

        ~CountedArray() {
            reset();
        }

        // n elements: the first min(size(), n) kept, the ones past the old
        // size default-initialized; zero gives the block back
        void resize(size_t n) noexcept {
            if (!n) {
                reset();
                return;
            }
            if (n > size_t(-1) / sizeof(T)) [[unlikely]] {
                counted_refused(n, sizeof(T));
            }
            _data = static_cast<T*>(counted_realloc(_data, _size * sizeof(T), n * sizeof(T)));
            if (n > _size) {
                std::uninitialized_default_construct_n(_data + _size, n - _size);
            }
            _size = n;
        }

        // the block given back; empty afterwards
        void reset() noexcept {
            if (T* p = std::exchange(_data, nullptr)) {
                counted_free(p, std::exchange(_size, 0) * sizeof(T));
            }
        }

        T* data() noexcept {
            return _data;
        }
        const T* data() const noexcept {
            return _data;
        }
        size_t size() const noexcept {
            return _size;
        }
        bool empty() const noexcept {
            return !_size;
        }
        T& operator[](size_t i) noexcept {
            return _data[i];
        }
        const T& operator[](size_t i) const noexcept {
            return _data[i];
        }
        T* begin() noexcept {
            return _data;
        }
        const T* begin() const noexcept {
            return _data;
        }
        T* end() noexcept {
            return _data + _size;
        }
        const T* end() const noexcept {
            return _data + _size;
        }

    private:
        T* _data = nullptr;
        size_t _size = 0;
    };
}

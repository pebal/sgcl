//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The out-of-line parts of src/core/detail/counted_memory.h (DESIGN 1399,
// 1400): the thread's word and its step to the shared count of
// MemoryCounters, realloc, and, in a build of the library with assertions,
// the size each block was taken with, checked where it is given back. The
// header's inline alloc and free take that path when counted_sized, a
// constant of this file, says so: the library's build decides whether a
// block carries its size, never the NDEBUG of the code that includes the
// header (DESIGN 571).
#include <src/core/detail/counted_memory.h>

#include <sgcl/core/detail/collector.h>   // waking_up_collector
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>   // config::cache_line_size
#include <src/core/detail/collector.h>   // Collector::created, Collector::terminated

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdlib>

namespace sgcl::inline v1::detail {
    constinit thread_local CountedLine counted_line = {{}, CountedUnarmed, {}};
    static_assert(CountedStep == MemoryCounters::PlainStep);
    static_assert(offsetof(CountedLine, word) == config::cache_line_size - sizeof(ptrdiff_t)
                  && sizeof(CountedLine) == 2 * config::cache_line_size - sizeof(ptrdiff_t),
                  "the word with a line less itself on each side (counted_memory.h)");

#if !defined(NDEBUG)
    const bool counted_sized = true;
#else
    const bool counted_sized = false;
#endif

    namespace {
        constinit thread_local bool counted_word_ended = false;

        // Who brings the bytes: a living thread at a step or a flush, which
        // may make the collector by waking it as a first page does, or a
        // thread at its end, which wakes only a collector that runs
        enum class CountedBy { Step, End };

        // The thread's bytes into the shared count: taken, an add, after
        // which the wake rule is evaluated once and the collector woken when
        // it holds (Collector::waking_up: a fence and a read of its sleep
        // flag, the mutex only while it sleeps); given back, a subtraction
        // that lowers the floor when it takes the held bytes below it. In
        // the child of a fork no collector runs and its copied mutex may be
        // held (os.h: forked_child): the count stands, nobody is woken. A
        // thread's end asks the rule as a step does (bytes a thread brought
        // only at its end were counted and never weighed: holders whose
        // blocks ended threads took piled up past the rule, DESIGN 1400), but
        // it makes no collector (the end may be the process's, where the
        // collector's static must not be made) and wakes none that
        // terminates
        void counted_share(ptrdiff_t delta, CountedBy by) noexcept {
            if (delta > 0) {
                MemoryCounters::add_plain(delta);
                if (!MemoryCounters::wake_due() || os::forked_child.load(std::memory_order_relaxed)) {
                    return;
                }
                if (by == CountedBy::End && (!Collector::created() || Collector::terminated())) {
                    return;
                }
                waking_up_collector();
            } else if (delta < 0) {
                MemoryCounters::sub_plain(-delta);
            }
        }

        // What the word holds when the thread ends, brought to the shared
        // count (without it every ended thread would leave up to a step of
        // its bytes counted twice or not at all, for good), the rule asked
        // and a running collector woken as at a step (counted_share). The
        // word is left unarmed and the end recorded: a counted operation in
        // a later thread_local destructor of the thread counts straight into
        // the shared count, asking the rule the same way, with nothing kept
        // in a word nobody will bring
        struct CountedWordEnd {
            ~CountedWordEnd() {
                ptrdiff_t delta = counted_line.word;
                counted_line.word = CountedUnarmed;
                counted_word_ended = true;
                if (delta != CountedUnarmed) {
                    counted_share(delta, CountedBy::End);
                }
            }
        };

        void counted_arm() noexcept {
            static thread_local CountedWordEnd end;
            (void)end;
        }

#if !defined(NDEBUG)
        // A build with assertions keeps the size a block was taken with in
        // 16 bytes before it (malloc's alignment kept), and a check word
        // that a block of another allocator, or one given back twice, does
        // not hold. The 16 bytes are not counted: the level, the trigger's
        // growth and statistics::plain_bytes say what the holders asked for,
        // the same figure in every build
        struct CountedHead {
            size_t bytes;
            size_t check;
        };
        static_assert(sizeof(CountedHead) == 16);
        constexpr size_t CountedHeadSize = sizeof(CountedHead);
        constexpr size_t CountedCheck = 0x53474c43'4e544544;

        void* counted_head(void* block, size_t bytes) noexcept {
            auto head = static_cast<CountedHead*>(block);
            head->bytes = bytes;
            head->check = bytes ^ CountedCheck;
            return static_cast<char*>(block) + CountedHeadSize;
        }

        CountedHead* counted_checked(void* p, size_t bytes) noexcept {
            auto head = reinterpret_cast<CountedHead*>(static_cast<char*>(p) - CountedHeadSize);
            assert(head->check == (head->bytes ^ CountedCheck) && "a block given back to the counted allocator that it did not give, or given back twice");
            assert(head->bytes == bytes && "a counted block given back with another size than it was taken with");
            head->check = 0;
            return head;
        }
#endif
    }

    SGCL_NOINLINE void counted_step(ptrdiff_t delta, ptrdiff_t bytes) noexcept {
        if (delta < CountedUnarmed / 2) {
            if (counted_word_ended) {
                counted_share(bytes, CountedBy::End);
                return;
            }
            counted_arm();
            delta = bytes;
            if (delta < CountedStep && delta > -CountedStep) {
                counted_line.word = delta;
                return;
            }
        }
        counted_line.word = 0;
        counted_share(delta, CountedBy::Step);
    }

    // In a library without assertions counted_sized is false and these two
    // are never called; they are the plain path then all the same
    void* counted_sized_alloc(size_t bytes) noexcept {
#if !defined(NDEBUG)
        void* block = bytes <= size_t(-1) - CountedHeadSize ? std::malloc(bytes + CountedHeadSize) : nullptr;
        if (!block) [[unlikely]] {
            os::memory_refused("a counted block", bytes);
        }
        void* p = counted_head(block, bytes);
#else
        void* p = std::malloc(bytes ? bytes : 1);
        if (!p) [[unlikely]] {
            os::memory_refused("a counted block", bytes);
        }
#endif
        counted_count(ptrdiff_t(bytes));
        return p;
    }

    void counted_sized_free(void* p, size_t bytes) noexcept {
        if (!p) {
            assert(!bytes && "a null counted block given back with bytes");
            return;
        }
        counted_count(-ptrdiff_t(bytes));
#if !defined(NDEBUG)
        std::free(counted_checked(p, bytes));
#else
        std::free(p);
#endif
    }

    void* counted_realloc(void* p, size_t old_bytes, size_t new_bytes) noexcept {
        if (!p) {
            assert(!old_bytes && "a null counted block grown from bytes");
            return counted_alloc(new_bytes);
        }
#if !defined(NDEBUG)
        void* old = counted_checked(p, old_bytes);
        void* block = new_bytes <= size_t(-1) - CountedHeadSize ? std::realloc(old, new_bytes + CountedHeadSize) : nullptr;
        if (!block) [[unlikely]] {
            os::memory_refused("a counted block", new_bytes);
        }
        void* q = counted_head(block, new_bytes);
#else
        void* q = std::realloc(p, new_bytes ? new_bytes : 1);
        if (!q) [[unlikely]] {
            os::memory_refused("a counted block", new_bytes);
        }
#endif
        counted_count(ptrdiff_t(new_bytes) - ptrdiff_t(old_bytes));
        return q;
    }

    void counted_note(ptrdiff_t bytes) noexcept {
        counted_count(bytes);
    }

    void counted_flush() noexcept {
        ptrdiff_t delta = counted_line.word;
        if (delta == CountedUnarmed || !delta) {
            return;
        }
        counted_line.word = 0;
        counted_share(delta, CountedBy::Step);
    }

    void counted_refused(size_t count, size_t size) noexcept {
        os::memory_refused("a counted array", count > size_t(-1) / size ? size_t(-1) : count * size);
    }
}

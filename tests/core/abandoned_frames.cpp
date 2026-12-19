//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Abandoned coroutine frames (DESIGN 597): a frame that nothing destroys
// before it is unreachable has its coroutine destroyed by the sweep that
// frees it (the destructors of its locals, parameters and promise run,
// once); a frame_ptr holds its frame by a traced word in managed memory and
// on a registered stack, by a cell elsewhere, so that a frame holding the
// owner of a coroutine that holds the frame back is an ordinary cycle.
// The coroutines here are the core's alone (a promise of managed_frame, a
// frame_ptr, the core's generator); the async module's are in
// tests/async/abandoned_frames.cpp.
#include <tests/types.h>

#include <sgcl/core/generator.h>

#include <atomic>
#include <coroutine>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {
    // Counts its destructions and the live ones
    struct Probe {
        Probe() noexcept {
            ++alive;
        }
        Probe(const Probe&) noexcept {
            ++alive;
        }
        Probe(Probe&&) noexcept {
            ++alive;
        }
        ~Probe() {
            ++destroyed;
            --alive;
        }
        inline static std::atomic<int> alive = 0;
        inline static std::atomic<int> destroyed = 0;
    };

    // A coroutine on a managed frame, suspended at its start and where it
    // awaits; the promise counts its destructions, and may hold a frame
    // (the back edge of a cycle, as async's continuation is)
    struct Task {
        struct promise_type : managed_frame {
            tracked_ptr<managed_frame::word> back;

            ~promise_type() {
                ++promises_destroyed;
            }

            Task get_return_object() {
                return Task{frame_ptr<promise_type>(std::coroutine_handle<promise_type>::from_promise(*this))};
            }
            std::suspend_always initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_void() noexcept {}
            void unhandled_exception() noexcept {}
        };
        frame_ptr<promise_type> frame;

        inline static std::atomic<int> promises_destroyed = 0;
    };

    // A frame holding a Probe, a std::string past the small-string buffer
    // and a managed object across its suspension
    Task holds(std::atomic<int>* reached) {
        Probe probe;
        std::string text(1000, 'x');   // unmanaged memory: freed by its destructor alone
        tracked_ptr<Int> local = make_tracked<Int>(1);
        ++*reached;
        co_await std::suspend_always{};
        *reached += *local + int(text.size());
    }

    // Never started: the parameter's copy in the frame is all it has
    Task takes(Probe p) {
        co_await std::suspend_always{};
        (void)p;
    }

    // The awaiter of `co_await take_self{}`: the frame of the awaiting
    // coroutine, without a suspension
    struct take_self {
        tracked_ptr<managed_frame::word> frame;
        bool await_ready() const noexcept { return false; }
        template<class P>
        bool await_suspend(std::coroutine_handle<P> h) noexcept {
            frame = h.promise().self;
            return false;
        }
        tracked_ptr<managed_frame::word> await_resume() noexcept { return std::move(frame); }
    };

    // A parent holding a child's Task in its frame (the child's frame_ptr
    // there, traced), the child started and suspended; `cycle`: the child's
    // promise holds the parent's frame back
    Task child() {
        Probe probe;
        co_await std::suspend_always{};
    }

    Task parent(bool cycle, std::atomic<int>* reached) {
        Probe probe;
        Task c = child();
        c.frame.resume();
        if (cycle) {
            c.frame.promise().back = co_await take_self{};
        }
        ++*reached;
        co_await std::suspend_always{};
        (void)c;
    }

    // Collections until pred holds, at most 20 (each a full cycle, waited
    // for: the sweep, and the destructors it runs, are done by its return)
    template<class P>
    SGCL_ALWAYS_INLINE bool collect_until(P pred) {
        for (int i = 0; i < 20 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    // The word a frame_ptr holds its frame by: the frame, or a cell with
    // the low bit set
    template<class F>
    uintptr_t word_of(const F& f) {
        uintptr_t w;
        std::memcpy(&w, (const void*)&f, sizeof(w));
        return w;
    }
}

TEST(AbandonedFrames_Tests, AnAbandonedFrameRunsTheDestructorsOfItsLocals) {
    settle_heap();
    const int alive = Probe::alive;
    const int promises = Task::promises_destroyed;
    std::atomic<int> reached = 0;
    off_frame([&] {
        Task t = holds(&reached);
        t.frame.resume();
        (void)t.frame.release();   // let go of, never destroyed: what a task waiting on what was dropped is
    });
    ASSERT_EQ(reached, 1);
    EXPECT_EQ(Probe::alive, alive + 1);
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; })) << "the frame's locals never destroyed: " << Probe::alive - alive << " live";
    EXPECT_EQ(Task::promises_destroyed, promises + 1);   // the promise too, once
    EXPECT_EQ(reached, 1);   // destroyed, never resumed
}

TEST(AbandonedFrames_Tests, ANeverStartedFrameDestroysItsParametersOnce) {
    settle_heap();
    const int alive = Probe::alive;
    const int destroyed = Probe::destroyed;
    off_frame([&] {
        Task t = takes(Probe());
        EXPECT_EQ(Probe::alive, alive + 1);   // the parameter's copy in the frame
        (void)t.frame.release();
    });
    const int before = Probe::destroyed;   // the temporaries
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; }));
    EXPECT_EQ(Probe::destroyed, before + 1);
    settle_heap();
    EXPECT_EQ(Probe::destroyed, before + 1);   // once, whatever the collections after
    EXPECT_GT(before, destroyed);
}

TEST(AbandonedFrames_Tests, AFrameDestroyedByItsOwnerIsNeverDestroyedAgain) {
    settle_heap();
    const int alive = Probe::alive;
    const int destroyed = Probe::destroyed;
    const int promises = Task::promises_destroyed;
    std::atomic<int> reached = 0;
    off_frame([&] {
        Task t = holds(&reached);
        t.frame.resume();
        t.frame.resume();   // to its end (final suspension)
        EXPECT_TRUE(t.frame.done());
        t.frame.destroy();
    });
    EXPECT_EQ(Probe::alive, alive);
    EXPECT_EQ(Probe::destroyed, destroyed + 1);
    EXPECT_EQ(Task::promises_destroyed, promises + 1);
    off_frame([&] {
        Task t = holds(&reached);   // destroyed by its frame_ptr's destructor, suspended
        t.frame.resume();
    });
    EXPECT_EQ(Probe::destroyed, destroyed + 2);
    EXPECT_EQ(Task::promises_destroyed, promises + 2);
    settle_heap();
    settle_heap();
    EXPECT_EQ(Probe::destroyed, destroyed + 2);
    EXPECT_EQ(Task::promises_destroyed, promises + 2);
    EXPECT_EQ(Probe::alive, alive);
}

// A child's Task in its parent's frame: traced, so the child's frame is the
// parent's to keep; the parent abandoned, both are destroyed. With the
// child's promise holding the parent's frame back, a cycle through the
// child's frame_ptr: collected as any other (a root there kept both for good)
TEST(AbandonedFrames_Tests, AChildHeldByAnAbandonedFrameGoesWithIt) {
    for (bool cycle : {false, true}) {
        settle_heap();
        const int alive = Probe::alive;
        const int promises = Task::promises_destroyed;
        std::atomic<int> reached = 0;
        off_frame([&] {
            Task p = parent(cycle, &reached);
            p.frame.resume();
            (void)p.frame.release();
        });
        ASSERT_EQ(reached, 1);
        EXPECT_EQ(Probe::alive, alive + 2);
        EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; })) << (cycle ? "the cycle" : "the child") << ": " << Probe::alive - alive << " live";
        EXPECT_EQ(Task::promises_destroyed, promises + 2);
    }
}

// Where the collector traces it, a frame_ptr holds its frame by its own
// word (the frame's address); in unmanaged memory by a cell (its address
// with the low bit set). Moved from the stack into a std::vector, into a
// managed object and back, the frame is kept at every step, through
// collections, and the coroutine runs on
TEST(AbandonedFrames_Tests, ATaskMovedBetweenStackUnmanagedAndManagedMemory) {
    struct Holder {
        Task t;
    };
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    off_frame([&] {
        Task t = holds(&reached);
        EXPECT_EQ(word_of(t.frame) >> 63, 0u);   // on this thread's stack: traced
        EXPECT_EQ(word_of(t.frame) + detail::FrameHeaderWords * sizeof(void*), (uintptr_t)t.frame.handle().address());
        t.frame.resume();
        settle_heap();
        std::vector<Task> v;
        v.push_back(std::move(t));
        EXPECT_EQ(word_of(v[0].frame) >> 63, 1u);   // a std::vector's buffer: a cell (bit 63, box_ptr.h)
        EXPECT_FALSE(t.frame);
        settle_heap();
        EXPECT_EQ(Probe::alive, alive + 1);
        tracked_ptr<Holder> h = make_tracked<Holder>(Holder{std::move(v[0])});
        EXPECT_EQ(word_of(h->t.frame) >> 63, 0u);   // a managed object: traced
        v.clear();
        settle_heap();
        EXPECT_EQ(Probe::alive, alive + 1);
        v.push_back(std::move(h->t));
        h = nullptr;
        settle_heap();
        EXPECT_EQ(Probe::alive, alive + 1);
        Task back = std::move(v[0]);
        v.clear();
        settle_heap();
        EXPECT_EQ(Probe::alive, alive + 1);
        back.frame.resume();
        EXPECT_TRUE(back.frame.done());
    });
    EXPECT_EQ(reached, 1 + 1 + 1000);
    EXPECT_EQ(Probe::alive, alive);
}

// A std::vector of frame_ptrs (unmanaged memory) roots its frames: nothing
// else holds them, and collections leave them whole
TEST(AbandonedFrames_Tests, FramesInAStdVectorAreRooted) {
    settle_heap();
    const int alive = Probe::alive;
    std::atomic<int> reached = 0;
    auto* v = new std::vector<Task>();
    off_frame([&] {
        for (int i = 0; i < 10; ++i) {
            v->push_back(holds(&reached));
            v->back().frame.resume();
        }
    });
    settle_heap();
    settle_heap();
    EXPECT_EQ(Probe::alive, alive + 10);
    off_frame([&] {
        for (auto& t : *v) {
            t.frame.resume();
            EXPECT_TRUE(t.frame.done());
        }
    });
    EXPECT_EQ(reached, 10 + 10 * 1001);
    delete v;
    EXPECT_EQ(Probe::alive, alive);
}

// The rooted form's word, the cell's address with bit 63 set (box_ptr.h),
// inside a frame (traced conservatively) is data: no address of the heap,
// so it never marks the block of cells; followed, it would keep a block
// whose cells are all free and let go of. The cell's own address on the
// stack, which the scan follows, keeps it: the control
TEST(AbandonedFrames_Tests, TheTaggedCellWordInAFrameIsData) {
    auto live = [] {
        detail::cell_allocator.release();
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        return collector::get_live_object_count();
    };
    struct Keeper {
        struct promise_type : managed_frame {
            Keeper get_return_object() {
                return Keeper{frame_ptr<promise_type>(std::coroutine_handle<promise_type>::from_promise(*this))};
            }
            std::suspend_always initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_void() noexcept {}
            void unhandled_exception() noexcept {}
        };
        frame_ptr<promise_type> frame;
    };
    static std::atomic<uintptr_t> tagged = 0;
    auto keep = [](std::atomic<uintptr_t>* source) -> Keeper {
        volatile uintptr_t word = source->load();   // in the frame across the suspension
        co_await std::suspend_always{};
        (void)word;
    };
    for (bool on_stack : {false, true}) {
        live();
        live();
        auto* keeper = new Keeper();   // its frame_ptr in unmanaged memory: a cell of the block made after the release above
        const size_t live0 = live();
        volatile uintptr_t stack_word = 0;
        off_frame([&] {
            detail::cell_allocator.release();
            auto* v = new std::vector<frame_ptr<Keeper::promise_type>>(1);   // a cell of a block of its own
            tagged = word_of((*v)[0]);
            EXPECT_EQ(tagged >> 63, 1u);
            if (on_stack) {
                stack_word = tagged & ~(uintptr_t(1) << 63);   // the cell's address itself
            } else {
                *keeper = keep(&tagged);
                keeper->frame.resume();   // the word in the frame
            }
            delete v;   // the cell given back: every cell of its block free
        });
        tagged = 0;
        const size_t after = live();   // the block let go of: freed unless the word keeps it
        const size_t frame = on_stack ? 0 : 1;
        if (on_stack) {
            EXPECT_EQ(after, live0 + frame + 1) << "the control: the stack's word keeps the block";
        } else {
            EXPECT_EQ(after, live0 + frame) << "the frame's word kept the block of cells";
        }
        stack_word = 0;
        delete keeper;
    }
}

// The core's generator: an abandoned one (its object in a managed object
// that its own frame holds back, a cycle through the frame_ptr) is
// collected with its locals' destructors run
TEST(AbandonedFrames_Tests, AnAbandonedGeneratorRunsItsDestructors) {
    struct Holder {
        generator<int> g;
    };
    auto numbers = [](tracked_ptr<Holder> back) -> generator<int> {
        Probe probe;
        for (int i = 0;; ++i) {
            co_yield i;
        }
        (void)back;
    };
    settle_heap();
    const int alive = Probe::alive;
    off_frame([&] {
        tracked_ptr<Holder> h = make_tracked<Holder>();
        h->g = numbers(h);
        EXPECT_TRUE(h->g.next());
        EXPECT_TRUE(h->g.next());
        EXPECT_EQ(h->g.value(), 1);
    });
    EXPECT_EQ(Probe::alive, alive + 1);
    EXPECT_TRUE(collect_until([&] { return Probe::alive == alive; }));
}

// A frame the library did not allocate ends the program at its take-over
// (detail/maker.h: foreign_frame): a promise derived from managed_frame
// whose own operator new hides managed_frame's puts the frame in malloc
// memory, outside the managed heap, as an elided allocation (HALO) puts it
// in the caller's stack frame. The one line names the cause
namespace {
    struct ForeignFrame {
        struct promise_type : managed_frame {
            static void* operator new(size_t size) {
                return std::malloc(size);
            }
            static void operator delete(void* p, size_t) noexcept {
                std::free(p);
            }
            ForeignFrame get_return_object() {
                return ForeignFrame{frame_ptr<promise_type>(std::coroutine_handle<promise_type>::from_promise(*this))};
            }
            std::suspend_always initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_void() noexcept {}
            void unhandled_exception() noexcept {}
        };
        frame_ptr<promise_type> frame;
    };

    ForeignFrame foreign() {
        co_return;
    }
}

// The message by the build: in Debug the promise's `self` (managed_frame's
// tracked_ptr), constructed in the malloc frame, trips the placement
// assertion of tracked_ptr before the frame reaches the take-over; in
// Release that assertion is not compiled and the take-over's line ends it
TEST(AbandonedFrames_Tests, AFrameNotFromTheLibraryEndsTheProgram) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
#if defined(NDEBUG)
    constexpr const char* message = "a coroutine frame not allocated by the library";
#else
    constexpr const char* message = "a tracked_ptr must live on the stack or inside a managed object";
#endif
    EXPECT_DEATH({
        auto f = foreign();
        (void)f;
    }, message);
}

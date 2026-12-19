//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// weak_ptr: a pointer the collector clears instead of following.
#include <tests/types.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <thread>

namespace {
    struct Node {
        explicit Node(int v) : value(v) {}
        ~Node() { value = -1; }
        int value;
        tracked_ptr<Node> next;
        weak_ptr<Node> back;
    };
}

TEST(WeakGcTrackedPtr_Tests, LocksWhileTheObjectIsStronglyHeld) {
    tracked_ptr<Node> strong = make_tracked<Node>(7);
    weak_ptr<Node> weak = strong;
    EXPECT_FALSE(weak.expired());
    collector::force_collect(true);
    collector::force_collect(true);
    auto p = weak.lock();
    ASSERT_TRUE(p);
    EXPECT_EQ(p.get(), strong.get());
    EXPECT_EQ(p->value, 7);
}

TEST(WeakGcTrackedPtr_Tests, ClearedOnceTheObjectIsUnreachable) {
    weak_ptr<Node> weak;
    off_frame([&] {
        tracked_ptr<Node> strong = make_tracked<Node>(7);
        weak = strong;
    });
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_TRUE(weak.expired());
    EXPECT_FALSE(weak.lock());
}

TEST(WeakGcTrackedPtr_Tests, EmptyAndNullBehaveAsExpired) {
    weak_ptr<Node> empty;
    EXPECT_TRUE(empty.expired());
    EXPECT_FALSE(empty.lock());
    weak_ptr<Node> null = nullptr;
    EXPECT_TRUE(null.expired());
    tracked_ptr<Node> none;
    weak_ptr<Node> from_null = none;
    EXPECT_TRUE(from_null.expired());
    EXPECT_FALSE(from_null.lock());
}

TEST(WeakGcTrackedPtr_Tests, CopiesShareTheCellAndAssignmentReplacesIt) {
    tracked_ptr<Node> a = make_tracked<Node>(1);
    tracked_ptr<Node> b = make_tracked<Node>(2);
    weak_ptr<Node> w = a;
    weak_ptr<Node> copy = w;
    EXPECT_EQ(copy.lock().get(), a.get());
    w = b;                               // a new cell: the copy still sees a
    EXPECT_EQ(w.lock().get(), b.get());
    EXPECT_EQ(copy.lock().get(), a.get());
    w.reset();
    EXPECT_TRUE(w.expired());
    EXPECT_EQ(copy.lock().get(), a.get());
    weak_ptr<Node> moved = std::move(copy);
    EXPECT_EQ(moved.lock().get(), a.get());
    swap(moved, w);
    EXPECT_EQ(w.lock().get(), a.get());
    EXPECT_TRUE(moved.expired());
}

TEST(WeakGcTrackedPtr_Tests, ConvertsToABaseClass) {
    tracked_ptr<Baz> baz = make_tracked<Baz>();
    baz->value = 5;
    weak_ptr<Bar> base = baz;
    ASSERT_TRUE(base.lock());
    EXPECT_EQ(base.lock()->get_value(), 5);
    weak_ptr<Bar> from_weak = weak_ptr<Baz>(baz).lock();   // a weak_ptr reaches a base through lock()
    EXPECT_EQ(from_weak.lock().get(), baz.get());
}

TEST(WeakGcTrackedPtr_Tests, InsideAManagedObject) {
    tracked_ptr<Node> head;
    tracked_ptr<Node> tail;
    off_frame([&] {                      // the member accesses' pointers off this frame
        head = make_tracked<Node>(1);
        head->next = make_tracked<Node>(2);
        head->next->back = head;         // a back pointer that keeps nothing
        tail = head->next;
    });
    collector::force_collect(true);
    off_frame([&] {   // the locked pointer is a temporary: off this frame
        EXPECT_EQ(tail->back.lock().get(), head.get());
    });
    head = nullptr;
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_TRUE(tail->back.expired());   // the head died, the tail lives
    EXPECT_EQ(tail->value, 2);
}

TEST(WeakGcTrackedPtr_Tests, WeakPointersDoNotKeepACycle) {
    const size_t before = collector::get_live_object_count();
    off_frame([&] {
        tracked_ptr<Node> a = make_tracked<Node>(1);
        tracked_ptr<Node> b = make_tracked<Node>(2);
        a->next = b;
        b->back = a;
        a->back = b;
    });
    EXPECT_EQ(collector::get_live_object_count(), before);   // nodes and cells
}

// A cell made during a cycle, from a strong pointer dropped in the same
// cycle: cleared all the same, never a pointer into a reused slot.
TEST(WeakGcTrackedPtr_Tests, ATargetThatDiesInTheCycleTheCellWasMadeIn) {
    for (int round = 0; round < 50; ++round) {
        weak_ptr<Node> weak;
        off_frame([&] {
            tracked_ptr<Node> strong = make_tracked<Node>(round);
            weak = strong;
            collector::force_collect(false);
        });
        collector::force_collect(true);
        collector::force_collect(true);
        EXPECT_TRUE(weak.expired());
        EXPECT_FALSE(weak.lock());
    }
}

// Threads lock a weak pointer while the owner drops and replaces its
// object: every lock that succeeds hands out a live object. The weak
// pointer is published under a mutex (rule 6: a tracked_ptr shared
// between threads needs synchronization); the race under test is between
// lock() and the collector clearing the cell. The rounds and the readers
// run in a frame of their own, and the last object's end is checked in
// this one, which never touched it (RULES 7, counting objects): an
// optimized build with the undefined-behaviour sanitizer kept the last
// round's target in a word of this frame, 152 bytes below its frame
// pointer, the `void*` argument the inlined `shared->weak = strong` hands
// by reference to the making of the weak cell (Maker<WeakCell>::
// make_tracked_before_publish), and the conservative scan of the stack
// found the object alive after both collections (collector::explain: held
// by a word on this thread's stack, above the call; DESIGN 941)
TEST(WeakGcTrackedPtr_Tests, LockRacesWithTheClearing) {
    struct Shared {
        std::mutex mutex;
        weak_ptr<Node> weak;
        sgcl::atomic<bool> stop = {false};
    };
    tracked_ptr<Shared> shared = make_tracked<Shared>();
    sgcl::atomic<size_t> locked = {0};
    off_frame([&] {
        std::vector<std::thread> readers;
        for (int t = 0; t < 4; ++t) {
            // a raw pointer: this thread's tracked_ptr keeps the object, and a
            // lambda copied into a std::thread is no place for a tracked_ptr
            readers.emplace_back([&locked, shared = shared.get()] {
                while (!shared->stop.load(std::memory_order_relaxed)) {
                    weak_ptr<Node> weak;
                    {
                        std::lock_guard<std::mutex> guard(shared->mutex);
                        weak = shared->weak;
                    }
                    if (auto p = weak.lock()) {
                        EXPECT_GE(p->value, 0);   // never a destroyed object
                        ++locked;
                    }
                }
            });
        }
        for (int round = 0; round < 200; ++round) {
            tracked_ptr<Node> strong = make_tracked<Node>(round);
            {
                std::lock_guard<std::mutex> guard(shared->mutex);
                shared->weak = strong;
            }
            strong = nullptr;
            collector::force_collect(round % 8 == 0);
        }
        shared->stop = true;
        for (auto& r : readers) {
            r.join();
        }
    });
    EXPECT_GT(locked.load(), 0u);
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_TRUE(shared->weak.expired());
}

// DESIGN 1163, 1174 (weak_ptr.h: _make_cell). The weak phase visits the
// pages of cells its cycle registered; a page a thread publishes after the
// registration took its list waits for the next cycle. A cell on such a
// page, made from the last strong pointer to an object made before the
// flip, which the thread drops before its stack is scanned: the cycle
// swept the object while the cell kept the address for good. The making
// of a cell shades its target, as a copy of the pointer would: it survives
// that cycle, and the next one, which registers the page, clears the cell.
namespace {
    std::atomic<int> late_live{0};

    struct LateTarget {
        LateTarget() noexcept {
            late_live.fetch_add(1, std::memory_order_relaxed);
        }
        ~LateTarget() {
            value = -1;
            late_live.fetch_sub(1, std::memory_order_relaxed);
        }
        int value = 7;
    };

    struct LateHolder {
        weak_ptr<LateTarget> weak;
    };

    using step = collector::stepper::phase;

    // The cell of a weak_ptr: its one word (weak_ptr.h, the layout asserted)
    template<class T>
    const void* cell_of(const weak_ptr<T>& w) {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        return *reinterpret_cast<const void* const*>(&w);
    }

    // White box: whether the page of p is on this thread's list of the
    // pages it published since the collector last took the list (thread.h:
    // Data::pages, which the registration exchanges: collector.cpp,
    // _take_new_pages), that is, a page the cycle in progress has not
    // registered. The thread's Data is reached from the member a public
    // accessor hands out (stack_record).
    bool on_new_pages(const void* p) {
        auto& record = detail::current_thread().stack_record();
        auto data = reinterpret_cast<const detail::Thread::Data*>(reinterpret_cast<const char*>(&record) - offsetof(detail::Thread::Data, stack_record));
        auto page = detail::Page::page_of(p);
        for (auto q = data->pages.load(std::memory_order_acquire); q; q = q->next) {
            if (q == page) {
                return true;
            }
        }
        return false;
    }

    // On the fresh thread: the object made before the flip; after the
    // registration (stage 2) cells to another object until one lands on a
    // page published now (the thread's allocator of cells may first take
    // pages a cycle registered, from the type's buffer), then the cell of
    // the object, on that page; the strong pointer gone with this frame
    SGCL_NOINLINE bool late_cell_on_a_fresh_thread(std::atomic<int>& stage, LateHolder* holder) {
        tracked_ptr<LateTarget> t = make_tracked<LateTarget>();
        tracked_ptr<int> other = make_tracked<int>(0);
        stage.store(1, std::memory_order_release);
        while (stage.load(std::memory_order_acquire) != 2) {
            std::this_thread::yield();
        }
        for (int i = 0; i < (1 << 20); ++i) {
            weak_ptr<int> filler = other;
            if (on_new_pages(cell_of(filler))) {
                break;
            }
        }
        holder->weak = t;
        return on_new_pages(cell_of(holder->weak));
    }
}

TEST(WeakGcTrackedPtr_Tests, ACellOnAPageTheCycleDidNotRegisterKeepsNoFreedSlot) {
    const int before = late_live.load();
    tracked_ptr<LateHolder> holder = make_tracked<LateHolder>();
    std::atomic<int> stage{0};
    std::atomic<bool> fresh{false};
    collector::stepper s;   // full cycles
    s.finish_cycle();
    // a raw pointer to the holder: this frame's tracked_ptr keeps it, and a
    // lambda copied into a std::thread is no place for a tracked_ptr
    std::thread mutator([&stage, &fresh, raw = holder.get()] {
        fresh.store(late_cell_on_a_fresh_thread(stage, raw), std::memory_order_relaxed);
        collector::clear_stack();
        stage.store(3, std::memory_order_release);
        while (stage.load(std::memory_order_acquire) != 4) {
            std::this_thread::yield();
        }
    });
    struct Join {
        std::atomic<int>& stage;
        std::thread& thread;
        ~Join() {
            stage.store(4, std::memory_order_release);
            thread.join();
        }
    } join{stage, mutator};
    while (stage.load(std::memory_order_acquire) != 1) {
        std::this_thread::yield();
    }
    s.advance_to(step::registered);   // the object registered, the thread's list of pages taken
    stage.store(2, std::memory_order_release);
    while (stage.load(std::memory_order_acquire) != 3) {
        std::this_thread::yield();
    }
    ASSERT_TRUE(fresh.load()) << "the cell lies on a page the cycle registered: the test tests nothing";
    s.finish_cycle();   // the cell's cycle: the object survives it
    EXPECT_EQ(late_live.load(), before + 1);
    EXPECT_FALSE(holder->weak.expired());
    s.finish_cycle();   // the next one: the page registered, the cell cleared, the object swept
    EXPECT_EQ(late_live.load(), before);
    ASSERT_TRUE(holder->weak.expired());   // a cell kept by mistake would lock a freed slot: not tried then
    EXPECT_FALSE(holder->weak.lock());
}

// Under full cycles the shade keeps a weak pointer's object through the
// cycle in progress only: objects made before a cycle's flip, each given a
// weak_ptr of its own after the registration and dropped, survive that
// cycle and are all gone after the next full one, whatever the number of
// weak pointers (with young cycles between, the next test: the object, marked,
// lives until the next full cycle, as after a copy of the pointer)
namespace {
    SGCL_NOINLINE void cells_for_many(collector::stepper& s, sgcl::vector<weak_ptr<LateTarget>>& cells, size_t n) {
        sgcl::vector<tracked_ptr<LateTarget>> strong;
        for (size_t i = 0; i < n; ++i) {
            strong.push_back(make_tracked<LateTarget>());
        }
        s.advance_to(step::registered);
        for (auto& t : strong) {
            cells.push_back(weak_ptr<LateTarget>(t));
        }
    }
}

TEST(WeakGcTrackedPtr_Tests, AWeakPointerKeepsItsObjectOnlyThroughTheCycleItWasMadeIn) {
    constexpr size_t n = 5000;   // the cells of more than one page (4096 a page)
    const int before = late_live.load();
    sgcl::vector<weak_ptr<LateTarget>> cells;
    collector::stepper s;
    s.finish_cycle();
    cells_for_many(s, cells, n);
    collector::clear_stack();
    s.finish_cycle();
    EXPECT_EQ(late_live.load(), before + int(n));
    EXPECT_EQ(std::count_if(cells.begin(), cells.end(), [](const weak_ptr<LateTarget>& w) { return w.expired(); }), 0);
    s.finish_cycle();
    EXPECT_EQ(late_live.load(), before);
    EXPECT_EQ(std::count_if(cells.begin(), cells.end(), [](const weak_ptr<LateTarget>& w) { return w.expired(); }), std::ptrdiff_t(n));
    s.finish_cycle();
    EXPECT_EQ(late_live.load(), before);
}

// With young cycles: the object the shade alone kept is marked by the
// cell's cycle, and a young cycle keeps the marks (how-it-works.md, "Young
// and full cycles"), so it lives through the young cycles after and goes
// with the next full one, its cell cleared then, as an object a pointer
// was copied to in that cycle would. An object made beside it, given no
// weak_ptr, goes with the cell's own cycle.
namespace {
    std::atomic<int> young_control_live{0};

    struct YoungControl {
        YoungControl() noexcept {
            young_control_live.fetch_add(1, std::memory_order_relaxed);
        }
        ~YoungControl() {
            young_control_live.fetch_sub(1, std::memory_order_relaxed);
        }
    };

    SGCL_NOINLINE void cell_in_a_young_cycle(collector::stepper& s, weak_ptr<LateTarget>& w) {
        tracked_ptr<LateTarget> t = make_tracked<LateTarget>();
        tracked_ptr<YoungControl> control = make_tracked<YoungControl>();
        s.advance_to(step::registered);   // both registered by this young cycle
        w = t;
    }
}

TEST(WeakGcTrackedPtr_Tests, InYoungCyclesAWeakPointersObjectLivesUntilTheNextFullCycle) {
    const int before = late_live.load();
    const int control_before = young_control_live.load();
    weak_ptr<LateTarget> w;
    collector::stepper s;
    s.finish_cycle();
    s.full(false);   // the cycles from the next one on are young
    cell_in_a_young_cycle(s, w);
    collector::clear_stack();
    s.finish_cycle();   // the cell's cycle, a young one
    // expired() reads the cell's word, the object's address: in the test's
    // frame it stayed in a register the stepper's calls saved on the stack
    // (x26 under the thread sanitizer at -O1), which the full cycle's scan
    // read; the checks run in a frame of their own, cleared before that cycle
    off_frame([&] {
        EXPECT_EQ(young_control_live.load(), control_before);   // no weak_ptr: gone with this cycle
        EXPECT_EQ(late_live.load(), before + 1);
        EXPECT_FALSE(w.expired());
    });
    for (int i = 0; i < 4; ++i) {
        s.finish_cycle();   // a young cycle: the mark stays
        off_frame([&] {
            EXPECT_EQ(late_live.load(), before + 1) << "young cycle " << i;
            EXPECT_FALSE(w.expired()) << "young cycle " << i;
        });
    }
    s.full(true);
    collector::clear_stack();
    s.finish_cycle();   // the next full cycle: the cell cleared, the object swept
    EXPECT_EQ(late_live.load(), before);
    EXPECT_TRUE(w.expired());
}

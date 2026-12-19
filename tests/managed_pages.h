//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <tests/types.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <typeinfo>
#include <unordered_set>
#include <vector>

// The calling thread's Data (thread.h: Thread::Data), a private member of
// its Thread, named through an explicit instantiation, whose arguments the
// access rules do not cover (the form of slot_probe::Expose below). Read
// only: nothing of the engine is changed.
namespace heap_count_access {
    template<class Tag, auto M>
    struct Expose {
        friend auto member(Tag) {
            return M;
        }
    };

    struct ThreadData {};
    auto member(ThreadData);
    template struct Expose<ThreadData, &sgcl::detail::Thread::_data>;

    inline sgcl::detail::Thread::Data& own_thread_data() noexcept {
        auto& t = sgcl::detail::current_thread();
        return *(t.*member(ThreadData{}));
    }
}

// What an operation costs in managed memory, for the tests that hold a call
// to allocating only its answer there (the audit of 2026-09-26: scratch of
// one call belongs in plain memory).
namespace heap_count {
    // The pages the calling thread took from the heap since `mark`, the head
    // its list of new pages had then. Every page a thread's allocators take
    // from the heap (a pool's page from the thread's cache, a range of an
    // object past a page) is pushed onto that list (thread.h: Data::pages;
    // object_pool_allocator_base.cpp, object_allocator.h) right after its
    // count in MemoryCounters, and only the collector's registration takes
    // the list away (collector.cpp: _register_pages), which a parked
    // collector does not run
    inline size_t own_pages_since(const sgcl::detail::Thread::Data& d, const sgcl::detail::Page* mark) noexcept {
        size_t n = 0;
        for (auto p = d.pages.load(std::memory_order_acquire); p && p != mark; p = p->next) {
            n += p->page_count;
        }
        return n;
    }

    // The pages of managed memory `f` takes from the heap over `n` calls on
    // the calling thread, with the collector parked: nothing is swept
    // meanwhile, so what one call drops is not taken again by the next, and
    // whatever a call leaves behind shows as pages. One round of `n` calls
    // goes first uncounted, to use up the free slots earlier sweeps left in
    // pages already taken. A page is 64 KB, so `n` has to be large enough for
    // the difference a test looks for to come to several of them.
    // The figure is the calling thread's own: the pages its allocators took
    // in the counted round. The process's count (MemoryCounters::
    // alloc_since_cycle) also counts every other thread that allocates
    // meanwhile, which a parked collector does not stop: a task an earlier
    // test left on the workers, a job of the blocking pool, the reactor's,
    // the timers' or the signals' thread, a thread of the program's (the
    // collector's own threads and its helpers allocate only in a sweep's
    // destructors, and no sweep runs while it is parked). Crypto_KeyPem.EcKeys
    // read 1 page for 0 so once, in a whole run under load (DESIGN 1112, 1146).
    // The pages others took are printed, not counted, so that a log names the
    // event: every function measured here does its work on the calling
    // thread, so another thread's page is none of the call's.
    template<class F>
    size_t pages_of(size_t n, F&& f) {
        using sgcl::detail::MemoryCounters;
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        size_t before = 0;
        size_t after = 0;
        size_t own = 0;
        {
            collector::stepper s(true);
            s.advance_to(collector::stepper::phase::start);
            off_frame([&] {
                for (size_t i = 0; i < n; ++i) {
                    f();
                }
            });
            const auto& data = heap_count_access::own_thread_data();
            const sgcl::detail::Page* mark = data.pages.load(std::memory_order_acquire);
            before = MemoryCounters::alloc_since_cycle();
            off_frame([&] {
                for (size_t i = 0; i < n; ++i) {
                    f();
                }
            });
            after = MemoryCounters::alloc_since_cycle();
            own = own_pages_since(data, mark);
            s.finish_cycle();
            s.finish_cycle();
        }
        collector::clear_stack();
        collector::force_collect(true);
        const size_t process = after - before;
        if (process > own) {
            std::fprintf(stderr, "heap_count::pages_of: %zu pages taken by other threads in the counted round, not counted (the calling thread's %zu)\n",
                         process - own, own);
        }
        return own;
    }

    // The live managed buffers whose elements are T: those of the library's
    // vectors of T, of a buffer made for T's. Live means reachable when the
    // count is taken, so the objects that hold them have to be held.
    template<class T>
    size_t live_buffers_of() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.buffers && s.type && (*s.type == typeid(T) || *s.type == typeid(T[]))) {
                n += s.live_objects;
            }
        }
        return n;
    }
}

// What a slot holds before its constructor runs, where the collector may
// already read it (maker.h: _init): slots taken raw, with the collector
// parked, and the words where the type holds pointers read.
namespace slot_probe {
    // The data pages objects were made on (raw addresses, no roots)
    struct PageSet {
        std::unordered_set<uintptr_t> pages;

        void add(const void* p) {
            pages.insert(sgcl::detail::Page::page_of(p)->data);
        }

        bool has(const void* p) const {
            return pages.count(sgcl::detail::Page::page_of(p)->data) != 0;
        }
    };

    struct Probed {
        size_t reused = 0;    // slots on the given pages
        size_t nonzero = 0;   // non-zero words among the checked ones of those slots, the self-links taken aside
        size_t self = 0;      // words at `self_offsets` holding their slot's own address
    };

    // n slots of T taken raw (no constructor) with the collector parked,
    // so that nothing reads them meanwhile: the words at the byte offsets
    // `offsets` (every word when empty) of the slots on `pages` counted,
    // then nulled, so that the destructor the dropped slot runs and the
    // next cycle meet nothing stale. A word at one of `self_offsets` (a
    // subset of `offsets`) holding the address of the slot it lies in
    // counts in `self`, not in `nonzero`: a forward_list node erased by the
    // mutator keeps it in its link (DESIGN 1511)
    template<class T>
    SGCL_NOINLINE Probed probe_slots(size_t n, const PageSet& pages, std::vector<size_t> offsets = {},
                                     std::vector<size_t> self_offsets = {}) {
        if (offsets.empty()) {
            for (size_t o = 0; o + sizeof(uintptr_t) <= sizeof(T); o += sizeof(uintptr_t)) {
                offsets.push_back(o);
            }
        }
        Probed r;
        collector::stepper parked(true);
        parked.advance_to(collector::stepper::phase::start);
        for (size_t i = 0; i < n; ++i) {
            auto slot = sgcl::detail::Maker<T>::make_tracked_data();
            auto bytes = (unsigned char*)slot.get();
            if (pages.has(bytes)) {
                ++r.reused;
                for (auto o : offsets) {
                    uintptr_t w;
                    std::memcpy(&w, bytes + o, sizeof(w));
                    if (w) {
                        bool may_self = false;
                        for (auto s : self_offsets) {
                            may_self = may_self || s == o;
                        }
                        ++(may_self && w == uintptr_t(bytes) ? r.self : r.nonzero);
                        std::memset(bytes + o, 0, sizeof(w));
                    }
                }
            }
        }
        parked.finish_cycle();
        return r;
    }

    // Byte offsets of the given words of an object of T, from a shape of
    // it (storage of its size: only addresses are computed)
    template<class T>
    struct Shape {
        alignas(T) unsigned char bytes[sizeof(T)];

        const T* operator->() const noexcept {
            return (const T*)bytes;
        }

        std::vector<size_t> offsets(std::initializer_list<const void*> words) const {
            std::vector<size_t> r;
            for (auto w : words) {
                r.push_back(size_t((const char*)w - (const char*)bytes));
            }
            return r;
        }
    };

    // A private nested type of a container (its node) named through an
    // explicit instantiation, whose arguments the access rules do not
    // cover: `template struct Expose<Tag, C::Node>;` and a declaration
    // `auto exposed(Tag);` in this namespace, then
    // `decltype(exposed(Tag{}))::type`
    template<class Tag, class T>
    struct Expose {
        friend auto exposed(Tag) {
            return std::type_identity<T>{};
        }
    };
}

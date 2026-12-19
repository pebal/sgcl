//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/collector.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/box_ptr.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/unique_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {
    // The words in front of every managed frame's buffer (managed_frame:
    // operator new; the coroutine's own frame starts past them): a header
    // that belongs to whoever drives the coroutine. The core gives it no
    // layout, only its length; the async module lays its header out there
    // (async/coroutine.h: FrameHeader, the executor the frame runs on, its
    // task-locals, the link of an executor's queue) and asserts that it
    // fits. A coroutine type that needs no header (the generator) leaves
    // the words zero, which is what null tracked words are. Four words, a
    // multiple of sixteen bytes, so that the coroutine's frame past them
    // stays as aligned as the buffer (array_base.h: sixteen), which is
    // what operator new promises a frame.
    inline constexpr size_t FrameHeaderWords = 4;
    static_assert(FrameHeaderWords * sizeof(FrameWord) % 16 == 0);

    // The low bit of the last word of the header is the core's own: set
    // while the frame holds a coroutine that a frame_ptr took over and
    // nothing has destroyed yet (set by the frame_ptr's constructor, the
    // word cleared by managed_frame's operator delete, which every
    // destruction of the coroutine ends in). The sweep that frees a frame
    // with the bit set destroys the coroutine first, so that the
    // destructors of its locals, parameters and promise run
    // (detail/maker.h: make_frame, DESIGN 597); a frame destroyed by its
    // owner has the bit cleared, and is never destroyed twice. The bits
    // above it are the header's owner's (async's scheduler keeps a small
    // number there, the bit kept): an odd small number, data to the
    // conservative tracing, never an address in the heap.
    inline constexpr size_t FrameLiveWord = FrameHeaderWords - 1;

    // A frame is named by its buffer's address (the promise's `self`,
    // every queue's and waiter's word): the header is there, the
    // coroutine's frame, what the handle addresses, four words past it.
    // A pointer into the middle of a buffer keeps nothing (README, rule
    // 4), which is why the frame's pointers are the buffer's and the
    // handle is computed, not the other way round
    SGCL_INLINE_HOT std::coroutine_handle<> handle_of(void* frame) noexcept {
        return std::coroutine_handle<>::from_address((FrameWord*)frame + FrameHeaderWords);
    }

    SGCL_INLINE_HOT FrameWord* frame_of_handle(void* address) noexcept {
        return (FrameWord*)address - FrameHeaderWords;
    }

    // The address of a coroutine's frame made opaque to the optimizer: what
    // frame_ptr keeps as its handle, so that no destruction the caller of a
    // coroutine inlines (a task made, waited for and dropped in one
    // expression: pool's blocking get) is seen as the destruction of the
    // frame the inlined ramp began, and the compiler never elides the
    // frame's allocation (HALO, clang's CoroElide: the frame put in the
    // caller's stack frame, operator new not called). A managed frame must
    // come from managed_frame's operator new: a buffer of the managed heap
    // that frame_ptr takes over, the collector traces and the sweep destroys
    // (the pool fuzz harness, results-2026-10-17: a frame on the stack, its
    // take-over a read of the heap's table far outside it). No instruction:
    // the value passes through an empty asm the compiler cannot see into
    // (as crypto::detail::value_barrier). Without GNU asm (MSVC) a volatile
    // round trip: unverified until the Windows machine (whether MSVC elides
    // a frame at all, and whether this stops it)
    SGCL_ALWAYS_INLINE void* opaque_address(void* p) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        __asm__ volatile("" : "+r"(p));
#else
        void* volatile w = p;
        p = w;
#endif
        return p;
    }

    // The live word as the atomic it is to its writers (the frame_ptr that
    // takes the frame over, the claims below, operator delete, async's
    // scheduler for the bits above the core's)
    SGCL_INLINE_HOT std::atomic_ref<uintptr_t> frame_live_word(FrameWord* frame) noexcept {
        static_assert(sizeof(FrameWord) == sizeof(uintptr_t));
        return std::atomic_ref<uintptr_t>(*reinterpret_cast<uintptr_t*>(&frame[FrameLiveWord].word));
    }

    // The one claim every destruction of a taken-over coroutine goes
    // through (frame_ptr::destroy, the end of a detached task, the sweep
    // that frees an abandoned frame): the live bit cleared by one atomic
    // read-modify-write, and true for the one caller that cleared it, which
    // destroys the coroutine; every other caller lets go of it. Exactly one
    // destroys, whichever way they race, and none waits for another
    SGCL_INLINE_HOT bool claim_destroy(FrameWord* frame) noexcept {
        return frame_live_word(frame).fetch_and(~uintptr_t(1), std::memory_order_acq_rel) & 1;
    }
}

namespace sgcl::inline v1 {
    // The frame of a coroutine is allocated with operator new and is no
    // place for a tracked_ptr (README, "The rules"): a promise type that
    // derives from managed_frame gets its frames from the managed heap
    // instead, as buffers of words traced conservatively (detail/frame_word.h),
    // so the tracked_ptr parameters, locals and promise members of the
    // coroutine are roots for as long as the frame is held. A frame is
    // held through a frame_ptr (below), made from the coroutine handle in
    // get_return_object; it leaves operator new in the state of an object
    // a unique_ptr owns (a root), which the frame_ptr takes over. operator
    // delete frees nothing for a frame taken over: destroying the
    // coroutine (frame_ptr::destroy, the handle's destroy) runs the
    // destructors of its locals and promise, and the memory is the
    // collector's once nothing holds it; a frame nothing took over (an
    // exception before get_return_object) is freed at once. A frame taken
    // over that nothing destroys before it is unreachable (a task that
    // waits on what was dropped with it, one that never started) is
    // destroyed by the sweep that frees it (detail::FrameLiveWord). The
    // promise keeps the frame's own tracked_ptr (`self`, set by the
    // frame_ptr that takes it over): a cycle of one, which holds nothing
    // alive, and the word an awaiter copies to hold the frame while the
    // coroutine waits on a channel or sits on the scheduler's queue (a raw
    // handle would not do: the frame is a managed array, which the checks
    // of the raw constructor of tracked_ptr do not accept).
    // The buffer is four words longer than the frame, and the frame starts
    // past them: the first four words are the header (detail::FrameHeaderWords;
    // async's FrameHeader: the executor the frame runs on, its task-locals,
    // the link of an executor's queue; the last word the core's own,
    // detail::FrameLiveWord), zero at the allocation like the rest of the
    // buffer, which is what null tracked words are. `self`, the entries of
    // the queues and the words of the waiters address the buffer, as a
    // container's pointer does; the handle's address is four words further
    // (detail::handle_of).
    struct managed_frame {
        // One word of the frame's buffer: what `self` points at, and the
        // type the library's queues and waiters hold a frame by
        using word = detail::FrameWord;

        // From the frames' pools (detail/maker.h: make_frame), whose pages
        // the sweep destroys an abandoned coroutine of
        SGCL_INLINE_HOT static void* operator new(size_t size) noexcept {
            auto words = (size + sizeof(detail::FrameWord) - 1) / sizeof(detail::FrameWord);
            return (detail::FrameWord*)detail::make_frame(words + detail::FrameHeaderWords) + detail::FrameHeaderWords;
        }

        // The end of every destruction of the coroutine: the live word
        // cleared (the sweep destroys nothing again), the memory the
        // collector's, unless nothing took the frame over
        SGCL_INLINE_HOT static void operator delete(void* p, size_t) noexcept {
            auto frame = detail::frame_of_handle(p);
            detail::frame_live_word(frame).store(0, std::memory_order_relaxed);   // a destroy of the handle's own, past the claim, claims nothing either
            if (detail::Page::is_unique(frame)) {
                detail::delete_unique(frame);
            }
        }

        tracked_ptr<word> self;
    };

    namespace detail {
        // The frame of a coroutine from its typed handle: the promise
        // must derive from managed_frame (the rule of every wait: the
        // tracked pointers of the frame are roots only there)
        template<class P>
        SGCL_INLINE_HOT tracked_ptr<FrameWord> frame_of(std::coroutine_handle<P> h) noexcept {
            static_assert(std::is_base_of_v<managed_frame, P>, "a coroutine that waits (on a channel, on a task, on the scheduler) must have a managed frame: derive its promise from sgcl::managed_frame, or use sgcl::async::task");
            return h.promise().self;
        }
    }

    // The owner of a coroutine whose promise derives from managed_frame:
    // the frame and the coroutine handle. Move-only; destroys the
    // coroutine when destroyed, which runs the destructors of its locals
    // and promise. It lives anywhere: a task in a std::vector of tasks, in
    // an object on the unmanaged heap, in a managed object or in another
    // frame. The frame is held by a box_ptr (box_ptr.h): where the
    // collector traces the frame_ptr (inside a managed object, a frame
    // among them, or on the stack of a registered thread) a tracked word
    // of its own, which the collector follows as any other, so that a
    // frame that holds the task of a coroutine that holds the frame back
    // (a parent awaiting a child, the child's continuation the parent) is
    // a cycle like any other, collected once nothing else reaches it;
    // elsewhere (unmanaged memory: a std container, new, a global, the
    // stack of a thread that is not registered) a root's cell. Which of
    // the two is decided in each constructor by the address of the
    // frame_ptr, and kept for its life; a move decides again where it
    // lands. One word of frame and one of handle.
    template<class Promise>
    class frame_ptr {
    public:
        using promise_type = Promise;
        using handle_type = std::coroutine_handle<Promise>;

        frame_ptr() noexcept = default;

        SGCL_INLINE_HOT explicit frame_ptr(handle_type h) noexcept
        : _handle(handle_type::from_address(detail::opaque_address(h.address()))) {
            auto frame = detail::frame_of_handle(_handle.address());
            // out of the unique state operator new left it in, by the store
            // into this pointer's word (the barrier of a release from a
            // unique_ptr), which holds it from that store on; `self` copied
            // from it after. Never the other way round: `self` is a word of
            // the frame itself, which holds nothing, so a frame released
            // into it first was held by registers alone until the copy, and
            // a collection that began in between, its stack scan seeing the
            // copy's word still null, destroyed the coroutine under its
            // maker (the task's start then read a null `self`: a SIGSEGV
            // under load, fix-async-segv). The coroutine live from now on
            // (FrameLiveWord)
            if (!detail::Heap::contains(frame)) [[unlikely]] {   // one compare of the heap's range: a frame the library did not allocate ends the program (detail/maker.h: foreign_frame)
                detail::foreign_frame(frame);
            }
            // The word found once (the box's form, kept for its life) and
            // `self` copied from it: through _frame.ptr() again the copy
            // reloaded the box word just stored, then the word, a chain of
            // two loads behind a store-release (+5..8 ns a task measured)
            auto& word = _frame.ptr();
            word = unique_ptr<detail::FrameWord>(detail::UniquePtr<detail::FrameWord>(frame));
            _handle.promise().self = word;
            detail::frame_live_word(frame).store(1, std::memory_order_relaxed);   // before the frame is published: the release of the stores that publish it orders it
        }

        // The frame held here before the source lets go of it (box_ptr's
        // move): held by one of the two at every moment
        SGCL_INLINE_HOT frame_ptr(frame_ptr&& o) noexcept
        : _frame(std::move(o._frame))
        , _handle(std::exchange(o._handle, {})) {
        }

        SGCL_INLINE_HOT frame_ptr& operator=(frame_ptr&& o) noexcept {
            if (this != &o) {
                destroy();
                _frame = std::move(o._frame);
                _handle = std::exchange(o._handle, {});
            }
            return *this;
        }

        frame_ptr(const frame_ptr&) = delete;
        frame_ptr& operator=(const frame_ptr&) = delete;

        SGCL_INLINE_HOT ~frame_ptr() noexcept {
            destroy();
        }

        // The handle's interface: whether there is a coroutine, its handle
        // and promise, resume() and done()
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_handle;
        }

        SGCL_INLINE_HOT handle_type handle() const noexcept {
            return _handle;
        }

        SGCL_INLINE_HOT Promise& promise() const noexcept {
            return _handle.promise();
        }

        SGCL_INLINE_HOT void resume() {
            _handle.resume();
        }

        SGCL_INLINE_HOT bool done() const noexcept {
            return !_handle || _handle.done();
        }

        // Runs the destructors of the coroutine's locals and promise and
        // lets go of the frame. In a destructor the sweep runs (the
        // frame_ptr inside garbage: a task local of an abandoned frame), a
        // frame that dies in the same sweep is the sweep's, which destroys
        // its coroutine itself: only let go of here (README, rule 5). The
        // destruction through the one claim (detail::claim_destroy): a
        // coroutine destroyed already (a detached task at its end, the
        // sweep) is only let go of
        SGCL_INLINE_HOT void destroy() noexcept {
            if (_handle) {
                if (!detail::dies_in_sweep(_handle.address()) && detail::claim_destroy(detail::frame_of_handle(_handle.address()))) {
                    _handle.destroy();
                }
                _handle = {};
            }
            _frame.reset();
        }

        // Lets go of the frame without destroying the coroutine: it goes
        // on wherever it is (a task detached); the handle given back, as
        // unique_ptr::release gives the pointer, no longer keeps the frame
        [[nodiscard]] SGCL_INLINE_HOT handle_type release() noexcept {
            _frame.reset();
            return std::exchange(_handle, {});
        }

    private:
        box_ptr<detail::FrameWord> _frame;   // the frame's buffer, traced or through a cell (box_ptr.h)
        handle_type _handle;
    };

    static_assert(sizeof(frame_ptr<managed_frame>) == 2 * sizeof(void*), "frame_ptr: one word of frame and one of handle");
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/tracked.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cassert>
#include <compare>
#include <cstddef>
#include <iosfwd>   // operator<< (std::ostream)
#include <memory>   // to_shared (std::shared_ptr), std::hash
#include <type_traits>
#include <typeinfo>
#include <utility>
// IWYU pragma: no_include <functional> (std::hash comes with <memory>: <functional> is 4000 lines more)

namespace sgcl::inline v1 {
    namespace detail {
        template<class, class> class AtomicWord;   // detail/atomic_word.h: the operations of the atomics

        template<class T>
        T* load_plain(const tracked_ptr<T>& p) noexcept;   // below the class

        // Tag of the callers that hold a reference to current_thread():
        // the thread is registered, the constructor need not check.
        struct OnRegisteredThread {};

        struct SharedHolder;

#if !defined(NDEBUG)
        // The Debug checks of DESIGN 636: nothing of them in an NDEBUG
        // build, not even the evaluation of their arguments (the macros
        // below), so the optimized code is the same instruction for
        // instruction. Each names core README rule 5 and if_alive().
        //   On a thread that is sweeping (thread.h: dies_in_sweep, Page::dying,
        // stable there until the sweep ends, DESIGN 34): a barrier on a
        // target that dies in this sweep (a copy, a move, a converting
        // construction or assignment, a reset, a shade), which raises a
        // dying object's state and races the sweep (core README, The rules, 5); a word
        // written with the barrier inside a managed object that dies in
        // this sweep (an erase, pop or splice in a member container, a
        // store into the object's own member or a dying node); a
        // dereference of a dying target, which may be destroyed already.
        //   Outside such a sweep: a copy of a pointer whose slot is free or
        // whose object is destroyed (Destroyed, BadAlloc), a dangling
        // pointer. An object built or being released is live (UniqueLock,
        // Releasing, Reachable|Fresh); a null is never checked. In a sweep
        // a dying target's slot may read free already (the sweep frees
        // slots as it goes), so a dying target is the first check's alone.
        //   The forms without the barrier (store and the constructor with
        // barrier::off) raise no state: they check only the dangling
        // target. The library's nested destruction moves a dying buffer's
        // or node's word that way into its work list in a sweep
        // (nested_destroy.h: sweep_detach).
        //   get(), operator bool and the comparisons are not checked: a
        // destructor may read a child that dies in the same sweep through
        // the raw pointer (DESIGN 637, 4), the containers' sweep paths do
        // (list.h: _release_in_sweep), and if_alive() is that very test.
        //   The messages stand in the asserts themselves: assert prints its
        // expression as written, a macro's name and not its text.

        // The slot of p is free or its object destroyed
        inline bool debug_dangling(const void* p) noexcept {
            auto page = Heap::page_of_checked_acquire(p);
            if (!page) {
                return true;   // outside the heap, or a page given back to it
            }
            auto index = page->index_of(p);
            if (index >= page->object_count) {
                return true;
            }
            auto state = page->states()[index].load(std::memory_order_acquire);
            return (state & State::FreeMask) || state == State::Destroyed || state == State::BadAlloc;
        }

        // A store of `target` with the barrier into the word at `location`
        inline void debug_check_copy(const void* target, const void* location) noexcept {
            if (target) {
                bool dying = dies_in_sweep(target);
                assert((!dying) && "sgcl: a copy, move, assignment, reset or shade of a pointer to an object that dies in this sweep, in a destructor the collector runs: the barrier raises the dying object's state and races the sweep; read the peer through if_alive() (core README, The rules, 5)");
                assert((!dies_in_sweep(location)) && "sgcl: a pointer stored into a managed object that dies in this sweep, in a destructor the collector runs (an erase, pop, extract, splice or merge in a member container, a store into a dying node, buffer or member): clear the container or leave it to its destructor, read peers through if_alive() (core README, The rules, 5)");
                assert((dying || !debug_dangling(target)) && "sgcl: a copy of a dangling pointer: its object was destroyed or its slot is free (a peer kept from a destructor without if_alive(), an erased element, the object of a deleted unique_ptr; core README, The rules, 5)");
            }
        }

        // A store of `target` without the barrier
        inline void debug_check_unbarriered(const void* target) noexcept {
            if (target && !dies_in_sweep(target)) {
                assert((!debug_dangling(target)) && "sgcl: a copy of a dangling pointer: its object was destroyed or its slot is free (a peer kept from a destructor without if_alive(), an erased element, the object of a deleted unique_ptr; core README, The rules, 5)");
            }
        }

        // The barrier alone (shade), no word written
        inline void debug_check_shade(const void* target) noexcept {
            if (target) {
                bool dying = dies_in_sweep(target);
                assert((!dying) && "sgcl: a copy, move, assignment, reset or shade of a pointer to an object that dies in this sweep, in a destructor the collector runs: the barrier raises the dying object's state and races the sweep; read the peer through if_alive() (core README, The rules, 5)");
                assert((dying || !debug_dangling(target)) && "sgcl: a copy of a dangling pointer: its object was destroyed or its slot is free (a peer kept from a destructor without if_alive(), an erased element, the object of a deleted unique_ptr; core README, The rules, 5)");
            }
        }

        // An object released from its unique_ptr into the word at `location`
        inline void debug_check_store_into(const void* target, const void* location) noexcept {
            if (target) {
                assert((!dies_in_sweep(location)) && "sgcl: a pointer stored into a managed object that dies in this sweep, in a destructor the collector runs (an erase, pop, extract, splice or merge in a member container, a store into a dying node, buffer or member): clear the container or leave it to its destructor, read peers through if_alive() (core README, The rules, 5)");
            }
        }

        inline void debug_check_access(const void* target) noexcept {
            assert((!dies_in_sweep(target)) && "sgcl: a dereference of a pointer to an object that dies in this sweep, in a destructor the collector runs: it may be destroyed already; read the peer through if_alive() (core README, The rules, 5)");
            (void)target;
        }

        // The place of a word for the assertion of the constructors that
        // skip _init() (DESIGN 1156): the managed heap or this thread's
        // stack, registering nothing. A registered thread's range is the
        // one its registration kept; a thread not registered (one that made
        // only empty slices, whose null registers nothing; a sweeping
        // thread, which stays unregistered, DESIGN 563) asks the system.
        // Four lines in a public header: a check of a build with assertions
        // alone, nothing of it in an NDEBUG one
        inline bool debug_placed(const void* p) noexcept {
            if (Heap::contains_acquire(p) || thread_stack.holds(p)) {
                return true;
            }
            uintptr_t begin = 0, end = 0;
            return !thread_registered() && os::thread_stack(begin, end) && (uintptr_t)p - begin < end - begin;
        }
#endif

        // The target of a handle's state word for the handle's methods,
        // whose state answers the dying test itself (core README, The
        // rules, 5): get(), with the null test of operator-> (a default-
        // constructed or moved-from handle) in a build with assertions and
        // without its dying check (DESIGN 636); without assertions get()
        // alone. Not for the sweep paths that read a dying child on
        // purpose, where null is legal and tested.
        template<class T>
        SGCL_INLINE_HOT auto nonnull(const tracked_ptr<T>& p) noexcept {
            auto q = p.get();
            assert(q != nullptr && "sgcl: an operation of an empty handle (default-constructed or moved-from): its page says which operations it has");
            return q;
        }
    }

    // DESIGN 636: the checks above in a Debug build; in an NDEBUG one
    // nothing, not even the evaluation of the arguments (an atomic load of
    // the word, which the compiler would keep)
#if !defined(NDEBUG)
#define SGCL_DEBUG_CHECK_COPY(target, location) ::sgcl::detail::debug_check_copy((target), (location))
#define SGCL_DEBUG_CHECK_UNBARRIERED(target) ::sgcl::detail::debug_check_unbarriered((target))
#define SGCL_DEBUG_CHECK_SHADE(target) ::sgcl::detail::debug_check_shade((target))
#define SGCL_DEBUG_CHECK_STORE_INTO(target, location) ::sgcl::detail::debug_check_store_into((target), (location))
#define SGCL_DEBUG_CHECK_ACCESS(target) ::sgcl::detail::debug_check_access((target))
#define SGCL_DEBUG_CHECKED(value) _checked(value)
#define SGCL_DEBUG_CHECKED_UNBARRIERED(value) _checked_unbarriered(value)
#else
#define SGCL_DEBUG_CHECK_COPY(target, location) ((void)0)
#define SGCL_DEBUG_CHECK_UNBARRIERED(target) ((void)0)
#define SGCL_DEBUG_CHECK_SHADE(target) ((void)0)
#define SGCL_DEBUG_CHECK_STORE_INTO(target, location) ((void)0)
#define SGCL_DEBUG_CHECK_ACCESS(target) ((void)0)
#define SGCL_DEBUG_CHECKED(value) (value)
#define SGCL_DEBUG_CHECKED_UNBARRIERED(value) (value)
#endif

    // One word: the pointer itself. A tracked_ptr lives either inside a
    // managed object (the collector finds it through the type's pointer
    // map, which it builds itself) or on a thread's stack (the collector
    // scans the stacks); nowhere else. Construction is a check of the
    // thread-registration flag (one thread-local load; skipping it for
    // members of managed objects with a heap range check measured slower
    // than the load), a store of the value with the barrier, and an escape
    // of the address: an atomic whose address never escapes may otherwise
    // be kept in a register, where no scan can see it. The registration
    // comes first: a thread registered before the store has its stack
    // scanned after it, or does the barrier after the cycle's demotion, so
    // either the word or the state is seen (_registered).
    template<class T>
    class tracked_ptr : detail::Tracked {
    public:
        using element_type = T;

        SGCL_INLINE_HOT tracked_ptr() noexcept
        : _raw_ptr(_registered((element_type*)nullptr)) {
            _init();
        }

        SGCL_INLINE_HOT tracked_ptr(std::nullptr_t) noexcept
        : tracked_ptr() {
        }

        // From a raw pointer: into a managed object (the object, a base
        // subobject, a member), never into a buffer of a container, whose
        // elements no tracked_ptr may address (README, "Pointer aliases"),
        // and never into an object a unique_ptr owns.
        // The constructors with a value store it once, with the barrier,
        // and never write a null first (detail::Pointer: the Registering
        // constructor), but on a thread not registered yet, whose word
        // stays null until the registration.
        template<class U, std::enable_if_t<std::is_convertible_v<U*, element_type*>, int> = 0>
        SGCL_INLINE_HOT explicit tracked_ptr(U* p) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(static_cast<element_type*>(p)), detail::Pointer::Registering{}) {
            _init();
            assert((!p || detail::Page::is_object(p)) && "a tracked_ptr may address a managed object or a part of it, not an element of a container's buffer");
            assert(!p || !detail::Page::is_unique(p));
        }

        SGCL_INLINE_HOT tracked_ptr(const tracked_ptr& p) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(p.get()), detail::Pointer::Registering{}) {
            _init();
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr(const tracked_ptr<U>& p) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(static_cast<element_type*>(p.get())), detail::Pointer::Registering{}) {
            _init();
        }

        SGCL_INLINE_HOT tracked_ptr(tracked_ptr&& p) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(p.get()), detail::Pointer::Registering{}) {
            _init();
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr(tracked_ptr<U>&& p) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(static_cast<element_type*>(p.get())), detail::Pointer::Registering{}) {
            _init();
        }

        // From a root_ptr of another type (a derived class, or const):
        // the root's operator const tracked_ptr<U>& is a conversion the
        // templates above cannot deduce through. A root_ptr of this very
        // type converts through that operator already.
        template<class U, std::enable_if_t<!std::is_same_v<U, T> && std::is_convertible_v<U*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr(const root_ptr<U>& r) noexcept
        : tracked_ptr(r.ptr()) {
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr(unique_ptr<U>&& u) noexcept
        : _raw_ptr(_registered(static_cast<element_type*>(u.release())), detail::Pointer::Released{}) {
            _init();
        }

        // Clears the word: a dead slot or stack word does not keep its
        // target alive. A plain store hidden from the thread sanitizer: the
        // destructor of an object the collector reclaims runs on its thread,
        // ordered after the object's last use by the cycle that found it
        // unreferenced, which the sanitizer cannot see (os::load_word does
        // the same for the collector's reads).
        // The word nulled: a dead local leaves no pointer for the stack
        // scan to find, and a dead member leaves its slot's pointer offset
        // null for the next object of the type, which is constructed on it
        // without any zeroing (maker.h: _init). Volatile: a store the
        // compiler may not drop as dead.
        SGCL_NO_SANITIZE ~tracked_ptr() noexcept {
            SGCL_TSAN_DROP(_raw_ptr.load());   // detail/types.h: the word may have held the last pointer to an object
            detail::drop_fence();   // detail/types.h: the volatile null orders nothing before it (DESIGN 567)
            *(void* volatile*)&_raw_ptr = nullptr;
        }

        SGCL_INLINE_HOT tracked_ptr& operator=(std::nullptr_t) noexcept {
            _ptr()->store(nullptr);
            return *this;
        }

        SGCL_INLINE_HOT tracked_ptr& operator=(const tracked_ptr& p) noexcept {
            SGCL_DEBUG_CHECK_COPY(p.get(), this);
            _ptr()->store(p.get());
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr& operator=(const tracked_ptr<U>& p) noexcept {
            SGCL_DEBUG_CHECK_COPY(p.get(), this);
            _ptr()->store(static_cast<element_type*>(p.get()));
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr& operator=(unique_ptr<U>&& u) noexcept {
            SGCL_DEBUG_CHECK_STORE_INTO(u.get(), this);
            _ptr()->store_released(static_cast<element_type*>(u.release()));
            return *this;
        }

        SGCL_INLINE_HOT tracked_ptr& operator=(tracked_ptr&& p) noexcept {
            SGCL_DEBUG_CHECK_COPY(p.get(), this);
            _ptr()->store(p.get());
            return *this;
        }

        template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
        SGCL_INLINE_HOT tracked_ptr& operator=(tracked_ptr<U>&& p) noexcept {
            SGCL_DEBUG_CHECK_COPY(p.get(), this);
            _ptr()->store(static_cast<element_type*>(p.get()));
            return *this;
        }

        // The same word as a tracked_ptr<void>: what the containers of
        // pointers store (one type of node for every T)
        SGCL_INLINE_HOT operator tracked_ptr<void>&() noexcept {
            return *(tracked_ptr<void>*)(this);
        }

        SGCL_INLINE_HOT operator const tracked_ptr<void>&() const noexcept {
            return *(const tracked_ptr<void>*)(this);
        }

        // The same word as a tracked_ptr<const void> (DESIGN 1019): what a
        // parameter `const tracked_ptr<const void>&` binds, the object
        // itself (a slice's owner, a node's word), with no temporary
        // pointer built for the call; the copy, where the callee keeps one,
        // is the callee's. The non-const view writes any object into the
        // word: the pointer containers' alone
        SGCL_INLINE_HOT operator tracked_ptr<const void>&() noexcept {
            return *(tracked_ptr<const void>*)(this);
        }

        SGCL_INLINE_HOT operator const tracked_ptr<const void>&() const noexcept {
            return *(const tracked_ptr<const void>*)(this);
        }

        // The interface of a smart pointer: bool, *, ->, get(), reset(),
        // swap(), the comparisons and casts below
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (get() != nullptr);
        }

        template <class U = element_type, std::enable_if_t<!std::is_void_v<U>, int> = 0>
        SGCL_INLINE_HOT U& operator*() const noexcept {
            assert(get() != nullptr);
            SGCL_DEBUG_CHECK_ACCESS(get());
            return *get();
        }

        template <class U = element_type, std::enable_if_t<!std::is_void_v<U>, int> = 0>
        SGCL_INLINE_HOT U* operator->() const noexcept {
            assert(get() != nullptr);
            SGCL_DEBUG_CHECK_ACCESS(get());
            return get();
        }

        SGCL_INLINE_HOT element_type* get() const noexcept {
            return (element_type*)_ptr()->load();
        }

        // For destructors: a copy of the pointer, or null when its target
        // dies in the same sweep as the object being destroyed (README,
        // "Pointer maps": a destructor may not touch such a peer, it may be
        // gone already). Elsewhere a plain copy: outside a sweep a
        // tracked_ptr in a live object points at a live object. The copy
        // of a live target is safe in the middle of a sweep too: the
        // barrier's mark lands on a marked object, which the sweep leaves
        // alone, and the next cycle demotes it as usual.
        SGCL_INLINE_HOT tracked_ptr if_alive() const noexcept {
            auto p = get();
            if (p && detail::sweeping && detail::Page::dying(p)) {
                return tracked_ptr();
            }
            return *this;
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _ptr()->store(nullptr);
        }

        // The pointer replaced by a raw one, under the rules of the raw
        // constructor (a managed object or a part of it): one store with
        // its barrier, no temporary. What the containers use to relink
        // nodes the container roots.
        SGCL_INLINE_HOT void reset(element_type* p) noexcept {
            assert((!p || detail::Page::is_object(p)) && "a tracked_ptr may address a managed object or a part of it, not an element of a container's buffer");
            assert(!p || !detail::Page::is_unique(p));
            SGCL_DEBUG_CHECK_COPY(p, this);
            _ptr()->store(p);
        }

        SGCL_INLINE_HOT void swap(tracked_ptr& p) noexcept {
            tracked_ptr<element_type> t = *this;
            *this = p;
            p = t;
        }

        // For an immutable structure copying a node: the words of the
        // copy stored without the barrier, `dst.store(src, barrier::off)`,
        // relaxed, one word at a time (the collector may read the copy
        // meanwhile: a word, never a torn vector store), and then one
        // shade() of the pointer to the source, which the copy took its
        // words from. The barrier's promise is that whatever a
        // pointer is stored to is reachable in the current cycle; the
        // source node, never modified, holds exactly the words the copy
        // holds, so making it reachable makes the marking visit it and
        // mark them all — one barrier for the node instead of one per
        // word. Sound only while the source is held through the copy and
        // the shade (im: the caller's version), and only for a node whose
        // words never change.
        SGCL_INLINE_HOT void store(const tracked_ptr& p, barrier::off_t) noexcept {
            SGCL_DEBUG_CHECK_UNBARRIERED(p.get());
            _ptr()->store_no_update(p.get(), std::memory_order_relaxed);
        }

        // The same as a constructor, for a word of a node built in place;
        // its place asserted as every constructor's (RULES 3.18)
        SGCL_INLINE_HOT tracked_ptr(const tracked_ptr& p, barrier::off_t) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED_UNBARRIERED(p.get()), detail::unshaded) {
            detail::os::escape(this);
            assert(detail::thread_registered());
            assert(detail::debug_placed(this) && "a tracked_ptr must live on the stack or inside a managed object");
        }

        // The write barrier for the target, on demand: reachable in the
        // current cycle, as a store of this pointer would make it
        SGCL_INLINE_HOT void shade() const noexcept {
            SGCL_DEBUG_CHECK_SHADE(get());
            const_cast<detail::Pointer*>(_ptr())->shade();
        }

        // The object held from unmanaged memory: a std::shared_ptr whose
        // control block owns a managed holder of this pointer (a root), so
        // the shared_ptr may live anywhere a tracked_ptr may not (new
        // memory, a std container, a global, a lambda on the heap), and
        // the object outlives the last copy of it no longer than it would
        // outlive any other root. Two allocations per call (the holder on
        // the managed heap, the control block on the unmanaged one): a
        // named function, not a conversion, so that the cost and the new
        // root are visible where they are paid. The object stays managed:
        // destroyed on a collector thread once nothing reaches it, under
        // the rules of destructors.
        std::shared_ptr<element_type> to_shared() const noexcept;   // below, after detail::SharedHolder

        // The dynamic type of the object, from its page: is<U>() compares it
        // with U (false for null: no object was created as a U), as<U>() is
        // the pointer to the object as a U, null when it is not one, type()
        // the type itself (typeid(T) for null); no virtual functions needed
        template<class U>
        SGCL_INLINE_HOT bool is() const noexcept {
            return detail::same_type(_ptr()->template type_info<detail::NoObject>(), typeid(U));
        }

        template<class U>
        SGCL_INLINE_HOT tracked_ptr<U> as() const noexcept {
            if (is<U>()) {
                return tracked_ptr<U>((typename tracked_ptr<U>::element_type*)_ptr()->data_base_address());
            } else {
                return {nullptr};
            }
        }

        SGCL_INLINE_HOT const std::type_info& type() const noexcept {
            return _ptr()->template type_info<element_type>();
        }

    protected:
        SGCL_INLINE_HOT detail::Pointer* _ptr() noexcept {
            return &_raw_ptr;
        }

        SGCL_INLINE_HOT const detail::Pointer* _ptr() const noexcept {
            return &_raw_ptr;
        }

        detail::Pointer _raw_ptr;

    private:
        // A null without the thread's registration (slice): a null roots
        // nothing, so the stack it lies on need not be known to the
        // collector; a value stored later into this word goes through
        // an assignment, whose caller registers first (slice::operator=).
        // Its place asserted as every constructor's, by a test that
        // registers nothing either (detail::debug_placed)
        SGCL_INLINE_HOT tracked_ptr(std::nullptr_t, detail::unregistered_t) noexcept
        : _raw_ptr(nullptr) {
            detail::os::escape(this);
            assert(detail::debug_placed(this) && "a tracked_ptr must live on the stack or inside a managed object");
        }

        // From a raw pointer on a thread known to be registered (the
        // atomics, right after current_thread() or
        // ensure_thread_registered()), or on a sweeping thread, which
        // ensure_thread_registered leaves unregistered (DESIGN 563): a
        // destructor the collector runs may store into a live peer's atomic
        // (DESIGN 673). The null store and the escape as in every
        // constructor, the thread-local check skipped.
        // The pointer is a word loaded from a tracked word (an atomic, a
        // weak cell) or a handle's own word: an object, or the start of a
        // buffer, which a string past the size classes and a container
        // hold (DESIGN 673).
        // On Darwin that check is a call into the dynamic loader per
        // construction, which costs the atomics a third of their time.
        // Its place asserted as every constructor's, on a sweeping thread
        // too (detail::debug_placed)
        SGCL_INLINE_HOT tracked_ptr(element_type* p, detail::OnRegisteredThread) noexcept
        : _raw_ptr(SGCL_DEBUG_CHECKED(p)) {
            detail::os::escape(this);
            assert(detail::thread_registered() || detail::sweeping);
            assert(!p || detail::Page::is_object(p) || detail::Page::is_array_start(p));
            assert(detail::debug_placed(this) && "a tracked_ptr must live on the stack or inside a managed object");
        }

        // Before the word is stored, in every constructor: the thread is
        // registered (here, or for the constructors with a value in
        // detail::Pointer's Registering constructor, which tests for it
        // inline and registers out of line with the barrier's slow cases). The write barrier skips its store when the target's
        // state is Reachable already, and a cycle's first round demotes
        // that state; a thread that copied a pointer onto its stack before
        // registering, and registered after the cycle's second round, had
        // neither its stack scanned in that cycle nor a state left on the
        // target, and lost the object (DESIGN, the stack-root race). With
        // the registration first, a thread registered before the second
        // round has its stack scanned after the store, and one registered
        // later does the barrier after the demotion, so its store stands.
        SGCL_INLINE_HOT static element_type* _registered(element_type* p) noexcept {
            detail::ensure_thread_registered();
            return p;
        }

#if !defined(NDEBUG)
        // The constructors with a value, before the store (DESIGN 636):
        // the checks of the copy against this word, in a Debug build only
        // (SGCL_DEBUG_CHECKED is the value itself in an NDEBUG one)
        element_type* _checked(element_type* p) const noexcept {
            SGCL_DEBUG_CHECK_COPY(p, this);
            return p;
        }

        element_type* _checked_unbarriered(element_type* p) const noexcept {
            SGCL_DEBUG_CHECK_UNBARRIERED(p);
            return p;
        }
#endif

        // Every constructor, after the store: the address escapes (an
        // atomic that never escapes may live in a register only, invisible
        // to the stack scan), the location is a legal one.
        SGCL_INLINE_HOT void _init() noexcept {
            detail::os::escape(this);
            assert((detail::Heap::contains_acquire(this) || detail::on_this_stack(this)) && "a tracked_ptr must live on the stack or inside a managed object");
        }

        // The pointer read without an atomic load (detail::Pointer::load_plain):
        // for the containers, on the pointer to their own buffer, which no
        // other thread writes.
        SGCL_INLINE_HOT element_type* get_plain() const noexcept {
            return (element_type*)_ptr()->load_plain();
        }

        template<class> friend class atomic;
        template<class> friend class atomic_ref;
        template<class, class> friend class detail::AtomicWord;
        template<class> friend class tracked_ptr;
        template<class> friend class vector;
        template<class> friend class deque;
        template<class> friend class weak_ptr;
        template<class, size_t> friend class array;
        template<class> friend class dynamic_array;
        template<class> friend class slice;
        template<class U> friend U* detail::load_plain(const tracked_ptr<U>& p) noexcept;
        template<class> friend class detail::Maker;
    };

    // Arrays are not a public type: sgcl::vector and the other containers own
    // them and create them through detail::Maker<T[]>.
    template<class T>
    class tracked_ptr<T[]>;

    namespace detail {
        // The managed object behind tracked_ptr::to_shared: a root (its
        // unique_ptr owns it, from the control block of the shared_ptr)
        // holding the pointer where a tracked_ptr may live. One type for
        // every T: one pool of pages, not one per pointee type.
        struct SharedHolder {
            tracked_ptr<void> ptr;
        };
    }

    template<class T>
    SGCL_INLINE_HOT std::shared_ptr<T> tracked_ptr<T>::to_shared() const noexcept {
        auto p = get();
        if (!p) {
            return std::shared_ptr<T>();
        }
        std::shared_ptr<detail::SharedHolder> holder = make_tracked<detail::SharedHolder>();
        holder->ptr = *this;
        return std::shared_ptr<T>(std::move(holder), p);
    }

    template <typename T>
    tracked_ptr(T*) -> tracked_ptr<T>;

    template <typename T>
    tracked_ptr(tracked_ptr<T>) -> tracked_ptr<T>;

    template <typename T>
    tracked_ptr(unique_ptr<T>&&) -> tracked_ptr<T>;

    template<class T>
    tracked_ptr(const root_ptr<T>&) -> tracked_ptr<T>;

    template<class T, class U>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(const tracked_ptr<T>& l, const tracked_ptr<U>& r) noexcept {
        using Y = typename std::common_type<decltype(l.get()), decltype(r.get())>::type;
        return static_cast<Y>(l.get()) <=> static_cast<Y>(r.get());
    }

    // As raw pointers compare: in the common type of the two, so that a
    // pointer to a base subobject at an offset equals the pointer to its
    // object, as <=> orders them; two types without one (unrelated
    // classes) compare their addresses as const void*
    template<class T, class U>
    SGCL_INLINE_HOT bool operator==(const tracked_ptr<T>& l, const tracked_ptr<U>& r) noexcept {
        if constexpr (requires { l.get() == r.get(); }) {
            return l.get() == r.get();
        } else {
            return static_cast<const void*>(l.get()) == static_cast<const void*>(r.get());
        }
    }

    template<class T>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(const tracked_ptr<T>& l, std::nullptr_t) noexcept {
        return l.get() <=> static_cast<decltype(l.get())>(nullptr);
    }

    template<class T>
    SGCL_INLINE_HOT bool operator==(const tracked_ptr<T>& l, std::nullptr_t) noexcept {
        return l.get() == nullptr;
    }

    template<class T>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(std::nullptr_t, const tracked_ptr<T>& r) noexcept {
        return static_cast<decltype(r.get())>(nullptr) <=> r.get();
    }

    template<class T>
    SGCL_INLINE_HOT bool operator==(std::nullptr_t, const tracked_ptr<T>& r) noexcept {
        return r.get() == nullptr;
    }

    // The casts of std::shared_ptr; the result addresses a base or a
    // derived subobject of the same object
    template<class T, class U>
    SGCL_INLINE_HOT tracked_ptr<T> static_pointer_cast(const tracked_ptr<U>& p) noexcept {
        return tracked_ptr<T>(static_cast<typename tracked_ptr<T>::element_type*>(p.get()));
    }

    template<class T, class U>
    SGCL_INLINE_HOT tracked_ptr<T> const_pointer_cast(const tracked_ptr<U>& p) noexcept {
        return tracked_ptr<T>(const_cast<typename tracked_ptr<T>::element_type*>(p.get()));
    }

    template<class T, class U>
    SGCL_INLINE_HOT tracked_ptr<T> dynamic_pointer_cast(const tracked_ptr<U>& p) noexcept {
        return tracked_ptr<T>(dynamic_cast<typename tracked_ptr<T>::element_type*>(p.get()));
    }

    template<class T>
    SGCL_INLINE_HOT std::ostream& operator<<(std::ostream& s, const tracked_ptr<T>& p) {
        s << p.get();
        return s;
    }

    namespace detail {
        // The pointer read without an atomic load (get_plain), for a word
        // that no other thread writes while this one reads it: a value's
        // own word, as a container reads the pointer to its buffer. The
        // one door to it for the modules above core (time's zone), so that
        // core names none of their insides.
        template<class T>
        SGCL_INLINE_HOT T* load_plain(const tracked_ptr<T>& p) noexcept {
            return p.get_plain();
        }

        // The reference views of a tracked_ptr<T> as a tracked_ptr<void>
        // or a tracked_ptr<const void> (the four conversion operators,
        // DESIGN 1019) read its word as theirs: one word of one layout,
        // whatever T is (a class type, const, void)
        struct ViewLayoutProbe {};
        static_assert(std::is_standard_layout_v<tracked_ptr<ViewLayoutProbe>> && std::is_standard_layout_v<tracked_ptr<const void>>
                      && std::is_standard_layout_v<tracked_ptr<void>>);
        static_assert(sizeof(tracked_ptr<ViewLayoutProbe>) == sizeof(void*) && sizeof(tracked_ptr<const void>) == sizeof(void*)
                      && sizeof(tracked_ptr<void>) == sizeof(void*) && sizeof(tracked_ptr<const ViewLayoutProbe>) == sizeof(void*));
        static_assert(alignof(tracked_ptr<ViewLayoutProbe>) == alignof(tracked_ptr<const void>) && alignof(tracked_ptr<void>) == alignof(tracked_ptr<const void>));
    }
}

namespace std {
    template<class T>
    struct hash<sgcl::tracked_ptr<T>> {
        SGCL_INLINE_HOT std::size_t operator()(const sgcl::tracked_ptr<T>& p) const noexcept {
            return std::hash<T*>{}(p.get());
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::tracked_ptr<int>) == 8);
    static_assert(alignof(sgcl::tracked_ptr<int>) == 8);
}
#endif
// ABI layout end

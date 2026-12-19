//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/array.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/array_metadata.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/detail/unique_ptr.h>

#include <array>   // the buffer size classes (constexpr tables)
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <memory>  // std::destroy_at
#include <new>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    template<class> class unique_ptr;   // unique_ptr.h: MakerBase::adopt
}

namespace sgcl::inline v1::detail {
    // The construction of managed objects (make_tracked.h): a slot from
    // the thread's allocator for the type, the object constructed in it,
    // the slot handed to a UniquePtr. Default-initialized without
    // arguments (`new T`, not `new T()`): a trivial type, and a trivial
    // member of a class without a constructor of its own, keeps the
    // bytes the slot holds: what its last user left there, an object of
    // the type or, on a page the type took from the heap, of another
    // (the heap does not zero a page given back: object_pool_allocator_base.h,
    // _free); zeros only on a page fresh from the system. For a type
    // that may hold tracked pointers the words at its pointer offsets
    // are null (a page such a type takes from the heap is zeroed then:
    // object_pool_allocator_base.h, _next_page; a destroyed tracked_ptr
    // stores a null; a large object and a buffer of such a type are
    // zeroed when they are issued). The containers value-initialize
    // their elements themselves (vector.h, dynamic_array.h: _make_at).
    class MakerBase {
    public:
        // Whether constructing a T from A cannot throw: the constructor's
        // own noexcept, looked at from here, so that a type with private
        // constructors that befriends MakerBase is seen as it is
        // (std::is_nothrow_constructible sees no private constructor and
        // says false, and a noexcept caller got a terminate stub for it)
        template<class T, class... A>
        static constexpr bool nothrow_constructible = noexcept(::new (static_cast<void*>(nullptr)) T(std::declval<A>()...));

        // Every managed allocation of the library comes through here (the
        // makers below, the strings: string_data.h). It never fails: running
        // out of managed memory is handled where it can happen, the page
        // allocator's refill and the large object's range (page_allocator.h,
        // object_allocator.h): a full collection, one more try, then the end
        // of the program (heap.h: out_of_managed_memory, DESIGN 356). Nothing
        // here checks, so the fast path is the allocator's.
        template<class Allocator, class Init>
        SGCL_ALWAYS_INLINE static auto allocate(Allocator& allocator, size_t size, Init&& init) noexcept {
            return allocator.alloc(size, init);
        }

        // A new object of T constructed from the arguments in a slot of the
        // thread's allocator for its type: the object, a root by its slot's
        // state (UniqueLock, set by the allocator) until the caller hands
        // it to a unique_ptr (adopt), which nothing between the two can
        // prevent. make_tracked's body without a class of its own per type
        // and without a std::unique_ptr carried between the two (DESIGN
        // 572: per type they were instantiated for every make_tracked).
        // Not marked hot: as Maker<T>::_make was, the compiler decides (it
        // keeps the body out of line at the call sites of make_tracked).
        template<class T, class ...A>
        static typename TypeInfo<T>::Type* make_object(A&&... a) noexcept(nothrow_constructible<typename TypeInfo<T>::Type, A...>) {
            using Type = typename TypeInfo<T>::Type;
            auto& thread = current_thread();
            SGCL_TSAN_RELEASE(thread.barrier_word);   // as a barrier's end does (types.h: BarrierRegion)
            auto& allocator = thread.alocator<Type>();
            auto mem = allocate(allocator, 0, _init<T>);
            _construct_and_register<Type>(mem, std::forward<A>(a)...);
            return (Type*)mem;
        }

        // The object made by make_object owned by a unique_ptr<T> (its
        // constructor from a pointer is private: a friend's)
        template<class T, class U>
        SGCL_INLINE_HOT static unique_ptr<T> adopt(U* p) noexcept {
            return unique_ptr<T>(p);
        }

    protected:
        // The collector may read the words of the object once the slot is
        // published (state UniqueLock) and while it is being constructed:
        // a word at a pointer offset of the type must be null or its final
        // value, never a leftover of the slot's last object. A pool slot
        // (object_pool_allocator.h) needs nothing for that: its page was
        // zeroed when the type took it from the heap, on the allocating
        // thread before the page was published (object_pool_allocator_base.h,
        // _next_page: for a type whose pointer map still has an offset; a
        // map that reads empty is never read, and never fills again), and
        // every object of the type that died in the slot since
        // left its pointer words null, the destructor of tracked_ptr
        // storing a null (tracked_ptr.h) or, for a node with no destructor,
        // the container that let it go; one word is left that is not null:
        // the link of a forward_list's node the mutator erased, which names
        // that slot alone (forward_list.h: _erase_one_after), so that a
        // trace that reads it before the new node's link is written finds
        // the node itself and nothing else; what is left at the other
        // offsets is data of the same type, which the map's elimination
        // classifies as it would the final value. A large object
        // (object_allocator.h) is zeroed in the allocator's `init`, before
        // the publication, which the release store of the state orders
        // before the collector's reads: its page range comes from the heap
        // as it was freed.
        template<class T>
        SGCL_INLINE_HOT static void _init(void* p) noexcept {
            using Info = TypeInfo<T>;
            if constexpr(Info::MayContainTracked && !Info::Allocator::IsPoolAllocator::value) {
                std::memset(p, 0, sizeof(T));
            }
        }

        template<class T, class ...A>
        SGCL_INLINE_HOT static void _construct(void* p, A&&... a) {
            if constexpr(sizeof...(A)) {
                new(p) T(std::forward<A>(a)...);
            } else {
                new(p) T;
            }
        }

        // The allocator handed the slot out in state UniqueLock already.
        template<class T, class ...A>
        static void _construct_and_register(void* p, A&&... a) {
            try {
                _construct<T>(p, std::forward<A>(a)...);
            }
            catch (...) {
                Page::set_state<State::BadAlloc>(p);
                throw;
            }
        }
    };

    template<class T>
    class Maker : MakerBase {
    public:       
        // In place, in memory the container obtained: zeroed for a type
        // that may hold tracked pointers (or holding a destroyed element,
        // whose pointer words are null again), as its last user left it
        // otherwise; without arguments `new T` (MakerBase above).
        template<class ...A>
        SGCL_INLINE_HOT static void construct(void* p, A&&... a) {
            _construct<typename TypeInfo<T>::Type>(p, std::forward<A>(a)...);
        }

        // The element destroyed in place, by the container that owns it
        SGCL_INLINE_HOT static void destroy(T* p) noexcept {
            if constexpr(!std::is_trivially_destructible_v<T> && std::is_destructible_v<T>) {
                std::destroy_at(p);
            }
        }

        // A new object of T, constructed from the arguments; a root through
        // the UniquePtr until it is handed to a tracked_ptr
        template<class ...A>
        SGCL_INLINE_HOT static UniquePtr<T> make_tracked(A&&... a) noexcept(nothrow_constructible<Type, A...>) {
            return _make(std::forward<A>(a)...);
        }

        // Constructed inside the allocator's init, before the slot is
        // published: the collector never sees the object half-written, nor
        // the words of the slot's last occupant. For the cells of weak
        // pointers (weak_cell.h) only: a slot published after its
        // construction is no root while the constructor runs, so a
        // constructor that stored a tracked_ptr into the object would leave
        // the target unrooted; a cell's word is not traced at all.
        template<class ...A>
        static UniquePtr<T> make_tracked_before_publish(A&&... a) noexcept {
            static_assert(!Info::MayContainTracked, "a type constructed before publication may not hold tracked pointers");
            static_assert(nothrow_constructible<Type, A...>, "a type constructed before publication is constructed inside the allocator, which is noexcept");
            auto& thread = current_thread();
            auto& allocator = thread.alocator<Type>();
            auto mem = allocate(allocator, 0, [&](void* p) noexcept {
                _construct<Type>(p, std::forward<A>(a)...);
            });
            return UniquePtr<T>((Type*)mem);
        }

        // A slot for a T without a construction: raw storage the caller
        // fills (a trivial type; the slot holds null words at the pointer
        // offsets and, elsewhere, what its last user left, of this type or
        // of another: MakerBase above)
        template<class ...A>
        SGCL_INLINE_HOT static UniquePtr<T> make_tracked_data() noexcept {
            return _make_data();
        }

    private:
        using Info = TypeInfo<T>;
        using Type = typename Info::Type;

        // The slot from the thread's allocator, zeroed if it is a page range
        // (_init), the object constructed in it after the slot came out
        // (in state UniqueLock: the constructor's stores are barrier stores)
        template<class ...A>
        static UniquePtr<T> _make(A&&... a) noexcept(nothrow_constructible<Type, A...>) {
            return UniquePtr<T>(make_object<T>(std::forward<A>(a)...));
        }

        // A slot without a construction (make_tracked_data: raw storage)
        SGCL_INLINE_HOT static UniquePtr<T> _make_data() noexcept {
            auto& thread = current_thread();
            SGCL_TSAN_RELEASE(thread.barrier_word);   // as a barrier's end does (types.h: BarrierRegion)
            auto& allocator = thread.alocator<Type>();
            auto mem = allocate(allocator, 0, _init<T>);
            return UniquePtr<T>((Type*)mem);
        }
    };

    // The size classes of the buffers up to a page, in bytes of elements
    // (past the 16-byte header, ArrayBase), each class the whole of its
    // slot: the header and the class are a multiple of 16, the header's
    // alignment, so that no padding of the slot is left out of the
    // capacity. Up to 752 about 1.5 times the last (buffer_small_classes,
    // a chain of comparisons, allocate_small below); above, the classes
    // that fill a page: 64, 48, 32, 24, 16, 12, 8, 6, 4, 3, 2 and 1 slots
    // of it, each the largest whose slot fits that many times (an octave
    // table). A buffer past the last class is a range of pages.
    inline constexpr std::array<size_t, 22> buffer_classes = {
        16, 32, 48, 64, 96, 144, 224, 336, 496, 752,
        1008, 1344, 2032, 2704, 4080, 5440, 8176, 10896, 16368, 21824, 32752, 65520};

    // How many of the classes are the small ones, and the largest of them
    inline constexpr size_t buffer_small_classes = 10;
    inline constexpr size_t buffer_small_class_limit = buffer_classes[buffer_small_classes - 1];

    // The index of the smallest class that holds `bytes`, for a size past
    // the small classes and up to the last: the octave of the slot size,
    // bit_width(bytes + 15), gives the first class that can hold a size of
    // the octave, and one comparison the class after it, which holds the
    // rest (checked with the classes, below)
    inline constexpr size_t buffer_octaves = 17;

    consteval std::array<unsigned char, buffer_octaves> buffer_octave_first() {
        std::array<unsigned char, buffer_octaves> first = {};
        for (size_t k = 0; k < buffer_octaves; ++k) {
            // the least bytes of the octave: bytes + 15 >= 2^(k - 1)
            size_t least = k ? (size_t(1) << (k - 1)) : 0;
            least = least > sizeof(ArrayBase) - 1 ? least - (sizeof(ArrayBase) - 1) : 0;
            size_t i = buffer_small_classes - 1;
            while (i + 1 < buffer_classes.size() && buffer_classes[i] < least) {
                ++i;
            }
            first[k] = (unsigned char)i;
        }
        return first;
    }

    inline constexpr auto buffer_octave_table = buffer_octave_first();

    SGCL_INLINE_HOT constexpr size_t buffer_large_class_index(size_t bytes) noexcept {
        size_t i = buffer_octave_table[std::bit_width(bytes + sizeof(ArrayBase) - 1)];
        return i + (buffer_classes[i] < bytes);
    }

    // The classes as the allocators see them: sorted, each with the header
    // a multiple of 16 (the slot, sizeof(Array<class>), is then the header
    // and the class exactly), the last a whole page, and past the small
    // classes a page of slots of the class wastes at most 256 bytes; the
    // octave table finds the smallest class for every size from the small
    // classes' end up to the last
    template<size_t... I>
    consteval bool buffer_classes_valid(std::index_sequence<I...>) {
        constexpr size_t slots[] = {sizeof(Array<buffer_classes[I]>)...};
        for (size_t i = 0; i < buffer_classes.size(); ++i) {
            auto c = buffer_classes[i];
            if ((c + sizeof(ArrayBase)) % alignof(ArrayBase) || slots[i] != c + sizeof(ArrayBase) || (i && c <= buffer_classes[i - 1]) || slots[i] > PageDataSize) {
                return false;
            }
            if (i >= buffer_small_classes && PageDataSize % slots[i] > 256) {
                return false;
            }
        }
        if (slots[buffer_classes.size() - 1] != PageDataSize) {
            return false;
        }
        // the selection steps only where a class ends or an octave begins:
        // both sides of each such size checked
        auto finds_smallest = [](size_t bytes) {
            if (bytes <= buffer_small_class_limit || bytes > buffer_classes.back()) {
                return true;
            }
            size_t smallest = 0;
            while (buffer_classes[smallest] < bytes) {
                ++smallest;
            }
            return buffer_large_class_index(bytes) == smallest;
        };
        for (auto c : buffer_classes) {
            if (!finds_smallest(c) || !finds_smallest(c + 1)) {
                return false;
            }
        }
        for (size_t k = 1; k < buffer_octaves; ++k) {
            auto edge = size_t(1) << (k - 1);   // bytes + 15 == 2^(k - 1): the octave's first size
            if (edge >= sizeof(ArrayBase) && (!finds_smallest(edge - sizeof(ArrayBase)) || !finds_smallest(edge - sizeof(ArrayBase) + 1))) {
                return false;
            }
        }
        return true;
    }

    static_assert(buffer_classes_valid(std::make_index_sequence<buffer_classes.size()>()), "the buffer size classes do not fill their slots and pages");

    // The size classes as data: every class its own pool (its own
    // Metadata, pages and slab, as a type of its own), described by a row
    // of constants, its buffers made by one function for all classes and
    // element types (ArrayMaker::_alloc_class; a function per class, element
    // size and zeroing was code for each, and the classes of a page all of
    // it for every element size used). The type of a class's objects stays
    // Array<class> for the statistics.
    template<size_t Size>
    SGCL_INLINE_HOT constexpr TypeConstants buffer_class_constants_of() noexcept {
        using Info = TypeInfo<Array<Size>>;
        static_assert(Info::Allocator::IsPoolAllocator::value && !Info::MayContainTracked && !Info::get_destroy_function());
        return Metadata::constants_of<Array<Size>>();
    }

    template<size_t... I>
    SGCL_INLINE_HOT constexpr std::array<TypeConstants, sizeof...(I)> buffer_class_constants_of(std::index_sequence<I...>) noexcept {
        return {buffer_class_constants_of<buffer_classes[I]>()...};
    }

    inline constexpr auto buffer_class_constants = buffer_class_constants_of(std::make_index_sequence<buffer_classes.size()>());

    // The most elements of `object_size` bytes a buffer may be asked for:
    // their bytes with the header, rounded up to whole pages, still fit in
    // size_t (bytes + sizeof(ArrayBase) <= 2^N - page_size), so no
    // sum of _make_array or the range's allocator wraps. A capacity past it
    // is a buffer no memory holds: the program ends as when the heap
    // refuses one (heap.h: out_of_managed_memory).
    SGCL_INLINE_HOT constexpr size_t buffer_max_capacity(size_t object_size) noexcept {
        return (size_t(-1) - sizeof(ArrayBase) - (config::page_size - 1)) / object_size;
    }

    // How many elements of ObjectSize bytes each class holds: the size class
    // of a buffer is chosen by its capacity against these constants (a
    // comparison each, no product of the capacity and the size), and the
    // class and what it holds are then the same for every type of that
    // size. Under the address sanitizer (os.h: SGCL_ASAN) with the redzone
    // of 16 bytes past the elements (ArrayMaker::_make_array): the most
    // elements whose bytes and the redzone fit the class.
    template<size_t ObjectSize>
    inline constexpr auto class_capacity = []() consteval {
        std::array<size_t, buffer_classes.size()> caps{};
        for (size_t i = 0; i < caps.size(); ++i) {
            caps[i] = buffer_classes[i] / ObjectSize;
        }
        return caps;
    }();

    template<size_t ObjectSize>
    inline constexpr auto class_capacity_redzone = []() consteval {
        std::array<size_t, buffer_classes.size()> caps{};
        for (size_t i = 0; i < caps.size(); ++i) {
            caps[i] = (buffer_classes[i] - 16) / ObjectSize;   // the smallest class is 16 bytes: 0 elements and the redzone
        }
        return caps;
    }();

    // The pools of the classes: per class its number among the allocators
    // of every thread (thread.h: pool_allocator; 0 until its first use) and
    // its Metadata, made on the first use of the class on any thread
    // (Metadata::of_pool). Both constinit: no guard and no order of
    // initialization. Each on cache lines of its own: the slots are read
    // by every buffer's allocation, and placed after the collector's
    // counters, which it writes every cycle (memory_counters.h), they
    // shared a line with them (the classes of a page measured 4-9% slower).
    struct BufferPools {
        alignas(config::cache_line_size) SGCL_API static constinit std::atomic<unsigned> slots[buffer_classes.size()];
        alignas(config::cache_line_size) SGCL_API static constinit std::atomic<Metadata*> metadata[buffer_classes.size()];
    };

    class ArrayMaker : MakerBase {
    protected:
        // The header (the element type's metadata, the capacity) is written
        // into the slot before the allocator publishes it, and the elements
        // are zeroed then when their type may hold tracked pointers: what
        // the collector reads of a buffer is complete by the time it can
        // see the buffer (array_base.h). Plain stores: the slot is free and
        // unseen here, the release store of its state orders them.
        struct Header {
            ArrayMetadata* metadata;
            size_t capacity;
            size_t object_size;
            bool zero;
#if defined(SGCL_ASAN)
            size_t slot = 0;   // a size class's slot, header included, which the allocator unpoisoned whole; 0 for a range (object_allocator.h poisons its tail)
#endif

            // the allocator's init: the header and the zeroing, before publication
            SGCL_INLINE_HOT void operator()(void* p) const noexcept {
                auto array = (Array<>*)p;
                array->metadata = metadata;
                array->capacity = capacity;
                if (zero) {
                    std::memset(array->data, 0, object_size * capacity);
                }
#if defined(SGCL_ASAN)
                // the class's slack past the elements asked for, and the
                // redzone the class was chosen with (_make_array), poisoned
                if (slot) {
                    auto end = array->data + object_size * capacity;
                    SGCL_ASAN_POISON(end, (char*)p + slot - end);
                }
#endif
            }
        };

        // A buffer past a page (Array<>, the allocator of a range) with
        // `data_size` bytes past it: the address of its first element, the
        // range kept by its state (UniqueLock, set by the allocator) until
        // the caller hands it to a UniquePtr, which nothing between the two
        // can prevent
        template<class T>
        static void* _alloc(size_t data_size, const Header& header) noexcept {
            using Info = TypeInfo<T>;
            using Type = typename Info::Type;
            auto& thread = current_thread();
            auto& allocator = thread.alocator<Type>();
            auto mem = allocate(allocator, data_size, header);
            return ((Type*)mem)->data;
        }

        // A buffer of the size class c (buffer_classes) for `capacity`
        // elements of `object_size` bytes, what the class holds, from the
        // thread's allocator for the class; kept as _alloc's. One body for
        // every class and element type, the header's fields in registers
        // (a Header passed by reference went through the stack). In the
        // library (src/core/detail/maker.cpp), one call from the small
        // classes' chain and from _alloc_large: inline in each step of the
        // chain it was slower (2026-10-12, the chain on class capacities:
        // vector<int> push_back to 64 elements 109 ns -> 101 ns, reserve
        // of 200 ints 24.7 -> 14.8 ns, 64-byte elements 9.0 -> 7.6 ns; 2
        // ints 7.38 -> 7.46 ns, a hash map of 64 entries 1973 -> 1976 ns).
        SGCL_API static void* _alloc_class(unsigned c, ArrayMetadata* metadata, size_t capacity, size_t object_size, bool zero) noexcept;

        // Past the small classes, in the library, the element's size given
        // at run time (src/core/detail/maker.cpp): a class of a page (found
        // by buffer_large_class_index), else a range of pages; with
        // `whole_pages`, the range's capacity what its pages hold
        SGCL_API SGCL_NOINLINE static void* _alloc_large(size_t capacity, size_t object_size, ArrayMetadata* metadata, bool zero, bool whole_pages) noexcept;

        // A range of pages for `capacity` elements of `object_size` bytes
        // (Array<>, the allocator of a range), in the library
        SGCL_API SGCL_NOINLINE static void* _alloc_range(size_t capacity, size_t object_size, ArrayMetadata* metadata, bool zero) noexcept;

        // Zeroed when the element type may hold tracked pointers and its
        // map still has a pointer offset: a map emptied by elimination
        // (child_pointers.h; it only loses offsets) proves the elements
        // hold none, and the collector, which reads the elements only
        // while the map has an offset (collector.h: _mark_array_childs),
        // never reads this buffer's leftovers. One relaxed load per buffer.
        template<bool Zero>
        SGCL_INLINE_HOT static bool _zero(const ArrayMetadata* metadata) noexcept {
            if constexpr(Zero) {
                return metadata->child_pointers.any.load(std::memory_order_relaxed);
            } else {
                return false;
            }
        }

        // A buffer for at least `capacity` elements: from a pool of a size
        // class (the capacity rounded up to what the class holds) or, past
        // a page, from a range of pages; with `whole_pages`, the capacity
        // of a range rounded up to what its pages hold next to the header.
        // The range is whole pages anyway, and a container that grows by
        // its capacity (vector) then doubles into whole pages again: made
        // at a power of two of bytes past a page, which the header puts
        // onto a page more, it took 3, 5, 9 pages, and takes 2, 4, 8. The
        // others ask for what they index (a count of buckets, of blocks)
        // and would only have more slots to zero and to trace.
        // The small classes are a chain of comparisons of the capacity with
        // what each class holds (class_capacity, constants), one class
        // after another from the smallest, one function per class (I); the
        // compiler's inliner decides how much of the chain lands in the
        // caller: clang -O3 inlines the first classes there (the smallest
        // buffers, the most frequent: a call through a table of the classes
        // cost a nanosecond more) and calls the rest out of line in pieces
        // (2026-10-13: vector<int>::reserve inlines classes 0-1 and calls
        // _make_array<4, false, 2>, which calls _make_array<4, false, 6>;
        // the same cut for 1-, 8-, 16- and 64-byte elements). A fold into
        // one function was measured and not taken (DESIGN 574: no form
        // keeps this code; 0.3 % of a TU's compile time). Then one direct
        // call of the class's allocation (_alloc_class); past them one call
        // into the library (_alloc_large: the class of a page, then the
        // range). A capacity past buffer_max_capacity ends the program, one
        // comparison with a constant before the chain.
#if defined(SGCL_ASAN)
        // Under the address sanitizer (os.h: SGCL_ASAN): the buffer is the
        // capacity asked for, never what its class or its pages would hold
        // (the header says so, and the containers grow from it), in the
        // smallest class that holds it and a redzone of 16 bytes, or a range
        // with one (object_allocator.h); what lies past the elements is
        // poisoned (Header). A read past the capacity is reported, in a
        // buffer that fills its class exactly too. `whole_pages` is not
        // followed: the pages past the capacity are slack like the class's.
        template<size_t ObjectSize, bool Zero, size_t I = 0>
        static UniquePtr<void> _make_array(size_t capacity, ArrayMetadata* metadata, bool) noexcept {
            if (capacity > buffer_max_capacity(ObjectSize)) [[unlikely]] {
                out_of_managed_memory();
            }
            constexpr auto& caps = class_capacity_redzone<ObjectSize>;
            if (capacity <= caps.back()) {
                unsigned c = 0;
                while (caps[c] < capacity) {
                    ++c;
                }
                return UniquePtr<void>(_alloc_class(c, metadata, capacity, ObjectSize, _zero<Zero>(metadata)));
            }
            return UniquePtr<void>(_alloc_range(capacity, ObjectSize, metadata, _zero<Zero>(metadata)));
        }
#else
        template<size_t ObjectSize, bool Zero, size_t I = 0>
        static UniquePtr<void> _make_array(size_t capacity, ArrayMetadata* metadata, bool whole_pages) noexcept {
            if constexpr(I == 0) {
                if (capacity > buffer_max_capacity(ObjectSize)) [[unlikely]] {
                    out_of_managed_memory();
                }
            }
            if constexpr(I < buffer_small_classes) {
                if (capacity <= class_capacity<ObjectSize>[I]) {
                    return UniquePtr<void>(_alloc_class(I, metadata, class_capacity<ObjectSize>[I], ObjectSize, _zero<Zero>(metadata)));
                }
                return _make_array<ObjectSize, Zero, I + 1>(capacity, metadata, whole_pages);
            } else {
                return UniquePtr<void>(_alloc_large(capacity, ObjectSize, metadata, _zero<Zero>(metadata), whole_pages));
            }
        }
#endif
    };

    // Managed buffers exist only for the containers (vector, dynamic_array,
    // the maps of deque and the buckets of the hash tables): raw storage
    // for `capacity` elements, none constructed, zeroed when the element
    // type may hold tracked pointers (a zeroed tracked_ptr is null, and the
    // collector traces every slot), as the slot or the pages were left
    // otherwise: a container that wants zeros writes them (vector.h,
    // dynamic_array.h: value-initialization). The pointer returned addresses the
    // first element; the deleter finds the buffer through the page like for
    // any interior pointer.
    template<class T>
    class Maker<T[]> : ArrayMaker {
        static_assert(alignof(T) <= alignof(ArrayBase), "array elements aligned beyond 16 bytes are not supported");
    public:
        // A buffer for `capacity` elements of T
        SGCL_INLINE_HOT static UniquePtr<T> make_tracked_data(size_t capacity) noexcept {
            auto p = _make_array<sizeof(T), Info::MayContainTracked>(capacity, &Info::array_metadata(), false);
            return UniquePtr<T>((T*)p.release());
        }

        // A buffer for at least `capacity` elements of T, past a page as
        // many as its pages hold: for a container that reads the capacity
        // back from the header and grows from it (vector)
        SGCL_INLINE_HOT static UniquePtr<T> make_tracked_data_in_whole_pages(size_t capacity) noexcept {
            auto p = _make_array<sizeof(T), Info::MayContainTracked>(capacity, &Info::array_metadata(), true);
            return UniquePtr<T>((T*)p.release());
        }

    private:
        using Info = TypeInfo<T>;
        using Type = typename Info::Type;
    };

    // The buffer of a coroutine's frame (coroutine.h: managed_frame's
    // operator new): `words` FrameWords, zeroed, the address of the first,
    // in the unique state (UniqueLock, a root) until a frame_ptr takes it
    // over. A buffer as Maker<FrameWord[]> makes one (the same size classes,
    // the same header, the same tracing), from pools of its own: the pages
    // of frames have a destroy function, which the sweep runs for every
    // frame it frees, as for any managed object with a destructor
    // (src/core/detail/maker.cpp: destroy_frame). It destroys the coroutine
    // of an unreachable frame that nothing destroyed (coroutine.h:
    // FrameLiveWord), so that the destructors of its locals, parameters
    // and promise run (DESIGN 597). The pages of the other buffers keep no
    // destroy function, and their sweep costs what it did. One call into
    // the library per frame, as the buffer's allocation of its size class
    // was.
    SGCL_API void* make_frame(size_t words) noexcept;

    // A coroutine frame frame_ptr is given that the library did not
    // allocate (not in the managed heap): its allocation elided by the
    // compiler (HALO, coroutine.h: opaque_address), or a promise whose own
    // operator new hides managed_frame's. Nothing of it can be taken over
    // (the frame's own pointer, the collector's tracing, the sweep's
    // destroy all assume a buffer of the heap), so the program ends: one
    // line on stderr naming the cause, then std::terminate. Cold, out of
    // line: frame_ptr's take-over pays one compare of the heap's range
    [[noreturn]] SGCL_API SGCL_COLD void foreign_frame(const void* frame) noexcept;
}

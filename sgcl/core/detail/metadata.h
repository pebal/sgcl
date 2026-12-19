//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/child_pointers.h>
#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cstddef>
#include <type_traits>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    struct SharedHolder;   // tracked_ptr.h
    struct ExpiryNode;     // expiry_node.h

    // What a Metadata is made of: constants only, one row per type
    // (page_info.h: private_metadata, a constexpr static of the type) or
    // per size class of a pool described by data (the strings,
    // string_data.h, and the buffers, maker.h), made into the Metadata by one function for all of
    // them (a constructor per type was ~330 bytes of code each).
    struct TypeConstants {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(TypeConstants) == 56);
            static_assert(alignof(TypeConstants) == 8);
            static_assert(offsetof(TypeConstants, destroy) == 0);
            static_assert(offsetof(TypeConstants, free) == 8);
            static_assert(offsetof(TypeConstants, type) == 16);
            static_assert(offsetof(TypeConstants, object_size) == 24);
            static_assert(offsetof(TypeConstants, header_size) == 32);
            static_assert(offsetof(TypeConstants, object_count) == 40);
            static_assert(offsetof(TypeConstants, is_array) == 44);
            static_assert(offsetof(TypeConstants, pool_allocated) == 45);
            static_assert(offsetof(TypeConstants, is_weak_cell) == 46);
            static_assert(offsetof(TypeConstants, is_cell_block) == 47);
            static_assert(offsetof(TypeConstants, is_root_holder) == 48);
            static_assert(offsetof(TypeConstants, is_string) == 49);
            static_assert(offsetof(TypeConstants, is_expiry_node) == 50);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        void (*destroy)(void*) noexcept;
        void (*free)(Page*) noexcept;
        const std::type_info* type;
        size_t object_size;
        size_t header_size;
        unsigned object_count;
        bool is_array;
        bool pool_allocated;
        bool is_weak_cell;
        bool is_cell_block;
        bool is_root_holder;
        bool is_string;
        bool is_expiry_node;
#if defined(SGCL_ASAN)
        size_t user_size;   // sizeof the type; object_size is its slot with the redzone (page_info.h: SlotSize)
#endif
    };

    struct Metadata;

    // The record of one managed type (page_info.h: PageInfo<T>::record),
    // constinit: its constants, the two flags its pointer map is made
    // from, its number for the allocators of the threads (thread.h:
    // alocator) and the slots of its Metadata and its pointer map, null
    // until the type's first use on any thread (Metadata::of_type,
    // ChildPointers::of_type). One record per type instead of two
    // function-local statics, each with a guard and its code per type:
    // the record is data, and the functions that fill it take its
    // address, one for all the types. Constant-initialized (the slots
    // null, the number 0), so a use from a global's initializer in any
    // translation unit is ordered with nothing (a defect reported from
    // outside: such a use found a record not made yet).
    struct TypeRecord {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(TypeRecord) == 88);
            static_assert(alignof(TypeRecord) == 8);
            static_assert(offsetof(TypeRecord, slot) == 0);
            static_assert(offsetof(TypeRecord, metadata) == 8);
            static_assert(offsetof(TypeRecord, child_pointers) == 16);
            static_assert(offsetof(TypeRecord, constants) == 24);
            static_assert(offsetof(TypeRecord, may_contain_tracked) == 80);
            static_assert(offsetof(TypeRecord, conservative) == 81);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        std::atomic<unsigned> slot = {0};                       // the type's number, 0 until the first allocation of the type on any thread (thread.h: _slot_index)
        std::atomic<Metadata*> metadata = {nullptr};            // the type's Metadata, set once
        std::atomic<ChildPointers*> child_pointers = {nullptr}; // the type's pointer map, set once
        const TypeConstants constants;
        const bool may_contain_tracked;
        const bool conservative;
    };

    // What every page of one type shares, one per type (page_info.h:
    // private_metadata): the type's pointer map, its destroy and free
    // functions, the slab of its page headers, the size and count of its
    // objects, the kinds the collector treats apart, and for a pool type
    // the buffer of its emptied pages. The last three
    // fields are the releaser's: the list of the type's pages emptied by
    // a cycle, on the way back to the allocators and the heap (collector.h:
    // PageReleaser).
    struct Metadata {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(Metadata) == 96);
            static_assert(alignof(Metadata) == 8);
            static_assert(offsetof(Metadata, destroy) == 8);
            static_assert(offsetof(Metadata, free) == 16);
            static_assert(offsetof(Metadata, header_slab) == 24);
            static_assert(offsetof(Metadata, object_size) == 32);
            static_assert(offsetof(Metadata, object_count) == 40);
            static_assert(offsetof(Metadata, is_array) == 44);
            static_assert(offsetof(Metadata, pool_allocated) == 45);
            static_assert(offsetof(Metadata, is_weak_cell) == 46);
            static_assert(offsetof(Metadata, is_cell_block) == 47);
            static_assert(offsetof(Metadata, is_root_holder) == 48);
            static_assert(offsetof(Metadata, is_string) == 49);
            static_assert(offsetof(Metadata, is_expiry_node) == 50);
            static_assert(offsetof(Metadata, type_info) == 56);
            static_assert(offsetof(Metadata, pages_buffer) == 64);
            static_assert(offsetof(Metadata, empty_page) == 72);
            static_assert(offsetof(Metadata, next) == 80);
            static_assert(offsetof(Metadata, used) == 88);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        // The constants of the type T (its size and count, its destroy and
        // free functions, the kinds the collector treats apart)
        template<class T>
        SGCL_INLINE_HOT static constexpr TypeConstants constants_of() noexcept {
            using Info = TypeInfo<T>;
            using Type = std::remove_cv_t<T>;
            return {Info::get_destroy_function(), Info::Allocator::free, &typeid(T), Info::SlotSize, Info::HeaderSize,
                    (unsigned)Info::ObjectCount, Info::IsArray, Info::Allocator::IsPoolAllocator::value,
                    std::is_same_v<Type, WeakCell>, std::is_same_v<Type, CellBlock>,
                    std::is_same_v<Type, SharedHolder> || std::is_same_v<Type, CellBlock>, Info::IsString,
                    std::is_same_v<Type, ExpiryNode>
#if defined(SGCL_ASAN)
                  , Info::ObjectSize
#endif
                   };
        }

        // The Metadata of a type or of a pool described by data, from its
        // constants and its pointer map, with a slab of its page headers;
        // never freed, nor its map and slab (the pages point at it)
        SGCL_NOINLINE static Metadata* make(const TypeConstants& c, ChildPointers& child_pointers) {
            return new Metadata(c, child_pointers, new HeaderSlab(c.header_size));
        }

        // The Metadata of a pool described by data (a size class of the
        // strings, string_data.h, or of the buffers, maker.h), published in
        // `published` on the class's first use on any thread: a plain
        // pointer map (no tracked words) of its own. Cold: once per class
        // and thread. Threads racing to make it each make one and publish
        // it by a CAS from null; the losers delete theirs, which nothing has
        // seen. The acquire pairs with the winner's release: the Metadata
        // is whole.
        SGCL_API SGCL_NOINLINE static Metadata& of_pool(std::atomic<Metadata*>& published, const TypeConstants& c);

        // The Metadata of a type, published in its record on the type's
        // first use on any thread, with the type's pointer map. Cold: once
        // per type and thread (the thread's allocator for the type keeps
        // it), and for a type larger than a page once per page and per
        // object (page.h, object_allocator.h). Threads racing to make it
        // each make one and publish it by a CAS from null, as of_pool does;
        // the losers delete theirs, which nothing has seen, and keep the
        // map, which is the record's and shared. A CAS rather than a
        // once-guard: making a Metadata registers nothing anywhere (two
        // heap objects, no global list: the collector finds a Metadata
        // through the pages that name it), so a loser's copy is safe to
        // drop, and no thread ever waits on another; at most one spare
        // per racing thread, at the type's first use only. The acquire
        // pairs with the winner's release: the Metadata is whole.
        SGCL_API SGCL_NOINLINE static Metadata& of_type(TypeRecord& r);

        SGCL_INLINE_HOT Metadata(const TypeConstants& c, ChildPointers& cp, HeaderSlab* slab) noexcept
        : child_pointers(cp)
        , destroy(c.destroy)
        , free(c.free)
        , header_slab(slab)
        , object_size(c.object_size)
        , object_count(c.object_count)
        , is_array(c.is_array)
        , pool_allocated(c.pool_allocated)
        , is_weak_cell(c.is_weak_cell)
        , is_cell_block(c.is_cell_block)
        , is_root_holder(c.is_root_holder)
        , is_string(c.is_string)
        , is_expiry_node(c.is_expiry_node)
        , type_info(*c.type)
#if defined(SGCL_ASAN)
        , user_size(c.user_size)
#endif
        {
        }

        ChildPointers& child_pointers;
        void (*const destroy)(void*) noexcept;
        void (*const free)(Page*) noexcept;
        HeaderSlab* const header_slab;
        const size_t object_size;
        const unsigned object_count;
        const bool is_array;
        const bool pool_allocated;   // slots with a free bitmap, not page ranges
        const bool is_weak_cell;     // weak_cell.h: the pages the weak phase visits
        const bool is_cell_block;    // cell_block.h: the pages of the blocks of cells, traced by a map that stays full and released by state
        const bool is_root_holder;   // a SharedHolder (tracked_ptr.h: the object under a to_shared) or a CellBlock (cell_block.h: the cells of the root_ptrs): a root by state, never the target of a tracked_ptr, so a word naming one (the word of a shared_ptr's holder or of a root_ptr inside a managed object) is data (collector.h: _mark_childs)
        const bool is_string;        // string_data.h: the object holds a string's characters; a slice of the whole of one becomes the string (string.h)
        const bool is_expiry_node;   // expiry_node.h: the pages the collector's walk for the expiry queues visits (in the padding: no size changes)
        const std::type_info& type_info;
#if defined(SGCL_ASAN)
        const size_t user_size;   // sizeof the type, the bytes a slot has unpoisoned while its object lives (TypeConstants)
#endif
        std::atomic<Page*> pages_buffer = {nullptr};   // a pool type's emptied pages, sorted, for the allocators of every thread to refill from (object_pool_allocator_base.h, under its buffers_mutex)
        Page* empty_page = {nullptr};
        Metadata* next = {nullptr};
        bool used = {false};
    };
}

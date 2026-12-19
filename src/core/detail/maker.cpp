//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/maker.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/maker.h>

namespace sgcl::inline v1::detail {
    alignas(config::cache_line_size) constinit std::atomic<unsigned> BufferPools::slots[buffer_classes.size()] = {};

    alignas(config::cache_line_size) constinit std::atomic<Metadata*> BufferPools::metadata[buffer_classes.size()] = {};

    void* ArrayMaker::_alloc_class(unsigned c, ArrayMetadata* metadata, size_t capacity, size_t object_size, bool zero) noexcept {
        auto& allocator = current_thread().pool_allocator(BufferPools::slots[c], [c]() -> Metadata& {
            return Metadata::of_pool(BufferPools::metadata[c], buffer_class_constants[c]);
        });
#if defined(SGCL_ASAN)
        auto mem = allocate(allocator, 0, Header{metadata, capacity, object_size, zero, sizeof(ArrayBase) + buffer_classes[c]});
#else
        auto mem = allocate(allocator, 0, Header{metadata, capacity, object_size, zero});
#endif
        return ((Array<>*)mem)->data;
    }

    void* ArrayMaker::_alloc_large(size_t capacity, size_t object_size, ArrayMetadata* metadata, bool zero, bool whole_pages) noexcept {
        const size_t bytes = object_size * capacity;
        if (bytes <= buffer_classes.back()) {
            auto c = buffer_large_class_index(bytes);
            return _alloc_class(unsigned(c), metadata, buffer_classes[c] / object_size, object_size, zero);
        }
        if (whole_pages) {
            auto pages = (bytes + sizeof(ArrayBase) + config::page_size - 1) / config::page_size;
            capacity = (pages * config::page_size - sizeof(ArrayBase)) / object_size;
        }
        return _alloc_range(capacity, object_size, metadata, zero);
    }

    void* ArrayMaker::_alloc_range(size_t capacity, size_t object_size, ArrayMetadata* metadata, bool zero) noexcept {
        return _alloc<Array<>>(object_size * capacity + sizeof(ArrayBase) - sizeof(Array<>), Header{metadata, capacity, object_size, zero});
    }
}

// The frames of coroutines (maker.h: make_frame)
#include <sgcl/core/coroutine.h>   // FrameLiveWord, handle_of
#include <sgcl/core/detail/array.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/array_metadata.h>
#include <sgcl/core/detail/child_pointers.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/object_allocator.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/type_info.h>

#include <atomic>
#include <coroutine>
#include <cstdio>
#include <exception>

namespace sgcl::inline v1::detail {
    alignas(config::cache_line_size) constinit std::atomic<unsigned> sweeps_destroying = 0;   // a line of its own: read by every dying check, written by the sweeping threads alone (thread.h)

    bool dies_in_sweep_slow(const void* p) noexcept {
        return sweeping && p && Heap::contains(p) && Page::dying(p);
    }

    namespace {
        // What the sweep runs for every frame it frees (Collector::_sweep,
        // _destroy: the destroy function of the frames' pages, as for any
        // managed object with a destructor, with the same guarantees: on
        // the sweeping thread, `sweeping` raised, every peer that dies in
        // the same sweep still in its memory and read only through
        // if_alive(): README, rule 5). `slot` is the buffer's header. A
        // frame whose coroutine is live (coroutine.h: FrameLiveWord, set
        // by the frame_ptr that took the frame over, cleared by the
        // frame's operator delete, which every destruction of the
        // coroutine ends in) holds one that nothing destroyed: suspended
        // and abandoned (what it waits on dropped with it), never started,
        // or finished and not destroyed. Its destroy runs the destructors
        // of its locals, parameters and promise; the operator delete it
        // ends in clears the word and frees nothing (the slot is the
        // sweep's). A frame destroyed by its owner has the word cleared
        // already: nothing runs, so a coroutine is never destroyed twice.
        // A frame never taken over (made by the operator new and freed by
        // its operator delete at once, an exception before
        // get_return_object) never had it set. Standard API only:
        // std::coroutine_handle<>::from_address(...).destroy().
        void destroy_frame(void* slot) noexcept {
            auto frame = (FrameWord*)((ArrayBase*)slot + 1);
            if (claim_destroy(frame)) {
                handle_of(frame).destroy();
            }
        }

        // A frame past a page: the layout and the allocator of Array<>
        // (array.h), a type of its own so that its pages have the destroy
        // function too (a coroutine with a local array of 64 KB)
        struct FrameRange : Array<> {};
    }

    template<>
    struct PageInfo<FrameRange>
    : PageInfo<Array<PageDataSize>> {
        using Allocator = ObjectAllocator<FrameRange>;

        static constexpr auto get_destroy_function() -> void(*)(void*) noexcept {
            return &destroy_frame;
        }

        static TypeRecord record;

        static Metadata& private_metadata() {
            return Metadata::of_type(record);
        }

        static HeaderSlab& header_slab() {
            return *private_metadata().header_slab;
        }

        static ChildPointers& child_pointers() {
            return ChildPointers::of_type(record);
        }
    };

    constinit TypeRecord PageInfo<FrameRange>::record = {.constants = Metadata::constants_of<FrameRange>(), .may_contain_tracked = false, .conservative = false};

    static_assert(sizeof(FrameRange) == sizeof(Array<>) && TypeInfo<FrameRange>::IsArray && TypeInfo<FrameRange>::get_destroy_function() == &destroy_frame);

    namespace {
        // The pools of the frames: the buffers' size classes (maker.h:
        // buffer_classes), each a pool of its own as the buffers' are,
        // with the destroy function
        constexpr auto frame_class_constants = [] {
            auto c = buffer_class_constants;
            for (auto& k : c) {
                k.destroy = &destroy_frame;
            }
            return c;
        }();

        struct FramePools {
            alignas(config::cache_line_size) std::atomic<unsigned> slots[buffer_classes.size()];
            alignas(config::cache_line_size) std::atomic<Metadata*> metadata[buffer_classes.size()];
        };

        constinit FramePools frame_pools = {};

        class FrameMaker : ArrayMaker {
        public:
            static void* make(size_t words) noexcept {
                constexpr size_t W = sizeof(FrameWord);
                auto metadata = &TypeInfo<FrameWord>::array_metadata();
                if (words > buffer_max_capacity(W)) [[unlikely]] {
                    out_of_managed_memory();
                }
#if defined(SGCL_ASAN)
                // the capacity asked for and a redzone (maker.h: _make_array)
                constexpr auto& caps = class_capacity_redzone<W>;
                if (words <= caps.back()) {
                    unsigned c = 0;
                    while (caps[c] < words) {
                        ++c;
                    }
                    return _class(c, metadata, words);
                }
#else
                constexpr auto& caps = class_capacity<W>;
                if (words <= caps.back()) {
                    unsigned c = 0;
                    if (words * W > buffer_small_class_limit) {
                        c = unsigned(buffer_large_class_index(words * W));
                    } else {
                        while (caps[c] < words) {
                            ++c;
                        }
                    }
                    return _class(c, metadata, caps[c]);
                }
#endif
                return _alloc<FrameRange>(W * words + sizeof(ArrayBase) - sizeof(FrameRange), Header{metadata, words, W, true});
            }

        private:
            // ArrayMaker::_alloc_class over the frames' pools; zeroed always
            // (the header's words are null tracked words and the live word)
            static void* _class(unsigned c, ArrayMetadata* metadata, size_t capacity) noexcept {
                auto& allocator = current_thread().pool_allocator(frame_pools.slots[c], [c]() -> Metadata& {
                    return Metadata::of_pool(frame_pools.metadata[c], frame_class_constants[c]);
                });
#if defined(SGCL_ASAN)
                auto mem = allocator.alloc(0, Header{metadata, capacity, sizeof(FrameWord), true, sizeof(ArrayBase) + buffer_classes[c]});
#else
                auto mem = allocator.alloc(0, Header{metadata, capacity, sizeof(FrameWord), true});
#endif
                return ((Array<>*)mem)->data;
            }
        };
    }

    void* make_frame(size_t words) noexcept {
        return FrameMaker::make(words);
    }

    void foreign_frame(const void* frame) noexcept {
        std::fprintf(stderr, "sgcl: a coroutine frame not allocated by the library at %p (its allocation elided by the compiler, or a promise whose operator new is not managed_frame's): terminating\n", frame);
        std::terminate();
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/types.h>

#include <cassert>
#include <cstddef>

namespace sgcl::inline v1::detail {
    // The thread's source of cells for the root_ptrs (root_ptr.h), the
    // roots in unmanaged memory (cell_block.h): a block of a cache line
    // of slots, handed out in order, each zeroed as it goes. The block is
    // a root by its unique state while any slot of it may still be handed
    // out; the last slot handed out, or the thread ending, sets the block
    // UniqueReleased (types.h), with release after the last zeroing, and
    // the collector frees it in the cycle that finds every slot free
    // again. The root_ptr's destructor frees its slot on whatever thread
    // it runs, so a slot handed out here may be freed by another thread,
    // and a block is held by nothing but its slots. take() is called on a
    // registered thread (root_ptr registers it first).
    struct CellAllocator {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(CellAllocator) == 16);
            static_assert(alignof(CellAllocator) == 8);
            static_assert(offsetof(CellAllocator, block) == 0);
            static_assert(offsetof(CellAllocator, index) == 8);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        CellBlock* block = nullptr;
        unsigned index = 0;

        SGCL_INLINE_HOT ~CellAllocator() noexcept {
            release();
        }

        // The next cell of the block, zeroed, a block made when there is
        // none; the block let go of after its last cell
        SGCL_API Pointer* take() noexcept;

        // A cell given back, from any thread: free again, its own address
        // (cell_block.h)
        SGCL_INLINE_HOT static void free(Pointer* cell) noexcept {
            assert(!CellBlock::is_free(cell));
            cell->store_no_update(cell);
        }

        // The block let go of: its state, after the slots handed out so far
        SGCL_INLINE_HOT void release() noexcept {
            if (block) {
                Page::set_state<State::UniqueReleased>(block);
                block = nullptr;
            }
        }
    };

    inline thread_local CellAllocator cell_allocator SGCL_VISIBLE;   // os.h: SGCL_VISIBLE
}

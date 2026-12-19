//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/cell_allocator.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cell_allocator.h>
#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/make_tracked.h>

namespace sgcl::inline v1::detail {
    auto CellAllocator::take() noexcept -> Pointer* {
        if (!block) [[unlikely]] {
            block = make_tracked<CellBlock>().release();
            index = 0;
        }
        auto slot = (Pointer*)&block->slots[index];   // the word, a tracked word from here on
        slot->store(nullptr);
        if (++index == CellBlock::Slots) [[unlikely]] {
            release();
        }
        return slot;
    }
}

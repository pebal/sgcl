//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The slow part of sgcl/encoding/detail/text_buffer.h's CharBuffer (a growth and a release), and the blocks of
// counted plain memory that buffer and the others of sgcl/encoding/detail/ in their counted mode take
// (element_block.h: counted_block, counted_block_resize, counted_block_free), over the counted allocator of
// src/core/detail/counted_memory.h, which no public header includes (DESIGN 1400, 1418)
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // count * size, or the program ends as refused memory does
        size_t block_bytes(size_t count, size_t size) noexcept {
            if (size && count > size_t(-1) / size) [[unlikely]] {
                sgcl::detail::counted_refused(count, size);
            }
            return count * size;
        }
    }

    void* counted_block(size_t count, size_t size) noexcept {
        return sgcl::detail::counted_alloc(block_bytes(count, size));
    }

    void* counted_block_resize(void* p, size_t old_count, size_t new_count, size_t size) noexcept {
        return sgcl::detail::counted_realloc(p, old_count * size, block_bytes(new_count, size));
    }

    void counted_block_free(void* p, size_t count, size_t size) noexcept {
        sgcl::detail::counted_free(p, count * size);
    }

    void BlockReport::add(bool in_counted_mode, size_t block) noexcept {
        counted += in_counted_mode;
        if (block) {
            if (taken < 8) {
                bytes[taken] = block;
            }
            ++taken;
        }
    }

    // Grown in place where the system's allocator can: the count moves by
    // the difference alone, so a buffer doubling to a large text never makes
    // it dip below what it holds and rise again (a block taken anew and the
    // old one given back did: DESIGN 1418)
    void CharBuffer::_grow(size_t need) noexcept {
        const size_t capacity = std::max<size_t>({need, _capacity * 2, 256});
        _data = static_cast<char*>(counted_block_resize(_data, _capacity, capacity, 1));
        _capacity = capacity;
    }

    CharBuffer::CharBuffer(CharBuffer&& o) noexcept
    : _data(std::exchange(o._data, nullptr))
    , _size(std::exchange(o._size, 0))
    , _capacity(std::exchange(o._capacity, 0)) {
    }

    CharBuffer& CharBuffer::operator=(CharBuffer&& o) noexcept {
        if (this != &o) {
            if (_data) {
                _let_go();
            }
            _data = std::exchange(o._data, nullptr);
            _size = std::exchange(o._size, 0);
            _capacity = std::exchange(o._capacity, 0);
        }
        return *this;
    }

    void CharBuffer::_let_go() noexcept {
        counted_block_free(_data, _capacity, 1);
        _data = nullptr;
        _capacity = 0;
        _size = 0;
    }
}

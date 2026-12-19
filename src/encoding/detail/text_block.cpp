//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The slow part of sgcl/encoding/detail/text_block.h: a growth, plain or counted as the text is, a growth past
// the limit, and the release of the block
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>                // memory_refused
#include <sgcl/encoding/detail/element_block.h>  // counted_block
#include <sgcl/encoding/detail/text_block.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    SGCL_COLD bool TextBlock::_past_limit(size_t n) noexcept {
        _over = true;
        _stopped = true;
        _size = 0;
        return n <= _capacity;
    }

    void TextBlock::_grow(size_t n) noexcept {
        if (n > _limit - _size) [[unlikely]] {
            if (_past_limit(n)) {
                return;
            }
        }
        // never past the limit, so that no append within the block
        // passes it unweighed
        size_t capacity = std::max(std::min(std::max(_capacity * 2, size_t(256)), _limit), _size + n);
        if (_counted) {
            // grown in place where the system's allocator can: the count
            // moves by the difference alone, never down and up again
            _own = static_cast<char*>(_own ? counted_block_resize(_own, _capacity, capacity, 1) : counted_block(capacity, 1));
            _data = _own;
            _capacity = capacity;
            return;
        }
        std::unique_ptr<char[]> more(new (std::nothrow) char[capacity]);
        if (!more) [[unlikely]] {
            sgcl::detail::os::memory_refused("a writing's text", capacity);   // never bad_alloc (RULES §5)
        }
        if (_size) {
            sgcl::detail::copy_bytes(more.get(), _data, _size);
        }
        _data = more.get();
        _lent = std::move(more);
        _capacity = capacity;
    }

    void TextBlock::_let_go() noexcept {
        if (_own) {
            counted_block_free(_own, _capacity, 1);
            _own = nullptr;
        }
        _lent.reset();
        _data = nullptr;
        _capacity = 0;
        _size = 0;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A piece of a gathered write (net::detail::ConnImpl::start_write_parts,
// DESIGN 827)
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>

namespace sgcl::inline v1::net::detail {
    // A piece of a gathered write (start_write_parts, DESIGN 827): its
    // bytes and, when they lie in managed memory, their owner (a
    // slice's, held for as long as the write needs them); made of a
    // span, a lent piece — memory the caller keeps alive until the
    // write ends (a head in its frame, a frame buffer of a state). The
    // address is zeroed when the piece dies (RULES 3.5)
    class WritePart {
    public:
        WritePart() noexcept = default;

        SGCL_INLINE_HOT WritePart(const slice<const byte>& s) noexcept
        : _owner(s.owner())
        , _data(s.data())
        , _size(s.size()) {
        }

        SGCL_INLINE_HOT explicit WritePart(span<const byte> s) noexcept
        : _data(s.data())
        , _size(s.size()) {
        }

        WritePart(const WritePart&) noexcept = default;
        WritePart& operator=(const WritePart&) noexcept = default;

        SGCL_INLINE_HOT ~WritePart() {
            *(const byte* volatile*)&_data = nullptr;
        }

        SGCL_INLINE_HOT const byte* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT operator span<const byte>() const noexcept {
            return span<const byte>(_data, _size);
        }

    private:
        tracked_ptr<const void> _owner;
        const byte* _data = nullptr;
        size_t _size = 0;
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/bytes.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bytes.h>

#include <cstddef>

namespace sgcl::inline v1::io {
    namespace detail {
        auto AsyncStage::_room(size_t n) noexcept -> slice<byte> {
            if (n <= config::io_buffer_size) {
                tracked_ptr b = make_tracked<IoBlock>();
                return slice<byte>(b, b->data(), b->size());
            }
            if (n <= config::io_copy_buffer_size) {
                tracked_ptr b = make_tracked<CopyBlock>();
                return slice<byte>(b, b->data(), b->size());
            }
            // Not zeroed, as the 8 and 32 KB blocks are not (managed
            // memory without pointer words, RULES 3.16): a read into a
            // large span that returns a few bytes pays for no fill of the
            // rest. Every user writes before it reads: stage and
            // copied_to_block copy their n bytes in at once, a read
            // (read_through_async, read_via_pool, read_full_through_async)
            // copies out only the bytes the stream reports it wrote
            vector<byte> v;
            sgcl::detail::VectorOverwrite::resize(v, n);
            return v.as_slice();
        }
    }
}

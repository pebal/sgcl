//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/wire_room.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/settings.h>
#include <src/net/http/detail/h2/frame.h>
#include <src/net/http/detail/h2/wire_room.h>
#include <src/net/http/detail/wire_state.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::http::detail::h2 {
    void room_for_frame(Wire& wire) noexcept {
        const size_t have = wire.buffered();
        if (have < wire.capacity() || have < FrameHeaderSize) [[likely]] {
            return;
        }
        const FrameHeader h = read_frame_header(reinterpret_cast<const uint8_t*>(wire.view().data()));
        const size_t need = FrameHeaderSize + size_t(h.length);
        if (need > wire.capacity()) {
            wire.reserve(sgcl::detail::IngressReserve{.declared = need, .arrived = have}.next(have));
        }
    }

    void room_at_rest(Wire& wire) noexcept {
        if (wire.capacity() > config::io_buffer_size && wire.buffered() == 0) [[unlikely]] {
            wire.shrink(config::io_buffer_size);
        }
    }
}

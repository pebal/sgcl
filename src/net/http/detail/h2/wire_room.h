//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/net/http/detail/wire.h>

#include <cstddef>

// The read buffer of an HTTP/2 connection (both roles): the machine takes
// whole frames, so the buffer must hold the largest frame that comes. It
// starts at io's block (8 KB) and grows only when it is full with a frame
// that is not whole at its front, to that frame (the length the machine
// checked against our SETTINGS_MAX_FRAME_SIZE already; trusted only as far
// as the bytes come can hold it, IngressReserve: 64 KiB past them at most);
// it goes back to io's block when the reader is to wait with nothing
// buffered (the connection without streams, or its socket dry): an idle
// connection holds 8 KB, and the regrowth, an allocation and a copy of
// what came, is paid only by a connection that waited anyway. A connection
// that never sees a frame past 8 KB keeps its 8 KB.
namespace sgcl::inline v1::net::http::detail::h2 {
    // Before a read: room for the frame at the front of a full buffer
    SGCL_API void room_for_frame(Wire& wire) noexcept;

    // The reader about to wait with nothing buffered: a large frame's room
    // given back
    SGCL_API void room_at_rest(Wire& wire) noexcept;
}

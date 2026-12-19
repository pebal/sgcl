//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>

// The refill of a stream reader's own block (DESIGN 836): the json, csv
// and xml readers, the decoders of the codecs and of quoted-printable
namespace sgcl::inline v1::encoding::detail {
    // The source's async_read on the room, waited for here: the room is
    // the reader's own managed block, which the slice holds, so the source
    // writes into it with no block of io's bounce between
    SGCL_API expected<size_t, io::error> refill_waited(const io::reader& in, const slice<byte>& room);

    // More of the stream into the room, a managed block of the reader's
    // own: the source's read, given the room as a span; over a source
    // whose read goes through io's bounce (async_read alone, or a wrapper
    // over such a source: io::detail::reads_through_async), its async_read
    // on the room itself, waited for. The bounce makes a block of the
    // request's size for every read, whatever the read gives: a room that
    // grows with a long token, filled by a stream that comes in small
    // pieces, cost a block of the whole room a piece (the review of 831,
    // rv2 finding 2: quadratic). The question is asked once a refill,
    // never per byte; in is not empty
    SGCL_INLINE_HOT expected<size_t, io::error> refill(const io::reader& in, const slice<byte>& room) {
        if (io::detail::reads_through_async(in, room.size())) [[unlikely]] {
            return refill_waited(in, room);
        }
        return in.read(span<byte>(room.data(), room.size()));
    }
}

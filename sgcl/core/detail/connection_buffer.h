//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstddef>

// The buffers a connection keeps from one message to the next (DESIGN 561
// (2)): a command with its literals, a message's data, a reply made whole,
// what a channel has not read yet. Cleared at a message's end, such a
// buffer keeps the room of the largest message it ever held for the
// connection's life: one APPEND of 64 MiB, then an idle session, holds 64
// MiB until the timeout, and a thousand such sessions 64 GiB. The rule,
// HTTP/1.1's for its output (64 KB): where a message ends, the room past
// BufferKeep is given back, the buffer back to what it started as. The
// check is one compare a message, never a byte; the buffer pays the
// system's allocator again only after a message past the room it keeps.
namespace sgcl::inline v1::detail {
    // The room a connection's buffer keeps between messages
    inline constexpr size_t BufferKeep = size_t(64) << 10;

    // A buffer (std::string, std::vector) whose message is done: emptied,
    // its room given back when it is past `keep` (a new empty buffer, what
    // it was made as), kept otherwise
    template<class Buffer>
    SGCL_INLINE_HOT void clear_buffer(Buffer& b, size_t keep = BufferKeep) noexcept {
        if (b.capacity() > keep) [[unlikely]] {
            Buffer().swap(b);
        } else {
            b.clear();
        }
    }

    // A buffer whose first `at` bytes are read out: they are dropped, and
    // when nothing is left the room past `keep` is given back
    // (clear_buffer); a buffer still holding the start of the next message
    // keeps its room until it is read out
    template<class Buffer>
    SGCL_INLINE_HOT void consume_buffer(Buffer& b, size_t at, size_t keep = BufferKeep) {
        if (at == b.size()) {
            clear_buffer(b, keep);
        } else if (at) {
            b.erase(b.begin(), b.begin() + std::ptrdiff_t(at));
        }
    }
}

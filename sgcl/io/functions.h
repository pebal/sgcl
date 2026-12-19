//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/gathered.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>

namespace sgcl::inline v1::io {
    // The algorithms over the streams, written once over the values (DESIGN
    // 763): a handle of the library, a tracked_ptr, a temporary, a callable
    // and the standard streams convert to io::reader and io::writer at the
    // call; an lvalue of a plain object does not (reader.h). The name
    // without a prefix does its work now, on the calling thread; async_ is
    // the same for a task, which takes the value by value: its owner holds
    // the stream for the task's life. The bodies are the library's
    // (src/io/functions.cpp, one per operation), each the value's member of
    // the name.

    // Fills the whole buffer: its size, or an error. The stream ending
    // before the first byte is the end of the stream, 0, as a read's (Go's
    // ReadFull gives io.EOF), which a loop over records ends on; ending
    // part way is errc::unexpected_eof, the bytes read until then at the
    // front of the buffer and their number the error's count() (Go's n
    // beside io.ErrUnexpectedEOF). An empty buffer is 0 at once.
    SGCL_API expected<size_t, error> read_full(const reader& r, span<byte> buffer);

    SGCL_API async::task<expected<size_t, error>> async_read_full(reader r, slice<byte> buffer);

    // Everything to the end of the stream
    SGCL_API expected<vector<byte>, error> read_all(const reader& r);

    SGCL_API async::task<expected<vector<byte>, error>> async_read_all(reader r);

    // Everything to the end of the stream, as text: gathered, then one
    // string of their size
    SGCL_API expected<string, error> read_all_text(const reader& r);

    SGCL_API async::task<expected<string, error>> async_read_all_text(reader r);

    // Data written, the type telling what it is: bytes (a slice, a vector,
    // an array, a span — a stack array's, a std::vector's —, a secret's
    // bytes), text (a string, a text slice such as a line of a
    // buffered_reader, a literal or a character array to its first NUL, a C
    // string, a std::string_view), or one byte; each from where it lies, no
    // string made. A member of the family is written to as the full class
    // (the static form: a handle's or the value's own write, no value made
    // for a write of 4 ns); what converts to a value (a tracked_ptr, a
    // temporary, a callable) through the value
    template<class W, class D>
    requires req::declares<W, family::writer> && (detail::Text<D> || std::convertible_to<const D&, span<const byte>>)
    SGCL_INLINE_HOT expected<size_t, error> write(W& w, const D& data) noexcept(noexcept(w.write(detail::data_bytes(data)))) {
        return w.write(detail::data_bytes(data));
    }

    template<class D>
    requires detail::Text<D> || std::convertible_to<const D&, span<const byte>>
    SGCL_INLINE_HOT expected<size_t, error> write(const writer& w, const D& data) {
        return w.write(detail::data_bytes(data));
    }

    template<class W>
    requires req::declares<W, family::writer>
    SGCL_INLINE_HOT expected<size_t, error> write(W& w, byte b) noexcept(noexcept(w.write(span<const byte>(&b, 1)))) {
        return w.write(span<const byte>(&b, 1));
    }

    SGCL_INLINE_HOT expected<size_t, error> write(const writer& w, byte b) {
        return w.write(span<const byte>(&b, 1));
    }

    // The data kept for the task's life: a string, a slice or a vector by
    // its owner, a literal, a std::string_view or a character array copied
    // on entry, before the task starts (RULES §4 "Text in"); a member of
    // the family as the full class (its own async_write, which holds what
    // it needs), what converts to a value through the value
    template<class W, class D>
    requires req::declares<W, family::writer> && (detail::Text<D> || std::convertible_to<const D&, slice<const byte>>)
    SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(W& w, const D& data) {
        return w.async_write(detail::owned_bytes(data));
    }

    template<class D>
    requires detail::Text<D> || std::convertible_to<const D&, slice<const byte>>
    SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(writer w, const D& data) {
        return w.async_write(detail::owned_bytes(data));
    }

    template<class W>
    requires req::declares<W, family::writer>
    SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(W& w, byte b) noexcept(noexcept(w.async_write(b))) {
        return w.async_write(b);
    }

    SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(writer w, byte b) {
        return w.async_write(b);
    }

    // Copies r to its end into w: the bytes copied, config::io_copy_buffer_size
    // (32 KB) at a time through one block (on copy's stack; managed for
    // async_copy, whose reads may run on the pool), or in one call when the
    // reader's class has a way of its own (write_to: a buffer hands over
    // what it holds) or the writer's (read_from)
    SGCL_API expected<size_t, error> copy(const writer& w, const reader& r);

    SGCL_API async::task<expected<size_t, error>> async_copy(writer w, reader r);
}

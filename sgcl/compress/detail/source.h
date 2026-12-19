//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>

#include <cstdint>
#include <cstring>
#include <exception>

namespace sgcl::inline v1::compress::detail {
    // Where an archive's bytes come from (zip, 7z): a source read at
    // offsets — any io::random_source (an io::file, an SFTP file, a class of
    // the program's), held as long as the archive lives — or bytes in memory
    // (held when they are managed; an unmanaged buffer is the caller's to
    // keep)
    struct Source {
        io::random_source input;   // none: the bytes in memory
        io::file file;             // the file the archive opened itself from a path: closed by its close()
        slice<const byte> memory;
        uint64_t size = 0;

        // Up to n bytes at off, fewer only at the end. An exception the
        // source's class throws is caught here and kept in thrown — the
        // place of the one read operation under way (an entry's reader, a
        // folder's decoder, an open), never this shared Source — and the
        // read fails as an ordinary read failure does, so the decoders above
        // unwind unchanged; the operation's public boundary rethrows it
        // (DESIGN 790)
        SGCL_API expected<size_t, io::error> read_at(uint8_t* dst, size_t n, uint64_t off, std::exception_ptr& thrown) const noexcept;

        // A task's: through the source's async_read_at (its own, or read_at
        // on the blocking pool), so dst is managed memory, and the slices
        // given carry its owner; an exception of the source's class reaches
        // the task's co_await as any exception in a task does
        SGCL_API async::task<expected<size_t, io::error>> async_read_at(slice<byte> dst, uint64_t off) const noexcept;
    };

    // A source's size for a task: its stream_size on the blocking pool, as
    // a read_at without an async form runs there, since a source's may wait
    // (an SFTP file's is a FSTAT the thread waits for, a program's class may
    // block) and a wait never holds a worker (DESIGN 846)
    SGCL_API async::task<expected<uint64_t, io::error>> async_stream_size(io::random_source source) noexcept;
}

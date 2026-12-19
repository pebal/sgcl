//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The halves a stream lacks, made from the other on the blocking pool
// (src/io/reader.cpp, writer.cpp). The pool is given only slices, which hold
// their owners (a slice always holds its owner: the constructor with the
// owner refuses a null one with elements), never plain memory: its job may
// outlive the frame of a task let go of, and plain memory with it.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <type_traits>

namespace sgcl::inline v1::io::detail {
    // Bytes copied into a managed block of their size (8 KB, 32 KB, or a
    // buffer of theirs), which the slice returned holds; none for none
    inline slice<const byte> copied_to_block(span<const byte> data) noexcept {
        if (data.empty()) {
            return slice<const byte>();
        }
        slice<byte> b = AsyncStage::room(data.size());
        sgcl::detail::copy_bytes(b.data(), data.data(), data.size());
        return slice<const byte>(b.owner(), b.data(), data.size());
    }

    // A read on the pool into buffer (read(span<byte>) run there): the job
    // holds the slice and so its owner, which a task let go of leaves to
    // the job alone
    template<class Read>
    async::task<expected<size_t, error>> read_via_pool(slice<byte> buffer, Read read) noexcept(std::is_nothrow_move_constructible_v<Read>) {
        co_return co_await async::spawn_blocking([read, buffer]() mutable { return read(buffer); });
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/refill.h
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/encoding/detail/refill.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    expected<size_t, io::error> refill_waited(const io::reader& in, const slice<byte>& room) {
        return std::move(async::spawn(in.async_read(room)).wait());   // wait() gives the task's result by reference: moved out
    }
}

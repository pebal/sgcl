//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's part of sgcl/hash/mixin/hasher.h: of_file's open (io's file
// stays out of the hashers' header)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/hash/mixin/hasher.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/reader.h>

#include <utility>

namespace sgcl::inline v1::hash::detail {
    expected<io::reader, io::error> open_for_hash(string_view path) {
        auto f = io::open(string(path));
        if (!f) {
            return io::detail::fail(f);
        }
        return io::reader(std::move(*f));
    }

    async::task<expected<io::reader, io::error>> async_open_for_hash(string path) noexcept {
        auto f = co_await io::async_open(path);
        if (!f) {
            co_return io::detail::fail(f);
        }
        co_return io::reader(std::move(*f));
    }
}

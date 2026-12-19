//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/writer.h (DESIGN 763)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/io/functions.h>
#include <src/io/pool.h>

#include <cerrno>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
        int StreamDescriptor::dup(const writer& w) noexcept {
            if (!w._table) {
                errno = EBADF;
                return -1;
            }
            return w._table->dup_fd(w._object);
        }

        async::task<expected<size_t, error>> write_on_pool(writer self, slice<const byte> data) noexcept {
            co_return co_await async::spawn_blocking([self, data]() mutable { return self.write(data); });
        }

        expected<size_t, error> write_through_async(const writer& self, span<const byte> data) {
            return async::spawn(self.async_write(copied_to_block(data))).wait();
        }

        async::task<expected<void, error>> close_on_pool(writer self) noexcept {
            co_return co_await async::spawn_blocking([self]() mutable { return self.close(); });
        }
    }

    // the value in the frame, alive across the wait (the value the
    // provider made is a temporary of the caller's expression); the byte in
    // a managed block, since the write keeps a slice with its owner (DESIGN 825)
    async::task<expected<size_t, error>> writer::_async_write_byte(writer self, byte b) noexcept {
        const vector<byte> one(1, b);
        co_return co_await self.async_write(one.as_slice());
    }

    expected<size_t, error> writer::copy_from(const reader& r) const {
        return io::copy(*this, r);   // this writer's logic_error first (copy checks the writer first)
    }

    async::task<expected<size_t, error>> writer::async_copy_from(reader r) const {
        return io::async_copy(*this, std::move(r));
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/source.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/error.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <system_error>

namespace sgcl::inline v1::compress::detail {
    auto Source::async_read_at(slice<byte> dst, uint64_t off) const noexcept -> async::task<expected<size_t, io::error>> {
        if (!input) {
            std::exception_ptr none;   // bytes in memory throw nothing
            co_return read_at(reinterpret_cast<uint8_t*>(dst.data()), dst.size(), off, none);
        }
        size_t got = 0;
        while (got < dst.size()) {
            auto r = co_await input.async_read_at(dst.subslice(got), off + got);
            if (!r) {
                co_return io::detail::fail(r);
            }
            if (*r == 0) {
                break;
            }
            got += std::min(*r, dst.size() - got);   // a source that answers past the room: within it (review F5)
        }
        co_return got;
    }

    async::task<expected<uint64_t, io::error>> async_stream_size(io::random_source source) noexcept {
        co_return co_await async::spawn_blocking([source] {
            return source.stream_size();
        });
    }
}

namespace sgcl::inline v1::compress::detail {
    namespace {
        // The read failure that stands for an exception of the source's
        // class on its way to the operation's boundary (never seen there:
        // the boundary rethrows the exception)
        SGCL_NOINLINE io::error thrown_by_source() noexcept {
            return io::error(std::make_error_code(std::errc::io_error), "read_at", "a source that threw");
        }
    }

    auto Source::read_at(uint8_t* dst, size_t n, uint64_t off, std::exception_ptr& thrown) const noexcept -> expected<size_t, io::error> {
        if (!input) {
            if (off >= memory.size()) {
                return 0;
            }
            size_t k = size_t(std::min<uint64_t>(n, memory.size() - off));
            sgcl::detail::copy_bytes(dst, bytes(memory) + off, k);
            return k;
        }
        size_t got = 0;
        try {
            while (got < n) {
                auto r = input.read_at(span<byte>(reinterpret_cast<byte*>(dst + got), n - got), off + got);
                if (!r) {
                    return io::detail::fail(r);
                }
                if (*r == 0) {
                    break;
                }
                got += std::min(*r, n - got);   // a source that answers past the room: within it (review F5)
            }
        } catch (...) {
            thrown = std::current_exception();
            return io::detail::fail(thrown_by_source());
        }
        return got;
    }
}

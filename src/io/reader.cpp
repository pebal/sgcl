//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/reader.h: the derived operations of any reader,
// compiled once over the value (DESIGN 763), and the halves made on the pool
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/gathered.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <src/io/pool.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
        int StreamDescriptor::dup(const reader& r) noexcept {
            if (!r._table) {
                errno = EBADF;
                return -1;
            }
            return r._table->dup_fd(r._object);
        }

        async::task<expected<void, error>> closed_now() noexcept {
            co_return expected<void, error>();
        }

        async::task<expected<size_t, error>> read_on_pool(reader self, slice<byte> buffer) noexcept {
            co_return co_await read_via_pool(buffer, [self](span<byte> b) mutable { return self.read(b); });
        }

        expected<size_t, error> read_through_async(const reader& self, span<byte> buffer) {
            if (buffer.empty()) {
                return async::spawn(self.async_read(slice<byte>())).wait();
            }
            const slice<byte> block = AsyncStage::room(buffer.size()).first(buffer.size());
            auto r = async::spawn(self.async_read(block)).wait();
            if (r && *r) {
                sgcl::detail::copy_bytes(buffer.data(), block.data(), std::min(*r, buffer.size()));
            }
            return r;
        }

        async::task<expected<void, error>> close_on_pool(reader self) noexcept {
            co_return co_await async::spawn_blocking([self]() mutable { return self.close(); });
        }

        namespace {
            // The bound of read_full_through_async's block: a block of the
            // buffer's size would hold a second copy of the whole buffer;
            // the chunk bounds that at 1 MB, for one spawn and wait a MB
            // (DESIGN 831 point 8).
            constexpr size_t BounceChunk = size_t(1) << 20;
        }

        // read_full of a value whose read goes through the bounce: one
        // block for the rest of the operation, of the rest's size up to
        // BounceChunk, filled by the async form (the class's own, else the
        // loop over async_read on the block) a chunk at a time and the
        // bytes it reports copied out after each wait: all of them, or the
        // error's count() at the front (the bytes read before the stream
        // ended, Go's n), that count then made the whole operation's, the
        // `done` bytes a loop over read put in the front included. The rest
        // of the block, never written, is never copied.
        SGCL_NOINLINE expected<size_t, error> read_full_through_async(const reader& self, span<byte> b, size_t done) {
            const size_t chunk = std::min(b.size() - done, BounceChunk);
            const slice<byte> block = AsyncStage::room(chunk).first(chunk);
            while (done < b.size()) {
                const size_t m = std::min(chunk, b.size() - done);
                auto r = async::spawn(self.async_read_full(block.first(m))).wait();
                const size_t filled = std::min(r ? *r : r.error().count(), m);
                if (filled) {
                    sgcl::detail::copy_bytes(b.data() + done, block.data(), filled);
                }
                if (!r) {
                    if (done == 0 || !r.error().is_eof()) {
                        return r;   // another failure as the stream gave it, as the loop over read hands it on
                    }
                    return fail(error(r.error().code(), r.error().op(), r.error().path(), done + filled));
                }
                if (*r == 0) {   // the end before this chunk's first byte
                    if (done == 0) {
                        return 0;   // the end of the stream, Go's io.EOF
                    }
                    return fail(error(errc::unexpected_eof, "read", {}, done));
                }
                done += filled;
            }
            return done;
        }

        // The question asked with the request's size: a buffered_reader
        // over a bouncing source answers no for a request under 8 KB,
        // which its block serves or a refill of it does, and the loop
        // over read is a copy
        expected<size_t, error> generic_read_full(const reader& self, void*, span<byte> b) {
            if (b.empty()) {
                return 0;
            }
            if (reads_through_async(self, b.size())) [[unlikely]] {
                return read_full_through_async(self, b, 0);
            }
            size_t n = 0;
            while (n < b.size()) {
                auto got = self.read(b.subspan(n));
                if (!got) {
                    return fail(got);
                }
                if (*got == 0) {
                    if (n == 0) {
                        return 0;   // the end before the first byte: the end of the stream, Go's io.EOF
                    }
                    return fail(error(errc::unexpected_eof, "read", {}, n));   // part way: Go's ErrUnexpectedEOF, n beside it
                }
                n += *got;
            }
            return n;
        }

        async::task<expected<size_t, error>> generic_async_read_full(reader self, void*, slice<byte> b) noexcept {
            size_t n = 0;
            while (n < b.size()) {
                auto got = co_await self.async_read(b.subspan(n));
                if (!got) {
                    co_return fail(got);
                }
                if (*got == 0) {
                    if (n == 0) {
                        co_return 0;
                    }
                    co_return fail(error(errc::unexpected_eof, "read", {}, n));
                }
                n += *got;
            }
            co_return n;
        }

        // Over a value whose read goes through the bounce, the async form
        // once, waited for here (its managed blocks of 8 and 32 KB, filled
        // in turn): a loop of read into the gathered room would make a
        // block of the room's size for every piece the stream gives. The
        // request is the rest of the stream, however long: a
        // buffered_reader over such a source answers yes whatever its
        // block holds, and its async_read gives that first
        expected<vector<byte>, error> generic_read_all(const reader& self, void*) {
            if (reads_through_async(self, SIZE_MAX)) [[unlikely]] {
                return std::move(async::spawn(self.async_read_all()).wait());   // wait() gives the task's result by reference: moved out, never copied
            }
            Gathered all;
            for (;;) {
                auto got = self.read(all.room());
                if (!got) {
                    return fail(got);
                }
                if (*got == 0) {
                    return all.take();
                }
                all.added(*got);
            }
        }

        expected<string, error> generic_read_all_text(const reader& self, void*) {
            if (reads_through_async(self, SIZE_MAX)) [[unlikely]] {
                return std::move(async::spawn(self.async_read_all_text()).wait());   // wait() gives the task's result by reference: moved out, never copied
            }
            Gathered all;
            for (;;) {
                auto got = self.read(all.room());
                if (!got) {
                    return fail(got);
                }
                if (*got == 0) {
                    return all.take_text();
                }
                all.added(*got);
            }
        }

        namespace {
            // The reads go into managed blocks, which the slice a read on
            // the pool is given holds (a task let go of meanwhile frees
            // nothing the pool writes into): io's 8 KB first, then blocks
            // of 32 KB for a stream that proves longer, each filled before
            // the next is made; at the end, one copy into the result of
            // exactly the size: a vector of bytes, or the string itself
            // for the text (a vector first and the string made of it were
            // a third copy). The blocks are dropped then: for 100 KB, 8 +
            // 3 x 32 KB of them, where a vector grown by doubling left 8 +
            // 16 + 32 + 64 + 128.
            template<class Out>
            async::task<expected<Out, error>> async_read_all_as(reader self) noexcept {
                tracked_ptr<IoBlock> first = make_tracked<IoBlock>();
                size_t in_first = 0;
                vector<tracked_ptr<CopyBlock>> more;
                size_t in_last = 0;
                for (;;) {
                    slice<byte> room;
                    if (in_first < first->size()) {
                        room = slice<byte>(first, first->data() + in_first, first->size() - in_first);
                    } else {
                        if (more.empty() || in_last == more.back()->size()) {
                            more.push_back(make_tracked<CopyBlock>());
                            in_last = 0;
                        }
                        auto& last = more.back();
                        room = slice<byte>(last, last->data() + in_last, last->size() - in_last);
                    }
                    auto got = co_await self.async_read(room);
                    if (!got) {
                        co_return fail(got);
                    }
                    if (*got == 0) {
                        break;
                    }
                    (more.empty() ? in_first : in_last) += *got;
                }
                size_t total = in_first + (more.empty() ? 0 : (more.size() - 1) * config::io_copy_buffer_size + in_last);
                auto copy = [&](void* to) {
                    auto at = static_cast<byte*>(to);
                    sgcl::detail::copy_bytes(at, first->data(), in_first);
                    at += in_first;
                    for (size_t i = 0; i < more.size(); ++i) {
                        size_t n = i + 1 < more.size() ? config::io_copy_buffer_size : in_last;
                        sgcl::detail::copy_bytes(at, more[i]->data(), n);
                        at += n;
                    }
                };
                if constexpr (std::is_same_v<Out, string>) {
                    co_return sgcl::detail::StringAccess::filled<string>(total, copy);
                } else {
                    vector<byte> out(total);
                    copy(out.data());
                    co_return out;
                }
            }
        }

        async::task<expected<vector<byte>, error>> generic_async_read_all(reader self, void*) noexcept {
            return async_read_all_as<vector<byte>>(std::move(self));
        }

        async::task<expected<string, error>> generic_async_read_all_text(reader self, void*) noexcept {
            return async_read_all_as<string>(std::move(self));
        }
    }

    // this reader's logic_error first, when it is empty
    expected<size_t, error> reader::copy_to(const writer& w) const {
        (void)_ops();
        return io::copy(w, *this);
    }

    async::task<expected<size_t, error>> reader::async_copy_to(writer w) const {
        (void)_ops();
        return io::async_copy(std::move(w), *this);
    }
}

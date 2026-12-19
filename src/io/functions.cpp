//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/functions.h: the algorithms over the values, one
// body each (DESIGN 763)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::io {
    expected<size_t, error> read_full(const reader& r, span<byte> buffer) {
        return r.read_full(buffer);
    }

    async::task<expected<size_t, error>> async_read_full(reader r, slice<byte> buffer) {
        return r.async_read_full(buffer);
    }

    expected<vector<byte>, error> read_all(const reader& r) {
        return r.read_all();
    }

    async::task<expected<vector<byte>, error>> async_read_all(reader r) {
        return r.async_read_all();
    }

    expected<string, error> read_all_text(const reader& r) {
        return r.read_all_text();
    }

    async::task<expected<string, error>> async_read_all_text(reader r) {
        return r.async_read_all_text();
    }

    namespace detail {
        namespace {
            // An empty writer's or reader's logic_error at the call, the
            // writer's first as it is the first argument
            void check_values(const writer& w, const reader& r) {
                if (!w) [[unlikely]] {
                    used_empty_value("io::writer");
                }
                if (!r) [[unlikely]] {
                    used_empty_value("io::reader");
                }
            }

            // The copy through a block, whatever the two have of their own
            expected<size_t, error> copy_loop(const writer& w, const reader& r) {
                StackCopyBlock block;
                size_t total = 0;
                for (;;) {
                    const span<byte> room(block.data(), block.size());
                    auto got = r.read(room);
                    if (!got) {
                        return fail(got);
                    }
                    if (*got == 0) {
                        return total;
                    }
                    auto put = w.write(span<const byte>(room.first(*got)));
                    if (!put) {
                        return fail(put);
                    }
                    total += *got;
                }
            }

            // The copy through a managed block (the reads may run on the
            // pool and outlive the frame of a task let go of)
            async::task<expected<size_t, error>> async_copy_loop(writer w, reader r) noexcept {
                tracked_ptr<CopyBlock> block = make_tracked<CopyBlock>();
                size_t total = 0;
                for (;;) {
                    slice<byte> room(block, block->data(), block->size());
                    auto got = co_await r.async_read(room);
                    if (!got) {
                        co_return fail(got);
                    }
                    if (*got == 0) {
                        co_return total;
                    }
                    auto put = co_await w.async_write(slice<const byte>(room.first(*got)));
                    if (!put) {
                        co_return fail(put);
                    }
                    total += *got;
                }
            }
        }
    }

    expected<size_t, error> copy(const writer& w, const reader& r) {
        detail::check_values(w, r);
        const auto* rt = detail::ValueAccess::table(r);
        if (rt->write_to) {
            return rt->write_to(r, detail::ValueAccess::object(r), w);
        }
        const auto* wt = detail::ValueAccess::table(w);
        if (wt->read_from) {
            return wt->read_from(w, detail::ValueAccess::object(w), r);
        }
        return detail::copy_loop(w, r);
    }

    async::task<expected<size_t, error>> async_copy(writer w, reader r) {
        detail::check_values(w, r);   // before the task
        const auto* rt = detail::ValueAccess::table(r);
        if (rt->async_write_to) {
            return rt->async_write_to(r, detail::ValueAccess::object(r), std::move(w));
        }
        const auto* wt = detail::ValueAccess::table(w);
        if (wt->async_read_from) {
            return wt->async_read_from(w, detail::ValueAccess::object(w), std::move(r));
        }
        return detail::async_copy_loop(std::move(w), std::move(r));
    }
}

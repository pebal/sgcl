//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/files.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    expected<string, error> read_bounded(const io::reader& in, size_t max) {
        if (in && io::detail::reads_through_async(in, SIZE_MAX)) [[unlikely]] {
            // a source whose read is io's bounce: a read of the rest of
            // the doubled buffer would make a block of that size for every
            // piece the stream gives (DESIGN 836); the task's form once,
            // its reads into one copy block, waited for here. The question
            // reads the value's table: an empty value is not asked and
            // reaches in.read below, which throws its logic_error
            return std::move(async::spawn(async_read_bounded(in, max)).wait());
        }
        std::string all;
        size_t n = 0;
        const size_t cap = max < SIZE_MAX ? max + 1 : SIZE_MAX;   // one byte past max tells it is passed
        for (;;) {
            if (n == all.size()) {
                if (n >= cap) {
                    error e(errc::limit_exceeded, 0, string("a text past max_size"));
                    return unexpected(std::move(ErrorAccess::without_place(e)));
                }
                const size_t grow = std::max<size_t>(all.size(), config::io_buffer_size);
                all.resize(std::min(cap, all.size() + grow));
            }
            auto got = in.read(span<byte>(reinterpret_cast<byte*>(all.data() + n), all.size() - n));
            if (!got) {
                return unexpected(error(got.error(), 0));
            }
            if (*got == 0) {
                break;
            }
            n += *got;
        }
        if (n > max) {
            error e(errc::limit_exceeded, 0, string("a text past max_size"));
            return unexpected(std::move(ErrorAccess::without_place(e)));
        }
        return string(std::string_view(all.data(), n));
    }

    async::task<expected<string, error>> async_read_bounded(io::reader in, size_t max) noexcept {
        // the text gathered across the reads' suspensions, the task's frame's
        // (RULES 3.6 e): counted plain memory, at most max + an io block,
        // freed when the task ends (DESIGN 1418)
        sgcl::detail::CountedString all;
        tracked_ptr<io::detail::CopyBlock> block = make_tracked<io::detail::CopyBlock>();
        for (;;) {
            const size_t room = max - all.size();
            const size_t ask = room < block->size() ? room + 1 : block->size();
            auto got = co_await in.async_read(slice<byte>(block, block->data(), ask));
            if (!got) {
                co_return unexpected(error(got.error(), 0));
            }
            if (*got == 0) {
                break;
            }
            if (*got > room) {
                error e(errc::limit_exceeded, 0, string("a text past max_size"));
                co_return unexpected(std::move(ErrorAccess::without_place(e)));
            }
            all.append(reinterpret_cast<const char*>(block->data()), *got);
        }
        co_return string(std::string_view(all));
    }
}

namespace sgcl::inline v1::encoding::detail {
    error file_error(const io::error& e) noexcept {
        error f(e, 0);
        return std::move(ErrorAccess::without_place(f));
    }
}

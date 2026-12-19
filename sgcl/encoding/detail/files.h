//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <string>
#include <utility>

// What the formats' load and save share (json, xml, csv, yaml, toml; DESIGN 285/312):
// the file opened for a reader, the text written with a new line after it.
// An error of the file rather than of its text (it does not open, read,
// write or close) has no place: "input/output error: open cfg.json: No
// such file or directory", not "offset 0: ..."
namespace sgcl::inline v1::encoding::detail {
    // The stream's error as the error of a file: no place
    SGCL_API error file_error(const io::error& e) noexcept;

    // f(reader) over the file, the file closed after it; a file that does
    // not open is errc::io, one that fails while it is read the same, both
    // without a place
    template<class F>
    auto with_file(const string& path, F f) noexcept(noexcept(f(std::declval<const io::reader&>()))) -> decltype(f(std::declval<const io::reader&>())) {
        auto file = io::open(path);
        if (!file) {
            return unexpected(file_error(file.error()));
        }
        auto r = f(io::reader(*file));
        (void)file->close();
        if (!r && r.error().io_error()) {
            ErrorAccess::without_place(r.error());
        }
        return r;
    }

    // A stream read to its end, at most max bytes: errc::limit_exceeded
    // as soon as a byte past them arrives, before more is read or held
    // (the audit's group (l): a format's max_size checked after the whole
    // stream was in memory let a peer send gigabytes first). Reads of
    // the stream's own size, the buffer grown by doubling, never past
    // max + 1 bytes; over a source whose read is io's bounce
    // (io::detail::reads_through_async), the task's form below, waited for
    SGCL_API expected<string, error> read_bounded(const io::reader& in, size_t max);

    // The same for a task: each read into io's managed copy block (a read
    // on the pool writes into memory that its slice keeps), the bytes
    // gathered after it; a read asks for no more than one byte past max
    // (a whole block of 32 KiB was read past a max_size of 1000)
    SGCL_API async::task<expected<string, error>> async_read_bounded(io::reader in, size_t max) noexcept;

    // The text into the file, made or written over, a new line after it
    SGCL_INLINE_HOT expected<void, error> save_text(string_view path, string_view text) {
        std::string all(text.data(), text.size());
        all += '\n';
        if (auto w = io::write_file(path, string(all)); !w) {
            return unexpected(file_error(w.error()));
        }
        return {};
    }

    // A document's text into the file as it is (YAML's and TOML's end
    // every line already)
    SGCL_INLINE_HOT expected<void, error> save_document(string_view path, string_view text) {
        if (auto w = io::write_file(path, text); !w) {
            return unexpected(file_error(w.error()));
        }
        return {};
    }
}

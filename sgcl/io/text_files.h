//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/watch.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

// The text files of a tree, by name: what a set of templates
// (txt::stencil_set), a catalogue of translations or the assets of a
// server read at startup, from the disk, from memory or from files compiled
// into the program — and, while a program is being written, read again
// after each save.
namespace sgcl::inline v1::io {
    // How much a reading may take: the files and their bytes together
    struct text_files_options {
        size_t max_files = 4096;
        uint64_t max_bytes = uint64_t(64) << 20;   // 64 MiB
    };

    // The text of every file of the tree whose name matches the pattern
    // (glob_pattern's syntax: "**/*.html", "mail/*.{txt,html}"), by its name
    // in the tree ("mail/welcome.txt"). A file that is not UTF-8 is
    // errc::invalid_argument naming it; more than max_files files or
    // max_bytes bytes in all is errc::limit_exceeded, found before the
    // file past the limit is read
    SGCL_API expected<sorted_map<string, string>, error> read_text_files(const fs& tree, string_view pattern,
                                                                         const text_files_options& options = {});

    // How the files are kept current
    struct watched_files_options {
        text_files_options limits;
        duration coalesce = duration(std::chrono::milliseconds(100));   // the changes within it read once
        function<void(const error&)> on_error;                           // empty: the error written to stderr
    };

    // The same files kept current, for a program being written: read now,
    // then read again after each change under the directory (io::watch over
    // its whole tree, the changes within `coalesce` read once) and sent as
    // a new version when they differ. A reading that fails keeps the version
    // before it and is handed to on_error. The watch is closed when the stop
    // is requested. On macOS a kqueue note on each of the tree's first 256
    // directories wakes it beside FSEvents (DESIGN 1051); what no note sees
    // (a file written in place, a directory past the 256th) waits for the
    // daemon. In production the files come from embedded_fs, read
    // once by read_text_files
    SGCL_API expected<async::watch<sorted_map<string, string>>, error> watch_text_files(
        const string& dir, const string& pattern, const watched_files_options& options = {},
        async::stop_token stop = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::io::text_files_options) == 16);
    static_assert(alignof(sgcl::io::text_files_options) == 8);
}
#endif
// ABI layout end
